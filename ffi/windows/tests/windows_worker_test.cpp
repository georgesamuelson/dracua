/*
 * Permanent C++17 Tier 1 ASan + UBSan test suite for ffi/windows/dracua_windows_worker.hpp.
 *
 * Compiled and executed by scripts/gate/ffi-windows.sh (G2-FFI-WINDOWS) with
 * -fsanitize=address,undefined and ASAN_OPTIONS=detect_stack_use_after_return=1.
 * Covers:
 *   (a) LRU eviction across 24+ windows while worker threads run/wait (0 UAF),
 *   (b) job timing out while worker writes its result after caller's stack frame returns
 *       (0 stack-use-after-return),
 *   (c) snapshot walk budget < outer watchdog so normal slow walks truncate cleanly
 *       instead of tripping the worker timeout,
 *   (d) quarantine slot recovery after a late job exits so transient slow trees never
 *       permanently exhaust quarantine slots, and
 *   (e) recovery from a failed per-slot setup without waiting for LRU eviction.
 */
#include "dracua_windows_abi.h"
#include "dracua_windows_worker.hpp"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace {

using dracua::windows::SnapshotBudgets;
using dracua::windows::UiaWorkerPool;
using dracua::windows::WorkerPoolConfig;
using dracua::windows::compute_snapshot_budgets;

int g_checks = 0;
int g_failures = 0;

#define CHECK(cond)                                                                         \
    do {                                                                                    \
        g_checks++;                                                                         \
        if (!(cond)) {                                                                      \
            g_failures++;                                                                   \
            std::printf("FAIL %s:%d %s: %s\n", __FILE__, __LINE__, __func__, #cond);        \
        }                                                                                   \
    } while (0)

struct FakeComContext {
    bool initialized = false;
    uint32_t jobs_run = 0;
};

struct Gate {
    std::mutex mu;
    std::condition_variable cv;
    bool open = false;

    void release() {
        {
            std::lock_guard<std::mutex> lock(mu);
            open = true;
        }
        cv.notify_all();
    }

    bool wait(uint32_t timeout_ms) {
        std::unique_lock<std::mutex> lock(mu);
        return cv.wait_for(lock, std::chrono::milliseconds(timeout_ms), [this]() { return open; });
    }
};

/* (a) LRU eviction across 24 windows while worker threads are active or waiting (0 UAF). */
void test_lru_eviction_no_uaf() {
    std::atomic<uint32_t> init_count{0};
    std::atomic<uint32_t> uninit_count{0};

    WorkerPoolConfig cfg{};
    cfg.max_window_slots = 8;
    cfg.max_quarantined_workers = 16;

    {
        UiaWorkerPool<FakeComContext> pool(
            cfg,
            [&init_count](FakeComContext &ctx) {
                ctx.initialized = true;
                init_count.fetch_add(1, std::memory_order_relaxed);
                return true;
            },
            [&uninit_count](FakeComContext &ctx) {
                ctx.initialized = false;
                uninit_count.fetch_add(1, std::memory_order_relaxed);
            });

        struct EchoJob {
            uint64_t wid = 0;
            std::string json;
            uint32_t seen_jobs = 0;
        };

        /* Exercise 28 distinct windows (> 3x max_window_slots) with overlapping in-flight work. */
        std::vector<std::thread> callers;
        std::atomic<int32_t> ok_count{0};
        for (uint64_t w = 1; w <= 28; w++) {
            callers.emplace_back([&pool, &ok_count, w]() {
                auto slot = pool.acquire_slot(1000 + static_cast<int32_t>(w), w);
                if (!slot) return;
                auto state = std::make_shared<EchoJob>();
                state->wid = w;
                int32_t rc = slot->run_job(
                    state,
                    [](FakeComContext &ctx, EchoJob &st) -> int32_t {
                        if (!ctx.initialized) return DRACUA_WINDOWS_ERR_AX_UNRESPONSIVE;
                        ctx.jobs_run++;
                        st.seen_jobs = ctx.jobs_run;
                        st.json = "[{\"window\":" + std::to_string(st.wid) + "}]";
                        return DRACUA_WINDOWS_OK;
                    },
                    2000);
                if (rc == DRACUA_WINDOWS_OK && !state->json.empty()) {
                    ok_count.fetch_add(1, std::memory_order_relaxed);
                }
            });
        }
        for (auto &t : callers) t.join();

        CHECK(ok_count.load() > 0);
        CHECK(pool.active_slot_count() <= cfg.max_window_slots);

        /* Sequential churn across 24 more windows to force deterministic LRU evictions. */
        for (uint64_t w = 100; w < 124; w++) {
            auto slot = pool.acquire_slot(2000, w);
            CHECK(slot != nullptr);
            auto state = std::make_shared<EchoJob>();
            state->wid = w;
            int32_t rc = slot->run_job(
                state,
                [](FakeComContext &ctx, EchoJob &st) -> int32_t {
                    ctx.jobs_run++;
                    st.seen_jobs = ctx.jobs_run;
                    st.json = "[]";
                    return DRACUA_WINDOWS_OK;
                },
                2000);
            CHECK(rc == DRACUA_WINDOWS_OK);
            CHECK(state->json == "[]");
        }
        CHECK(pool.active_slot_count() == cfg.max_window_slots);

        pool.shutdown_all();
        CHECK(pool.wait_for_live_workers_at_most(0, 5000));
    }

    CHECK(init_count.load() == uninit_count.load());
    CHECK(init_count.load() >= 24u);
}

/* (b) Timed-out job writes result after caller stack frame has returned (0 stack-UAR). */
struct LateWriteState {
    std::shared_ptr<Gate> release_gate;
    std::shared_ptr<Gate> started_gate;
    std::shared_ptr<Gate> finished_gate;
    std::string out_json;
    uint32_t nodes_visited = 0;
};

int32_t run_short_timeout_in_inner_frame(UiaWorkerPool<FakeComContext> &pool, uint64_t wid,
                                         std::shared_ptr<Gate> started_gate,
                                         std::shared_ptr<Gate> release_gate,
                                         std::shared_ptr<Gate> finished_gate) {
    /* Local stack variables that would trigger ASan stack-use-after-return if captured by [&]. */
    std::string stack_canary = "stack-frame-canary";
    uint32_t stack_nodes = 0;

    auto slot = pool.acquire_slot(3001, wid);
    if (!slot) return DRACUA_WINDOWS_ERR_AX_UNRESPONSIVE;

    /* Warm up the worker thread so scheduling startup cannot race the short timeout below. */
    struct Warmup {};
    auto warm = std::make_shared<Warmup>();
    if (slot->run_job(warm, [](FakeComContext &, Warmup &) -> int32_t { return DRACUA_WINDOWS_OK; },
                      2000) != DRACUA_WINDOWS_OK) {
        return DRACUA_WINDOWS_ERR_AX_UNRESPONSIVE;
    }

    auto state = std::make_shared<LateWriteState>();
    state->started_gate = std::move(started_gate);
    state->release_gate = std::move(release_gate);
    state->finished_gate = std::move(finished_gate);

    int32_t rc = slot->run_job(
        state,
        [](FakeComContext &, LateWriteState &st) -> int32_t {
            st.started_gate->release();
            st.release_gate->wait(5000);
            st.out_json = "[{\"index\":0,\"role\":\"Button\",\"title\":\"LateWrite\"}]";
            st.nodes_visited = 42;
            st.finished_gate->release();
            return DRACUA_WINDOWS_OK;
        },
        40);

    if (rc == DRACUA_WINDOWS_OK) {
        stack_canary = state->out_json;
        stack_nodes = state->nodes_visited;
    }
    (void)stack_canary;
    (void)stack_nodes;
    return rc;
}

void test_timeout_heap_state_no_stack_uar() {
    WorkerPoolConfig cfg{};
    cfg.max_window_slots = 8;
    cfg.max_quarantined_workers = 8;
    UiaWorkerPool<FakeComContext> pool(cfg);

    auto started = std::make_shared<Gate>();
    auto release = std::make_shared<Gate>();
    auto finished = std::make_shared<Gate>();

    int32_t rc = run_short_timeout_in_inner_frame(pool, 777, started, release, finished);
    CHECK(rc == DRACUA_WINDOWS_ERR_WIN_UIA_TIMEOUT);
    CHECK(started->wait(2000));
    CHECK(pool.quarantined_count() == 1u);

    /* Caller stack frame has returned; now let the late worker write its result. */
    release->release();
    CHECK(finished->wait(2000));
    CHECK(pool.wait_for_quarantine_at_most(0, 5000));
    CHECK(pool.quarantined_count() == 0u);

    pool.shutdown_all();
    CHECK(pool.wait_for_live_workers_at_most(0, 5000));
}

/* (c) Snapshot walk budget < outer watchdog so normal slow walks truncate cleanly. */
void test_snapshot_walk_budget_truncates_before_watchdog() {
    SnapshotBudgets b1 = compute_snapshot_budgets(100, 2000, 30000);
    CHECK(b1.walk_budget_ms == 100u);
    CHECK(b1.watchdog_ms == 2100u);
    CHECK(b1.watchdog_ms > b1.walk_budget_ms);

    SnapshotBudgets b2 = compute_snapshot_budgets(60000, 2000, 30000);
    CHECK(b2.walk_budget_ms == 28000u);
    CHECK(b2.watchdog_ms == 30000u);
    CHECK(b2.watchdog_ms > b2.walk_budget_ms);

    WorkerPoolConfig cfg{};
    cfg.watchdog_headroom_ms = 500;
    cfg.max_watchdog_ms = 5000;
    UiaWorkerPool<FakeComContext> pool(cfg);

    auto slot = pool.acquire_slot(4001, 888);
    CHECK(slot != nullptr);

    struct WalkState {
        uint32_t walk_budget_ms = 0;
        uint32_t visited = 0;
        uint32_t truncation_reason = DRACUA_WINDOWS_TRUNCATED_NONE;
        std::string out_json;
    };
    SnapshotBudgets b = compute_snapshot_budgets(40, cfg.watchdog_headroom_ms, cfg.max_watchdog_ms);
    CHECK(b.walk_budget_ms == 40u);
    CHECK(b.watchdog_ms == 540u);

    auto state = std::make_shared<WalkState>();
    state->walk_budget_ms = b.walk_budget_ms;

    int32_t rc = slot->run_job(
        state,
        [](FakeComContext &, WalkState &st) -> int32_t {
            auto start = std::chrono::steady_clock::now();
            st.out_json = "[";
            for (uint32_t i = 0; i < 100000; i++) {
                auto elapsed = static_cast<uint32_t>(
                    std::chrono::duration_cast<std::chrono::milliseconds>(
                        std::chrono::steady_clock::now() - start)
                        .count());
                if (elapsed >= st.walk_budget_ms) {
                    st.truncation_reason = DRACUA_WINDOWS_TRUNCATED_TIME;
                    break;
                }
                if (st.visited > 0) st.out_json.push_back(',');
                st.out_json.append("{\"role\":\"Control\"}");
                st.visited++;
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
            st.out_json.push_back(']');
            return DRACUA_WINDOWS_OK;
        },
        b.watchdog_ms);

    CHECK(rc == DRACUA_WINDOWS_OK);
    CHECK(state->truncation_reason == DRACUA_WINDOWS_TRUNCATED_TIME);
    CHECK(state->visited > 0u);
    CHECK(pool.quarantined_count() == 0u);

    pool.shutdown_all();
    CHECK(pool.wait_for_live_workers_at_most(0, 5000));
}

/* (d) Quarantine slots are reclaimed when late jobs finish (no permanent lockout). */
void test_quarantine_slot_recovery() {
    WorkerPoolConfig cfg{};
    cfg.max_window_slots = 4;
    cfg.max_quarantined_workers = 2;
    UiaWorkerPool<FakeComContext> pool(cfg);

    /* Fill both quarantine slots to the cap (2). */
    std::vector<std::shared_ptr<Gate>> releases;
    std::vector<std::shared_ptr<Gate>> finished_gates;
    for (uint64_t i = 0; i < 2; i++) {
        auto started = std::make_shared<Gate>();
        auto release = std::make_shared<Gate>();
        auto finished = std::make_shared<Gate>();
        int32_t rc = run_short_timeout_in_inner_frame(pool, 900 + i, started, release, finished);
        CHECK(rc == DRACUA_WINDOWS_ERR_WIN_UIA_TIMEOUT);
        CHECK(started->wait(2000));
        releases.push_back(release);
        finished_gates.push_back(finished);
    }

    CHECK(pool.quarantined_count() == 2u);
    /* While at the quarantine cap, new slots are refused cleanly. */
    CHECK(pool.acquire_slot(5000, 999) == nullptr);

    /* Release the stalled workers; quarantine slots must be reclaimed to 0. */
    for (auto &g : releases) g->release();
    for (auto &f : finished_gates) CHECK(f->wait(2000));
    CHECK(pool.wait_for_quarantine_at_most(0, 5000));
    CHECK(pool.quarantined_count() == 0u);

    /* Pool accepts fresh windows again and completes jobs normally. */
    auto recovered = pool.acquire_slot(5000, 999);
    CHECK(recovered != nullptr);
    struct PingState {
        int value = 0;
    };
    auto ping = std::make_shared<PingState>();
    int32_t rc = recovered->run_job(
        ping,
        [](FakeComContext &, PingState &st) -> int32_t {
            st.value = 7;
            return DRACUA_WINDOWS_OK;
        },
        2000);
    CHECK(rc == DRACUA_WINDOWS_OK);
    CHECK(ping->value == 7);

    pool.shutdown_all();
    CHECK(pool.wait_for_live_workers_at_most(0, 5000));
}

/* (e) A slot whose COM setup failed is replaced on the next call for the same window. */
void test_failed_setup_recovers_without_eviction() {
    std::atomic<uint32_t> attempts{0};
    WorkerPoolConfig cfg{};
    cfg.max_window_slots = 4;
    UiaWorkerPool<FakeComContext> pool(cfg, [&attempts](FakeComContext &ctx) {
        uint32_t n = attempts.fetch_add(1, std::memory_order_acq_rel);
        if (n == 1) throw 7; /* setup can fail by exception as well as by result */
        ctx.initialized = n >= 2;
        return ctx.initialized;
    });

    struct PingState {
        int value = 0;
    };
    int32_t rcs[3] = {0, 0, 0};
    int values[3] = {0, 0, 0};
    for (int i = 0; i < 3; i++) {
        auto slot = pool.acquire_slot(6001, 55);
        CHECK(slot != nullptr);
        if (!slot) return;
        auto ping = std::make_shared<PingState>();
        rcs[i] = slot->run_job(
            ping,
            [](FakeComContext &ctx, PingState &st) -> int32_t {
                if (!ctx.initialized) return DRACUA_WINDOWS_ERR_AX_UNRESPONSIVE;
                st.value = 7;
                return DRACUA_WINDOWS_OK;
            },
            2000);
        values[i] = ping->value;
    }
    CHECK(rcs[0] == DRACUA_WINDOWS_ERR_AX_UNRESPONSIVE && values[0] == 0);
    CHECK(rcs[1] == DRACUA_WINDOWS_ERR_AX_UNRESPONSIVE && values[1] == 0);
    CHECK(rcs[2] == DRACUA_WINDOWS_OK && values[2] == 7);
    CHECK(attempts.load() == 3u);
    CHECK(pool.active_slot_count() == 1u);
    CHECK(pool.quarantined_count() == 0u);

    pool.shutdown_all();
    CHECK(pool.wait_for_live_workers_at_most(0, 5000));
}

}  // namespace

int main() {
    test_lru_eviction_no_uaf();
    test_timeout_heap_state_no_stack_uar();
    test_snapshot_walk_budget_truncates_before_watchdog();
    test_quarantine_slot_recovery();
    test_failed_setup_recovers_without_eviction();
    std::printf("%d worker checks, %d failed\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
