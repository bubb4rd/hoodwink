#include "hoodwink/d3d12_phone_probe.hpp"
#include "hoodwink/engine.hpp"
#include "hoodwink/game_bridge.hpp"
#include "hoodwink/phone_d2d_rasterizer.hpp"
#include "hoodwink/ui_overlay.hpp"

#include <vise.hpp>

#ifndef HOODWINK_VERSION
#define HOODWINK_VERSION "0.1.0"
#endif

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace {

struct PluginRuntime {
    vise::Host host{nullptr};
    std::unique_ptr<hoodwink::ViseBuckMeAdapter> bank;
    std::unique_ptr<hoodwink::ViseWorldBridge> world;
    std::unique_ptr<hoodwink::ViseNotificationBridge> notifications;
    std::unique_ptr<hoodwink::D3D12PhoneProbe> phone_probe;
    std::filesystem::path probe_report_path;
    std::filesystem::path hook_sentinel_path;
    std::filesystem::path diag_path;
    bool probe_install_attempted = false;
    bool hook_sentinel_cleared = false;
    bool hook_crash_fallback = false;
    std::thread phone_3d_thread;
    std::mutex phone_3d_mtx;
    std::condition_variable phone_3d_cv;
    std::atomic<bool> phone_3d_stop{false};
    std::atomic<bool> phone_3d_want_render{false};
    hoodwink::HoodwinkEngine engine;
    hoodwink::HoodwinkOverlay overlay;

    vise_handle_t tick_handle{0u, 0u};
    vise_handle_t hud_handle{0u, 0u};
    vise_handle_t key_handle{0u, 0u};
    vise_handle_t evt_cmd_handle{0u, 0u};
    vise_handle_t evt_snap_req_handle{0u, 0u};
    vise_handle_t evt_chain_req_handle{0u, 0u};
    vise_handle_t evt_ui_ctrl_handle{0u, 0u};
    vise_handle_t evt_ui_input_handle{0u, 0u};
    vise_handle_t evt_luau_hb_handle{0u, 0u};

    double real_clock = 0.0;
    double world_poll_accum = 0.0;
    double balance_poll_accum = 0.0;
    double cpp_hb_accum = 0.0;
    bool balance_polled_once = false;
    bool live_bank_baseline_synced = false;
    bool native_settings_registered = false;
    bool last_unread_dot = false;
    uint32_t luau_phone_app_id = 0u;
    hoodwink::OverlayMode last_published_mode = hoodwink::OverlayMode::Hidden;
    bool logged_mosaic_mode = false;
    std::atomic<bool> allow_debug_hotkeys{false};
    std::atomic<bool> active{false};
    std::atomic<int32_t> in_flight_callbacks{0};
};

// RAII guard preventing UAF during VISE_PLUGIN_SHUTDOWN across script, HUD, and key threads.
struct CallbackGuard {
    PluginRuntime* rt = nullptr;
    bool acquired = false;

    explicit CallbackGuard(PluginRuntime* runtime) noexcept : rt(runtime)
    {
        if (!rt || !rt->active.load(std::memory_order_seq_cst))
            return;
        rt->in_flight_callbacks.fetch_add(1, std::memory_order_seq_cst);
        if (!rt->active.load(std::memory_order_seq_cst)) {
            rt->in_flight_callbacks.fetch_sub(1, std::memory_order_seq_cst);
            return;
        }
        acquired = true;
    }

    ~CallbackGuard() noexcept
    {
        if (acquired && rt) {
            rt->in_flight_callbacks.fetch_sub(1, std::memory_order_seq_cst);
        }
    }

    CallbackGuard(const CallbackGuard&) = delete;
    CallbackGuard& operator=(const CallbackGuard&) = delete;

    explicit operator bool() const noexcept { return acquired; }
};

void phone_3d_render_worker(PluginRuntime* rt)
{
    hoodwink::PhoneD2DRasterizer raster;
    if (!raster.initialize()) {
        rt->host.log(VISE_LOG_WARN,
                     "[Hoodwink 3DPhone] Direct2D rasterizer init failed; falling back to Focused Overlay.");
        return;
    }

    std::vector<uint8_t> rgba_frame;
    rgba_frame.reserve(static_cast<size_t>(hoodwink::D3D12PhoneProbe::kPhoneWidth) *
                       static_cast<size_t>(hoodwink::D3D12PhoneProbe::kPhoneHeight) * 4u);

    while (!rt->phone_3d_stop.load(std::memory_order_acquire)) {
        if (!rt->phone_3d_want_render.load(std::memory_order_acquire)) {
            std::unique_lock<std::mutex> lk(rt->phone_3d_mtx);
            rt->phone_3d_cv.wait_for(lk, std::chrono::milliseconds(100), [&]() {
                return rt->phone_3d_stop.load(std::memory_order_acquire) ||
                       rt->phone_3d_want_render.load(std::memory_order_acquire);
            });
            continue;
        }

        if (rt->phone_probe && rt->phone_probe->installed()) {
            const uint64_t snap_rev = rt->engine.snapshot_revision();
            const bool active_redraw = rt->overlay.needs_3d_phone_redraw(snap_rev);
            const bool ok = raster.render_frame(
                [&](const vise_draw_api_v1& d2d_api) {
                    rt->overlay.render_3d_phone_frame(d2d_api, rt->engine);
                },
                rgba_frame);
            if (ok &&
                rgba_frame.size() ==
                    static_cast<size_t>(hoodwink::D3D12PhoneProbe::kPhoneWidth) *
                        static_cast<size_t>(hoodwink::D3D12PhoneProbe::kPhoneHeight) * 4u) {
                rt->phone_probe->submit_rgba_frame(
                    rgba_frame.data(),
                    hoodwink::D3D12PhoneProbe::kPhoneWidth,
                    hoodwink::D3D12PhoneProbe::kPhoneHeight);
            }

            // 60Hz during active animations/input/ticks; relaxed ~8Hz idle cadence when static
            // to cut D2D software CPU & 2 MB/frame GPU upload churn by ~85%!
            const int sleep_ms = active_redraw ? 16 : 120;
            std::unique_lock<std::mutex> lk(rt->phone_3d_mtx);
            rt->phone_3d_cv.wait_for(lk, std::chrono::milliseconds(sleep_ms), [&]() {
                return rt->phone_3d_stop.load(std::memory_order_acquire) ||
                       !rt->phone_3d_want_render.load(std::memory_order_acquire) ||
                       rt->engine.snapshot_revision() != snap_rev;
            });
            continue;
        }

        std::unique_lock<std::mutex> lk(rt->phone_3d_mtx);
        rt->phone_3d_cv.wait_for(lk, std::chrono::milliseconds(16), [&]() {
            return rt->phone_3d_stop.load(std::memory_order_acquire) ||
                   !rt->phone_3d_want_render.load(std::memory_order_acquire);
        });
    }

    raster.shutdown();
}

PluginRuntime* g_runtime = nullptr;

std::filesystem::path resolve_plugin_root()
{
#ifdef _WIN32
    HMODULE hm = nullptr;
    if (GetModuleHandleExW(
            GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCWSTR>(&resolve_plugin_root), &hm) &&
        hm != nullptr) {
        wchar_t buf[MAX_PATH * 2]{};
        const DWORD len = GetModuleFileNameW(hm, buf, static_cast<DWORD>(std::size(buf) - 1));
        if (len > 0) {
            std::error_code ec;
            const std::filesystem::path dll_dir = std::filesystem::path(buf).parent_path();

            // 1) Runner flat-plugins layout: <runner>/plugins/hoodwink.asi + <runner>/plugins/hoodwink/{config,assets,data}
            const auto sibling_pkg = dll_dir / "hoodwink";
            if (std::filesystem::exists(sibling_pkg / "config" / "hoodwink.json", ec)) {
                return sibling_pkg;
            }

            // 2) Standard VISE package layout: <pkg>/plugins/hoodwink.asi -> <pkg>/{config,assets,data}
            const auto parent = dll_dir.parent_path();
            if ((dll_dir.filename() == L"plugins" || dll_dir.filename() == L"Plugins") &&
                std::filesystem::exists(parent / "config" / "hoodwink.json", ec)) {
                return parent;
            }

            // 3) Fallback: keep data isolated in <dll_dir>/hoodwink/ if placed in a shared plugins/ folder
            if (dll_dir.filename() == L"plugins" || dll_dir.filename() == L"Plugins") {
                return sibling_pkg;
            }
            return dll_dir;
        }
    }
#endif
    return std::filesystem::current_path();
}

const char* overlay_mode_name(hoodwink::OverlayMode m) noexcept
{
    switch (m) {
    case hoodwink::OverlayMode::Phone: return "phone";
    case hoodwink::OverlayMode::ExpandedF7: return "f7";
    case hoodwink::OverlayMode::Hidden:
    default: return "hidden";
    }
}

void publish_ui_state(PluginRuntime& rt, hoodwink::OverlayMode m)
{
    if (!rt.host.has_events())
        return;
    hoodwink::JsonValue::Object o;
    o["open"] = (m != hoodwink::OverlayMode::Hidden);
    o["mode"] = std::string(overlay_mode_name(m));
    rt.host.emit_event("hoodwink:ui_state",
                       hoodwink::JsonValue(std::move(o)).dump(false, 0),
                       VISE_EVENT_EMIT_EXCLUDE_SELF);
}

void publish_cpp_heartbeat(PluginRuntime& rt, hoodwink::OverlayMode m)
{
    if (!rt.host.has_events())
        return;
    hoodwink::JsonValue::Object o;
    o["alive"] = true;
    o["open"] = (m != hoodwink::OverlayMode::Hidden);
    o["mode"] = std::string(overlay_mode_name(m));
    rt.host.emit_event("hoodwink:cpp_heartbeat",
                       hoodwink::JsonValue(std::move(o)).dump(false, 0),
                       VISE_EVENT_EMIT_EXCLUDE_SELF);
}

void publish_unread_state(PluginRuntime& rt, bool has_unread)
{
    if (!rt.host.has_events())
        return;
    hoodwink::JsonValue::Object o;
    o["unread"] = has_unread;
    rt.host.emit_event("hoodwink:unread",
                       hoodwink::JsonValue(std::move(o)).dump(false, 0),
                       VISE_EVENT_EMIT_EXCLUDE_SELF);
}

void emit_compact_snapshot(PluginRuntime& rt)
{
    if (!rt.host.has_events())
        return;
    auto snap = rt.engine.snapshot();
    if (!snap)
        return;
    std::string payload = hoodwink::snapshot_to_json(*snap).dump(false, 0);
    if (payload.size() >= VISE_EVENT_MAX_PAYLOAD_BYTES) {
        hoodwink::UiSnapshot slim = *snap;
        for (auto& t : slim.tickers)
            t.sparkline.clear();
        if (slim.feed.size() > 8)
            slim.feed.resize(8);
        payload = hoodwink::snapshot_to_json(slim).dump(false, 0);
        if (payload.size() >= VISE_EVENT_MAX_PAYLOAD_BYTES) {
            for (auto& t : slim.tickers) {
                t.catalyst_hint.clear();
                t.rivals.clear();
                t.downstream.clear();
            }
            if (slim.feed.size() > 6)
                slim.feed.resize(6);
            payload = hoodwink::snapshot_to_json(slim).dump(false, 0);
            if (payload.size() >= VISE_EVENT_MAX_PAYLOAD_BYTES) {
                for (auto& t : slim.tickers) {
                    t.name.clear();
                    t.accent_hex.clear();
                }
                if (slim.feed.size() > 2)
                    slim.feed.resize(2);
                slim.upcoming_catalysts.clear();
                payload = hoodwink::snapshot_to_json(slim).dump(false, 0);
            }
        }
    }
    if (payload.size() < VISE_EVENT_MAX_PAYLOAD_BYTES) {
        rt.host.emit_event("hoodwink:snapshot", payload, VISE_EVENT_EMIT_EXCLUDE_SELF);
    }
}

void VISE_CALL on_event_cmd(void* user, vise_str_view_t /*name*/, vise_str_view_t payload)
{
    auto* rt = static_cast<PluginRuntime*>(user);
    CallbackGuard guard(rt);
    if (!guard)
        return;
    const std::string_view text(payload.data ? payload.data : "", payload.len);
    std::string err;
    auto parsed = hoodwink::parse_ui_command_json(text, &err);
    if (!parsed.has_value()) {
        rt->host.log(VISE_LOG_WARN, "[Hoodwink] Invalid hoodwink:cmd payload: " + err);
        return;
    }

    const hoodwink::TradeResult res = rt->engine.execute_command(*parsed);
    if (rt->host.has_events()) {
        hoodwink::JsonValue::Object o;
        o["ok"] = res.ok;
        o["error"] = res.error;
        o["position_id"] = res.position_id;
        o["client_order_id"] = res.client_order_id;
        o["filled_quantity"] = static_cast<int64_t>(res.filled_quantity);
        o["cash_delta"] = res.cash_delta;
        o["realized_pnl"] = res.realized_pnl;
        o["fill_price"] = res.fill_price;
        o["slippage_pct"] = res.slippage_pct;
        rt->host.emit_event("hoodwink:trade_result",
                            hoodwink::JsonValue(std::move(o)).dump(false, 0),
                            VISE_EVENT_EMIT_EXCLUDE_SELF);
        emit_compact_snapshot(*rt);
    }
}

void VISE_CALL on_event_req_snapshot(void* user, vise_str_view_t /*name*/, vise_str_view_t /*payload*/)
{
    auto* rt = static_cast<PluginRuntime*>(user);
    CallbackGuard guard(rt);
    if (!guard)
        return;
    emit_compact_snapshot(*rt);
}

void VISE_CALL on_event_req_chain(void* user, vise_str_view_t /*name*/, vise_str_view_t payload)
{
    auto* rt = static_cast<PluginRuntime*>(user);
    CallbackGuard guard(rt);
    if (!guard || !rt->host.has_events())
        return;
    const std::string_view text(payload.data ? payload.data : "", payload.len);
    auto req = hoodwink::JsonValue::parse(text);
    const std::string sym = req ? req->get_string("symbol", "RON") : "RON";
    const std::string kstr = req ? req->get_string("kind", "PUT") : "PUT";
    const double exp_h = req ? req->get_number("expiry_hours", 24.0) : 24.0;
    const auto kind = (kstr == "CALL" || kstr == "call") ? hoodwink::OptionKind::Call
                                                         : hoodwink::OptionKind::Put;

    const auto chain = rt->engine.option_chain(sym, kind, exp_h, 4);
    const std::string out = hoodwink::option_chain_to_json(chain).dump(false, 0);
    if (out.size() < VISE_EVENT_MAX_PAYLOAD_BYTES) {
        rt->host.emit_event("hoodwink:chain", out, VISE_EVENT_EMIT_EXCLUDE_SELF);
    }
}

void VISE_CALL on_event_ui_control(void* user, vise_str_view_t /*name*/, vise_str_view_t payload)
{
    auto* rt = static_cast<PluginRuntime*>(user);
    CallbackGuard guard(rt);
    if (!guard)
        return;

    const std::string_view text(payload.data ? payload.data : "", payload.len);
    auto req = hoodwink::JsonValue::parse(text);
    if (!req)
        return;

    const double raw_app_id = req->get_number("app_id", 0.0);
    if (raw_app_id >= 1.0 && raw_app_id <= 4294967295.0) {
        rt->luau_phone_app_id = static_cast<uint32_t>(raw_app_id);
    }

    const std::string action = req->get_string("action", "");
    hoodwink::PhoneDockRect rect{};
    rect.x = static_cast<float>(req->get_number("x", 0.0));
    rect.y = static_cast<float>(req->get_number("y", 0.0));
    rect.w = static_cast<float>(req->get_number("w", 0.0));
    rect.h = static_cast<float>(req->get_number("h", 0.0));
    rect.active = (rect.w >= 64.0f && rect.h >= 96.0f);

    if (action == "open_phone") {
        rt->overlay.open_from_native_phone(rect);
    } else if (action == "phone_rect") {
        if (rect.active)
            rt->overlay.update_native_phone_rect(rect);
    } else if (action == "close_from_phone") {
        rt->overlay.close_if_from_native_phone();
    } else if (action == "close") {
        rt->overlay.set_mode(hoodwink::OverlayMode::Hidden);
    } else if (action == "toggle_phone") {
        rt->overlay.on_nav_action(hoodwink::UiNavAction::TogglePhone, true);
    } else if (action == "toggle_f7") {
        rt->overlay.on_nav_action(hoodwink::UiNavAction::ToggleF7, true);
    }

    if (rt->phone_3d_want_render.load(std::memory_order_acquire)) {
        rt->phone_3d_cv.notify_one();
    }

    const auto m = rt->overlay.mode();
    if (m != rt->last_published_mode) {
        rt->last_published_mode = m;
        publish_ui_state(*rt, m);
    } else if (action == "open_phone" || action == "toggle_phone" || action == "toggle_f7") {
        publish_cpp_heartbeat(*rt, m);
    }
}

void VISE_CALL on_event_ui_input(void* user, vise_str_view_t /*name*/, vise_str_view_t payload)
{
    auto* rt = static_cast<PluginRuntime*>(user);
    CallbackGuard guard(rt);
    if (!guard)
        return;
    rt->overlay.notify_luau_heartbeat();

    const std::string_view text(payload.data ? payload.data : "", payload.len);
    auto req = hoodwink::JsonValue::parse(text);
    if (!req)
        return;

    const std::string act = req->get_string("action", "");
    hoodwink::UiNavAction nav = hoodwink::UiNavAction::None;
    if (act == "up") nav = hoodwink::UiNavAction::Up;
    else if (act == "down") nav = hoodwink::UiNavAction::Down;
    else if (act == "left") nav = hoodwink::UiNavAction::Left;
    else if (act == "right") nav = hoodwink::UiNavAction::Right;
    else if (act == "accept") nav = hoodwink::UiNavAction::Accept;
    else if (act == "back") nav = hoodwink::UiNavAction::Back;
    else if (act == "alt") nav = hoodwink::UiNavAction::Alt;
    else if (act == "extra") nav = hoodwink::UiNavAction::Extra;
    else if (act == "tab_left") nav = hoodwink::UiNavAction::TabLeft;
    else if (act == "tab_right") nav = hoodwink::UiNavAction::TabRight;
    else if (act == "page_up") nav = hoodwink::UiNavAction::PageUp;
    else if (act == "page_down") nav = hoodwink::UiNavAction::PageDown;

    if (nav != hoodwink::UiNavAction::None) {
        rt->overlay.on_nav_action(nav, true);
        if (rt->phone_3d_want_render.load(std::memory_order_acquire)) {
            rt->phone_3d_cv.notify_one();
        }
    }
}

void VISE_CALL on_event_luau_heartbeat(void* user, vise_str_view_t /*name*/, vise_str_view_t payload)
{
    auto* rt = static_cast<PluginRuntime*>(user);
    CallbackGuard guard(rt);
    if (!guard)
        return;

    bool luau_owns_raw_pad = false;
    const std::string_view text(payload.data ? payload.data : "", payload.len);
    if (!text.empty()) {
        if (auto req = hoodwink::JsonValue::parse(text); req.has_value()) {
            luau_owns_raw_pad = req->get_bool("raw_pad", false);
            const double raw_app_id = req->get_number("app_id", 0.0);
            if (raw_app_id >= 1.0 && raw_app_id <= 4294967295.0) {
                const uint32_t next_id = static_cast<uint32_t>(raw_app_id);
                if (next_id != rt->luau_phone_app_id) {
                    rt->luau_phone_app_id = next_id;
                    if (rt->world && rt->last_unread_dot) {
                        rt->world->set_phone_unread_dot(rt->luau_phone_app_id, true);
                    }
                }
            }
        }
    }

    // Only suppress C++ SDL3/XInput gamepad polling when Luau actually has raw vise.input.pad_down;
    // otherwise Luau blocks 100% of GTA PAD controls while C++ reads hardware controller state cleanly!
    if (luau_owns_raw_pad) {
        rt->overlay.notify_luau_heartbeat();
    }

    // Acknowledge back to Luau so its 3.0s control-lock fail-safe knows C++ is alive.
    publish_cpp_heartbeat(*rt, rt->overlay.mode());
}

void VISE_CALL on_tick(void* user, double dt_seconds)
{
    auto* rt = static_cast<PluginRuntime*>(user);
    CallbackGuard guard(rt);
    if (!guard)
        return;

    const double dt = (dt_seconds > 0.0 && dt_seconds < 5.0) ? dt_seconds : 0.016;
    rt->real_clock += dt;
    rt->world_poll_accum += dt;
    rt->balance_poll_accum += dt;
    rt->cpp_hb_accum += dt;

    const hoodwink::EngineConfig cfg = rt->engine.config_copy();
    rt->allow_debug_hotkeys.store(cfg.insider.allow_debug_hotkeys, std::memory_order_release);

    // 1) Early BuckMe balance refresh starting on tick 1 (0.5s until valid, 1.0s thereafter).
    if (rt->bank && rt->host.has_natives()) {
        const double bal_interval = rt->bank->available() ? 1.0 : 0.5;
        if (!rt->balance_polled_once || rt->balance_poll_accum >= bal_interval) {
            rt->balance_poll_accum = 0.0;
            rt->balance_polled_once = true;
            rt->bank->refresh_cached_balances(false);
            if (!rt->live_bank_baseline_synced && rt->bank->available()) {
                rt->live_bank_baseline_synced = true;
                rt->engine.sync_live_bank_baseline();
            }
        }
    }

    // 2) Register native GTA VI Pause Settings page once host natives are active.
    if (!rt->native_settings_registered && rt->world && rt->host.has_natives()) {
        rt->world->register_native_settings(cfg, rt->overlay.live_hud_enabled());
        rt->native_settings_registered = true;
    }

    // 2b) Ground-up D3D12 In-Hand 3D Phone Glass Compositor & optional RT Probe
    //     (deferred >= 3.5s after boot so NVIDIA boot shader compile & VISE's 2s probe finish first).
    //     Protected by a crash-guard sentinel (`data/.d3d12_hook_pending`) so any overlay/driver
    //     conflict auto-falls back cleanly to Focused Overlay on the next launch instead of boot-looping.
    if (rt->phone_probe) {
        const bool need_d3d12_hook =
            !rt->hook_crash_fallback &&
            (cfg.phone_3d.in_hand_rendering_enabled || cfg.phone_3d.d3d12_probe_enabled);
        if (need_d3d12_hook) {
            if (!rt->probe_install_attempted && rt->real_clock >= 3.5 && rt->host.has_natives()) {
                rt->probe_install_attempted = true;
                std::error_code ec;
                if (!rt->hook_sentinel_path.empty() && std::filesystem::exists(rt->hook_sentinel_path, ec)) {
                    rt->hook_crash_fallback = true;
                    std::filesystem::remove(rt->hook_sentinel_path, ec);
                    rt->host.log(VISE_LOG_WARN,
                                 "[Hoodwink 3DPhone] Prior D3D12 hook crash sentinel detected — auto-falling back to Focused Overlay for stability.");
                } else {
                    if (!rt->hook_sentinel_path.empty()) {
                        std::filesystem::create_directories(rt->hook_sentinel_path.parent_path(), ec);
                        hoodwink::JsonValue::Object so;
                        so["status"] = "installing";
                        (void)hoodwink::JsonValue::save_file_atomic(
                            rt->hook_sentinel_path, hoodwink::JsonValue(std::move(so)), false, nullptr);
                    }
                    auto probe_log = [host = rt->host](bool is_err, const std::string& msg) {
                        host.log(is_err ? VISE_LOG_WARN : VISE_LOG_INFO, msg);
                    };
                    if (rt->phone_probe->install(
                            rt->probe_report_path, cfg.phone_3d.d3d12_probe_enabled, std::move(probe_log))) {
                        if (!rt->phone_3d_thread.joinable()) {
                            rt->phone_3d_stop.store(false, std::memory_order_release);
                            rt->phone_3d_thread = std::thread(&phone_3d_render_worker, rt);
                        }
                    } else if (!rt->hook_sentinel_path.empty()) {
                        std::filesystem::remove(rt->hook_sentinel_path, ec);
                        rt->hook_sentinel_cleared = true;
                    }
                }
            }
            if (rt->phone_probe->installed()) {
                if (!rt->hook_sentinel_cleared && !rt->hook_sentinel_path.empty() &&
                    (rt->phone_probe->injected_frame_count() >= 60u || rt->real_clock >= 15.0)) {
                    std::error_code ec;
                    std::filesystem::remove(rt->hook_sentinel_path, ec);
                    rt->hook_sentinel_cleared = true;
                }
                rt->phone_probe->set_probe_logging_enabled(cfg.phone_3d.d3d12_probe_enabled);
                const bool native_phone_up = rt->world && rt->world->is_native_phone_open();
                rt->phone_probe->set_phone_open(native_phone_up);
                rt->phone_probe->tick_report(rt->real_clock);
            }
        } else if (rt->phone_probe->installed()) {
            rt->phone_3d_want_render.store(false, std::memory_order_release);
            rt->phone_probe->set_inject_active(false);
            rt->overlay.set_in_hand_3d_active(false);
        }
    }

    // 3) Poll live GTA VI world telemetry.
    hoodwink::WorldObservation obs{};
    const hoodwink::WorldObservation* obs_ptr = nullptr;
    const double poll_interval = cfg.world.poll_interval_real_seconds;
    if (rt->world_poll_accum >= poll_interval && rt->world && rt->bank) {
        rt->world_poll_accum = 0.0;
        if (rt->world->sample(obs, *rt->bank, cfg, rt->real_clock)) {
            obs_ptr = &obs;
        }
    }

    if (rt->world && rt->world->consume_save_reload_detected()) {
        rt->host.log(VISE_LOG_INFO, "[Hoodwink] Save reload detected; re-syncing BuckMe balance & persisted state");
        if (rt->bank)
            rt->bank->refresh_cached_balances(false);
        rt->engine.handle_game_save_reload();
    }
    if (rt->world && rt->world->consume_protagonist_swapped()) {
        if (rt->bank)
            rt->bank->refresh_cached_balances(false);
    }
    if (rt->world && obs_ptr != nullptr && obs.game_ready) {
        (void)rt->world->check_target_arrival(obs.player_pos);
    }

    // 4) Auto-close overlay cleanly across Wasted, Busted, missions/cutscenes, or Pause menu
    //    so player controls are never left locked.
    const bool game_menu_open = rt->host.is_menu_open() || (obs_ptr != nullptr && obs.game_paused);
    if (obs_ptr != nullptr && rt->overlay.is_open() &&
        (obs.player_dead || obs.player_arrested || obs.in_mission_or_cutscene || obs.game_paused)) {
        rt->overlay.set_mode(hoodwink::OverlayMode::Hidden);
    }

    // 4b) Route Phone mode either directly onto Lucia/Jason's held 3D phone glass
    //     (ONLY when native phone is actually open in hand & 512x1024 phone RT is live!)
    //     or to Centered Focused App Takeover (with native HUD_PauseMenu blur).
    const bool native_phone_open_now = rt->world && rt->world->is_native_phone_open();
    const bool want_3d_glass =
        cfg.phone_3d.in_hand_rendering_enabled &&
        native_phone_open_now &&
        rt->overlay.mode() == hoodwink::OverlayMode::Phone &&
        rt->phone_probe && rt->phone_probe->installed() &&
        rt->phone_probe->is_phone_rt_live() &&
        rt->phone_3d_thread.joinable();

    rt->overlay.set_in_hand_3d_active(want_3d_glass);
    if (rt->phone_probe) {
        rt->phone_probe->set_inject_active(want_3d_glass);
    }
    const bool prev_want = rt->phone_3d_want_render.exchange(want_3d_glass, std::memory_order_acq_rel);
    if (want_3d_glass && !prev_want) {
        rt->phone_3d_cv.notify_one();
    }

    if (rt->world) {
        rt->world->set_focused_blur(rt->overlay.is_open() && !want_3d_glass, game_menu_open);
    }

    // 5) Step core simulation.
    const bool trigger_fib_raid = rt->engine.tick(dt, obs_ptr);
    const hoodwink::EngineConfig cfg_now = rt->engine.config_copy();
    rt->allow_debug_hotkeys.store(cfg_now.insider.allow_debug_hotkeys, std::memory_order_release);
    rt->overlay.set_debug_hotkeys_enabled(cfg_now.insider.allow_debug_hotkeys);

    // 6) Drain tactile GTA VI world payoffs (GPS waypoints, FIB SMS/calls/SWAT, audio/haptics).
    if (rt->world) {
        for (const auto& wp : rt->engine.drain_waypoint_requests()) {
            (void)rt->world->set_target_waypoint(wp);
        }

        const auto fib_events = rt->engine.drain_fib_escalations();
        bool raid_dispatched = false;
        const auto fib_snap = rt->engine.snapshot();
        for (const auto& ev : fib_events) {
            if (ev.kind == hoodwink::FibEscalationKind::RaidSwat)
                raid_dispatched = true;
            rt->world->dispatch_fib_escalation(ev, cfg_now);
            if (ev.kind == hoodwink::FibEscalationKind::WatchlistSms &&
                cfg_now.insider.fib_sms_and_calls_enabled) {
                hoodwink::DeskSmsMessage dm;
                dm.kind = hoodwink::DeskSmsKind::FibCompliance;
                dm.compliance_symbol = ev.symbol;
                dm.fib_heat_pct = std::clamp(static_cast<int32_t>(std::lround(ev.heat)), 0, 100);
                if (fib_snap) {
                    for (const auto& tk : fib_snap->tickers) {
                        if (tk.symbol != ev.symbol &&
                            (tk.symbol == "FLY" || tk.symbol == "RON" || tk.symbol == "FLC")) {
                            dm.alt_symbol = tk.symbol;
                            break;
                        }
                    }
                }
                dm.duration_sec = 6.5f;
                rt->overlay.push_desk_sms(std::move(dm));
            }
        }
        rt->world->tick_fib_call(dt, rt->overlay.is_open());
        if (const int32_t sms_rep = rt->world->poll_fib_sms_reply(); sms_rep >= 0) {
            std::string ack_msg;
            if (rt->engine.handle_fib_sms_reply(sms_rep, &ack_msg) && !ack_msg.empty()) {
                rt->world->send_broker_sms_reply_ack(ack_msg);
            }
        }
        if (trigger_fib_raid && !raid_dispatched && cfg_now.insider.fib_heat_wanted_enabled) {
            (void)rt->world->apply_fib_wanted_stars(cfg_now.insider.fib_raid_wanted_stars);
        }

        for (const auto& cue : rt->overlay.drain_feedback_cues()) {
            rt->world->play_ui_feedback_cue(cue, cfg_now.notifications.play_phone_sound);
        }

        // 7) Poll native Pause Settings toggles and sync bidirectionally with engine/overlay.
        const auto sdelta = rt->world->poll_native_settings();
        if (sdelta.in_hand_3d_changed) {
            rt->engine.enqueue_command(
                hoodwink::CmdSetNotificationFlag{"in_hand_3d_phone_enabled", sdelta.in_hand_3d_enabled});
        }
        if (sdelta.sms_digest_changed) {
            rt->engine.enqueue_command(hoodwink::CmdSetSmsDigestInterval{sdelta.sms_digest_minutes});
        }
        if (sdelta.fib_wanted_changed) {
            rt->engine.enqueue_command(hoodwink::CmdSetFibWantedEnabled{sdelta.fib_wanted_enabled});
        }
        if (sdelta.fib_sms_changed) {
            rt->engine.enqueue_command(
                hoodwink::CmdSetNotificationFlag{"fib_sms_and_calls_enabled", sdelta.fib_sms_enabled});
        }
        if (sdelta.live_hud_changed) {
            rt->overlay.set_live_hud_enabled(sdelta.live_hud_enabled);
            rt->engine.enqueue_command(
                hoodwink::CmdSetNotificationFlag{"live_hud_widget_enabled", sdelta.live_hud_enabled});
        } else if (rt->overlay.live_hud_enabled() != cfg_now.notifications.live_hud_widget_enabled) {
            rt->overlay.set_live_hud_enabled(cfg_now.notifications.live_hud_widget_enabled);
        }
        if (sdelta.phone_toasts_changed) {
            rt->engine.enqueue_command(
                hoodwink::CmdSetNotificationFlag{"native_phone_hud_enabled", sdelta.phone_toasts_enabled});
        }
        if (sdelta.social_mirror_changed) {
            rt->engine.enqueue_command(
                hoodwink::CmdSetNotificationFlag{"mirror_to_vise_social", sdelta.social_mirror_enabled});
        }
        if (sdelta.phone_sound_changed) {
            rt->engine.enqueue_command(
                hoodwink::CmdSetNotificationFlag{"play_phone_sound", sdelta.phone_sound_enabled});
        }
        rt->world->sync_native_settings(cfg_now, rt->overlay.live_hud_enabled());
    }

    // 8) Flush optional native phone HUD banners, scheduled SMS digest, & social feed mirroring.
    const auto snap = rt->engine.snapshot();
    if (rt->notifications) {
        const auto alerts = rt->engine.recent_alerts_copy();
        const auto feed = rt->engine.feed_copy();
        (void)rt->notifications->flush_copied(
            alerts, feed, cfg_now, rt->real_clock, rt->overlay.is_open());
        if (snap) {
            if (rt->notifications->flush_sms_digest(
                    *snap, cfg_now, rt->real_clock, rt->overlay.is_open(), /*suppress_native_popup=*/true)) {
                hoodwink::DeskSmsMessage dm;
                const hoodwink::UiTickerView* top1 = nullptr;
                const hoodwink::UiTickerView* top2 = nullptr;
                for (const auto& tk : snap->tickers) {
                    if (!top1 || std::abs(tk.change_pct) > std::abs(top1->change_pct)) {
                        top2 = top1;
                        top1 = &tk;
                    } else if (!top2 || std::abs(tk.change_pct) > std::abs(top2->change_pct)) {
                        top2 = &tk;
                    }
                }
                const size_t open_n = snap->option_positions.size() + snap->share_positions.size();
                dm.equity_usd = snap->total_equity;
                dm.pnl_usd = snap->unrealized_pnl;
                dm.open_count = static_cast<int32_t>(open_n);
                dm.cash_usd = snap->cash_available;
                dm.fib_heat_pct = std::clamp(static_cast<int32_t>(std::lround(snap->fib_heat)), 0, 100);
                if (top1) {
                    dm.top1_symbol = top1->symbol;
                    dm.top1_pct = top1->change_pct;
                }
                if (top2) {
                    dm.top2_symbol = top2->symbol;
                    dm.top2_pct = top2->change_pct;
                }
                if (open_n > 0u) {
                    dm.kind = hoodwink::DeskSmsKind::PortfolioDigest;
                    bool has_lead = false;
                    for (const auto& op : snap->option_positions) {
                        if (!has_lead || std::abs(op.unrealized_pnl) > std::abs(dm.lead_pnl_usd)) {
                            has_lead = true;
                            dm.lead_symbol = op.symbol;
                            dm.lead_pnl_usd = op.unrealized_pnl;
                        }
                    }
                    for (const auto& sp : snap->share_positions) {
                        if (!has_lead || std::abs(sp.unrealized_pnl) > std::abs(dm.lead_pnl_usd)) {
                            has_lead = true;
                            dm.lead_symbol = sp.symbol;
                            dm.lead_pnl_usd = sp.unrealized_pnl;
                        }
                    }
                } else {
                    dm.kind = hoodwink::DeskSmsKind::MarketCheck;
                }
                dm.duration_sec = 5.5f;
                rt->overlay.push_desk_sms(std::move(dm));
            }
        }
    }

    // 9) Sync native smartphone icon unread dot whenever unread breaking/FIB/recovery alerts change.
    if (snap) {
        const bool has_unread = rt->overlay.has_unread_feed(*snap);
        if (has_unread != rt->last_unread_dot) {
            rt->last_unread_dot = has_unread;
            if (rt->world && rt->luau_phone_app_id != 0u) {
                rt->world->set_phone_unread_dot(rt->luau_phone_app_id, has_unread);
            }
            publish_unread_state(*rt, has_unread);
        }
    }

    // 10) Sync overlay open/close state and periodic C++ heartbeat back to hoodwink_phone.luau.
    const auto cur_mode = rt->overlay.mode();
    if (cur_mode != rt->last_published_mode) {
        rt->last_published_mode = cur_mode;
        publish_ui_state(*rt, cur_mode);
        rt->cpp_hb_accum = 0.0;
    } else if (rt->cpp_hb_accum >= 1.0) {
        rt->cpp_hb_accum = 0.0;
        publish_cpp_heartbeat(*rt, cur_mode);
    }

    if (!rt->logged_mosaic_mode && rt->overlay.using_mosaic_logos()) {
        rt->logged_mosaic_mode = true;
        rt->host.log(VISE_LOG_INFO,
                     "[Hoodwink] Real brand logos rendering via 2D mosaic fallback (External D3D11 overlay)");
    }
}

void VISE_CALL on_hud(void* user, const vise_draw_api_v1* draw)
{
    auto* rt = static_cast<PluginRuntime*>(user);
    CallbackGuard guard(rt);
    if (!guard || !draw)
        return;
    rt->overlay.render(*draw, rt->engine, nullptr);
}

void VISE_CALL on_key(void* user, uint32_t vk_code, int32_t down, uint32_t modifiers)
{
    auto* rt = static_cast<PluginRuntime*>(user);
    CallbackGuard guard(rt);
    if (!guard)
        return;
    if (down != 0 &&
        rt->allow_debug_hotkeys.load(std::memory_order_acquire) &&
        (modifiers & (VISE_KEY_MOD_CTRL | VISE_KEY_MOD_SHIFT)) == (VISE_KEY_MOD_CTRL | VISE_KEY_MOD_SHIFT)) {
        switch (vk_code) {
        case '1': rt->overlay.trigger_test_action(0, rt->engine); return; // Portfolio Digest SMS
        case '2': rt->overlay.trigger_test_action(1, rt->engine); return; // Market Check SMS (BuckMe)
        case '3': rt->overlay.trigger_test_action(2, rt->engine); return; // Trade Fill SMS
        case '4': rt->overlay.trigger_test_action(3, rt->engine); return; // FIB Compliance SMS (Fleeca)
        case '0': rt->overlay.trigger_test_action(4, rt->engine); return; // Queue All 4 Desk Texts
        case '5': rt->overlay.trigger_test_action(6, rt->engine); return; // Sabotage Fleeca (-15%)
        case '6': rt->overlay.trigger_test_action(8, rt->engine); return; // Toggle Live HUD Widget
        case '7': rt->overlay.trigger_test_action(9, rt->engine); return; // Spike FIB Heat (+25%)
        case '8': rt->overlay.trigger_test_action(10, rt->engine); return; // Trigger FIB Incoming Call
        case '9': rt->overlay.trigger_test_action(11, rt->engine); return; // Reset FIB Heat (0%)
        case 0x77u: { // Ctrl+Shift+F8: live test depot hit on selected/RON ticker
            const std::string sym = rt->overlay.selected_symbol();
            rt->engine.enqueue_command(hoodwink::CmdTriggerDebugSabotage{
                sym.empty() ? "RON" : sym, 0.14, (sym.empty() ? "RON" : sym) + " depot hit in Vice Dale"});
            return;
        }
        case 0x78u: // Ctrl+Shift+F9: live test rebound wave
            rt->engine.enqueue_command(hoodwink::CmdTriggerDebugRebound{0.72});
            return;
        default:
            break;
        }
    }
    rt->overlay.on_key(vk_code, down != 0, modifiers);
    if (rt->phone_3d_want_render.load(std::memory_order_acquire)) {
        rt->phone_3d_cv.notify_one();
    }
}

} // namespace

// Clean exported accessor so a separate native C++ UI .asi module can bind directly
// to the live in-process HoodwinkEngine without event-bus JSON overhead!
extern "C" {

#ifdef _WIN32
__declspec(dllexport)
#endif
hoodwink::HoodwinkEngine* VISE_CALL hoodwink_get_engine() noexcept
{
    return (g_runtime && g_runtime->active.load(std::memory_order_acquire))
               ? &g_runtime->engine
               : nullptr;
}

} // extern "C"

VISE_PLUGIN_ENTRY(const vise_host_api_v1* host_api, vise_plugin_info_v1* info)
{
    if (!host_api || !info)
        return VISE_ERR_INVALID_ARG;
    const size_t min_v10_size =
        offsetof(vise_host_api_v1, unregister_tick) + sizeof(host_api->unregister_tick);
    if (host_api->abi_major != VISE_ABI_MAJOR || host_api->size < min_v10_size)
        return VISE_ERR_ABI_MISMATCH;

    info->size = sizeof(*info);
    info->abi_major = VISE_ABI_MAJOR;
    info->abi_minor = (host_api->abi_minor < VISE_ABI_MINOR) ? host_api->abi_minor : VISE_ABI_MINOR;
    info->name = vise::view("Hoodwink");
    info->version = vise::view(HOODWINK_VERSION);
    info->author = vise::view("Hoodwink");

    auto rt = std::make_unique<PluginRuntime>();
    rt->host = vise::Host(host_api);
    rt->bank = std::make_unique<hoodwink::ViseBuckMeAdapter>(rt->host);
    rt->world = std::make_unique<hoodwink::ViseWorldBridge>(rt->host);
    rt->notifications = std::make_unique<hoodwink::ViseNotificationBridge>(rt->host);
    rt->phone_probe = std::make_unique<hoodwink::D3D12PhoneProbe>();

    const auto root = resolve_plugin_root();
    const auto config_dir = root / "config";
    const auto logos_dir = root / "assets" / "logos";
    const auto save_path = root / "data" / "hoodwink_save.json";
    rt->probe_report_path = root / "data" / "d3d12_phone_probe.log";
    rt->hook_sentinel_path = root / "data" / ".d3d12_hook_pending";
    rt->diag_path = root / "data" / "hoodwink_diag.json";

    auto logger = [host = rt->host](bool is_err, const std::string& msg) {
        host.log(is_err ? VISE_LOG_ERROR : VISE_LOG_INFO, msg);
    };

    rt->engine.initialize(config_dir, save_path, rt->bank.get(), std::move(logger));
    const size_t loaded_logos = rt->overlay.initialize(logos_dir);
    const hoodwink::EngineConfig init_cfg = rt->engine.config_copy();
    rt->overlay.set_live_hud_enabled(init_cfg.notifications.live_hud_widget_enabled);
    rt->notifications->sync_baseline(rt->engine.recent_alerts_copy(), rt->engine.feed_copy());
    rt->allow_debug_hotkeys.store(
        init_cfg.insider.allow_debug_hotkeys, std::memory_order_release);
    rt->overlay.set_debug_hotkeys_enabled(init_cfg.insider.allow_debug_hotkeys);
    rt->active.store(true, std::memory_order_seq_cst);

    const vise_status_t tick_st = rt->host.register_tick(&on_tick, rt.get(), &rt->tick_handle);
    if (tick_st != VISE_OK) {
        rt->active.store(false, std::memory_order_seq_cst);
        rt->overlay.shutdown();
        rt->engine.shutdown();
        return tick_st;
    }

    if (rt->host.has_overlay_draw()) {
        (void)rt->host.register_hud(&on_hud, rt.get(), &rt->hud_handle);
    }
    if (rt->host.has_keyboard()) {
        (void)rt->host.register_key(&on_key, rt.get(), &rt->key_handle);
    }

    if (rt->host.has_events()) {
        (void)rt->host.subscribe_event("hoodwink:cmd", &on_event_cmd, rt.get(), &rt->evt_cmd_handle);
        (void)rt->host.subscribe_event("hoodwink:req_snapshot", &on_event_req_snapshot, rt.get(), &rt->evt_snap_req_handle);
        (void)rt->host.subscribe_event("hoodwink:req_chain", &on_event_req_chain, rt.get(), &rt->evt_chain_req_handle);
        (void)rt->host.subscribe_event("hoodwink:ui_control", &on_event_ui_control, rt.get(), &rt->evt_ui_ctrl_handle);
        (void)rt->host.subscribe_event("hoodwink:ui_input", &on_event_ui_input, rt.get(), &rt->evt_ui_input_handle);
        (void)rt->host.subscribe_event("hoodwink:luau_heartbeat", &on_event_luau_heartbeat, rt.get(), &rt->evt_luau_hb_handle);
    }

    rt->host.log(VISE_LOG_INFO, std::string("[Hoodwink] ") + HOODWINK_VERSION +
                                    " initialized (ABI 1." +
                                    std::to_string(host_api->abi_minor) + ", " +
                                    std::to_string(rt->engine.market().ticker_count()) +
                                    " tickers, " + std::to_string(loaded_logos) +
                                    " logos, hud=" + (rt->hud_handle.id != 0u ? "on" : "off") +
                                    ", key=" + (rt->key_handle.id != 0u ? "on" : "off") +
                                    ", root=" + root.string() +
                                    ", PhoneApp + Gamepad + F6/F7 ready)");

    // Emit lightweight diagnostics snapshot for one-file mod support & triage.
    {
        hoodwink::JsonValue::Object diag;
        diag["version"] = HOODWINK_VERSION;
        diag["abi_major"] = static_cast<int>(host_api->abi_major);
        diag["abi_minor"] = static_cast<int>(host_api->abi_minor);
        diag["tickers_loaded"] = static_cast<int64_t>(rt->engine.market().ticker_count());
        diag["logos_loaded"] = static_cast<int64_t>(loaded_logos);
        diag["hud_registered"] = (rt->hud_handle.id != 0u);
        diag["key_registered"] = (rt->key_handle.id != 0u);
        diag["events_available"] = rt->host.has_events();
        diag["natives_available"] = rt->host.has_natives();
        diag["in_hand_3d_configured"] = init_cfg.phone_3d.in_hand_rendering_enabled;
        diag["root"] = root.string();
        (void)hoodwink::JsonValue::save_file_atomic(
            rt->diag_path, hoodwink::JsonValue(std::move(diag)), true, nullptr);
    }

    g_runtime = rt.release();
    return VISE_OK;
}

VISE_PLUGIN_SHUTDOWN(const vise_host_api_v1* /*host_api*/)
{
    PluginRuntime* rt = g_runtime;
    g_runtime = nullptr;
    if (!rt)
        return;

    // 1) Immediately notify hoodwink_phone.luau to close & unlock all GTA player controls
    //    BEFORE tearing down events or runtime state!
    publish_ui_state(*rt, hoodwink::OverlayMode::Hidden);
    publish_unread_state(*rt, false);
    rt->overlay.set_in_hand_3d_active(false);
    rt->overlay.request_gpu_release();
    rt->phone_3d_want_render.store(false, std::memory_order_release);
    rt->phone_3d_stop.store(true, std::memory_order_release);
    rt->phone_3d_cv.notify_all();
    if (rt->phone_3d_thread.joinable()) {
        rt->phone_3d_thread.join();
    }
    if (rt->phone_probe) {
        rt->phone_probe->shutdown();
    }
    if (!rt->hook_sentinel_path.empty()) {
        std::error_code ec;
        std::filesystem::remove(rt->hook_sentinel_path, ec);
    }
    if (rt->world) {
        rt->world->set_focused_blur(false, false);
        if (rt->luau_phone_app_id != 0u) {
            rt->world->set_phone_unread_dot(rt->luau_phone_app_id, false);
        }
        rt->world->end_active_fib_call(2u, false);
        rt->world->clear_target_blip();
        rt->world->unregister_native_settings();
    }

    // 2) Fence all callbacks and unregister hooks cleanly.
    rt->active.store(false, std::memory_order_seq_cst);
    if (rt->hud_handle.id != 0u)
        rt->host.unregister_hud(rt->hud_handle);
    if (rt->key_handle.id != 0u)
        rt->host.unregister_key(rt->key_handle);
    if (rt->evt_cmd_handle.id != 0u)
        rt->host.unsubscribe_event(rt->evt_cmd_handle);
    if (rt->evt_snap_req_handle.id != 0u)
        rt->host.unsubscribe_event(rt->evt_snap_req_handle);
    if (rt->evt_chain_req_handle.id != 0u)
        rt->host.unsubscribe_event(rt->evt_chain_req_handle);
    if (rt->evt_ui_ctrl_handle.id != 0u)
        rt->host.unsubscribe_event(rt->evt_ui_ctrl_handle);
    if (rt->evt_ui_input_handle.id != 0u)
        rt->host.unsubscribe_event(rt->evt_ui_input_handle);
    if (rt->evt_luau_hb_handle.id != 0u)
        rt->host.unsubscribe_event(rt->evt_luau_hb_handle);
    if (rt->tick_handle.id != 0u)
        rt->host.unregister_tick(rt->tick_handle);

    // 3) Wait briefly for any in-flight HUD/key/tick callback to finish before deleting rt.
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(500);
    while (rt->in_flight_callbacks.load(std::memory_order_seq_cst) > 0 &&
           std::chrono::steady_clock::now() < deadline) {
        std::this_thread::yield();
    }

    rt->overlay.shutdown();
    rt->engine.shutdown();
    delete rt;
}
