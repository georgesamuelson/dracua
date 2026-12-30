/*
 * Portable pure-C++17 per-window UIA worker slot and LRU pool.
 *
 * Contains zero Win32 or COM headers so the exact concurrency, LRU eviction, watchdog,
 * heap-owned job state, and quarantine recovery logic is compiled and tested under
 * AddressSanitizer and UndefinedBehaviorSanitizer on macOS and Linux as well as Windows.
 */
#ifndef DRACUA_WINDOWS_WORKER_HPP
#define DRACUA_WINDOWS_WORKER_HPP

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <utility>

namespace dracua {
namespace windows {

struct WorkerPoolConfig {
    size_t max_window_slots = 16;
    uint32_t max_quarantined_workers = 32;
    uint32_t default_timeout_ms = 2000;
    uint32_t watchdog_headroom_ms = 2000;
    uint32_t max_watchdog_ms = 30000;
    int32_t timeout_status = -32;       /* DRACUA_WINDOWS_ERR_WIN_UIA_TIMEOUT */
    int32_t unresponsive_status = -5;   /* DRACUA_WINDOWS_ERR_AX_UNRESPONSIVE */
    int32_t internal_status = -99;      /* DRACUA_WINDOWS_ERR_INTERNAL */
};

struct SnapshotBudgets {
    uint32_t walk_budget_ms;
    uint32_t watchdog_ms;
};

/*
 * Computes an effective walk budget and an outer watchdog timeout such that the outer
 * watchdog is strictly larger than the walk budget, letting ordinary slow trees truncate
 * cleanly inside the walk instead of tripping a worker timeout.
 */
inline SnapshotBudgets compute_snapshot_budgets(uint32_t requested_walk_ms,
                                                uint32_t headroom_ms = 2000,
                                                uint32_t max_watchdog_ms = 30000) {
    if (max_watchdog_ms < 2) max_watchdog_ms = 2;
    if (headroom_ms == 0) headroom_ms = 1;
    if (headroom_ms >= max_watchdog_ms) headroom_ms = max_watchdog_ms - 1;

    uint32_t walk = requested_walk_ms == 0 ? 1u : requested_walk_ms;
    uint32_t max_walk = max_watchdog_ms - headroom_ms;
    if (walk > max_walk) walk = max_walk;

    uint64_t outer = static_cast<uint64_t>(walk) + static_cast<uint64_t>(headroom_ms);
    if (outer > static_cast<uint64_t>(max_watchdog_ms)) {
        outer = static_cast<uint64_t>(max_watchdog_ms);
    }
    return SnapshotBudgets{walk, static_cast<uint32_t>(outer)};
}

struct WindowKey {
    int32_t pid = 0;
    uint64_t window_id = 0;

    bool operator==(const WindowKey &other) const {
        return pid == other.pid && window_id == other.window_id;
    }
};

struct WindowKeyHash {
    size_t operator()(const WindowKey &k) const noexcept {
        uint64_t a = static_cast<uint64_t>(static_cast<uint32_t>(k.pid));
        uint64_t b = k.window_id;
        uint64_t h = (a * 11400714819323198485ULL) ^ (b + 0x9e3779b97f4a7c15ULL);
        h ^= (h >> 30);
        h *= 0xbf58476d1ce4e5b9ULL;
        h ^= (h >> 27);
        return static_cast<size_t>(h);
    }
};

struct PoolSharedState {
    std::atomic<uint32_t> quarantined_workers{0};
    std::atomic<uint32_t> live_workers{0};
    std::mutex exit_mu;
    std::condition_variable exit_cv;
};

template <typename ThreadContext>
class UiaWorkerPool {
public:
    using InitFn = std::function<bool(ThreadContext &)>;
    using UninitFn = std::function<void(ThreadContext &)>;

    struct QueuedJob {
        std::mutex mu;
        std::condition_variable cv;
        bool done = false;
        int32_t status = -99;
        std::function<int32_t(ThreadContext &)> run;
    };

    class Slot : public std::enable_shared_from_this<Slot> {
    public:
        Slot(int32_t pid, uint64_t window_id, uint64_t epoch, uint64_t lru_clock,
             WorkerPoolConfig config, std::shared_ptr<PoolSharedState> shared, InitFn init_fn,
             UninitFn uninit_fn)
            : pid_(pid),
              window_id_(window_id),
              epoch_(epoch),
              lru_clock_(lru_clock),
              config_(config),
              shared_(std::move(shared)),
              init_fn_(std::move(init_fn)),
              uninit_fn_(std::move(uninit_fn)) {}

        int32_t pid() const noexcept { return pid_; }
        uint64_t window_id() const noexcept { return window_id_; }
        uint64_t epoch() const noexcept { return epoch_; }
        uint64_t lru_clock() const noexcept { return lru_clock_; }
        void set_lru_clock(uint64_t clock) noexcept { lru_clock_ = clock; }

        bool is_closed() const {
            std::lock_guard<std::mutex> lock(mu_);
            return shutdown_ || quarantined_;
        }

        void request_shutdown() {
            std::deque<std::shared_ptr<QueuedJob>> abandoned;
            {
                std::lock_guard<std::mutex> lock(mu_);
                shutdown_ = true;
                abandoned.swap(queue_);
            }
            fail_jobs(abandoned, config_.unresponsive_status);
            cv_.notify_all();
        }

        /*
         * Submits a heap-owned job state to the worker thread and waits up to timeout_ms.
         * Callers must place all job inputs and outputs inside `state` and pass a function
         * that operates on `(ThreadContext &, JobState &)` with zero stack-reference captures.
         */
        template <typename JobState, typename Fn>
        int32_t run_job(std::shared_ptr<JobState> state, Fn fn, uint32_t timeout_ms) {
            if (!state) return config_.internal_status;
            if (timeout_ms == 0) timeout_ms = config_.default_timeout_ms;

            auto job = std::make_shared<QueuedJob>();
            job->status = config_.internal_status;
            job->run = [state = std::move(state),
                        fn = std::move(fn)](ThreadContext &ctx) mutable -> int32_t {
                return fn(ctx, *state);
            };

            {
                std::lock_guard<std::mutex> lock(mu_);
                if (shutdown_ || quarantined_ || worker_exited_) {
                    return config_.unresponsive_status;
                }
                queue_.push_back(job);
            }
            cv_.notify_one();

            std::unique_lock<std::mutex> jlock(job->mu);
            bool finished = job->cv.wait_for(
                jlock, std::chrono::milliseconds(timeout_ms), [&job]() { return job->done; });
            if (finished) {
                return job->status;
            }
            jlock.unlock();

            std::deque<std::shared_ptr<QueuedJob>> abandoned;
            {
                std::lock_guard<std::mutex> lock(mu_);
                quarantined_ = true;
                shutdown_ = true;
                if (!worker_exited_ && !counted_quarantined_) {
                    counted_quarantined_ = true;
                    shared_->quarantined_workers.fetch_add(1, std::memory_order_acq_rel);
                }
                abandoned.swap(queue_);
            }
            fail_jobs(abandoned, config_.unresponsive_status);
            cv_.notify_all();
            return config_.timeout_status;
        }

        void start_thread() {
            auto self = this->shared_from_this();
            shared_->live_workers.fetch_add(1, std::memory_order_acq_rel);
            std::thread([self = std::move(self)]() { self->worker_loop(); }).detach();
        }

    private:
        static void fail_jobs(std::deque<std::shared_ptr<QueuedJob>> &jobs, int32_t status) {
            for (auto &j : jobs) {
                {
                    std::lock_guard<std::mutex> lock(j->mu);
                    if (!j->done) {
                        j->status = status;
                        j->done = true;
                    }
                }
                j->cv.notify_all();
            }
            jobs.clear();
        }

        void worker_loop() {
            ThreadContext ctx{};
            bool init_ok = true;
            if (init_fn_) {
                try {
                    init_ok = init_fn_(ctx);
                } catch (...) {
                    init_ok = false;
                }
            }
            /* Close a slot that never set up, so the next call for this window gets a fresh one. */
            if (!init_ok) request_shutdown();

            for (;;) {
                std::shared_ptr<QueuedJob> current;
                {
                    std::unique_lock<std::mutex> lock(mu_);
                    cv_.wait(lock, [this]() {
                        return shutdown_ || quarantined_ || !queue_.empty();
                    });
                    if (shutdown_ || quarantined_) {
                        break;
                    }
                    current = std::move(queue_.front());
                    queue_.pop_front();
                }

                int32_t res = config_.unresponsive_status;
                if (current && current->run) {
                    try {
                        res = current->run(ctx);
                    } catch (...) {
                        res = config_.internal_status;
                    }
                }

                if (current) {
                    {
                        std::lock_guard<std::mutex> jlock(current->mu);
                        current->status = res;
                        current->done = true;
                    }
                    current->cv.notify_all();
                    current.reset();
                }
            }

            if (uninit_fn_) {
                try {
                    uninit_fn_(ctx);
                } catch (...) {
                }
            }

            std::deque<std::shared_ptr<QueuedJob>> leftover;
            {
                std::lock_guard<std::mutex> lock(mu_);
                worker_exited_ = true;
                if (counted_quarantined_) {
                    counted_quarantined_ = false;
                    shared_->quarantined_workers.fetch_sub(1, std::memory_order_acq_rel);
                }
                leftover.swap(queue_);
            }
            fail_jobs(leftover, config_.unresponsive_status);

            {
                std::lock_guard<std::mutex> lock(shared_->exit_mu);
                shared_->live_workers.fetch_sub(1, std::memory_order_acq_rel);
            }
            shared_->exit_cv.notify_all();
        }

        int32_t pid_;
        uint64_t window_id_;
        uint64_t epoch_;
        uint64_t lru_clock_;
        WorkerPoolConfig config_;
        std::shared_ptr<PoolSharedState> shared_;
        InitFn init_fn_;
        UninitFn uninit_fn_;

        mutable std::mutex mu_;
        std::condition_variable cv_;
        bool shutdown_ = false;
        bool quarantined_ = false;
        bool counted_quarantined_ = false;
        bool worker_exited_ = false;
        std::deque<std::shared_ptr<QueuedJob>> queue_;
    };

    explicit UiaWorkerPool(WorkerPoolConfig config = {}, InitFn init_fn = {},
                           UninitFn uninit_fn = {})
        : config_(config),
          init_fn_(std::move(init_fn)),
          uninit_fn_(std::move(uninit_fn)),
          shared_(std::make_shared<PoolSharedState>()) {}

    ~UiaWorkerPool() { shutdown_all(); }

    UiaWorkerPool(const UiaWorkerPool &) = delete;
    UiaWorkerPool &operator=(const UiaWorkerPool &) = delete;

    std::shared_ptr<Slot> acquire_slot(int32_t pid, uint64_t window_id) {
        std::lock_guard<std::mutex> lock(slots_mu_);

        for (auto it = slots_.begin(); it != slots_.end();) {
            if (it->second->is_closed()) {
                it = slots_.erase(it);
            } else {
                ++it;
            }
        }

        WindowKey key{pid, window_id};
        auto found = slots_.find(key);
        if (found != slots_.end()) {
            found->second->set_lru_clock(++lru_clock_);
            return found->second;
        }

        if (shared_->quarantined_workers.load(std::memory_order_acquire) >=
            config_.max_quarantined_workers) {
            return nullptr;
        }

        if (slots_.size() >= config_.max_window_slots) {
            auto oldest = std::min_element(
                slots_.begin(), slots_.end(), [](const auto &a, const auto &b) {
                    return a.second->lru_clock() < b.second->lru_clock();
                });
            if (oldest != slots_.end()) {
                oldest->second->request_shutdown();
                slots_.erase(oldest);
            }
        }

        uint64_t epoch = next_epoch_.fetch_add(1, std::memory_order_relaxed);
        auto fresh = std::make_shared<Slot>(pid, window_id, epoch, ++lru_clock_, config_, shared_,
                                            init_fn_, uninit_fn_);
        fresh->start_thread();
        slots_.emplace(key, fresh);
        return fresh;
    }

    void shutdown_all() {
        std::unordered_map<WindowKey, std::shared_ptr<Slot>, WindowKeyHash> dying;
        {
            std::lock_guard<std::mutex> lock(slots_mu_);
            dying.swap(slots_);
        }
        for (auto &kv : dying) {
            kv.second->request_shutdown();
        }
    }

    uint32_t quarantined_count() const noexcept {
        return shared_->quarantined_workers.load(std::memory_order_acquire);
    }

    uint32_t live_worker_count() const noexcept {
        return shared_->live_workers.load(std::memory_order_acquire);
    }

    size_t active_slot_count() const {
        std::lock_guard<std::mutex> lock(slots_mu_);
        return slots_.size();
    }

    bool wait_for_quarantine_at_most(uint32_t target, uint32_t timeout_ms) const {
        std::unique_lock<std::mutex> lock(shared_->exit_mu);
        return shared_->exit_cv.wait_for(
            lock, std::chrono::milliseconds(timeout_ms), [this, target]() {
                return shared_->quarantined_workers.load(std::memory_order_acquire) <= target;
            });
    }

    bool wait_for_live_workers_at_most(uint32_t target, uint32_t timeout_ms) const {
        std::unique_lock<std::mutex> lock(shared_->exit_mu);
        return shared_->exit_cv.wait_for(
            lock, std::chrono::milliseconds(timeout_ms), [this, target]() {
                return shared_->live_workers.load(std::memory_order_acquire) <= target;
            });
    }

private:
    WorkerPoolConfig config_;
    InitFn init_fn_;
    UninitFn uninit_fn_;
    std::shared_ptr<PoolSharedState> shared_;
    std::atomic<uint64_t> next_epoch_{1};

    mutable std::mutex slots_mu_;
    uint64_t lru_clock_ = 0;
    std::unordered_map<WindowKey, std::shared_ptr<Slot>, WindowKeyHash> slots_;
};

}  // namespace windows
}  // namespace dracua

#endif /* DRACUA_WINDOWS_WORKER_HPP */
