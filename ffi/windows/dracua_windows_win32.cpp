/*
 * dracua Windows native backend (Win32 / UIA3 / pure COM-WRL WGC / SendInput / UIPI / DWM).
 *
 * Compiles exclusively under _WIN32 (C++20, zero <winrt/*> headers). All pure deterministic logic
 * (Per-Monitor V2 coordinate transforms, UIPI integrity gating, secure-desktop checks, surface
 * allowlist, password redaction, element fingerprint/writability checks, HWND owner validation,
 * DWM border compensation and verification, WGC format and PrintWindow crop helpers, and 53-bit
 * RuntimeId hashing) is embedded from dracua_windows_core.c under extern "C".
 */
#ifdef _WIN32

#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>
#include <aclapi.h>
#include <dwmapi.h>
#include <oleauto.h>
#include <sddl.h>
#include <shellscalingapi.h>
#include <uiautomation.h>
#include <wincodec.h>
#include <wtsapi32.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <roapi.h>
#include <winstring.h>
#include <wrl/client.h>
#include <wrl/event.h>
#include <wrl/wrappers/corewrappers.h>

#include <windows.foundation.h>
#include <windows.graphics.capture.h>
#include <windows.graphics.capture.interop.h>
#include <windows.graphics.directx.direct3d11.h>
#include <windows.graphics.directx.direct3d11.interop.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include "dracua_windows_internal.h"
#include "dracua_windows_worker.hpp"

/* Single-TU Windows build: embed the pure C11/C++20 core (non-Windows stubs stay excluded under _WIN32). */
extern "C" {
#include "dracua_windows_core.c"
}

using Microsoft::WRL::ComPtr;

namespace {

constexpr uint32_t kUiaTimeoutMs = 2000;
constexpr uint32_t kMaxSnapshotWatchdogMs = 30000;
constexpr size_t kMaxWindowSlots = 16;
constexpr size_t kMaxQuarantinedWorkers = 32;
constexpr size_t kMaxValueBytes = 512;
constexpr uint32_t kMaxCaptureEdgePx = 16384;
constexpr int32_t kFrameVerifyTolerancePx = 2;

/* Per-thread RAII WinRT/COM apartment guard; tolerates an existing STA (RPC_E_CHANGED_MODE). */
class RoInitGuard {
public:
    RoInitGuard() noexcept {
        HRESULT hr = RoInitialize(RO_INIT_MULTITHREADED);
        if (SUCCEEDED(hr)) {
            should_uninit_ = true;
            ok_ = true;
        } else if (hr == RPC_E_CHANGED_MODE) {
            should_uninit_ = false;
            ok_ = true;
        } else {
            should_uninit_ = false;
            ok_ = false;
        }
    }

    ~RoInitGuard() noexcept {
        if (should_uninit_) {
            RoUninitialize();
        }
    }

    RoInitGuard(const RoInitGuard &) = delete;
    RoInitGuard &operator=(const RoInitGuard &) = delete;

    bool ok() const noexcept { return ok_; }

private:
    bool should_uninit_ = false;
    bool ok_ = false;
};

int32_t verify_hwnd_owner(HWND hwnd, int32_t expected_pid, DWORD *out_owner_pid = nullptr) {
    if (out_owner_pid) *out_owner_pid = 0;
    BOOL is_win = IsWindow(hwnd);
    DWORD owner_pid = 0;
    if (is_win) {
        GetWindowThreadProcessId(hwnd, &owner_pid);
    }
    int32_t rc = dracua_win_check_hwnd_owner(expected_pid, is_win ? 1 : 0,
                                             static_cast<uint32_t>(owner_pid));
    if (rc == DRACUA_WINDOWS_OK && out_owner_pid) {
        *out_owner_pid = owner_pid;
    }
    return rc;
}

bool is_wgc_supported() noexcept {
    try {
        RoInitGuard ro_guard;
        if (!ro_guard.ok()) return false;
        ComPtr<ABI::Windows::Graphics::Capture::IGraphicsCaptureSessionStatics> statics;
        Microsoft::WRL::Wrappers::HStringReference cls(
            RuntimeClass_Windows_Graphics_Capture_GraphicsCaptureSession);
        HRESULT hr = RoGetActivationFactory(cls.Get(), IID_PPV_ARGS(&statics));
        if (FAILED(hr) || !statics) return false;
        boolean supported = FALSE;
        hr = statics->IsSupported(&supported);
        return SUCCEEDED(hr) && (supported != FALSE);
    } catch (...) {
        return false;
    }
}

bool extract_safearray_i4(SAFEARRAY *arr, std::vector<int32_t> &out) {
    if (!arr || SafeArrayGetDim(arr) != 1) return false;
    LONG lb = 0;
    LONG ub = -1;
    if (FAILED(SafeArrayGetLBound(arr, 1, &lb)) || FAILED(SafeArrayGetUBound(arr, 1, &ub)) ||
        ub < lb) {
        return false;
    }
    int32_t *raw = nullptr;
    if (FAILED(SafeArrayAccessData(arr, reinterpret_cast<void **>(&raw))) || !raw) {
        return false;
    }
    out.assign(raw, raw + (ub - lb + 1));
    SafeArrayUnaccessData(arr);
    return true;
}

void read_element_runtime_id(IUIAutomationElement *el, std::vector<int32_t> &out) {
    out.clear();
    if (!el) return;

    VARIANT vrid = {};
    VariantInit(&vrid);
    bool got_cached = false;
    if (SUCCEEDED(el->GetCachedPropertyValue(UIA_RuntimeIdPropertyId, &vrid))) {
        if (vrid.vt == (VT_ARRAY | VT_I4) && vrid.parray != nullptr) {
            got_cached = extract_safearray_i4(vrid.parray, out);
        }
        VariantClear(&vrid);
    }
    if (got_cached) return;

    /* Safe fallback only when cached UIA_RuntimeIdPropertyId was unavailable. */
    SAFEARRAY *rid_arr = nullptr;
    if (SUCCEEDED(el->GetRuntimeId(&rid_arr)) && rid_arr) {
        extract_safearray_i4(rid_arr, out);
        SafeArrayDestroy(rid_arr);
    }
}

std::once_flag g_dpi_once;

void ensure_dpi_awareness() {
    std::call_once(g_dpi_once, []() {
        SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    });
}

std::string wide_to_utf8(const wchar_t *wstr, int wlen = -1) {
    if (!wstr || wlen == 0) return {};
    int needed = WideCharToMultiByte(CP_UTF8, 0, wstr, wlen, nullptr, 0, nullptr, nullptr);
    if (needed <= 0) return {};
    std::string out(static_cast<size_t>(needed), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wstr, wlen, out.data(), needed, nullptr, nullptr);
    if (wlen < 0 && !out.empty() && out.back() == '\0') out.pop_back();
    return out;
}

std::wstring utf8_to_wide(const uint8_t *utf8, size_t len) {
    if (!utf8 || len == 0) return {};
    int needed = MultiByteToWideChar(CP_UTF8, 0, reinterpret_cast<const char *>(utf8),
                                     static_cast<int>(len), nullptr, 0);
    if (needed <= 0) return {};
    std::wstring out(static_cast<size_t>(needed), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, reinterpret_cast<const char *>(utf8), static_cast<int>(len),
                        out.data(), needed);
    return out;
}

std::string truncate_utf8(const std::string &in, size_t max_bytes, bool *was_truncated) {
    if (in.size() <= max_bytes) {
        if (was_truncated) *was_truncated = false;
        return in;
    }
    size_t cut = max_bytes;
    while (cut > 0 && (static_cast<unsigned char>(in[cut]) & 0xC0u) == 0x80u) {
        cut--;
    }
    if (was_truncated) *was_truncated = true;
    return in.substr(0, cut);
}

void json_append_escaped(std::string &out, const std::string &s) {
    out.push_back('"');
    for (unsigned char c : s) {
        switch (c) {
            case '"': out.append("\\\""); break;
            case '\\': out.append("\\\\"); break;
            case '\b': out.append("\\b"); break;
            case '\f': out.append("\\f"); break;
            case '\n': out.append("\\n"); break;
            case '\r': out.append("\\r"); break;
            case '\t': out.append("\\t"); break;
            default:
                if (c < 0x20) {
                    char buf[7];
                    snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned>(c));
                    out.append(buf);
                } else {
                    out.push_back(static_cast<char>(c));
                }
        }
    }
    out.push_back('"');
}

/* ---------------------------------------------------------------- UIPI & desktop guards */

bool read_process_integrity(DWORD pid, uint32_t *out_rid, int32_t *out_uiaccess) {
    HANDLE proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!proc) return false;

    HANDLE tok = nullptr;
    bool ok = false;
    if (OpenProcessToken(proc, TOKEN_QUERY, &tok)) {
        DWORD needed = 0;
        GetTokenInformation(tok, TokenIntegrityLevel, nullptr, 0, &needed);
        if (needed > 0) {
            std::vector<uint8_t> buf(needed);
            if (GetTokenInformation(tok, TokenIntegrityLevel, buf.data(), needed, &needed)) {
                auto *tml = reinterpret_cast<TOKEN_MANDATORY_LABEL *>(buf.data());
                UCHAR count = *GetSidSubAuthorityCount(tml->Label.Sid);
                if (count > 0) {
                    *out_rid = *GetSidSubAuthority(tml->Label.Sid, count - 1);
                    ok = true;
                }
            }
        }
        DWORD uiaccess = 0;
        DWORD uilen = sizeof(uiaccess);
        if (GetTokenInformation(tok, TokenUIAccess, &uiaccess, uilen, &uilen)) {
            *out_uiaccess = uiaccess ? 1 : 0;
        } else {
            *out_uiaccess = 0;
        }
        CloseHandle(tok);
    }
    CloseHandle(proc);
    return ok;
}

int32_t check_target_uipi(DWORD target_pid) {
    uint32_t caller_rid = 0;
    int32_t caller_uiaccess = 0;
    uint32_t target_rid = 0;
    int32_t target_uiaccess = 0;
    if (!read_process_integrity(GetCurrentProcessId(), &caller_rid, &caller_uiaccess)) {
        return DRACUA_WINDOWS_ERR_WIN_UIPI_BLOCKED;
    }
    if (!read_process_integrity(target_pid, &target_rid, &target_uiaccess)) {
        return DRACUA_WINDOWS_ERR_WIN_UIPI_BLOCKED;
    }
    DWORD caller_session = 0;
    DWORD target_session = 0;
    if (!ProcessIdToSessionId(GetCurrentProcessId(), &caller_session) ||
        !ProcessIdToSessionId(target_pid, &target_session)) {
        return DRACUA_WINDOWS_ERR_WIN_UIPI_BLOCKED;
    }
    int32_t s = dracua_win_check_session_match(caller_session, target_session);
    if (s != DRACUA_WINDOWS_OK) return s;
    return dracua_win_check_uipi(caller_rid, target_rid, caller_uiaccess);
}

int32_t check_live_desktop_state() {
    HDESK desk = OpenInputDesktop(0, FALSE, DESKTOP_READOBJECTS | DESKTOP_SWITCHDESKTOP);
    int32_t open_ok = desk != nullptr ? 1 : 0;
    std::string desk_name;
    if (desk) {
        wchar_t name_buf[128] = {};
        DWORD needed = 0;
        if (GetUserObjectInformationW(desk, UOI_NAME, name_buf, sizeof(name_buf), &needed)) {
            desk_name = wide_to_utf8(name_buf);
        }
        CloseDesktop(desk);
    }

    int32_t wts_state = DRACUA_WIN_WTS_DISCONNECTED;
    WTS_CONNECTSTATE_CLASS *pstate = nullptr;
    DWORD bytes = 0;
    if (WTSQuerySessionInformationW(WTS_CURRENT_SERVER_HANDLE, WTS_CURRENT_SESSION, WTSConnectState,
                                    reinterpret_cast<LPWSTR *>(&pstate), &bytes) &&
        pstate) {
        wts_state = static_cast<int32_t>(*pstate);
        WTSFreeMemory(pstate);
    }

    int32_t locked = (wts_state != DRACUA_WIN_WTS_ACTIVE) ? 1 : 0;
    return dracua_win_check_desktop_state(open_ok, desk_name.empty() ? nullptr : desk_name.c_str(),
                                          wts_state, locked, 0);
}

/* ---------------------------------------------------------------- Display enumeration */

std::vector<dracua_windows_display_t> enumerate_displays() {
    ensure_dpi_awareness();
    struct Context {
        std::vector<dracua_windows_display_t> list;
        uint32_t next_id = 1;
        bool failed = false;
    } ctx;

    EnumDisplayMonitors(
        nullptr, nullptr,
        [](HMONITOR hmon, HDC, LPRECT, LPARAM lparam) -> BOOL {
            auto *c = reinterpret_cast<Context *>(lparam);
            /* A C++ exception must never unwind through the Windows frames that call this. */
            try {
                MONITORINFOEXW mi = {};
                mi.cbSize = sizeof(mi);
                if (!GetMonitorInfoW(hmon, &mi)) return TRUE;

                UINT dpi_x = 96;
                UINT dpi_y = 96;
                if (FAILED(GetDpiForMonitor(hmon, MDT_EFFECTIVE_DPI, &dpi_x, &dpi_y))) {
                    dpi_x = 96;
                }

                dracua_windows_display_t d = {};
                d.display_id = c->next_id++;
                d.is_main = (mi.dwFlags & MONITORINFOF_PRIMARY) ? 1u : 0u;
                d.x = static_cast<double>(mi.rcMonitor.left);
                d.y = static_cast<double>(mi.rcMonitor.top);
                d.width = static_cast<double>(mi.rcMonitor.right - mi.rcMonitor.left);
                d.height = static_cast<double>(mi.rcMonitor.bottom - mi.rcMonitor.top);
                d.pixel_width = static_cast<uint32_t>(std::max<LONG>(0, mi.rcMonitor.right - mi.rcMonitor.left));
                d.pixel_height = static_cast<uint32_t>(std::max<LONG>(0, mi.rcMonitor.bottom - mi.rcMonitor.top));
                d.scale_factor = static_cast<double>(dpi_x) / 96.0;
                d.is_virtual = 0;
                d.reserved = 0;

                DISPLAY_DEVICEW dd = {};
                dd.cb = sizeof(dd);
                if (EnumDisplayDevicesW(mi.szDevice, 0, &dd, 0)) {
                    if ((dd.StateFlags & DISPLAY_DEVICE_MIRRORING_DRIVER) != 0) {
                        d.is_virtual = 1;
                    }
                }
                c->list.push_back(d);
                return TRUE;
            } catch (...) {
                c->failed = true;
                return FALSE;
            }
        },
        reinterpret_cast<LPARAM>(&ctx));
    /* Rethrown on our own frames; the ABI entry points turn it into ERR_INTERNAL. */
    if (ctx.failed) throw std::runtime_error("display enumeration failed");
    return ctx.list;
}

/* ---------------------------------------------------------------- Human input hooks */

struct HumanHookState {
    std::mutex mu;
    std::atomic<uint64_t> total{0};
    std::unordered_map<uint64_t, uint64_t> per_window;
    /* Presses that could not be credited to one window. They count against every window. */
    std::atomic<uint64_t> uncredited{0};
    std::once_flag start_once;
    std::mutex init_mu;
    std::condition_variable init_cv;
    bool init_done = false;
    std::atomic<int32_t> kb_installed{0};
    std::atomic<int32_t> ms_installed{0};
    std::atomic<int32_t> loop_running{0};
};

HumanHookState g_human_hooks;

/* Runs inside both low-level hooks, so no exception may leave it. */
void record_human_event() noexcept {
    g_human_hooks.total.fetch_add(1, std::memory_order_relaxed);
    try {
        HWND fg = GetForegroundWindow();
        HWND root = fg ? GetAncestor(fg, GA_ROOT) : nullptr;
        if (root) {
            uint64_t wid = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(root));
            std::lock_guard<std::mutex> lock(g_human_hooks.mu);
            g_human_hooks.per_window[wid] += 1;
        }
    } catch (...) {
        g_human_hooks.uncredited.fetch_add(1, std::memory_order_relaxed);
    }
}

LRESULT CALLBACK ll_keyboard_proc(int code, WPARAM wparam, LPARAM lparam) {
    if (code == HC_ACTION && (wparam == WM_KEYDOWN || wparam == WM_SYSKEYDOWN)) {
        auto *info = reinterpret_cast<const KBDLLHOOKSTRUCT *>(lparam);
        if (info && (info->flags & LLKHF_INJECTED) == 0) {
            record_human_event();
        }
    }
    return CallNextHookEx(nullptr, code, wparam, lparam);
}

LRESULT CALLBACK ll_mouse_proc(int code, WPARAM wparam, LPARAM lparam) {
    if (code == HC_ACTION && (wparam == WM_LBUTTONDOWN || wparam == WM_RBUTTONDOWN ||
                              wparam == WM_MBUTTONDOWN || wparam == WM_XBUTTONDOWN)) {
        auto *info = reinterpret_cast<const MSLLHOOKSTRUCT *>(lparam);
        if (info && (info->flags & LLMHF_INJECTED) == 0) {
            record_human_event();
        }
    }
    return CallNextHookEx(nullptr, code, wparam, lparam);
}

void ensure_human_hooks_started() {
    std::call_once(g_human_hooks.start_once, []() {
        try {
            std::thread([]() {
                HHOOK kb = nullptr;
                HHOOK ms = nullptr;
                bool ok = false;
                try {
                    HINSTANCE mod = GetModuleHandleW(nullptr);
                    kb = SetWindowsHookExW(WH_KEYBOARD_LL, ll_keyboard_proc, mod, 0);
                    ms = SetWindowsHookExW(WH_MOUSE_LL, ll_mouse_proc, mod, 0);
                    ok = (dracua_win_check_human_hooks(kb != nullptr ? 1 : 0,
                                                       ms != nullptr ? 1 : 0, 1) ==
                          DRACUA_WINDOWS_OK);
                    if (!ok) {
                        if (kb) {
                            UnhookWindowsHookEx(kb);
                            kb = nullptr;
                        }
                        if (ms) {
                            UnhookWindowsHookEx(ms);
                            ms = nullptr;
                        }
                    }
                    g_human_hooks.kb_installed.store(ok ? 1 : 0, std::memory_order_release);
                    g_human_hooks.ms_installed.store(ok ? 1 : 0, std::memory_order_release);
                    g_human_hooks.loop_running.store(ok ? 1 : 0, std::memory_order_release);
                } catch (...) {
                    if (kb) UnhookWindowsHookEx(kb);
                    if (ms) UnhookWindowsHookEx(ms);
                    kb = nullptr;
                    ms = nullptr;
                    ok = false;
                    g_human_hooks.kb_installed.store(0, std::memory_order_release);
                    g_human_hooks.ms_installed.store(0, std::memory_order_release);
                    g_human_hooks.loop_running.store(0, std::memory_order_release);
                }
                {
                    std::lock_guard<std::mutex> lock(g_human_hooks.init_mu);
                    g_human_hooks.init_done = true;
                }
                g_human_hooks.init_cv.notify_all();
                if (!ok) return;

                MSG msg = {};
                while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
                    TranslateMessage(&msg);
                    DispatchMessageW(&msg);
                }
                g_human_hooks.loop_running.store(0, std::memory_order_release);
                g_human_hooks.kb_installed.store(0, std::memory_order_release);
                g_human_hooks.ms_installed.store(0, std::memory_order_release);
                if (kb) UnhookWindowsHookEx(kb);
                if (ms) UnhookWindowsHookEx(ms);
            }).detach();
        } catch (...) {
            {
                std::lock_guard<std::mutex> lock(g_human_hooks.init_mu);
                g_human_hooks.init_done = true;
            }
            g_human_hooks.init_cv.notify_all();
        }
    });

    std::unique_lock<std::mutex> lock(g_human_hooks.init_mu);
    g_human_hooks.init_cv.wait_for(lock, std::chrono::milliseconds(kUiaTimeoutMs),
                                   []() { return g_human_hooks.init_done; });
}

/* ---------------------------------------------------------------- Per-window MTA UIA3 worker */

struct CachedElementEntry {
    ComPtr<IUIAutomationElement> element;
    CONTROLTYPEID control_type = 0;
    std::string automation_id;
    std::string name;
};

struct UiaThreadContext {
    HRESULT com_hr = E_FAIL;
    ComPtr<IUIAutomation2> uia;
    ComPtr<IUIAutomationCacheRequest> req;
    std::unordered_map<uint64_t, CachedElementEntry> live_elements;
};

bool init_uia_thread_context(UiaThreadContext &ctx) {
    ctx.com_hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (FAILED(ctx.com_hr)) return false;

    if (FAILED(CoCreateInstance(CLSID_CUIAutomation8, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&ctx.uia))) ||
        !ctx.uia) {
        return false;
    }
    ctx.uia->put_AutoSetFocus(FALSE);
    ctx.uia->put_ConnectionTimeout(kUiaTimeoutMs);
    ctx.uia->put_TransactionTimeout(kUiaTimeoutMs);
    if (FAILED(ctx.uia->CreateCacheRequest(&ctx.req)) || !ctx.req) {
        return false;
    }
    ctx.req->put_TreeScope(TreeScope_Subtree);
    ctx.req->put_AutomationElementMode(AutomationElementMode_Full);
    const PROPERTYID props[] = {
        UIA_RuntimeIdPropertyId,
        UIA_BoundingRectanglePropertyId,
        UIA_ProcessIdPropertyId,
        UIA_ControlTypePropertyId,
        UIA_LocalizedControlTypePropertyId,
        UIA_NamePropertyId,
        UIA_HasKeyboardFocusPropertyId,
        UIA_IsKeyboardFocusablePropertyId,
        UIA_IsEnabledPropertyId,
        UIA_AutomationIdPropertyId,
        UIA_ClassNamePropertyId,
        UIA_HelpTextPropertyId,
        UIA_IsControlElementPropertyId,
        UIA_IsContentElementPropertyId,
        UIA_IsPasswordPropertyId,
        UIA_NativeWindowHandlePropertyId,
        UIA_IsOffscreenPropertyId,
        UIA_FrameworkIdPropertyId,
        UIA_ItemStatusPropertyId,
        UIA_ValueValuePropertyId,
        UIA_ValueIsReadOnlyPropertyId,
        UIA_ToggleToggleStatePropertyId,
        UIA_ExpandCollapseExpandCollapseStatePropertyId,
        UIA_SelectionItemIsSelectedPropertyId,
    };
    for (PROPERTYID prop : props) ctx.req->AddProperty(prop);
    const PATTERNID pats[] = {
        UIA_InvokePatternId,         UIA_ValuePatternId,
        UIA_ExpandCollapsePatternId, UIA_SelectionItemPatternId,
        UIA_TogglePatternId,
    };
    for (PATTERNID pat : pats) ctx.req->AddPattern(pat);
    return true;
}

void uninit_uia_thread_context(UiaThreadContext &ctx) {
    ctx.live_elements.clear();
    ctx.req.Reset();
    ctx.uia.Reset();
    if (SUCCEEDED(ctx.com_hr)) {
        CoUninitialize();
        ctx.com_hr = E_FAIL;
    }
}

using WinUiaPool = dracua::windows::UiaWorkerPool<UiaThreadContext>;

WinUiaPool &uia_worker_pool() {
    static WinUiaPool *pool = []() {
        dracua::windows::WorkerPoolConfig cfg{};
        cfg.max_window_slots = kMaxWindowSlots;
        cfg.max_quarantined_workers = static_cast<uint32_t>(kMaxQuarantinedWorkers);
        cfg.default_timeout_ms = kUiaTimeoutMs;
        cfg.watchdog_headroom_ms = kUiaTimeoutMs;
        cfg.max_watchdog_ms = kMaxSnapshotWatchdogMs;
        cfg.timeout_status = DRACUA_WINDOWS_ERR_WIN_UIA_TIMEOUT;
        cfg.unresponsive_status = DRACUA_WINDOWS_ERR_AX_UNRESPONSIVE;
        cfg.internal_status = DRACUA_WINDOWS_ERR_INTERNAL;
        return new WinUiaPool(cfg, init_uia_thread_context, uninit_uia_thread_context);
    }();
    return *pool;
}

INPUT make_modifier_key_input(uint16_t vk, bool key_up) {
    INPUT in = {};
    in.type = INPUT_KEYBOARD;
    in.ki.wVk = static_cast<WORD>(vk);
    DWORD flags = 0;
    if (vk == DRACUA_WIN_VK_LWIN) flags |= KEYEVENTF_EXTENDEDKEY;
    if (key_up) flags |= KEYEVENTF_KEYUP;
    in.ki.dwFlags = flags;
    return in;
}

std::string control_type_name(CONTROLTYPEID ct) {
    switch (ct) {
        case UIA_ButtonControlTypeId: return "Button";
        case UIA_CheckBoxControlTypeId: return "CheckBox";
        case UIA_ComboBoxControlTypeId: return "ComboBox";
        case UIA_EditControlTypeId: return "Edit";
        case UIA_HyperlinkControlTypeId: return "Hyperlink";
        case UIA_ListControlTypeId: return "List";
        case UIA_ListItemControlTypeId: return "ListItem";
        case UIA_MenuControlTypeId: return "Menu";
        case UIA_MenuItemControlTypeId: return "MenuItem";
        case UIA_RadioButtonControlTypeId: return "RadioButton";
        case UIA_TabItemControlTypeId: return "TabItem";
        case UIA_TextControlTypeId: return "Text";
        case UIA_WindowControlTypeId: return "Window";
        default: return "Control";
    }
}

bool has_cached_pattern(IUIAutomationElement *el, PATTERNID pattern) {
    ComPtr<IUnknown> found;
    return SUCCEEDED(el->GetCachedPattern(pattern, &found)) && found;
}

/* DRACUA_WIN_PATTERN_* bits for the patterns ax_perform can run on a cached element. */
uint32_t cached_pattern_mask(IUIAutomationElement *el) {
    uint32_t mask = 0;
    if (has_cached_pattern(el, UIA_InvokePatternId)) mask |= DRACUA_WIN_PATTERN_INVOKE;
    if (has_cached_pattern(el, UIA_TogglePatternId)) mask |= DRACUA_WIN_PATTERN_TOGGLE;
    if (has_cached_pattern(el, UIA_SelectionItemPatternId)) mask |= DRACUA_WIN_PATTERN_SELECT;
    if (has_cached_pattern(el, UIA_ValuePatternId)) {
        VARIANT ro = {};
        if (SUCCEEDED(el->GetCachedPropertyValue(UIA_ValueIsReadOnlyPropertyId, &ro))) {
            if (ro.vt == VT_BOOL && ro.boolVal == VARIANT_FALSE) {
                mask |= DRACUA_WIN_PATTERN_SET_VALUE;
            }
            VariantClear(&ro);
        }
    }
    return mask;
}

/* ---------------------------------------------------------------- WGC + PrintWindow JPEG */

int32_t encode_bgra_to_jpeg(const uint8_t *bgra, uint32_t width, uint32_t height, uint32_t stride,
                            uint32_t max_edge, uint32_t quality, std::vector<uint8_t> &out_jpeg,
                            uint32_t *out_w, uint32_t *out_h) {
    RoInitGuard ro_guard;
    if (!ro_guard.ok()) return DRACUA_WINDOWS_ERR_CAPTURE_UNAVAILABLE;

    ComPtr<IWICImagingFactory> factory;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&factory)))) {
        return DRACUA_WINDOWS_ERR_CAPTURE_UNAVAILABLE;
    }

    ComPtr<IWICBitmap> bitmap;
    if (FAILED(factory->CreateBitmapFromMemory(width, height, GUID_WICPixelFormat32bppBGRA, stride,
                                               stride * height, const_cast<BYTE *>(bgra),
                                               &bitmap))) {
        return DRACUA_WINDOWS_ERR_CAPTURE_UNAVAILABLE;
    }

    uint32_t target_w = width;
    uint32_t target_h = height;
    uint32_t limit = max_edge == 0 ? 1280u : max_edge;
    uint32_t longest = std::max(width, height);
    if (longest > limit && longest > 0) {
        double ratio = static_cast<double>(limit) / static_cast<double>(longest);
        target_w = std::max<uint32_t>(1, static_cast<uint32_t>(std::lround(width * ratio)));
        target_h = std::max<uint32_t>(1, static_cast<uint32_t>(std::lround(height * ratio)));
    }

    ComPtr<IWICBitmapSource> source = bitmap;
    if (target_w != width || target_h != height) {
        ComPtr<IWICBitmapScaler> scaler;
        if (SUCCEEDED(factory->CreateBitmapScaler(&scaler)) &&
            SUCCEEDED(scaler->Initialize(bitmap.Get(), target_w, target_h,
                                         WICBitmapInterpolationModeFant))) {
            source = scaler;
        }
    }

    ComPtr<IStream> mem_stream;
    if (FAILED(CreateStreamOnHGlobal(nullptr, TRUE, &mem_stream))) {
        return DRACUA_WINDOWS_ERR_CAPTURE_UNAVAILABLE;
    }

    ComPtr<IWICBitmapEncoder> encoder;
    if (FAILED(factory->CreateEncoder(GUID_ContainerFormatJpeg, nullptr, &encoder)) ||
        FAILED(encoder->Initialize(mem_stream.Get(), WICBitmapEncoderNoCache))) {
        return DRACUA_WINDOWS_ERR_CAPTURE_UNAVAILABLE;
    }

    ComPtr<IWICBitmapFrameEncode> frame;
    ComPtr<IPropertyBag2> props;
    if (FAILED(encoder->CreateNewFrame(&frame, &props))) {
        return DRACUA_WINDOWS_ERR_CAPTURE_UNAVAILABLE;
    }

    float q = static_cast<float>(quality == 0 ? 80u : std::min<uint32_t>(100u, quality)) / 100.0f;
    PROPBAG2 opt = {};
    opt.pstrName = const_cast<LPOLESTR>(L"ImageQuality");
    VARIANT var = {};
    var.vt = VT_R4;
    var.fltVal = q;
    props->Write(1, &opt, &var);

    if (FAILED(frame->Initialize(props.Get())) || FAILED(frame->SetSize(target_w, target_h))) {
        return DRACUA_WINDOWS_ERR_CAPTURE_UNAVAILABLE;
    }
    WICPixelFormatGUID fmt = GUID_WICPixelFormat24bppBGR;
    frame->SetPixelFormat(&fmt);
    if (FAILED(frame->WriteSource(source.Get(), nullptr)) || FAILED(frame->Commit()) ||
        FAILED(encoder->Commit())) {
        return DRACUA_WINDOWS_ERR_CAPTURE_UNAVAILABLE;
    }

    STATSTG stat = {};
    if (FAILED(mem_stream->Stat(&stat, STATFLAG_NONAME))) {
        return DRACUA_WINDOWS_ERR_CAPTURE_UNAVAILABLE;
    }
    LARGE_INTEGER zero = {};
    mem_stream->Seek(zero, STREAM_SEEK_SET, nullptr);
    out_jpeg.resize(static_cast<size_t>(stat.cbSize.QuadPart));
    ULONG read_bytes = 0;
    if (FAILED(mem_stream->Read(out_jpeg.data(), static_cast<ULONG>(out_jpeg.size()),
                                &read_bytes))) {
        return DRACUA_WINDOWS_ERR_CAPTURE_UNAVAILABLE;
    }
    out_jpeg.resize(read_bytes);
    *out_w = target_w;
    *out_h = target_h;
    return DRACUA_WINDOWS_OK;
}

bool has_non_black_pixels(const uint8_t *bgra, size_t total_bytes) {
    for (size_t i = 0; i + 3 < total_bytes; i += 16) {
        if (bgra[i] != 0 || bgra[i + 1] != 0 || bgra[i + 2] != 0) return true;
    }
    return false;
}

int32_t capture_via_wgc(HWND hwnd, uint32_t timeout_ms, std::vector<uint8_t> &out_bgra,
                        uint32_t *out_w, uint32_t *out_h) {
    RoInitGuard ro_guard;
    if (!ro_guard.ok() || !is_wgc_supported()) {
        return DRACUA_WINDOWS_ERR_WIN_WGC_UNAVAILABLE;
    }

    ComPtr<ID3D11Device> d3d_device;
    ComPtr<ID3D11DeviceContext> d3d_ctx;
    D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_0;
    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr,
                                   D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION,
                                   &d3d_device, &level, &d3d_ctx);
    if (FAILED(hr)) {
        hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr,
                               D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION,
                               &d3d_device, &level, &d3d_ctx);
    }
    if (FAILED(hr) || !d3d_device || !d3d_ctx) return DRACUA_WINDOWS_ERR_WIN_WGC_UNAVAILABLE;

    ComPtr<IDXGIDevice> dxgi_device;
    if (FAILED(d3d_device.As(&dxgi_device)) || !dxgi_device) {
        return DRACUA_WINDOWS_ERR_WIN_WGC_UNAVAILABLE;
    }

    ComPtr<IInspectable> inspectable_device;
    if (FAILED(CreateDirect3D11DeviceFromDXGIDevice(dxgi_device.Get(), &inspectable_device)) ||
        !inspectable_device) {
        return DRACUA_WINDOWS_ERR_WIN_WGC_UNAVAILABLE;
    }
    ComPtr<ABI::Windows::Graphics::DirectX::Direct3D11::IDirect3DDevice> winrt_device;
    if (FAILED(inspectable_device.As(&winrt_device)) || !winrt_device) {
        return DRACUA_WINDOWS_ERR_WIN_WGC_UNAVAILABLE;
    }

    ComPtr<IGraphicsCaptureItemInterop> interop;
    Microsoft::WRL::Wrappers::HStringReference item_cls(
        RuntimeClass_Windows_Graphics_Capture_GraphicsCaptureItem);
    if (FAILED(RoGetActivationFactory(item_cls.Get(), IID_PPV_ARGS(&interop))) || !interop) {
        return DRACUA_WINDOWS_ERR_WIN_WGC_UNAVAILABLE;
    }
    ComPtr<ABI::Windows::Graphics::Capture::IGraphicsCaptureItem> item;
    if (FAILED(interop->CreateForWindow(hwnd, IID_PPV_ARGS(&item))) || !item) {
        return DRACUA_WINDOWS_ERR_CAPTURE_UNAVAILABLE;
    }

    ABI::Windows::Graphics::SizeInt32 size = {};
    if (FAILED(item->get_Size(&size)) || size.Width <= 0 || size.Height <= 0) {
        return DRACUA_WINDOWS_ERR_CAPTURE_UNAVAILABLE;
    }

    ComPtr<ABI::Windows::Graphics::Capture::IDirect3D11CaptureFramePoolStatics2> pool_statics;
    Microsoft::WRL::Wrappers::HStringReference pool_cls(
        RuntimeClass_Windows_Graphics_Capture_Direct3D11CaptureFramePool);
    if (FAILED(RoGetActivationFactory(pool_cls.Get(), IID_PPV_ARGS(&pool_statics))) ||
        !pool_statics) {
        return DRACUA_WINDOWS_ERR_WIN_WGC_UNAVAILABLE;
    }

    ComPtr<ABI::Windows::Graphics::Capture::IDirect3D11CaptureFramePool> pool;
    if (FAILED(pool_statics->CreateFreeThreaded(
            winrt_device.Get(),
            ABI::Windows::Graphics::DirectX::DirectXPixelFormat_B8G8R8A8UIntNormalized, 1, size,
            &pool)) ||
        !pool) {
        return DRACUA_WINDOWS_ERR_CAPTURE_UNAVAILABLE;
    }

    ComPtr<ABI::Windows::Graphics::Capture::IGraphicsCaptureSession> session;
    if (FAILED(pool->CreateCaptureSession(item.Get(), &session)) || !session) {
        ComPtr<ABI::Windows::Foundation::IClosable> pool_closable;
        if (SUCCEEDED(pool.As(&pool_closable)) && pool_closable) pool_closable->Close();
        return DRACUA_WINDOWS_ERR_CAPTURE_UNAVAILABLE;
    }
    /* Keep border enabled by default; never request borderless consent. */
    ComPtr<ABI::Windows::Graphics::Capture::IGraphicsCaptureSession2> session2;
    if (SUCCEEDED(session.As(&session2)) && session2) {
        session2->put_IsCursorCaptureEnabled(FALSE);
    }

    struct WgcFrameState {
        std::mutex mu;
        std::condition_variable cv;
        bool completed = false;
        bool canceled = false;
        int32_t status = DRACUA_WINDOWS_ERR_CAPTURE_TIMEOUT;
        ComPtr<ID3D11Device> d3d_device;
        ComPtr<ID3D11DeviceContext> d3d_ctx;
        std::vector<uint8_t> bgra;
        uint32_t width = 0;
        uint32_t height = 0;
    };
    auto state = std::make_shared<WgcFrameState>();
    state->d3d_device = d3d_device;
    state->d3d_ctx = d3d_ctx;

    using FrameArrivedHandler = ABI::Windows::Foundation::ITypedEventHandler<
        ABI::Windows::Graphics::Capture::Direct3D11CaptureFramePool *, IInspectable *>;
    auto handler = Microsoft::WRL::Callback<FrameArrivedHandler>(
        [state](ABI::Windows::Graphics::Capture::IDirect3D11CaptureFramePool *sender,
                IInspectable *) -> HRESULT {
            try {
                if (!sender) return S_OK;
                {
                    std::lock_guard<std::mutex> lock(state->mu);
                    if (state->completed || state->canceled) return S_OK;
                }
                ComPtr<ABI::Windows::Graphics::Capture::IDirect3D11CaptureFrame> frame;
                if (FAILED(sender->TryGetNextFrame(&frame)) || !frame) return S_OK;

                ComPtr<ABI::Windows::Graphics::DirectX::Direct3D11::IDirect3DSurface> surface;
                std::vector<uint8_t> local_bgra;
                uint32_t local_w = 0;
                uint32_t local_h = 0;
                int32_t local_status = DRACUA_WINDOWS_ERR_CAPTURE_UNAVAILABLE;

                if (SUCCEEDED(frame->get_Surface(&surface)) && surface) {
                    ComPtr<Windows::Graphics::DirectX::Direct3D11::IDirect3DDxgiInterfaceAccess>
                        access;
                    ComPtr<ID3D11Texture2D> tex;
                    if (SUCCEEDED(surface.As(&access)) && access &&
                        SUCCEEDED(access->GetInterface(IID_PPV_ARGS(&tex))) && tex) {
                        D3D11_TEXTURE2D_DESC desc = {};
                        tex->GetDesc(&desc);
                        /* W9: refuse HDR FP16 or unexpected formats instead of emitting corrupt BGRA. */
                        if (dracua_win_wgc_format_supported(static_cast<uint32_t>(desc.Format)) ==
                                DRACUA_WINDOWS_OK &&
                            desc.Width > 0u && desc.Height > 0u &&
                            desc.Width <= kMaxCaptureEdgePx && desc.Height <= kMaxCaptureEdgePx) {
                            desc.Usage = D3D11_USAGE_STAGING;
                            desc.BindFlags = 0;
                            desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
                            desc.MiscFlags = 0;
                            ComPtr<ID3D11Texture2D> staging;
                            if (SUCCEEDED(state->d3d_device->CreateTexture2D(&desc, nullptr,
                                                                             &staging)) &&
                                staging) {
                                state->d3d_ctx->CopyResource(staging.Get(), tex.Get());
                                D3D11_MAPPED_SUBRESOURCE mapped = {};
                                if (SUCCEEDED(state->d3d_ctx->Map(staging.Get(), 0, D3D11_MAP_READ,
                                                                  0, &mapped))) {
                                    uint32_t row_bytes = desc.Width * 4u;
                                    if (mapped.pData != nullptr && mapped.RowPitch >= row_bytes) {
                                        local_bgra.resize(static_cast<size_t>(row_bytes) *
                                                          desc.Height);
                                        for (uint32_t r = 0; r < desc.Height; r++) {
                                            memcpy(local_bgra.data() +
                                                       static_cast<size_t>(r) * row_bytes,
                                                   static_cast<const uint8_t *>(mapped.pData) +
                                                       static_cast<size_t>(r) * mapped.RowPitch,
                                                   row_bytes);
                                        }
                                        local_w = desc.Width;
                                        local_h = desc.Height;
                                        local_status = DRACUA_WINDOWS_OK;
                                    }
                                    state->d3d_ctx->Unmap(staging.Get(), 0);
                                }
                            }
                        }
                    }
                }

                ComPtr<ABI::Windows::Foundation::IClosable> frame_closable;
                if (SUCCEEDED(frame.As(&frame_closable)) && frame_closable) {
                    frame_closable->Close();
                }

                {
                    std::lock_guard<std::mutex> lock(state->mu);
                    if (!state->completed && !state->canceled) {
                        state->bgra = std::move(local_bgra);
                        state->width = local_w;
                        state->height = local_h;
                        state->status = local_status;
                        state->completed = true;
                    }
                }
                state->cv.notify_one();
                return S_OK;
            } catch (...) {
                std::lock_guard<std::mutex> lock(state->mu);
                if (!state->completed && !state->canceled) {
                    state->status = DRACUA_WINDOWS_ERR_CAPTURE_UNAVAILABLE;
                    state->completed = true;
                }
                state->cv.notify_one();
                return S_OK;
            }
        });

    EventRegistrationToken token = {};
    if (!handler || FAILED(pool->add_FrameArrived(handler.Get(), &token))) {
        ComPtr<ABI::Windows::Foundation::IClosable> session_closable;
        if (SUCCEEDED(session.As(&session_closable)) && session_closable) session_closable->Close();
        ComPtr<ABI::Windows::Foundation::IClosable> pool_closable;
        if (SUCCEEDED(pool.As(&pool_closable)) && pool_closable) pool_closable->Close();
        return DRACUA_WINDOWS_ERR_CAPTURE_UNAVAILABLE;
    }

    int32_t final_status = DRACUA_WINDOWS_ERR_CAPTURE_TIMEOUT;
    if (FAILED(session->StartCapture())) {
        final_status = DRACUA_WINDOWS_ERR_CAPTURE_UNAVAILABLE;
    } else {
        std::unique_lock<std::mutex> lock(state->mu);
        state->cv.wait_for(lock, std::chrono::milliseconds(timeout_ms == 0 ? 5000u : timeout_ms),
                           [&state]() { return state->completed; });
        if (state->completed && state->status == DRACUA_WINDOWS_OK) {
            out_bgra = std::move(state->bgra);
            *out_w = state->width;
            *out_h = state->height;
            final_status = DRACUA_WINDOWS_OK;
        } else {
            state->canceled = true;
            final_status = state->completed ? state->status : DRACUA_WINDOWS_ERR_CAPTURE_TIMEOUT;
        }
    }

    pool->remove_FrameArrived(token);
    ComPtr<ABI::Windows::Foundation::IClosable> session_closable;
    if (SUCCEEDED(session.As(&session_closable)) && session_closable) session_closable->Close();
    ComPtr<ABI::Windows::Foundation::IClosable> pool_closable;
    if (SUCCEEDED(pool.As(&pool_closable)) && pool_closable) pool_closable->Close();
    return final_status;
}

/* Turn any C++ exception from WGC COM/WRL setup into a status code. */
int32_t try_capture_via_wgc(HWND hwnd, uint32_t timeout_ms, std::vector<uint8_t> &out_bgra,
                            uint32_t *out_w, uint32_t *out_h) noexcept {
    try {
        return capture_via_wgc(hwnd, timeout_ms, out_bgra, out_w, out_h);
    } catch (...) {
        return DRACUA_WINDOWS_ERR_WIN_WGC_UNAVAILABLE;
    }
}

int32_t capture_via_print_window(HWND hwnd, std::vector<uint8_t> &out_bgra, uint32_t *out_w,
                                 uint32_t *out_h) {
    RECT rc = {};
    if (!GetWindowRect(hwnd, &rc)) return DRACUA_WINDOWS_ERR_CAPTURE_UNAVAILABLE;
    int w = rc.right - rc.left;
    int h = rc.bottom - rc.top;
    if (w <= 0 || h <= 0) return DRACUA_WINDOWS_ERR_CAPTURE_UNAVAILABLE;

    RECT ext_rc = {};
    BOOL has_ext = SUCCEEDED(
        DwmGetWindowAttribute(hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &ext_rc, sizeof(ext_rc)));
    dracua_win_rect_t win_rect = {static_cast<int32_t>(rc.left), static_cast<int32_t>(rc.top),
                                  static_cast<int32_t>(rc.right), static_cast<int32_t>(rc.bottom)};
    dracua_win_rect_t ext_rect = {static_cast<int32_t>(ext_rc.left),
                                  static_cast<int32_t>(ext_rc.top),
                                  static_cast<int32_t>(ext_rc.right),
                                  static_cast<int32_t>(ext_rc.bottom)};
    dracua_win_crop_rect_t crop = {};
    if (dracua_win_compute_print_crop(&win_rect, &ext_rect, has_ext ? 1 : 0, &crop) !=
        DRACUA_WINDOWS_OK) {
        if (dracua_win_compute_print_crop(&win_rect, nullptr, 0, &crop) != DRACUA_WINDOWS_OK) {
            return DRACUA_WINDOWS_ERR_CAPTURE_UNAVAILABLE;
        }
    }

    HDC screen_dc = GetDC(nullptr);
    HDC mem_dc = CreateCompatibleDC(screen_dc);
    BITMAPINFO bmi = {};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = w;
    bmi.bmiHeader.biHeight = -h;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    void *bits = nullptr;
    HBITMAP bmp = CreateDIBSection(mem_dc, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!bmp || !bits) {
        if (bmp) DeleteObject(bmp);
        DeleteDC(mem_dc);
        ReleaseDC(nullptr, screen_dc);
        return DRACUA_WINDOWS_ERR_CAPTURE_UNAVAILABLE;
    }

    HGDIOBJ old = SelectObject(mem_dc, bmp);
    BOOL printed = PrintWindow(hwnd, mem_dc, PW_RENDERFULLCONTENT);
    int32_t status = DRACUA_WINDOWS_ERR_CAPTURE_UNAVAILABLE;
    if (printed) {
        uint32_t src_stride = static_cast<uint32_t>(w) * 4u;
        size_t cropped_bytes =
            static_cast<size_t>(crop.width) * static_cast<size_t>(crop.height) * 4u;
        std::vector<uint8_t> cropped(cropped_bytes);
        size_t written = 0;
        if (dracua_win_crop_bgra(static_cast<const uint8_t *>(bits), static_cast<uint32_t>(w),
                                 static_cast<uint32_t>(h), src_stride, &crop, cropped.data(),
                                 cropped.size(), &written) == DRACUA_WINDOWS_OK &&
            has_non_black_pixels(cropped.data(), written)) {
            out_bgra = std::move(cropped);
            *out_w = crop.width;
            *out_h = crop.height;
            status = DRACUA_WINDOWS_OK;
        }
    }
    SelectObject(mem_dc, old);
    DeleteObject(bmp);
    DeleteDC(mem_dc);
    ReleaseDC(nullptr, screen_dc);
    return status;
}

}  // namespace

/* ---------------------------------------------------------------- 12 ABI entrypoints */

extern "C" {

int32_t dracua_windows_abi_version(void) { return DRACUA_WINDOWS_ABI_VERSION; }

int32_t dracua_windows_doctor_probe(dracua_windows_doctor_t *out, uint8_t *app_buf, size_t app_cap,
                                    uint64_t *app_len) {
    try {
        ensure_dpi_awareness();
        if (!out || !app_len) return DRACUA_WINDOWS_ERR_INVALID_ARG;

        memset(out, 0, sizeof(*out));
        out->accessibility_scope = 3; /* not_applicable */
        out->screen_recording = 3;    /* not_applicable */
        out->direct_capture = 3;      /* not_applicable */
        out->codesign_kind = 0;       /* unknown */
        out->uia_available = 1;
        out->wgc_available = 0;
        try {
            RoInitGuard ro_guard;
            out->wgc_available = (ro_guard.ok() && is_wgc_supported()) ? 1 : 0;
        } catch (...) {
            out->wgc_available = 0;
        }
        out->wgc_borderless_available = 0;
        out->reserved = 0;

        wchar_t path_buf[MAX_PATH] = {};
        DWORD n = GetModuleFileNameW(nullptr, path_buf, MAX_PATH);
        std::string app = wide_to_utf8(path_buf, static_cast<int>(n));
        return dracua_win_copy_utf8_buf(reinterpret_cast<const uint8_t *>(app.data()), app.size(),
                                        app_buf, app_cap, app_len);
    } catch (...) {
        return DRACUA_WINDOWS_ERR_INTERNAL;
    }
}

int32_t dracua_windows_list_displays(dracua_windows_display_t *out, size_t cap,
                                     uint64_t *out_count) {
    try {
        if (!out_count) return DRACUA_WINDOWS_ERR_INVALID_ARG;
        auto list = enumerate_displays();
        *out_count = static_cast<uint64_t>(list.size());
        size_t to_copy = std::min(cap, list.size());
        if (to_copy > 0) {
            if (!out) return DRACUA_WINDOWS_ERR_INVALID_ARG;
            memcpy(out, list.data(), to_copy * sizeof(dracua_windows_display_t));
        }
        return list.size() > cap ? DRACUA_WINDOWS_ERR_BUFFER_TOO_SMALL : DRACUA_WINDOWS_OK;
    } catch (...) {
        return DRACUA_WINDOWS_ERR_INTERNAL;
    }
}

int32_t dracua_windows_list_windows_json(uint32_t include_offscreen, uint8_t *json_buf,
                                         size_t json_cap, uint64_t *bytes_written) {
    try {
        ensure_dpi_awareness();
        if (!bytes_written) return DRACUA_WINDOWS_ERR_INVALID_ARG;

        auto displays = enumerate_displays();
        struct WalkCtx {
            uint32_t flags;
            const std::vector<dracua_windows_display_t> *displays;
            std::string json;
            bool first = true;
            bool failed = false;
        } ctx{include_offscreen, &displays, "[", true, false};

        EnumWindows(
            [](HWND hwnd, LPARAM lparam) -> BOOL {
                auto *c = reinterpret_cast<WalkCtx *>(lparam);
                /* A C++ exception must never unwind through the Windows frames that call this. */
                try {
                    BOOL visible = IsWindowVisible(hwnd);
                    DWORD cloaked = 0;
                    DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked));
                    bool on_screen = (visible != FALSE) && (cloaked == 0) && !IsIconic(hwnd);
                    if (!on_screen && (c->flags & DRACUA_WINDOWS_WINDOWS_OFFSCREEN) == 0) {
                        return TRUE;
                    }

                    RECT rc = {};
                    if (FAILED(DwmGetWindowAttribute(hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &rc,
                                                     sizeof(rc)))) {
                        if (!GetWindowRect(hwnd, &rc)) return TRUE;
                    }
                    int w = rc.right - rc.left;
                    int h = rc.bottom - rc.top;
                    if (w <= 0 || h <= 0) return TRUE;

                    DWORD pid = 0;
                    GetWindowThreadProcessId(hwnd, &pid);
                    if (pid == 0) return TRUE;

                    wchar_t pbuf[MAX_PATH] = {};
                    DWORD plen = MAX_PATH;
                    HANDLE proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
                    if (proc) {
                        if (!QueryFullProcessImageNameW(proc, 0, pbuf, &plen)) plen = 0;
                        CloseHandle(proc);
                    } else {
                        plen = 0;
                    }
                    /* Converted only after the process handle is closed, because this can throw. */
                    std::string exe_path = wide_to_utf8(pbuf, static_cast<int>(plen));

                    wchar_t tbuf[512] = {};
                    int tlen = GetWindowTextW(hwnd, tbuf, 512);
                    std::string title = wide_to_utf8(tbuf, tlen);

                    wchar_t cbuf[257] = {};
                    int clen = GetClassNameW(hwnd, cbuf, 257);
                    std::string class_name = wide_to_utf8(cbuf, clen);

                    uint32_t display_id = 0;
                    size_t idx = 0;
                    double cx = static_cast<double>(rc.left) + static_cast<double>(w) * 0.5;
                    double cy = static_cast<double>(rc.top) + static_cast<double>(h) * 0.5;
                    if (dracua_win_find_display_for_phys_point(c->displays->data(), c->displays->size(),
                                                               cx, cy, &idx) == DRACUA_WINDOWS_OK) {
                        display_id = (*c->displays)[idx].display_id;
                    }

                    if (!c->first) c->json.push_back(',');
                    c->first = false;
                    char head[256];
                    snprintf(head, sizeof(head),
                             "{\"window_id\":%llu,\"pid\":%lu,\"layer\":0,\"display_id\":%u,"
                             "\"is_on_screen\":%s,\"x\":%ld,\"y\":%ld,\"width\":%d,\"height\":%d,"
                             "\"bundle_id\":",
                             static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(hwnd)),
                             static_cast<unsigned long>(pid), display_id, on_screen ? "true" : "false",
                             rc.left, rc.top, w, h);
                    c->json.append(head);
                    json_append_escaped(c->json, exe_path);
                    c->json.append(",\"title\":");
                    json_append_escaped(c->json, title);
                    c->json.append(",\"class_name\":");
                    json_append_escaped(c->json, class_name);
                    c->json.push_back('}');
                    return TRUE;
                } catch (...) {
                    c->failed = true;
                    return FALSE;
                }
            },
            reinterpret_cast<LPARAM>(&ctx));
        /* A list cut short by an exception must not look like the whole desktop. */
        if (ctx.failed) return DRACUA_WINDOWS_ERR_INTERNAL;

        ctx.json.push_back(']');
        return dracua_win_copy_utf8_buf(reinterpret_cast<const uint8_t *>(ctx.json.data()),
                                        ctx.json.size(), json_buf, json_cap, bytes_written);
    } catch (...) {
        return DRACUA_WINDOWS_ERR_INTERNAL;
    }
}

int32_t dracua_windows_frontmost_pid(int32_t *out_pid) {
    try {
        if (!out_pid) return DRACUA_WINDOWS_ERR_INVALID_ARG;
        HWND fg = GetForegroundWindow();
        if (!fg) {
            *out_pid = 0;
            return DRACUA_WINDOWS_ERR_WINDOW_NOT_FOUND;
        }
        DWORD pid = 0;
        GetWindowThreadProcessId(fg, &pid);
        *out_pid = static_cast<int32_t>(pid);
        return DRACUA_WINDOWS_OK;
    } catch (...) {
        return DRACUA_WINDOWS_ERR_INTERNAL;
    }
}

int32_t dracua_windows_ax_snapshot_json(const dracua_windows_ax_req_t *req,
                                        dracua_windows_ax_stats_t *stats, uint8_t *json_buf,
                                        size_t json_cap) {
    try {
        ensure_dpi_awareness();
        if (!req || !stats || req->pid <= 0 || req->window_id == 0 || req->node_budget == 0 ||
            req->time_budget_ms == 0) {
            return DRACUA_WINDOWS_ERR_INVALID_ARG;
        }
        memset(stats, 0, sizeof(*stats));

        int32_t desk_status = check_live_desktop_state();
        if (desk_status != DRACUA_WINDOWS_OK) return desk_status;
        int32_t uipi_status = check_target_uipi(static_cast<DWORD>(req->pid));
        if (uipi_status != DRACUA_WINDOWS_OK) return uipi_status;

        HWND target_hwnd = reinterpret_cast<HWND>(static_cast<uintptr_t>(req->window_id));
        int32_t owner_rc = verify_hwnd_owner(target_hwnd, req->pid);
        if (owner_rc != DRACUA_WINDOWS_OK) return owner_rc;

        auto slot = uia_worker_pool().acquire_slot(req->pid, req->window_id);
        if (!slot) return DRACUA_WINDOWS_ERR_AX_UNRESPONSIVE;

        auto budgets = dracua::windows::compute_snapshot_budgets(
            req->time_budget_ms, kUiaTimeoutMs, kMaxSnapshotWatchdogMs);

        struct SnapshotJobState {
            int32_t pid = 0;
            uint64_t window_id = 0;
            uint32_t node_budget = 0;
            uint32_t depth_budget = 0;
            uint32_t walk_budget_ms = 0;
            uint64_t epoch = 0;
            std::string out_json;
            dracua_windows_ax_stats_t stats = {};
        };
        auto job_state = std::make_shared<SnapshotJobState>();
        job_state->pid = req->pid;
        job_state->window_id = req->window_id;
        job_state->node_budget = req->node_budget;
        job_state->depth_budget = req->depth_budget;
        job_state->walk_budget_ms = budgets.walk_budget_ms;
        job_state->epoch = slot->epoch();

        int32_t status = slot->run_job(
            job_state,
            [](UiaThreadContext &ctx, SnapshotJobState &st) -> int32_t {
                if (!ctx.uia || !ctx.req) return DRACUA_WINDOWS_ERR_AX_UNRESPONSIVE;

                auto start = std::chrono::steady_clock::now();
                HWND hwnd = reinterpret_cast<HWND>(static_cast<uintptr_t>(st.window_id));
                int32_t job_owner_rc = verify_hwnd_owner(hwnd, st.pid);
                if (job_owner_rc != DRACUA_WINDOWS_OK) return job_owner_rc;

                ComPtr<IUIAutomationElement> root;
                if (FAILED(ctx.uia->ElementFromHandleBuildCache(hwnd, ctx.req.Get(), &root)) ||
                    !root) {
                    return DRACUA_WINDOWS_ERR_AX_UNRESPONSIVE;
                }

                ctx.live_elements.clear();
                struct QueueNode {
                    ComPtr<IUIAutomationElement> el;
                    int64_t parent_idx;
                    uint32_t depth;
                };
                std::deque<QueueNode> q;
                q.push_back({root, -1, 0});

                st.out_json = "[";
                uint32_t visited = 0;
                uint32_t trunc_reason = DRACUA_WINDOWS_TRUNCATED_NONE;
                std::unordered_map<uint64_t, uint32_t> twin_counts;

                while (!q.empty()) {
                    auto elapsed = static_cast<uint32_t>(
                        std::chrono::duration_cast<std::chrono::milliseconds>(
                            std::chrono::steady_clock::now() - start)
                            .count());
                    if (elapsed >= st.walk_budget_ms) {
                        trunc_reason = DRACUA_WINDOWS_TRUNCATED_TIME;
                        break;
                    }
                    if (visited >= st.node_budget) {
                        trunc_reason = DRACUA_WINDOWS_TRUNCATED_NODES;
                        break;
                    }

                    QueueNode cur = std::move(q.front());
                    q.pop_front();

                    CONTROLTYPEID ct = 0;
                    cur.el->get_CachedControlType(&ct);
                    BSTR bname = nullptr;
                    cur.el->get_CachedName(&bname);
                    std::string name = bname ? wide_to_utf8(bname) : std::string();
                    if (bname) SysFreeString(bname);

                    BSTR baid = nullptr;
                    cur.el->get_CachedAutomationId(&baid);
                    std::string aid = baid ? wide_to_utf8(baid) : std::string();
                    if (baid) SysFreeString(baid);

                    BOOL is_pwd = FALSE;
                    cur.el->get_CachedIsPassword(&is_pwd);
                    BOOL enabled = TRUE;
                    cur.el->get_CachedIsEnabled(&enabled);
                    BOOL focused = FALSE;
                    cur.el->get_CachedHasKeyboardFocus(&focused);
                    RECT bounds = {};
                    bool has_bounds = SUCCEEDED(cur.el->get_CachedBoundingRectangle(&bounds));

                    std::vector<int32_t> rid_vec;
                    read_element_runtime_id(cur.el.Get(), rid_vec);

                    uint64_t base_hash = dracua_win_hash_runtime_id(
                        st.epoch, rid_vec.data(), rid_vec.size(), 0);
                    uint32_t twin = twin_counts[base_hash]++;
                    uint64_t eid = dracua_win_hash_runtime_id(
                        st.epoch, rid_vec.data(), rid_vec.size(), twin);
                    ctx.live_elements[eid] = {cur.el, ct, aid, name};

                    int32_t redact = dracua_win_should_redact_uia_element(
                        is_pwd ? 1 : 0, static_cast<int32_t>(ct), name.c_str(), aid.c_str());

                    bool has_value = false;
                    bool val_truncated = false;
                    std::string value_str;
                    if (redact) {
                        has_value = true;
                        value_str = "[redacted]";
                    } else {
                        VARIANT vval = {};
                        if (SUCCEEDED(
                                cur.el->GetCachedPropertyValue(UIA_ValueValuePropertyId, &vval))) {
                            if (vval.vt == VT_BSTR && vval.bstrVal) {
                                has_value = true;
                                value_str = truncate_utf8(
                                    wide_to_utf8(vval.bstrVal), kMaxValueBytes, &val_truncated);
                            }
                            VariantClear(&vval);
                        }
                    }

                    if (visited > 0) st.out_json.push_back(',');
                    char prefix[192];
                    if (cur.parent_idx < 0) {
                        snprintf(
                            prefix, sizeof(prefix),
                            "{\"index\":%u,\"parent\":null,\"element_id\":%llu,\"depth\":%u,\"role\":",
                            visited, static_cast<unsigned long long>(eid), cur.depth);
                    } else {
                        snprintf(
                            prefix, sizeof(prefix),
                            "{\"index\":%u,\"parent\":%lld,\"element_id\":%llu,\"depth\":%u,\"role\":",
                            visited, static_cast<long long>(cur.parent_idx),
                            static_cast<unsigned long long>(eid), cur.depth);
                    }
                    st.out_json.append(prefix);
                    json_append_escaped(st.out_json, control_type_name(ct));
                    if (!name.empty()) {
                        st.out_json.append(",\"title\":");
                        json_append_escaped(st.out_json, name);
                    }
                    if (!aid.empty()) {
                        st.out_json.append(",\"identifier\":");
                        json_append_escaped(st.out_json, aid);
                    }
                    st.out_json.append(enabled ? ",\"enabled\":true" : ",\"enabled\":false");
                    st.out_json.append(focused ? ",\"focused\":true" : ",\"focused\":false");
                    if (has_bounds) {
                        char rbuf[160];
                        snprintf(rbuf, sizeof(rbuf),
                                 ",\"x\":%ld,\"y\":%ld,\"width\":%ld,\"height\":%ld", bounds.left,
                                 bounds.top, bounds.right - bounds.left,
                                 bounds.bottom - bounds.top);
                        st.out_json.append(rbuf);
                    }
                    if (has_value) {
                        st.out_json.append(",\"value\":");
                        json_append_escaped(st.out_json, value_str);
                        if (val_truncated) st.out_json.append(",\"value_truncated\":true");
                        if (redact) st.out_json.append(",\"value_redacted\":true");
                    }
                    char actions[64];
                    size_t alen = dracua_win_actions_json(cached_pattern_mask(cur.el.Get()), actions,
                                                          sizeof(actions));
                    st.out_json.append(",\"actions\":");
                    st.out_json.append(alen > 0 ? actions : "[]");
                    st.out_json.push_back('}');

                    uint32_t my_idx = visited++;
                    if (cur.depth < st.depth_budget) {
                        ComPtr<IUIAutomationElementArray> children;
                        if (SUCCEEDED(cur.el->GetCachedChildren(&children)) && children) {
                            int len = 0;
                            children->get_Length(&len);
                            for (int i = 0; i < len; i++) {
                                ComPtr<IUIAutomationElement> child;
                                if (SUCCEEDED(children->GetElement(i, &child)) && child) {
                                    q.push_back(
                                        {child, static_cast<int64_t>(my_idx), cur.depth + 1});
                                }
                            }
                        }
                    } else {
                        ComPtr<IUIAutomationElementArray> children;
                        int len = 0;
                        if (SUCCEEDED(cur.el->GetCachedChildren(&children)) && children &&
                            SUCCEEDED(children->get_Length(&len)) && len > 0) {
                            trunc_reason = DRACUA_WINDOWS_TRUNCATED_DEPTH;
                        }
                    }
                }

                st.out_json.push_back(']');
                st.stats.nodes_visited = visited;
                st.stats.nodes_pending = static_cast<uint32_t>(q.size());
                st.stats.truncated = trunc_reason != DRACUA_WINDOWS_TRUNCATED_NONE ? 1u : 0u;
                st.stats.truncation_reason = trunc_reason;
                st.stats.elapsed_ms = static_cast<uint32_t>(
                    std::chrono::duration_cast<std::chrono::milliseconds>(
                        std::chrono::steady_clock::now() - start)
                        .count());
                return DRACUA_WINDOWS_OK;
            },
            budgets.watchdog_ms);

        if (status != DRACUA_WINDOWS_OK) return status;

        *stats = job_state->stats;
        uint64_t written = 0;
        int32_t copy_rc = dracua_win_copy_utf8_buf(
            reinterpret_cast<const uint8_t *>(job_state->out_json.data()),
            job_state->out_json.size(), json_buf, json_cap, &written);
        stats->bytes_written = static_cast<uint32_t>(written);
        return copy_rc;
    } catch (...) {
        return DRACUA_WINDOWS_ERR_INTERNAL;
    }
}

int32_t dracua_windows_ax_perform(int32_t pid, uint64_t window_id, const uint8_t *action_utf8,
                                  size_t action_len, const uint8_t *value_utf8, size_t value_len,
                                  uint64_t element_id, int32_t *out_ax_error) {
    try {
        ensure_dpi_awareness();
        if (out_ax_error) *out_ax_error = 0;
        if (pid <= 0 || window_id == 0 || !action_utf8 || action_len == 0 || element_id == 0) {
            return DRACUA_WINDOWS_ERR_INVALID_ARG;
        }

        int32_t action_kind = dracua_win_classify_ax_action(action_utf8, action_len);
        int32_t action_rc = dracua_win_check_ax_action(action_kind);
        if (action_rc != DRACUA_WINDOWS_OK) return action_rc;

        int32_t desk_status = check_live_desktop_state();
        if (desk_status != DRACUA_WINDOWS_OK) return desk_status;
        int32_t uipi_status = check_target_uipi(static_cast<DWORD>(pid));
        if (uipi_status != DRACUA_WINDOWS_OK) return uipi_status;

        HWND target_hwnd = reinterpret_cast<HWND>(static_cast<uintptr_t>(window_id));
        int32_t owner_rc = verify_hwnd_owner(target_hwnd, pid);
        if (owner_rc != DRACUA_WINDOWS_OK) return owner_rc;

        auto slot = uia_worker_pool().acquire_slot(pid, window_id);
        if (!slot) return DRACUA_WINDOWS_ERR_AX_UNRESPONSIVE;

        struct PerformJobState {
            int32_t pid = 0;
            uint64_t window_id = 0;
            uint64_t element_id = 0;
            int32_t action_kind = DRACUA_WIN_ACTION_UNKNOWN;
            std::wstring wvalue;
            int32_t ax_error = 0;
        };
        auto job_state = std::make_shared<PerformJobState>();
        job_state->pid = pid;
        job_state->window_id = window_id;
        job_state->element_id = element_id;
        job_state->action_kind = action_kind;
        job_state->wvalue = utf8_to_wide(value_utf8, value_len);

        int32_t status = slot->run_job(
            job_state,
            [](UiaThreadContext &ctx, PerformJobState &st) -> int32_t {
                if (!ctx.uia) return DRACUA_WINDOWS_ERR_AX_UNRESPONSIVE;

                HWND hwnd = reinterpret_cast<HWND>(static_cast<uintptr_t>(st.window_id));
                int32_t job_owner_rc = verify_hwnd_owner(hwnd, st.pid);
                if (job_owner_rc != DRACUA_WINDOWS_OK) return job_owner_rc;

                auto it = ctx.live_elements.find(st.element_id);
                if (it == ctx.live_elements.end()) return DRACUA_WINDOWS_ERR_ELEMENT_STALE;

                ComPtr<IUIAutomationCacheRequest> check_req;
                if (FAILED(ctx.uia->CreateCacheRequest(&check_req))) {
                    return DRACUA_WINDOWS_ERR_INTERNAL;
                }
                check_req->put_TreeScope(TreeScope_Element);
                check_req->AddProperty(UIA_ControlTypePropertyId);
                check_req->AddProperty(UIA_AutomationIdPropertyId);
                check_req->AddProperty(UIA_NamePropertyId);
                check_req->AddProperty(UIA_ValueIsReadOnlyPropertyId);

                ComPtr<IUIAutomationElement> updated;
                HRESULT hr = it->second.element->BuildUpdatedCache(check_req.Get(), &updated);
                if (FAILED(hr) || !updated) return DRACUA_WINDOWS_ERR_ELEMENT_STALE;

                CONTROLTYPEID ct = 0;
                if (FAILED(updated->get_CachedControlType(&ct))) {
                    return DRACUA_WINDOWS_ERR_ELEMENT_STALE;
                }
                BSTR baid = nullptr;
                std::string actual_aid;
                if (SUCCEEDED(updated->get_CachedAutomationId(&baid)) && baid) {
                    actual_aid = wide_to_utf8(baid);
                    SysFreeString(baid);
                }
                BSTR bname = nullptr;
                std::string actual_name;
                if (SUCCEEDED(updated->get_CachedName(&bname)) && bname) {
                    actual_name = wide_to_utf8(bname);
                    SysFreeString(bname);
                }
                int32_t fp_rc = dracua_win_check_element_fingerprint(
                    static_cast<int32_t>(it->second.control_type), static_cast<int32_t>(ct),
                    it->second.automation_id.c_str(), actual_aid.c_str(), it->second.name.c_str(),
                    actual_name.c_str());
                if (fp_rc != DRACUA_WINDOWS_OK) return fp_rc;

                switch (st.action_kind) {
                    case DRACUA_WIN_ACTION_SET_VALUE: {
                        ComPtr<IUIAutomationValuePattern> vp;
                        hr = it->second.element->GetCurrentPatternAs(UIA_ValuePatternId,
                                                                     IID_PPV_ARGS(&vp));
                        if (FAILED(hr) || !vp) return DRACUA_WINDOWS_ERR_UNSUPPORTED;

                        int32_t has_ro = 0;
                        int32_t is_ro = 1;
                        VARIANT vro = {};
                        VariantInit(&vro);
                        if (SUCCEEDED(updated->GetCachedPropertyValue(UIA_ValueIsReadOnlyPropertyId,
                                                                      &vro))) {
                            if (vro.vt == VT_BOOL) {
                                has_ro = 1;
                                is_ro = (vro.boolVal != VARIANT_FALSE) ? 1 : 0;
                            }
                            VariantClear(&vro);
                        }
                        if (!has_ro) {
                            BOOL cur_ro = TRUE;
                            if (SUCCEEDED(vp->get_CurrentIsReadOnly(&cur_ro))) {
                                has_ro = 1;
                                is_ro = cur_ro ? 1 : 0;
                            }
                        }
                        int32_t wr_rc = dracua_win_check_value_writable(has_ro, is_ro);
                        if (wr_rc != DRACUA_WINDOWS_OK) return wr_rc;

                        BSTR bval = SysAllocStringLen(st.wvalue.data(),
                                                      static_cast<UINT>(st.wvalue.size()));
                        if (!bval && !st.wvalue.empty()) return DRACUA_WINDOWS_ERR_INTERNAL;
                        hr = vp->SetValue(bval);
                        if (bval) SysFreeString(bval);
                        st.ax_error = static_cast<int32_t>(hr);
                        return SUCCEEDED(hr) ? DRACUA_WINDOWS_OK : DRACUA_WINDOWS_ERR_ACTION_FAILED;
                    }
                    case DRACUA_WIN_ACTION_INVOKE: {
                        ComPtr<IUIAutomationInvokePattern> ip;
                        hr = it->second.element->GetCurrentPatternAs(UIA_InvokePatternId,
                                                                     IID_PPV_ARGS(&ip));
                        if (FAILED(hr) || !ip) return DRACUA_WINDOWS_ERR_UNSUPPORTED;
                        hr = ip->Invoke();
                        st.ax_error = static_cast<int32_t>(hr);
                        return SUCCEEDED(hr) ? DRACUA_WINDOWS_OK : DRACUA_WINDOWS_ERR_ACTION_FAILED;
                    }
                    case DRACUA_WIN_ACTION_TOGGLE: {
                        ComPtr<IUIAutomationTogglePattern> tp;
                        hr = it->second.element->GetCurrentPatternAs(UIA_TogglePatternId,
                                                                     IID_PPV_ARGS(&tp));
                        if (FAILED(hr) || !tp) return DRACUA_WINDOWS_ERR_UNSUPPORTED;
                        hr = tp->Toggle();
                        st.ax_error = static_cast<int32_t>(hr);
                        return SUCCEEDED(hr) ? DRACUA_WINDOWS_OK : DRACUA_WINDOWS_ERR_ACTION_FAILED;
                    }
                    case DRACUA_WIN_ACTION_PRESS: {
                        ComPtr<IUIAutomationInvokePattern> ip;
                        hr = it->second.element->GetCurrentPatternAs(UIA_InvokePatternId,
                                                                     IID_PPV_ARGS(&ip));
                        if (SUCCEEDED(hr) && ip) {
                            hr = ip->Invoke();
                            st.ax_error = static_cast<int32_t>(hr);
                            return SUCCEEDED(hr) ? DRACUA_WINDOWS_OK
                                                 : DRACUA_WINDOWS_ERR_ACTION_FAILED;
                        }
                        ComPtr<IUIAutomationTogglePattern> tp;
                        hr = it->second.element->GetCurrentPatternAs(UIA_TogglePatternId,
                                                                     IID_PPV_ARGS(&tp));
                        if (SUCCEEDED(hr) && tp) {
                            hr = tp->Toggle();
                            st.ax_error = static_cast<int32_t>(hr);
                            return SUCCEEDED(hr) ? DRACUA_WINDOWS_OK
                                                 : DRACUA_WINDOWS_ERR_ACTION_FAILED;
                        }
                        return DRACUA_WINDOWS_ERR_UNSUPPORTED;
                    }
                    case DRACUA_WIN_ACTION_SELECT: {
                        ComPtr<IUIAutomationSelectionItemPattern> sp;
                        hr = it->second.element->GetCurrentPatternAs(UIA_SelectionItemPatternId,
                                                                     IID_PPV_ARGS(&sp));
                        if (FAILED(hr) || !sp) return DRACUA_WINDOWS_ERR_UNSUPPORTED;
                        hr = sp->Select();
                        st.ax_error = static_cast<int32_t>(hr);
                        return SUCCEEDED(hr) ? DRACUA_WINDOWS_OK : DRACUA_WINDOWS_ERR_ACTION_FAILED;
                    }
                    default:
                        return DRACUA_WINDOWS_ERR_UNSUPPORTED;
                }
            },
            kUiaTimeoutMs);

        if (out_ax_error && status != DRACUA_WINDOWS_ERR_WIN_UIA_TIMEOUT) {
            *out_ax_error = job_state->ax_error;
        }
        return status;
    } catch (...) {
        return DRACUA_WINDOWS_ERR_INTERNAL;
    }
}

int32_t dracua_windows_bg_event(int32_t pid, uint64_t window_id, uint32_t surface_kind,
                                const dracua_windows_event_t *event, const uint8_t *text_utf8,
                                size_t text_len) {
    try {
        ensure_dpi_awareness();
        if (pid <= 0 || window_id == 0 || !event) return DRACUA_WINDOWS_ERR_INVALID_ARG;

        /* Rung 2 PostMessageW cannot hold modifiers reliably; refuse modified or unknown masks. */
        int32_t mod_rc = dracua_win_validate_modifiers(event->modifiers, 1);
        if (mod_rc != DRACUA_WINDOWS_OK) return mod_rc;

        int32_t is_click = (event->kind == DRACUA_WINDOWS_EVENT_MOUSE_CLICK) ? 1 : 0;
        int32_t surf_rc =
            dracua_win_bg_surface_allowed(surface_kind, is_click, event->local_x, event->local_y);
        if (surf_rc != DRACUA_WINDOWS_OK) return surf_rc;

        int32_t desk_rc = check_live_desktop_state();
        if (desk_rc != DRACUA_WINDOWS_OK) return desk_rc;
        int32_t uipi_rc = check_target_uipi(static_cast<DWORD>(pid));
        if (uipi_rc != DRACUA_WINDOWS_OK) return uipi_rc;

        HWND hwnd = reinterpret_cast<HWND>(static_cast<uintptr_t>(window_id));
        int32_t owner_rc = verify_hwnd_owner(hwnd, pid);
        if (owner_rc != DRACUA_WINDOWS_OK) return owner_rc;

        /* ERR_ACTION_FAILED means part of the event went out; with nothing posted, say so. */
        uint32_t posted = 0;
        auto post = [&posted, hwnd](UINT msg, WPARAM wp, LPARAM lp) -> bool {
            if (!PostMessageW(hwnd, msg, wp, lp)) return false;
            posted++;
            return true;
        };
        auto post_failure = [&posted]() -> int32_t {
            return posted > 0 ? DRACUA_WINDOWS_ERR_ACTION_FAILED
                              : DRACUA_WINDOWS_ERR_BACKGROUND_UNAVAILABLE;
        };

        if (event->kind == DRACUA_WINDOWS_EVENT_MOUSE_CLICK) {
            LPARAM lp = MAKELPARAM(static_cast<int16_t>(std::lround(event->local_x)),
                                   static_cast<int16_t>(std::lround(event->local_y)));
            UINT down_msg = WM_LBUTTONDOWN;
            UINT up_msg = WM_LBUTTONUP;
            WPARAM wp = MK_LBUTTON;
            if (event->button == 1) {
                down_msg = WM_RBUTTONDOWN;
                up_msg = WM_RBUTTONUP;
                wp = MK_RBUTTON;
            } else if (event->button == 2) {
                down_msg = WM_MBUTTONDOWN;
                up_msg = WM_MBUTTONUP;
                wp = MK_MBUTTON;
            }
            uint32_t clicks = event->click_count == 0 ? 1u : event->click_count;
            for (uint32_t i = 0; i < clicks; i++) {
                if (!post(down_msg, wp, lp) || !post(up_msg, 0, lp)) return post_failure();
            }
            return DRACUA_WINDOWS_OK;
        }

        if (event->kind == DRACUA_WINDOWS_EVENT_TEXT_UNICODE) {
            std::wstring ws = utf8_to_wide(text_utf8, text_len);
            for (wchar_t ch : ws) {
                if (!post(WM_CHAR, static_cast<WPARAM>(ch), 1)) return post_failure();
            }
            return DRACUA_WINDOWS_OK;
        }

        if (event->kind == DRACUA_WINDOWS_EVENT_KEY_CODE) {
            uint32_t count = event->click_count == 0 ? 1u : event->click_count;
            for (uint32_t i = 0; i < count; i++) {
                if (!post(WM_KEYDOWN, static_cast<WPARAM>(event->button), 1) ||
                    !post(WM_KEYUP, static_cast<WPARAM>(event->button),
                          (1u << 30) | (1u << 31) | 1u)) {
                    return post_failure();
                }
            }
            return DRACUA_WINDOWS_OK;
        }

        return DRACUA_WINDOWS_ERR_UNSUPPORTED;
    } catch (...) {
        return DRACUA_WINDOWS_ERR_INTERNAL;
    }
}

int32_t dracua_windows_foreground_input(int32_t pid, uint64_t window_id,
                                        const dracua_windows_event_t *event,
                                        const uint8_t *text_utf8, size_t text_len) {
    try {
        ensure_dpi_awareness();
        if (pid <= 0 || window_id == 0 || !event) return DRACUA_WINDOWS_ERR_INVALID_ARG;

        uint16_t mod_vks[4] = {};
        size_t mod_count = 0;
        int32_t mod_rc = dracua_win_modifier_vks(event->modifiers, mod_vks, &mod_count);
        if (mod_rc != DRACUA_WINDOWS_OK) return mod_rc;
        if (event->kind == DRACUA_WINDOWS_EVENT_TEXT_UNICODE && mod_count > 0) {
            return DRACUA_WINDOWS_ERR_UNSUPPORTED;
        }

        int32_t desk_rc = check_live_desktop_state();
        if (desk_rc != DRACUA_WINDOWS_OK) return desk_rc;
        int32_t uipi_rc = check_target_uipi(static_cast<DWORD>(pid));
        if (uipi_rc != DRACUA_WINDOWS_OK) return uipi_rc;

        HWND hwnd = reinterpret_cast<HWND>(static_cast<uintptr_t>(window_id));
        int32_t owner_rc = verify_hwnd_owner(hwnd, pid);
        if (owner_rc != DRACUA_WINDOWS_OK) return owner_rc;

        SetForegroundWindow(hwnd);
        if (GetForegroundWindow() != hwnd) return DRACUA_WINDOWS_ERR_NOT_IN_FRONT;

        std::vector<INPUT> inputs;
        if (event->kind == DRACUA_WINDOWS_EVENT_MOUSE_CLICK) {
            int32_t abs_x = 0;
            int32_t abs_y = 0;
            int32_t rc = dracua_win_phys_to_virtual_desk_abs(
                event->local_x, event->local_y,
                static_cast<double>(GetSystemMetrics(SM_XVIRTUALSCREEN)),
                static_cast<double>(GetSystemMetrics(SM_YVIRTUALSCREEN)),
                static_cast<double>(GetSystemMetrics(SM_CXVIRTUALSCREEN)),
                static_cast<double>(GetSystemMetrics(SM_CYVIRTUALSCREEN)), &abs_x, &abs_y);
            if (rc != DRACUA_WINDOWS_OK) return rc;

            DWORD down_flag = MOUSEEVENTF_LEFTDOWN;
            DWORD up_flag = MOUSEEVENTF_LEFTUP;
            if (event->button == 1) {
                down_flag = MOUSEEVENTF_RIGHTDOWN;
                up_flag = MOUSEEVENTF_RIGHTUP;
            } else if (event->button == 2) {
                down_flag = MOUSEEVENTF_MIDDLEDOWN;
                up_flag = MOUSEEVENTF_MIDDLEUP;
            }

            INPUT move = {};
            move.type = INPUT_MOUSE;
            move.mi.dx = abs_x;
            move.mi.dy = abs_y;
            move.mi.dwFlags = MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK;
            inputs.push_back(move);

            for (size_t m = 0; m < mod_count; m++) {
                inputs.push_back(make_modifier_key_input(mod_vks[m], false));
            }

            uint32_t clicks = event->click_count == 0 ? 1u : event->click_count;
            for (uint32_t i = 0; i < clicks; i++) {
                INPUT down = move;
                down.mi.dwFlags = down_flag | MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK;
                INPUT up = move;
                up.mi.dwFlags = up_flag | MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK;
                inputs.push_back(down);
                inputs.push_back(up);
            }

            for (size_t m = mod_count; m > 0; m--) {
                inputs.push_back(make_modifier_key_input(mod_vks[m - 1], true));
            }
        } else if (event->kind == DRACUA_WINDOWS_EVENT_TEXT_UNICODE) {
            std::wstring ws = utf8_to_wide(text_utf8, text_len);
            for (wchar_t ch : ws) {
                INPUT down = {};
                down.type = INPUT_KEYBOARD;
                down.ki.wScan = static_cast<WORD>(ch);
                down.ki.dwFlags = KEYEVENTF_UNICODE;
                INPUT up = down;
                up.ki.dwFlags = KEYEVENTF_UNICODE | KEYEVENTF_KEYUP;
                inputs.push_back(down);
                inputs.push_back(up);
            }
        } else if (event->kind == DRACUA_WINDOWS_EVENT_KEY_CODE) {
            for (size_t m = 0; m < mod_count; m++) {
                inputs.push_back(make_modifier_key_input(mod_vks[m], false));
            }

            uint32_t count = event->click_count == 0 ? 1u : event->click_count;
            for (uint32_t i = 0; i < count; i++) {
                INPUT down = {};
                down.type = INPUT_KEYBOARD;
                down.ki.wVk = static_cast<WORD>(event->button);
                INPUT up = down;
                up.ki.dwFlags = KEYEVENTF_KEYUP;
                inputs.push_back(down);
                inputs.push_back(up);
            }

            for (size_t m = mod_count; m > 0; m--) {
                inputs.push_back(make_modifier_key_input(mod_vks[m - 1], true));
            }
        } else {
            return DRACUA_WINDOWS_ERR_UNSUPPORTED;
        }

        if (inputs.empty()) return DRACUA_WINDOWS_ERR_INVALID_ARG;
        UINT sent = SendInput(static_cast<UINT>(inputs.size()), inputs.data(), sizeof(INPUT));
        if (sent != inputs.size()) {
            /* Best-effort modifier release if a partial SendInput left modifiers down. */
            if (sent > 0 && mod_count > 0) {
                std::vector<INPUT> release;
                release.reserve(mod_count);
                for (size_t m = mod_count; m > 0; m--) {
                    release.push_back(make_modifier_key_input(mod_vks[m - 1], true));
                }
                SendInput(static_cast<UINT>(release.size()), release.data(), sizeof(INPUT));
            }
            return DRACUA_WINDOWS_ERR_ACTION_FAILED;
        }
        if (GetForegroundWindow() != hwnd) return DRACUA_WINDOWS_ERR_USER_INTERFERENCE;
        return DRACUA_WINDOWS_OK;
    } catch (...) {
        return DRACUA_WINDOWS_ERR_INTERNAL;
    }
}

int32_t dracua_windows_set_window_frame(int32_t pid, uint64_t window_id,
                                        const dracua_windows_frame_t *frame) {
    try {
        ensure_dpi_awareness();
        if (pid <= 0 || window_id == 0 || !frame) return DRACUA_WINDOWS_ERR_INVALID_ARG;
        if (!std::isfinite(frame->x) || !std::isfinite(frame->y) || !std::isfinite(frame->width) ||
            !std::isfinite(frame->height) || frame->width <= 0.0 || frame->height <= 0.0) {
            return DRACUA_WINDOWS_ERR_INVALID_ARG;
        }

        int32_t desk_rc = check_live_desktop_state();
        if (desk_rc != DRACUA_WINDOWS_OK) return desk_rc;
        int32_t uipi_rc = check_target_uipi(static_cast<DWORD>(pid));
        if (uipi_rc != DRACUA_WINDOWS_OK) return uipi_rc;

        HWND hwnd = reinterpret_cast<HWND>(static_cast<uintptr_t>(window_id));
        int32_t owner_rc = verify_hwnd_owner(hwnd, pid);
        if (owner_rc != DRACUA_WINDOWS_OK) return owner_rc;

        RECT win_rc = {};
        if (!GetWindowRect(hwnd, &win_rc)) return DRACUA_WINDOWS_ERR_WINDOW_NOT_FOUND;
        RECT ext_rc = {};
        BOOL has_ext = SUCCEEDED(
            DwmGetWindowAttribute(hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &ext_rc, sizeof(ext_rc)));

        dracua_win_rect_t cur_win = {static_cast<int32_t>(win_rc.left),
                                     static_cast<int32_t>(win_rc.top),
                                     static_cast<int32_t>(win_rc.right),
                                     static_cast<int32_t>(win_rc.bottom)};
        dracua_win_rect_t cur_ext = {static_cast<int32_t>(ext_rc.left),
                                     static_cast<int32_t>(ext_rc.top),
                                     static_cast<int32_t>(ext_rc.right),
                                     static_cast<int32_t>(ext_rc.bottom)};
        int32_t adj_x = 0, adj_y = 0, adj_w = 0, adj_h = 0;
        int32_t comp_rc = dracua_win_compensate_dwm_frame(frame, &cur_win, &cur_ext,
                                                          has_ext ? 1 : 0, &adj_x, &adj_y, &adj_w,
                                                          &adj_h);
        if (comp_rc != DRACUA_WINDOWS_OK) return comp_rc;

        HWND before_fg = GetForegroundWindow();
        BOOL ok = SetWindowPos(hwnd, nullptr, adj_x, adj_y, adj_w, adj_h,
                               SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
        if (!ok) return DRACUA_WINDOWS_ERR_ACTION_FAILED;

        if (GetForegroundWindow() != before_fg && GetForegroundWindow() == hwnd) {
            return DRACUA_WINDOWS_ERR_ACTION_FAILED;
        }

        RECT visible_rc = {};
        if (FAILED(DwmGetWindowAttribute(hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &visible_rc,
                                         sizeof(visible_rc)))) {
            if (!GetWindowRect(hwnd, &visible_rc)) {
                return DRACUA_WINDOWS_ERR_ACTION_FAILED;
            }
        }
        dracua_win_rect_t actual_visible = {static_cast<int32_t>(visible_rc.left),
                                            static_cast<int32_t>(visible_rc.top),
                                            static_cast<int32_t>(visible_rc.right),
                                            static_cast<int32_t>(visible_rc.bottom)};
        return dracua_win_verify_window_frame(frame, &actual_visible, kFrameVerifyTolerancePx);
    } catch (...) {
        return DRACUA_WINDOWS_ERR_INTERNAL;
    }
}

int32_t dracua_windows_human_events(uint64_t window_id, uint64_t *out_count) {
    try {
        if (!out_count) return DRACUA_WINDOWS_ERR_INVALID_ARG;
        *out_count = 0;
        ensure_human_hooks_started();
        int32_t hook_rc = dracua_win_check_human_hooks(
            g_human_hooks.kb_installed.load(std::memory_order_acquire),
            g_human_hooks.ms_installed.load(std::memory_order_acquire),
            g_human_hooks.loop_running.load(std::memory_order_acquire));
        if (hook_rc != DRACUA_WINDOWS_OK) return hook_rc;
        if (window_id == 0) {
            *out_count = g_human_hooks.total.load(std::memory_order_relaxed);
            return DRACUA_WINDOWS_OK;
        }
        std::lock_guard<std::mutex> lock(g_human_hooks.mu);
        auto it = g_human_hooks.per_window.find(window_id);
        *out_count = ((it == g_human_hooks.per_window.end()) ? 0ULL : it->second) +
                     g_human_hooks.uncredited.load(std::memory_order_relaxed);
        return DRACUA_WINDOWS_OK;
    } catch (...) {
        return DRACUA_WINDOWS_ERR_INTERNAL;
    }
}

int32_t dracua_windows_capture_window_jpeg(uint64_t window_id, uint32_t max_edge, uint32_t quality,
                                           uint32_t timeout_ms, dracua_windows_capture_t *meta,
                                           uint8_t *jpeg_buf, size_t jpeg_cap) {
    try {
        ensure_dpi_awareness();
        if (window_id == 0 || !meta) return DRACUA_WINDOWS_ERR_INVALID_ARG;
        memset(meta, 0, sizeof(*meta));

        int32_t desk_rc = check_live_desktop_state();
        if (desk_rc != DRACUA_WINDOWS_OK) return desk_rc;

        HWND hwnd = reinterpret_cast<HWND>(static_cast<uintptr_t>(window_id));
        DWORD owner_pid = 0;
        int32_t owner_rc = verify_hwnd_owner(hwnd, 0, &owner_pid);
        if (owner_rc != DRACUA_WINDOWS_OK) return owner_rc;
        int32_t uipi_rc = check_target_uipi(owner_pid);
        if (uipi_rc != DRACUA_WINDOWS_OK) return uipi_rc;

        DWORD cloaked = 0;
        DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked));
        if (IsIconic(hwnd) || cloaked != 0) return DRACUA_WINDOWS_ERR_CAPTURE_UNAVAILABLE;

        std::vector<uint8_t> bgra;
        uint32_t orig_w = 0;
        uint32_t orig_h = 0;
        int32_t cap_rc = try_capture_via_wgc(hwnd, timeout_ms, bgra, &orig_w, &orig_h);
        if (cap_rc != DRACUA_WINDOWS_OK) {
            /* A throw after the frame was copied can leave these set. */
            bgra.clear();
            orig_w = 0;
            orig_h = 0;
            cap_rc = capture_via_print_window(hwnd, bgra, &orig_w, &orig_h);
        }
        if (cap_rc != DRACUA_WINDOWS_OK) return cap_rc;

        std::vector<uint8_t> jpeg;
        uint32_t out_w = 0;
        uint32_t out_h = 0;
        int32_t enc_rc = encode_bgra_to_jpeg(bgra.data(), orig_w, orig_h, orig_w * 4u, max_edge,
                                             quality, jpeg, &out_w, &out_h);
        if (enc_rc != DRACUA_WINDOWS_OK) return enc_rc;

        UINT dpi = GetDpiForWindow(hwnd);
        double scale = dpi > 0 ? static_cast<double>(dpi) / 96.0 : 1.0;
        meta->width = out_w;
        meta->height = out_h;
        meta->original_width = orig_w;
        meta->original_height = orig_h;
        meta->pixel_to_logical_x = (static_cast<double>(orig_w) / scale) / static_cast<double>(out_w);
        meta->pixel_to_logical_y = (static_cast<double>(orig_h) / scale) / static_cast<double>(out_h);
        meta->reserved = 0;

        uint64_t written = 0;
        int32_t copy_rc =
            dracua_win_copy_utf8_buf(jpeg.data(), jpeg.size(), jpeg_buf, jpeg_cap, &written);
        meta->bytes_written = static_cast<uint32_t>(written);
        return copy_rc;
    } catch (...) {
        return DRACUA_WINDOWS_ERR_INTERNAL;
    }
}

/* ---------------------------------------------------------------- #328 Named Pipe local IPC */
}  // extern "C"

namespace {
#ifndef PIPE_REJECT_REMOTE_CLIENTS
#define PIPE_REJECT_REMOTE_CLIENTS 0x00000008u
#endif
struct WinPipeListener { std::mutex mu; std::wstring wname; uint32_t max_i = 64; HANDLE pipe = INVALID_HANDLE_VALUE; };
struct WinPipeConn { std::mutex mu; HANDLE pipe = INVALID_HANDLE_VALUE; bool is_srv = false; };
std::mutex g_pipe_mu;
uint64_t g_pipe_next = 1;
std::unordered_map<uint64_t, std::shared_ptr<WinPipeListener>> g_pipe_ls;
std::unordered_map<uint64_t, std::shared_ptr<WinPipeConn>> g_pipe_cs;
template <typename T> std::shared_ptr<T> find_pipe(std::unordered_map<uint64_t, std::shared_ptr<T>> &m, uint64_t id) {
    std::lock_guard<std::mutex> lk(g_pipe_mu); auto it = m.find(id); return it == m.end() ? nullptr : it->second;
}
template <typename T> uint64_t put_pipe(std::unordered_map<uint64_t, std::shared_ptr<T>> &m, std::shared_ptr<T> v) {
    std::lock_guard<std::mutex> lk(g_pipe_mu); uint64_t id = g_pipe_next++; m[id] = std::move(v); return id;
}
bool read_tok_sid(HANDLE tok, std::vector<uint8_t> &buf, PSID *out) {
    DWORD n = 0; GetTokenInformation(tok, TokenUser, nullptr, 0, &n);
    if (!n) return false;
    buf.resize(n);
    if (!GetTokenInformation(tok, TokenUser, buf.data(), n, &n)) return false;
    *out = reinterpret_cast<TOKEN_USER *>(buf.data())->User.Sid; return *out != nullptr;
}
bool self_sid(std::vector<uint8_t> &buf, PSID *out) {
    HANDLE t = nullptr; if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &t)) return false;
    bool ok = read_tok_sid(t, buf, out); CloseHandle(t); return ok;
}
bool verify_client_same_user(HANDLE pipe) {
    std::vector<uint8_t> sb, pb; PSID ss = nullptr, ps = nullptr; HANDLE ct = nullptr;
    if (!self_sid(sb, &ss) || !ImpersonateNamedPipeClient(pipe)) return false;
    bool op = OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &ct) != FALSE; RevertToSelf();
    if (!op) return false;
    bool ok = read_tok_sid(ct, pb, &ps) && EqualSid(ps, ss) != FALSE; CloseHandle(ct); return ok;
}
bool verify_owner_same_user(HANDLE pipe) {
    std::vector<uint8_t> sb; PSID ss = nullptr, os = nullptr; PSECURITY_DESCRIPTOR sd = nullptr;
    if (!self_sid(sb, &ss) || GetSecurityInfo(pipe, SE_KERNEL_OBJECT, OWNER_SECURITY_INFORMATION, &os, nullptr, nullptr, nullptr, &sd) != ERROR_SUCCESS) return false;
    bool ok = os != nullptr && EqualSid(os, ss) != FALSE; if (sd) LocalFree(sd); return ok;
}
int32_t create_owner_pipe(const std::wstring &wn, uint32_t max_i, bool first, HANDLE *out) {
    *out = INVALID_HANDLE_VALUE; PSECURITY_DESCRIPTOR sd = nullptr;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:P(A;;GA;;;OW)", SDDL_REVISION_1, &sd, nullptr)) return DRACUA_WINDOWS_ERR_PERMISSION_MISSING;
    DWORD om = PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | (first ? FILE_FLAG_FIRST_PIPE_INSTANCE : 0u);
    DWORD pm = PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS;
    int32_t pol = dracua_win_pipe_validate_security_policy(DRACUA_WIN_PIPE_SDDL, pm, om, first ? 1 : 0, 1);
    if (pol != DRACUA_WINDOWS_OK) { LocalFree(sd); return pol; }
    SECURITY_ATTRIBUTES sa{sizeof(sa), sd, FALSE};
    DWORD n = !max_i ? 64u : (max_i > PIPE_UNLIMITED_INSTANCES ? PIPE_UNLIMITED_INSTANCES : max_i);
    HANDLE h = CreateNamedPipeW(wn.c_str(), om, pm, n, 65536, 65536, 0, &sa); DWORD e = GetLastError(); LocalFree(sd);
    if (h == INVALID_HANDLE_VALUE) return (first && (e == ERROR_ACCESS_DENIED || e == ERROR_PIPE_BUSY)) ? DRACUA_WINDOWS_ERR_WIN_IPC_EXISTS : DRACUA_WINDOWS_ERR_PERMISSION_MISSING;
    *out = h; return DRACUA_WINDOWS_OK;
}
int32_t wait_ov(HANDLE h, OVERLAPPED &ov, uint32_t ms, DWORD *got) {
    DWORD w = WaitForSingleObject(ov.hEvent, ms);
    if (w == WAIT_TIMEOUT) { CancelIoEx(h, &ov); DWORD ig = 0; GetOverlappedResult(h, &ov, &ig, TRUE); return DRACUA_WINDOWS_ERR_WIN_IPC_TIMEOUT; }
    if (w != WAIT_OBJECT_0) return DRACUA_WINDOWS_ERR_INTERNAL;
    if (!GetOverlappedResult(h, &ov, got, FALSE)) { DWORD e = GetLastError(); *got = 0; return (e == ERROR_BROKEN_PIPE || e == ERROR_PIPE_NOT_CONNECTED) ? DRACUA_WINDOWS_ERR_WIN_IPC_CLOSED : DRACUA_WINDOWS_ERR_INTERNAL; }
    return DRACUA_WINDOWS_OK;
}
int32_t pipe_io_step(HANDLE p, bool is_read, uint8_t *buf, const uint8_t *cbuf, DWORD n, uint32_t ms, DWORD *got) {
    OVERLAPPED ov{}; ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr); if (!ov.hEvent) return DRACUA_WINDOWS_ERR_INTERNAL;
    int32_t rc = DRACUA_WINDOWS_OK; *got = 0;
    if (!(is_read ? ReadFile(p, buf, n, got, &ov) : WriteFile(p, cbuf, n, got, &ov))) {
        DWORD e = GetLastError();
        rc = (e == ERROR_IO_PENDING) ? wait_ov(p, ov, ms, got) : ((e == ERROR_BROKEN_PIPE || e == ERROR_PIPE_NOT_CONNECTED || e == ERROR_NO_DATA) ? DRACUA_WINDOWS_ERR_WIN_IPC_CLOSED : DRACUA_WINDOWS_ERR_INTERNAL);
    }
    CloseHandle(ov.hEvent);
    if (is_read && rc == DRACUA_WINDOWS_ERR_WIN_IPC_CLOSED) { *got = 0; return DRACUA_WINDOWS_OK; }
    return rc;
}
}  // namespace

extern "C" {
int32_t dracua_windows_pipe_default_name(uint32_t ch, uint8_t *buf, size_t cap, uint64_t *len) {
    try {
        if (!len) return DRACUA_WINDOWS_ERR_INVALID_ARG;
        *len = 0; wchar_t u[256] = {}; DWORD n = 256;
        if (!GetUserNameW(u, &n) || n <= 1) return DRACUA_WINDOWS_ERR_INTERNAL;
        return dracua_win_pipe_build_name(wide_to_utf8(u, static_cast<int>(n - 1)).c_str(), ch, buf, cap, len);
    } catch (...) { return DRACUA_WINDOWS_ERR_INTERNAL; }
}
int32_t dracua_windows_pipe_listen(const uint8_t *nm, size_t nl, uint32_t max_i, uint64_t *out) {
    try {
        if (!out) return DRACUA_WINDOWS_ERR_INVALID_ARG;
        *out = 0; int32_t rc = dracua_win_pipe_validate_name(nm, nl); if (rc != DRACUA_WINDOWS_OK) return rc;
        std::wstring wn = utf8_to_wide(nm, nl); HANDLE p = INVALID_HANDLE_VALUE;
        if ((rc = create_owner_pipe(wn, max_i, true, &p)) != DRACUA_WINDOWS_OK) return rc;
        auto ls = std::make_shared<WinPipeListener>(); ls->wname = std::move(wn); ls->max_i = max_i ? max_i : 64u; ls->pipe = p;
        *out = put_pipe(g_pipe_ls, std::move(ls)); return DRACUA_WINDOWS_OK;
    } catch (...) { return DRACUA_WINDOWS_ERR_INTERNAL; }
}
int32_t dracua_windows_pipe_accept(uint64_t lid, uint32_t ms, uint64_t *out) {
    try {
        if (!out || !lid) return DRACUA_WINDOWS_ERR_INVALID_ARG;
        *out = 0; auto ls = find_pipe(g_pipe_ls, lid); if (!ls) return DRACUA_WINDOWS_ERR_INVALID_ARG;
        std::lock_guard<std::mutex> io(ls->mu); if (ls->pipe == INVALID_HANDLE_VALUE) return DRACUA_WINDOWS_ERR_WIN_IPC_CLOSED;
        OVERLAPPED ov{}; ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr); if (!ov.hEvent) return DRACUA_WINDOWS_ERR_INTERNAL;
        int32_t rc = DRACUA_WINDOWS_OK; DWORD dm = 0;
        if (!ConnectNamedPipe(ls->pipe, &ov)) { DWORD e = GetLastError(); if (e == ERROR_IO_PENDING) rc = wait_ov(ls->pipe, ov, ms, &dm); else if (e != ERROR_PIPE_CONNECTED) rc = DRACUA_WINDOWS_ERR_WIN_IPC_CLOSED; }
        CloseHandle(ov.hEvent); if (rc != DRACUA_WINDOWS_OK) return rc;
        if (!verify_client_same_user(ls->pipe)) { DisconnectNamedPipe(ls->pipe); return DRACUA_WINDOWS_ERR_PERMISSION_MISSING; }
        HANDLE acc = ls->pipe, nxt = INVALID_HANDLE_VALUE;
        ls->pipe = (create_owner_pipe(ls->wname, ls->max_i, false, &nxt) == DRACUA_WINDOWS_OK) ? nxt : INVALID_HANDLE_VALUE;
        auto c = std::make_shared<WinPipeConn>(); c->pipe = acc; c->is_srv = true; *out = put_pipe(g_pipe_cs, std::move(c)); return DRACUA_WINDOWS_OK;
    } catch (...) { return DRACUA_WINDOWS_ERR_INTERNAL; }
}
int32_t dracua_windows_pipe_connect(const uint8_t *nm, size_t nl, uint32_t ms, uint64_t *out) {
    try {
        if (!out) return DRACUA_WINDOWS_ERR_INVALID_ARG;
        *out = 0; int32_t rc = dracua_win_pipe_validate_name(nm, nl); if (rc != DRACUA_WINDOWS_OK) return rc;
        std::wstring wn = utf8_to_wide(nm, nl); DWORD fl = FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION;
        HANDLE h = CreateFileW(wn.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, fl, nullptr);
        if (h == INVALID_HANDLE_VALUE && GetLastError() == ERROR_PIPE_BUSY && ms && WaitNamedPipeW(wn.c_str(), ms)) h = CreateFileW(wn.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, fl, nullptr);
        if (h == INVALID_HANDLE_VALUE) { DWORD e = GetLastError(); return e == ERROR_PIPE_BUSY ? DRACUA_WINDOWS_ERR_WIN_IPC_BUSY : (e == ERROR_ACCESS_DENIED ? DRACUA_WINDOWS_ERR_PERMISSION_MISSING : DRACUA_WINDOWS_ERR_WIN_IPC_CLOSED); }
        if (!verify_owner_same_user(h)) { CloseHandle(h); return DRACUA_WINDOWS_ERR_PERMISSION_MISSING; }
        auto c = std::make_shared<WinPipeConn>(); c->pipe = h; *out = put_pipe(g_pipe_cs, std::move(c)); return DRACUA_WINDOWS_OK;
    } catch (...) { return DRACUA_WINDOWS_ERR_INTERNAL; }
}
int32_t dracua_windows_pipe_read(uint64_t cid, uint32_t ms, uint8_t *buf, size_t cap, uint64_t *out) {
    try {
        if (!out || !cid || (cap && !buf)) return DRACUA_WINDOWS_ERR_INVALID_ARG;
        *out = 0; auto c = find_pipe(g_pipe_cs, cid); if (!c) return DRACUA_WINDOWS_ERR_INVALID_ARG;
        if (!cap) return DRACUA_WINDOWS_OK;
        std::lock_guard<std::mutex> io(c->mu); if (c->pipe == INVALID_HANDLE_VALUE) return DRACUA_WINDOWS_ERR_WIN_IPC_CLOSED;
        DWORD got = 0; int32_t rc = pipe_io_step(c->pipe, true, buf, nullptr, cap > 65536u ? 65536u : static_cast<DWORD>(cap), ms, &got); *out = static_cast<uint64_t>(got); return rc;
    } catch (...) { return DRACUA_WINDOWS_ERR_INTERNAL; }
}
int32_t dracua_windows_pipe_write(uint64_t cid, uint32_t ms, const uint8_t *buf, size_t len, uint64_t *out) {
    try {
        if (!out || !cid || (len && !buf)) return DRACUA_WINDOWS_ERR_INVALID_ARG;
        *out = 0; auto c = find_pipe(g_pipe_cs, cid); if (!c) return DRACUA_WINDOWS_ERR_INVALID_ARG;
        std::lock_guard<std::mutex> io(c->mu); if (c->pipe == INVALID_HANDLE_VALUE) return DRACUA_WINDOWS_ERR_WIN_IPC_CLOSED;
        size_t tot = 0; int32_t rc = DRACUA_WINDOWS_OK;
        while (tot < len && rc == DRACUA_WINDOWS_OK) { DWORD sent = 0, ch = (len - tot) > 65536u ? 65536u : static_cast<DWORD>(len - tot); rc = pipe_io_step(c->pipe, false, nullptr, buf + tot, ch, ms, &sent); if (rc == DRACUA_WINDOWS_OK) tot += sent; }
        *out = static_cast<uint64_t>(tot); return rc;
    } catch (...) { return DRACUA_WINDOWS_ERR_INTERNAL; }
}
int32_t dracua_windows_pipe_close(uint64_t h) {
    try {
        if (!h) return DRACUA_WINDOWS_ERR_INVALID_ARG;
        std::shared_ptr<WinPipeListener> ls; std::shared_ptr<WinPipeConn> c;
        { std::lock_guard<std::mutex> lk(g_pipe_mu); if (auto it = g_pipe_ls.find(h); it != g_pipe_ls.end()) { ls = std::move(it->second); g_pipe_ls.erase(it); } else if (auto ci = g_pipe_cs.find(h); ci != g_pipe_cs.end()) { c = std::move(ci->second); g_pipe_cs.erase(ci); } }
        if (ls) { std::lock_guard<std::mutex> io(ls->mu); if (ls->pipe != INVALID_HANDLE_VALUE) { CloseHandle(ls->pipe); ls->pipe = INVALID_HANDLE_VALUE; } return DRACUA_WINDOWS_OK; }
        if (c) { std::lock_guard<std::mutex> io(c->mu); if (c->pipe != INVALID_HANDLE_VALUE) { if (c->is_srv) { FlushFileBuffers(c->pipe); DisconnectNamedPipe(c->pipe); } CloseHandle(c->pipe); c->pipe = INVALID_HANDLE_VALUE; } return DRACUA_WINDOWS_OK; }
        return DRACUA_WINDOWS_ERR_INVALID_ARG;
    } catch (...) { return DRACUA_WINDOWS_ERR_INTERNAL; }
}
}  // extern "C"

#endif /* _WIN32 */
