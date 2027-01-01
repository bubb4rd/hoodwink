#include <vise.hpp>
#include <vise_builtins.hpp>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <unordered_map>

namespace {

// The plugin locates its save relative to the loaded module. Never touch data
// beside the caller's .asi, even if the test fails halfway through.
struct SmokeInstall {
    std::filesystem::path root;

    ~SmokeInstall()
    {
        std::error_code ec;
        std::filesystem::remove_all(root, ec);
    }
};

struct MockHostState {
    vise_tick_fn tick_fn = nullptr;
    void* tick_user = nullptr;
    vise_hud_fn hud_fn = nullptr;
    void* hud_user = nullptr;
    vise_key_fn key_fn = nullptr;
    void* key_user = nullptr;
    int draw_rect_calls = 0;
    int draw_text_calls = 0;
    int canvas_draws = 0;
    uint32_t next_canvas_id = 1;
    std::unordered_map<std::string, std::pair<vise_event_fn, void*>> events;
    int emitted_snapshots = 0;
    int emitted_results = 0;
    int log_count = 0;

    // Mock GTA VI 1.0.2.1 native tracking
    int64_t bank_balance = 50000;
    int64_t wallet_balance = 1200;
    int bank_balance_calls = 0;
    bool bank_balance_sync_hud_arg_ok = true;
    int wallet_read_calls = 0;
    int phone_notify_calls = 0;
    int phone_sound_calls = 0;
    int social_profile_calls = 0;
    int social_post_calls = 0;
    uint32_t next_social_id = 1;
};

void VISE_CALL mock_log(void* ctx, vise_log_level_t /*level*/, vise_str_view_t /*msg*/)
{
    auto* st = static_cast<MockHostState*>(ctx);
    ++st->log_count;
}

vise_status_t VISE_CALL mock_register_tick(void* ctx, vise_tick_fn fn, void* user, vise_handle_t* out)
{
    auto* st = static_cast<MockHostState*>(ctx);
    st->tick_fn = fn;
    st->tick_user = user;
    if (out)
        *out = vise_handle_t{1u, 1u};
    return VISE_OK;
}

vise_status_t VISE_CALL mock_unregister_tick(void* ctx, vise_handle_t /*h*/)
{
    auto* st = static_cast<MockHostState*>(ctx);
    st->tick_fn = nullptr;
    return VISE_OK;
}

vise_status_t VISE_CALL mock_query_cap(void* /*ctx*/, vise_str_view_t name, int32_t* out)
{
    const std::string_view sv(name.data ? name.data : "", name.len);
    if (out)
        *out = (sv == "events" || sv == "natives" || sv == "overlay_draw" || sv == "keyboard") ? 1 : 0;
    return VISE_OK;
}

vise_status_t VISE_CALL mock_register_hud(void* ctx, vise_hud_fn fn, void* user, vise_handle_t* out)
{
    auto* st = static_cast<MockHostState*>(ctx);
    st->hud_fn = fn;
    st->hud_user = user;
    if (out)
        *out = vise_handle_t{2u, 1u};
    return VISE_OK;
}

vise_status_t VISE_CALL mock_unregister_hud(void* ctx, vise_handle_t /*h*/)
{
    auto* st = static_cast<MockHostState*>(ctx);
    st->hud_fn = nullptr;
    return VISE_OK;
}

vise_status_t VISE_CALL mock_register_key(void* ctx, vise_key_fn fn, void* user, vise_handle_t* out)
{
    auto* st = static_cast<MockHostState*>(ctx);
    st->key_fn = fn;
    st->key_user = user;
    if (out)
        *out = vise_handle_t{3u, 1u};
    return VISE_OK;
}

vise_status_t VISE_CALL mock_unregister_key(void* ctx, vise_handle_t /*h*/)
{
    auto* st = static_cast<MockHostState*>(ctx);
    st->key_fn = nullptr;
    return VISE_OK;
}

void VISE_CALL mock_draw_rect(void* ctx, float, float, float, float, float, float, float, float, float)
{
    ++static_cast<MockHostState*>(ctx)->draw_rect_calls;
}
void VISE_CALL mock_draw_outline(void*, float, float, float, float, float, float, float, float, float, float) {}
void VISE_CALL mock_draw_line(void*, float, float, float, float, float, float, float, float, float) {}
void VISE_CALL mock_draw_text(void* ctx, float, float, vise_str_view_t, float, float, float, float, float, int32_t)
{
    ++static_cast<MockHostState*>(ctx)->draw_text_calls;
}
void VISE_CALL mock_measure_text(void*, vise_str_view_t t, float s, float* w, float* h)
{
    if (w) *w = static_cast<float>(t.len) * 8.0f * s;
    if (h) *h = 16.0f * s;
}
void VISE_CALL mock_draw_text_px(void* ctx, float, float, vise_str_view_t, float, int32_t, float, float, float, float, int32_t)
{
    ++static_cast<MockHostState*>(ctx)->draw_text_calls;
}
void VISE_CALL mock_measure_text_px(void*, vise_str_view_t t, float px, int32_t, float* w, float* h)
{
    if (w) *w = static_cast<float>(t.len) * px * 0.54f;
    if (h) *h = px * 1.25f;
}
void VISE_CALL mock_draw_grad(void* ctx, float, float, float, float, float, float, float, float, float, float, float, float, int32_t)
{
    ++static_cast<MockHostState*>(ctx)->draw_rect_calls;
}
void VISE_CALL mock_push_clip(void*, float, float, float, float) {}
void VISE_CALL mock_pop_clip(void*) {}
uint32_t VISE_CALL mock_create_canvas(void* ctx, uint32_t, uint32_t)
{
    return static_cast<MockHostState*>(ctx)->next_canvas_id++;
}
int32_t VISE_CALL mock_update_canvas(void*, uint32_t, const uint8_t*, size_t, uint32_t) { return 1; }
int32_t VISE_CALL mock_draw_canvas(void* ctx, uint32_t, float, float, float, float, float, float, float, float)
{
    ++static_cast<MockHostState*>(ctx)->canvas_draws;
    return 1;
}
void VISE_CALL mock_destroy_canvas(void*, uint32_t) {}

vise_status_t VISE_CALL mock_invoke_native(void* ctx, uint64_t hash, vise_native_ctx_v1* call)
{
    auto* st = static_cast<MockHostState*>(ctx);
    if (!call)
        return VISE_ERR_INVALID_ARG;

    if (hash == vise::economy::get_bank_balance_hash) {
        ++st->bank_balance_calls;
        // Verify Hoodwink passes sync_hud (0 or 1), NOT a 32-bit pathset hash!
        if (call->arg_count < 1u || call->args[0] > 1u) {
            st->bank_balance_sync_hud_arg_ok = false;
        }
        call->return_count = 1u;
        call->returns[0] = static_cast<uint64_t>(st->bank_balance);
        return VISE_OK;
    }
    if (hash == vise::economy::add_cash_hash && call->arg_count >= 2u) {
        const uint32_t pathset = static_cast<uint32_t>(call->args[0]);
        const int64_t delta = static_cast<int64_t>(call->args[1]);
        if (pathset == vise::economy::pathset_wallet) {
            ++st->wallet_read_calls;
            st->wallet_balance += delta;
            call->return_count = 1u;
            call->returns[0] = static_cast<uint64_t>(st->wallet_balance);
            return VISE_OK;
        }
        if (pathset == vise::economy::pathset_bank) {
            st->bank_balance += delta;
            call->return_count = 1u;
            call->returns[0] = static_cast<uint64_t>(st->bank_balance);
            return VISE_OK;
        }
    }
    if (hash == vise::economy::bank_debit_hash && call->arg_count >= 1u) {
        const int64_t amt = static_cast<int64_t>(call->args[0]);
        if (amt >= 0 && st->bank_balance >= amt) {
            st->bank_balance -= amt;
            call->return_count = 1u;
            call->returns[0] = static_cast<uint64_t>(amt);
            return VISE_OK;
        }
        call->return_count = 1u;
        call->returns[0] = 0u;
        return VISE_OK;
    }
    if (hash == vise::economy::bank_room_hash) {
        call->return_count = 1u;
        call->returns[0] = 1000000000ull;
        return VISE_OK;
    }
    if (hash == vise::economy::bank_credit_hash && call->arg_count >= 1u) {
        const int64_t amt = static_cast<int64_t>(call->args[0]);
        st->bank_balance += amt;
        call->return_count = 1u;
        call->returns[0] = static_cast<uint64_t>(amt);
        return VISE_OK;
    }
    if (hash == vise::phone::notify_hash) {
        ++st->phone_notify_calls;
        call->return_count = 1u;
        call->returns[0] = static_cast<uint64_t>(st->phone_notify_calls);
        return VISE_OK;
    }
    if (hash == vise::phone::play_sound_hash) {
        ++st->phone_sound_calls;
        call->return_count = 1u;
        call->returns[0] = 1u;
        return VISE_OK;
    }
    if (hash == vise::social::register_profile_hash) {
        ++st->social_profile_calls;
        call->return_count = 1u;
        call->returns[0] = st->next_social_id++;
        return VISE_OK;
    }
    if (hash == vise::social::add_post_hash) {
        ++st->social_post_calls;
        call->return_count = 1u;
        call->returns[0] = st->next_social_id++;
        return VISE_OK;
    }

    // Other world natives return 0/invalid handle safely in headless smoke test.
    call->return_count = 2u;
    call->returns[0] = 0u;
    call->returns[1] = 0u;
    return VISE_OK;
}

vise_status_t VISE_CALL mock_subscribe(void* ctx, vise_str_view_t name, vise_event_fn fn,
                                       void* user, vise_handle_t* out)
{
    auto* st = static_cast<MockHostState*>(ctx);
    st->events[std::string(name.data, name.len)] = {fn, user};
    if (out)
        *out = vise_handle_t{static_cast<uint32_t>(st->events.size() + 10u), 1u};
    return VISE_OK;
}

vise_status_t VISE_CALL mock_unsubscribe(void* /*ctx*/, vise_handle_t /*h*/)
{
    return VISE_OK;
}

vise_status_t VISE_CALL mock_emit(void* ctx, vise_str_view_t name, vise_str_view_t payload, uint32_t /*flags*/)
{
    auto* st = static_cast<MockHostState*>(ctx);
    const std::string_view sv(name.data ? name.data : "", name.len);
    if (sv == "hoodwink:snapshot" && payload.len > 0 && payload.len < VISE_EVENT_MAX_PAYLOAD_BYTES)
        ++st->emitted_snapshots;
    if (sv == "hoodwink:trade_result" && payload.len > 0)
        ++st->emitted_results;
    return VISE_OK;
}

} // namespace

int main(int argc, char** argv)
{
    if (argc < 2) {
        std::fprintf(stderr, "Usage: plugin_abi_smoke_tests <path-to-hoodwink.asi>\n");
        return EXIT_FAILURE;
    }

    const auto root = std::filesystem::temp_directory_path() /
        ("hoodwink-smoke-" + std::to_string(GetCurrentProcessId()) + "-" + std::to_string(GetTickCount64()));
    if (!std::filesystem::create_directory(root)) {
        std::fprintf(stderr, "[FAIL] Could not create isolated smoke install\n");
        return EXIT_FAILURE;
    }
    const SmokeInstall install{root};
    const auto config = root / "plugins" / "hoodwink" / "config";
    std::filesystem::create_directories(config);
    for (const auto* file : {"hoodwink.json", "market_catalog.json", "world_catalysts.json", "event_thumbnails.json"})
        std::filesystem::copy_file(std::filesystem::path(HOODWINK_SOURCE_DIR) / "config" / file, config / file);
    const auto plugin = root / "plugins" / "hoodwink.asi";
    std::filesystem::copy_file(argv[1], plugin);
    HMODULE mod = LoadLibraryW(plugin.c_str());
    if (!mod) {
        std::fprintf(stderr, "[FAIL] LoadLibraryW failed for %s (err=%lu)\n", argv[1], GetLastError());
        return EXIT_FAILURE;
    }

    using InitFn = vise_status_t(VISE_CALL*)(const vise_host_api_v1*, vise_plugin_info_v1*);
    using ShutFn = void(VISE_CALL*)(const vise_host_api_v1*);
    using GetEngFn = void*(VISE_CALL*)();

    auto init_fn = reinterpret_cast<InitFn>(GetProcAddress(mod, "vise_plugin_init"));
    auto shut_fn = reinterpret_cast<ShutFn>(GetProcAddress(mod, "vise_plugin_shutdown"));
    auto get_eng = reinterpret_cast<GetEngFn>(GetProcAddress(mod, "hoodwink_get_engine"));

    if (!init_fn || !shut_fn || !get_eng) {
        std::fprintf(stderr, "[FAIL] missing exported plugin symbols\n");
        FreeLibrary(mod);
        return EXIT_FAILURE;
    }

    MockHostState mock{};
    vise_host_api_v1 host{};
    host.size = sizeof(host);
    host.abi_major = VISE_ABI_MAJOR;
    host.abi_minor = VISE_ABI_MINOR;
    host.ctx = &mock;
    host.log = &mock_log;
    host.register_tick = &mock_register_tick;
    host.unregister_tick = &mock_unregister_tick;
    host.query_capability = &mock_query_cap;
    host.invoke_native = &mock_invoke_native;
    host.subscribe_event = &mock_subscribe;
    host.unsubscribe_event = &mock_unsubscribe;
    host.emit_event = &mock_emit;
    host.register_hud = &mock_register_hud;
    host.unregister_hud = &mock_unregister_hud;
    host.register_key = &mock_register_key;
    host.unregister_key = &mock_unregister_key;

    vise_plugin_info_v1 info{};
    const vise_status_t st = init_fn(&host, &info);
    if (st != VISE_OK) {
        std::fprintf(stderr, "[FAIL] vise_plugin_init returned %d\n", static_cast<int>(st));
        FreeLibrary(mod);
        return EXIT_FAILURE;
    }
    if (!mock.tick_fn || !mock.hud_fn || !mock.key_fn || !get_eng()) {
        std::fprintf(stderr, "[FAIL] plugin did not register tick/hud/key or expose live engine\n");
        shut_fn(&host);
        FreeLibrary(mod);
        return EXIT_FAILURE;
    }

    // Advance past the 5s post-spawn startup grace period so BuckMe + wallet balances refresh!
    mock.tick_fn(mock.tick_user, 2.5);
    mock.tick_fn(mock.tick_user, 3.0);
    if (mock.bank_balance_calls < 1 || !mock.bank_balance_sync_hud_arg_ok || mock.wallet_read_calls < 1) {
        std::fprintf(stderr, "[FAIL] BuckMe/wallet native calls malformed (bank=%d ok=%d wallet=%d)\n",
                     mock.bank_balance_calls, mock.bank_balance_sync_hud_arg_ok ? 1 : 0, mock.wallet_read_calls);
        shut_fn(&host);
        FreeLibrary(mod);
        return EXIT_FAILURE;
    }

    // Dispatch spot share buy + Phase-2 Covered Call + debug sabotage over the live VISE event bus!
    const auto it = mock.events.find("hoodwink:cmd");
    auto send_cmd = [&](const char* cmd) {
        if (it != mock.events.end()) {
            vise_str_view_t n{"hoodwink:cmd", 12};
            vise_str_view_t p{cmd, std::strlen(cmd)};
            it->second.first(it->second.second, n, p);
        }
    };
    send_cmd(R"({"op":"buy_shares","symbol":"RON","quantity":100})");
    send_cmd(R"({"op":"sell_covered_call","symbol":"RON","strike":52,"expiry_hours":24,"contracts":1})");
    send_cmd(R"({"op":"debug_sabotage","symbol":"RON","drop_fraction":0.14,"label":"Smoke blast"})");

    // Default config is quiet (top-right HUD widget OFF, instant toasts OFF, SMS digest Off).
    mock.tick_fn(mock.tick_user, 2.5);
    if (mock.phone_notify_calls != 0) {
        std::fprintf(stderr, "[FAIL] default silent config should not emit instant phone toasts (notify=%d)\n",
                     mock.phone_notify_calls);
        shut_fn(&host);
        FreeLibrary(mod);
        return EXIT_FAILURE;
    }

    // Opt into instant native phone toasts via event bus and trigger another catalyst -> verifies live bridge!
    send_cmd(R"({"op":"set_notification_flag","key":"native_phone_hud_enabled","enabled":true})");
    send_cmd(R"({"op":"debug_sabotage","symbol":"LTD","drop_fraction":0.14,"label":"Opt-in smoke blast"})");
    mock.tick_fn(mock.tick_user, 2.5);
    mock.tick_fn(mock.tick_user, 2.5);

    if (mock.emitted_results != 5 || mock.emitted_snapshots < 5) {
        std::fprintf(stderr, "[FAIL] event bus did not emit trade_result (%d) and snapshot (%d)\n",
                     mock.emitted_results, mock.emitted_snapshots);
        shut_fn(&host);
        FreeLibrary(mod);
        return EXIT_FAILURE;
    }
    if (mock.phone_notify_calls < 1 || mock.phone_sound_calls < 1) {
        std::fprintf(stderr, "[FAIL] opt-in native phone bridge did not fire (notify=%d sound=%d)\n",
                     mock.phone_notify_calls, mock.phone_sound_calls);
        shut_fn(&host);
        FreeLibrary(mod);
        return EXIT_FAILURE;
    }

    // With the shipped catalog, even a short trade history can exhaust the event budget.
    for (int i = 0; i < 12; ++i) {
        send_cmd(R"({"op":"buy_shares","symbol":"LTD","quantity":1})");
        send_cmd(R"({"op":"sell_shares","symbol":"LTD","quantity":1})");
    }
    if (mock.emitted_results != 29 || mock.emitted_snapshots != mock.emitted_results) {
        std::fprintf(stderr, "[FAIL] lost snapshots with trade history (%d snapshots for %d results)\n",
                     mock.emitted_snapshots, mock.emitted_results);
        shut_fn(&host);
        FreeLibrary(mod);
        return EXIT_FAILURE;
    }

    // Exercise live DX12 HUD + keyboard callbacks (Hidden=quiet -> F6 Phone -> F7 Terminal)!
    vise_draw_api_v1 draw{};
    draw.size = sizeof(draw);
    draw.ctx = &mock;
    draw.viewport_width = 1920.0f;
    draw.viewport_height = 1080.0f;
    draw.draw_rect = &mock_draw_rect;
    draw.draw_rect_outline = &mock_draw_outline;
    draw.draw_line = &mock_draw_line;
    draw.draw_text = &mock_draw_text;
    draw.measure_text = &mock_measure_text;
    draw.draw_text_px = &mock_draw_text_px;
    draw.measure_text_px = &mock_measure_text_px;
    draw.draw_rect_gradient = &mock_draw_grad;
    draw.push_clip_rect = &mock_push_clip;
    draw.pop_clip_rect = &mock_pop_clip;
    draw.create_canvas = &mock_create_canvas;
    draw.update_canvas = &mock_update_canvas;
    draw.draw_canvas = &mock_draw_canvas;
    draw.destroy_canvas = &mock_destroy_canvas;

    mock.hud_fn(mock.hud_user, &draw); // Hidden mode: top-right widget OFF by default
    if (mock.draw_rect_calls != 0 || mock.draw_text_calls != 0) {
        std::fprintf(stderr, "[FAIL] Hidden mode drew top-right HUD widget by default (rects=%d texts=%d)\n",
                     mock.draw_rect_calls, mock.draw_text_calls);
        shut_fn(&host);
        FreeLibrary(mod);
        return EXIT_FAILURE;
    }
    mock.key_fn(mock.key_user, VK_F6, 1, 0);
    mock.hud_fn(mock.hud_user, &draw); // Phone UI
    mock.key_fn(mock.key_user, VK_F7, 1, 0);
    mock.hud_fn(mock.hud_user, &draw); // Expanded F7 Terminal

    if (mock.draw_rect_calls < 30 || mock.draw_text_calls < 30) {
        std::fprintf(stderr, "[FAIL] HUD overlay did not draw expected geometry (rects=%d texts=%d)\n",
                     mock.draw_rect_calls, mock.draw_text_calls);
        shut_fn(&host);
        FreeLibrary(mod);
        return EXIT_FAILURE;
    }

    shut_fn(&host);
    if (get_eng() != nullptr) {
        std::fprintf(stderr, "[FAIL] engine pointer still non-null after shutdown\n");
        FreeLibrary(mod);
        return EXIT_FAILURE;
    }

    FreeLibrary(mod);
    std::printf("plugin_abi_smoke_tests: ALL PASSED (notify=%d, sound=%d, social=%d, rects=%d, texts=%d, logos=%d, bank=$%lld)\n",
                mock.phone_notify_calls, mock.phone_sound_calls, mock.social_post_calls,
                mock.draw_rect_calls, mock.draw_text_calls, mock.canvas_draws,
                static_cast<long long>(mock.bank_balance));
    return EXIT_SUCCESS;
}
