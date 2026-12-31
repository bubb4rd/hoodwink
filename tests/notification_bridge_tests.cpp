#include "hoodwink/engine.hpp"
#include "hoodwink/game_bridge.hpp"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <vector>

namespace {

int g_failures = 0;

void expect(bool cond, const char* msg)
{
    if (!cond) {
        std::fprintf(stderr, "[FAIL] %s\n", msg);
        ++g_failures;
    }
}

struct DispatchedNotice {
    uint32_t contact = 0;
    std::string sender;
    std::string title;
    std::string body;
    uint32_t duration_ms = 0;
    double sent_at_sec = 0.0;
};

struct MockNotifyHost {
    double now_sec = 0.0;
    std::vector<DispatchedNotice> notices;
    std::vector<std::string> sms_messages;
    std::vector<uint32_t> notify_flags;
    int sound_calls = 0;
    int social_post_calls = 0;
    uint32_t next_social_id = 1;
    uint32_t call_phase = vise::phone::call_idle;
    int incoming_call_count = 0;
    int answer_call_count = 0;
    int end_call_count = 0;
    int subtitle_count = 0;
    uint32_t fake_just_pressed_hash = 0;
};

vise_status_t VISE_CALL mock_query_cap(void*, vise_str_view_t name, int32_t* out)
{
    const std::string_view sv(name.data ? name.data : "", name.len);
    if (out)
        *out = (sv == "natives") ? 1 : 0;
    return VISE_OK;
}

vise_status_t VISE_CALL mock_invoke_native(void* ctx, uint64_t hash, vise_native_ctx_v1* call)
{
    auto* st = static_cast<MockNotifyHost*>(ctx);
    if (!call)
        return VISE_ERR_INVALID_ARG;

    if (hash == vise::phone::notify_hash && call->arg_count >= 7u) {
        DispatchedNotice n;
        n.contact = static_cast<uint32_t>(call->args[0]);
        const auto* sender = reinterpret_cast<const char*>(static_cast<uintptr_t>(call->args[1]));
        const auto* title = reinterpret_cast<const char*>(static_cast<uintptr_t>(call->args[2]));
        const auto* body = reinterpret_cast<const char*>(static_cast<uintptr_t>(call->args[3]));
        n.sender = sender ? sender : "";
        n.title = title ? title : "";
        n.body = body ? body : "";
        n.duration_ms = static_cast<uint32_t>(call->args[6]);
        n.sent_at_sec = st->now_sec;
        st->notify_flags.push_back(static_cast<uint32_t>(call->args[4]));
        st->notices.push_back(std::move(n));
        call->return_count = 1u;
        call->returns[0] = static_cast<uint64_t>(st->notices.size());
        return VISE_OK;
    }
    if (hash == vise::phone::sms_send_hash && call->arg_count >= 2u) {
        const auto* body = reinterpret_cast<const char*>(static_cast<uintptr_t>(call->args[1]));
        st->sms_messages.push_back(body ? body : "");
        call->return_count = 1u;
        call->returns[0] = static_cast<uint64_t>(st->sms_messages.size());
        return VISE_OK;
    }
    if (hash == vise::phone::play_sound_hash) {
        ++st->sound_calls;
        call->return_count = 1u;
        call->returns[0] = 1u;
        return VISE_OK;
    }
    if (hash == vise::phone::incoming_call_hash) {
        ++st->incoming_call_count;
        st->call_phase = vise::phone::call_ringing;
        call->return_count = 1u;
        call->returns[0] = static_cast<uint64_t>(st->incoming_call_count);
        return VISE_OK;
    }
    if (hash == vise::phone::call_state_hash && call->arg_count >= 1u) {
        const int32_t action = static_cast<int32_t>(call->args[0]);
        if (action == vise::phone::call_action_answer && st->call_phase == vise::phone::call_ringing) {
            st->call_phase = vise::phone::call_active;
            ++st->answer_call_count;
        }
        call->return_count = 3u;
        call->returns[0] = st->call_phase;
        call->returns[1] = static_cast<uint64_t>(st->incoming_call_count);
        call->returns[2] = 1u;
        return VISE_OK;
    }
    if (hash == vise::phone::end_call_hash) {
        st->call_phase = vise::phone::call_idle;
        ++st->end_call_count;
        call->return_count = 1u;
        call->returns[0] = 1u;
        return VISE_OK;
    }
    if (hash == vise::subtitle::show_native_hash) {
        ++st->subtitle_count;
        call->return_count = 1u;
        call->returns[0] = static_cast<uint64_t>(st->subtitle_count);
        return VISE_OK;
    }
    if (hash == vise::natives::PAD::IS_CONTROL_JUST_PRESSED && call->arg_count >= 2u) {
        const uint32_t req_hash = static_cast<uint32_t>(call->args[1]);
        call->return_count = 1u;
        call->returns[0] = (st->fake_just_pressed_hash != 0u && st->fake_just_pressed_hash == req_hash) ? 1u : 0u;
        return VISE_OK;
    }
    if (hash == vise::social::register_profile_hash) {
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
    call->return_count = 1u;
    call->returns[0] = 0u;
    return VISE_OK;
}

vise_host_api_v1 make_host_api(MockNotifyHost& state)
{
    vise_host_api_v1 api{};
    api.size = sizeof(api);
    api.abi_major = VISE_ABI_MAJOR;
    api.abi_minor = VISE_ABI_MINOR;
    api.ctx = &state;
    api.query_capability = &mock_query_cap;
    api.invoke_native = &mock_invoke_native;
    return api;
}

void test_strict_non_overlapping_breaking_and_fib()
{
    const auto cfg_dir = std::filesystem::path(HOODWINK_SOURCE_DIR) / "config";
    auto bundle = hoodwink::load_config_bundle(cfg_dir);
    // Even if user configures an aggressive 1.0s interval, bridge must enforce dur_ms + 1.5s!
    bundle.config.notifications.native_phone_hud_enabled = true;
    bundle.config.notifications.duration_ms = 3200u;
    bundle.config.notifications.min_interval_real_seconds = 1.0;

    hoodwink::InsiderEngine insider;
    insider.initialize(bundle.config, bundle.market);

    MockNotifyHost mock{};
    vise_host_api_v1 api = make_host_api(mock);
    hoodwink::ViseNotificationBridge bridge{vise::Host(&api)};
    bridge.sync_baseline(insider);

    // Reproduce exact crash scenario: Breaking + FibWatch pushed in the same tick!
    insider.push_hud_alert(
        hoodwink::FeedCategory::Breaking, "RON",
        "Commercial blaze reported in Bayside & North Vice Metro \xE2\x80\x94 $RON -6.2% while rival $LTD attracts bids.",
        10.0);
    insider.push_hud_alert(
        hoodwink::FeedCategory::FibWatch, "RON",
        "Analysts flagging suspiciously timed $RON options volume ($28637) minutes before the incident. FIB Financial Crimes Unit monitoring.",
        10.0);

    // t=10.0: Only Breaking dispatches (slot 0)
    mock.now_sec = 10.0;
    expect(bridge.flush(insider, bundle.config, mock.now_sec) == 1, "first flush dispatches Breaking only");
    expect(mock.notices.size() == 1 && mock.notices[0].title == "ALERT $RON", "first notice is ALERT $RON");

    // t=11.5 (the old 1.5s urgent bypass mark!): MUST NOT overlap!
    mock.now_sec = 11.5;
    expect(bridge.flush(insider, bundle.config, mock.now_sec) == 0, "no overlapping dispatch at +1.5s");

    // t=14.6 (still inside 3.2s + 1.5s = 4.7s clearance margin): MUST NOT overlap!
    mock.now_sec = 14.6;
    expect(bridge.flush(insider, bundle.config, mock.now_sec) == 0, "no overlapping dispatch before duration+margin");

    // t=14.8 (>= 10.0 + 4.7s): Breaking has expired & cleared; FibWatch dispatches safely!
    mock.now_sec = 14.8;
    expect(bridge.flush(insider, bundle.config, mock.now_sec) == 1, "FibWatch dispatches cleanly after clearance window");
    expect(mock.notices.size() == 2 && mock.notices[1].title == "FIB $RON", "second notice is FIB $RON");
    expect((mock.notices[1].sent_at_sec - mock.notices[0].sent_at_sec) >= 4.7,
           "verified gap between native phone banners exceeds duration_ms + 1.5s");
}

void test_duplicate_banner_suppression()
{
    const auto cfg_dir = std::filesystem::path(HOODWINK_SOURCE_DIR) / "config";
    auto bundle = hoodwink::load_config_bundle(cfg_dir);
    bundle.config.notifications.native_phone_hud_enabled = true;
    bundle.config.notifications.duration_ms = 3200u;
    bundle.config.notifications.min_interval_real_seconds = 5.0;

    hoodwink::InsiderEngine insider;
    insider.initialize(bundle.config, bundle.market);

    MockNotifyHost mock{};
    vise_host_api_v1 api = make_host_api(mock);
    hoodwink::ViseNotificationBridge bridge{vise::Host(&api)};
    bridge.sync_baseline(insider);

    // 1) Repeated blaze headlines with different percentages compact to identical phone body -> deduplicated!
    insider.push_hud_alert(
        hoodwink::FeedCategory::Breaking, "RON",
        "Commercial blaze reported in Bayside & North Vice Metro \xE2\x80\x94 $RON -4.5% while rival $LTD attracts bids.",
        20.0);
    mock.now_sec = 20.0;
    expect(bridge.flush(insider, bundle.config, mock.now_sec) == 1, "initial RON blaze alert dispatched");

    // 35s later (past 5s interval, slightly different pct): must be suppressed!
    insider.push_hud_alert(
        hoodwink::FeedCategory::Breaking, "RON",
        "Commercial blaze reported in Bayside & North Vice Metro \xE2\x80\x94 $RON -4.2% while rival $LTD attracts bids.",
        55.0);
    mock.now_sec = 55.0;
    expect(bridge.flush(insider, bundle.config, mock.now_sec) == 0,
           "repeated identical-body RON blaze suppressed within 180s");

    // 2) Cross-ticker multi-catalyst burst (PursuitChaos hitting 3 tickers with same body): only ONE notice!
    insider.push_hud_alert(
        hoodwink::FeedCategory::Breaking, "GRP",
        "Live police pursuit grips Vice metro \xE2\x80\x94 $GRP +6.0%.", 100.0);
    insider.push_hud_alert(
        hoodwink::FeedCategory::Breaking, "WZL",
        "Live police pursuit grips Vice metro \xE2\x80\x94 $WZL +5.5%.", 100.0);
    insider.push_hud_alert(
        hoodwink::FeedCategory::Breaking, "COI",
        "Live police pursuit grips Vice metro \xE2\x80\x94 $COI +5.2%.", 100.0);

    mock.now_sec = 100.0;
    expect(bridge.flush(insider, bundle.config, mock.now_sec) == 1, "first pursuit ticker dispatches");
    mock.now_sec = 106.0;
    expect(bridge.flush(insider, bundle.config, mock.now_sec) == 0, "second pursuit ticker with same body suppressed");
    mock.now_sec = 112.0;
    expect(bridge.flush(insider, bundle.config, mock.now_sec) == 0, "third pursuit ticker with same body suppressed");

    // 3) Duplicate push_hud_alert within 30s deduplicated at InsiderEngine level too
    const size_t before_count = insider.hud_alerts().size();
    insider.push_hud_alert(hoodwink::FeedCategory::TradeFill, "LTD", "Sold 1x $LTD $60 Covered Call", 130.0);
    insider.push_hud_alert(hoodwink::FeedCategory::TradeFill, "LTD", "Sold 1x $LTD $60 Covered Call", 132.0);
    expect(insider.hud_alerts().size() == before_count + 1,
           "InsiderEngine::push_hud_alert drops identical alert within 30s");
}

void test_no_double_alert_on_option_writes_and_single_fib_attribution()
{
    hoodwink::OfflineBankAdapter bank(100000.0);
    hoodwink::HoodwinkEngine engine;
    const auto cfg_dir = std::filesystem::path(HOODWINK_SOURCE_DIR) / "config";
    expect(engine.initialize(cfg_dir, {}, &bank), "engine initialized");

    // 1) Writing 10x Covered Calls (meets quantity >= 10 threshold) must produce ONLY 1 HUD alert (TradeFill),
    // NOT both UnusualFlow + TradeFill!
    expect(engine.execute_command(hoodwink::CmdBuyShares{"RON", 1000}).ok, "bought 1000 RON shares");
    const size_t alerts_before_write = engine.insider().hud_alerts().size();
    expect(engine.execute_command(hoodwink::CmdSellCoveredCall{"RON", 52.0, 24.0, 10}).ok,
           "wrote 10x RON Covered Calls");
    expect(engine.insider().hud_alerts().size() == alerts_before_write + 1,
           "large Covered Call write emits single TradeFill alert without duplicate UnusualFlow alert");
    expect(engine.insider().hud_alerts().front().category == hoodwink::FeedCategory::TradeFill,
           "emitted alert for Covered Call write is TradeFill");

    // 2) Pre-positioned Put trade triggers FIB Watch ONCE, not twice on repeated headlines!
    expect(engine.execute_command(hoodwink::CmdBuyOption{"LTD", hoodwink::OptionKind::Put, 58.0, 24.0, 12}).ok,
           "bought 12x LTD Puts");

    auto count_ltd_fib = [&]() {
        int n = 0;
        for (const auto& a : engine.insider().hud_alerts()) {
            if (a.category == hoodwink::FeedCategory::FibWatch && a.symbol == "LTD")
                ++n;
        }
        return n;
    };

    expect(engine.execute_command(hoodwink::CmdTriggerDebugSabotage{"LTD", 0.10, "LTD blaze #1"}).ok,
           "sabotage #1");
    expect(count_ltd_fib() == 1, "first incident attributes pre-positioned LTD Puts once");

    expect(engine.execute_command(hoodwink::CmdTriggerDebugSabotage{"LTD", 0.10, "LTD blaze #2"}).ok,
           "sabotage #2");
    expect(count_ltd_fib() == 1,
           "second incident without new trades does NOT emit duplicate FIB Watch for already-flagged trade");
}

void test_continuous_fire_does_not_spam_catalysts()
{
    const auto cfg_dir = std::filesystem::path(HOODWINK_SOURCE_DIR) / "config";
    auto bundle = hoodwink::load_config_bundle(cfg_dir);
    hoodwink::WorldEventDetector det;
    det.initialize(bundle.config, bundle.market, bundle.catalysts);

    hoodwink::WorldObservation obs{};
    obs.game_ready = true;
    obs.real_seconds = 1.0;
    obs.player_pos = {-2759.0f, 916.8f, 5.2f}; // RON Gas - Balsero West
    det.process(obs); // baseline

    int fire_events = 0;
    // Continuous active fire for 50 seconds -> should fire ONCE, not every 20 seconds!
    for (int t = 2; t <= 52; ++t) {
        obs.real_seconds = static_cast<double>(t);
        obs.fires_near_player = 4;
        for (const auto& c : det.process(obs)) {
            if (c.kind == hoodwink::CatalystKind::Fire)
                ++fire_events;
        }
    }
    expect(fire_events == 1, "continuous burning fire triggers only 1 catalyst within 50s");

    // Fire goes out, then a brand-new fire starts -> triggers cleanly again!
    obs.real_seconds = 55.0;
    obs.fires_near_player = 0;
    det.process(obs);

    obs.real_seconds = 56.0;
    obs.fires_near_player = 4;
    for (const auto& c : det.process(obs)) {
        if (c.kind == hoodwink::CatalystKind::Fire)
            ++fire_events;
    }
    expect(fire_events == 2, "new fire after previous fire extinguished triggers cleanly");
}

void test_periodic_sms_digest_and_silent_mode()
{
    const auto cfg_dir = std::filesystem::path(HOODWINK_SOURCE_DIR) / "config";
    auto bundle = hoodwink::load_config_bundle(cfg_dir);

    // Default config must be completely quiet: no top-right widget, no instant toasts, SMS digest Off.
    expect(!bundle.config.notifications.live_hud_widget_enabled,
           "default config keeps top-right HUD widget OFF");
    expect(!bundle.config.notifications.native_phone_hud_enabled,
           "default config keeps instant phone HUD toasts OFF");
    expect(bundle.config.notifications.sms_digest_interval_minutes == 0,
           "default config sets periodic SMS digest to 0 (Off)");

    hoodwink::OfflineBankAdapter bank(25000.0);
    const auto temp_save = std::filesystem::temp_directory_path() / "hoodwink_sms_digest_pref_test.json";
    std::error_code ec;
    std::filesystem::remove(temp_save, ec);

    hoodwink::HoodwinkEngine engine;
    expect(engine.initialize(cfg_dir, temp_save, &bank), "engine initialized for SMS digest test");
    expect(engine.execute_command(hoodwink::CmdBuyShares{"RON", 20}).ok, "bought 20 RON shares");

    MockNotifyHost mock{};
    vise_host_api_v1 api = make_host_api(mock);
    hoodwink::ViseNotificationBridge bridge{vise::Host(&api)};

    auto snap = engine.snapshot();
    expect(snap != nullptr, "snapshot available");

    // 1) Silent mode (0 min): zero texts even after 4 hours.
    auto cfg = engine.config_copy();
    mock.now_sec = 10.0;
    expect(!bridge.flush_sms_digest(*snap, cfg, mock.now_sec, false), "silent mode emits nothing at t=10s");
    mock.now_sec = 14400.0;
    expect(!bridge.flush_sms_digest(*snap, cfg, mock.now_sec, false), "silent mode emits nothing after 4h");
    expect(mock.sms_messages.empty() && mock.notices.empty(), "silent mode emitted zero SMS and zero banners");

    // 2) Set 15-minute SMS digest via engine command & verify timer arms without immediate spam.
    expect(engine.execute_command(hoodwink::CmdSetSmsDigestInterval{15}).ok, "set 15m SMS digest");
    snap = engine.snapshot();
    cfg = engine.config_copy();
    expect(snap->sms_digest_interval_minutes == 15, "snapshot reflects 15m SMS digest interval");

    mock.now_sec = 100.0;
    expect(!bridge.flush_sms_digest(*snap, cfg, mock.now_sec, false), "enabling 15m arms timer without immediate text");
    mock.now_sec = 999.0;
    expect(!bridge.flush_sms_digest(*snap, cfg, mock.now_sec, false), "no text before 15m elapses");

    // 3) At 15m (100 + 900 = 1000s), defer while Hoodwink overlay is open, then send right after close!
    mock.now_sec = 1000.0;
    expect(!bridge.flush_sms_digest(*snap, cfg, mock.now_sec, true), "defers SMS digest while overlay is open");
    mock.now_sec = 1002.0;
    expect(bridge.flush_sms_digest(*snap, cfg, mock.now_sec, false), "sends scheduled SMS digest once closed");
    expect(mock.sms_messages.size() == 1u, "one incoming SMS written to thread");
    expect(mock.notices.size() == 1u && mock.notify_flags[0] == vise::phone::notify_sms,
           "native phone banner uses notify_sms speech-bubble flag");
    expect(mock.sms_messages[0].find("Equity $") != std::string::npos &&
               mock.sms_messages[0].find("1 open") != std::string::npos,
           "SMS digest summarizes portfolio equity and open position");

    // 4) Next digest fires cleanly 15m later (1002 + 900 = 1902s).
    mock.now_sec = 1901.0;
    expect(!bridge.flush_sms_digest(*snap, cfg, mock.now_sec, false), "no second SMS before next 15m");
    mock.now_sec = 1902.0;
    expect(bridge.flush_sms_digest(*snap, cfg, mock.now_sec, false), "second scheduled SMS fires at +15m");
    expect(mock.sms_messages.size() == 2u, "two SMS digests sent across 30m");

    // 5) Turning back to Off cancels future texts cleanly.
    expect(engine.execute_command(hoodwink::CmdSetSmsDigestInterval{0}).ok, "set SMS digest back to Off");
    cfg = engine.config_copy();
    mock.now_sec = 10000.0;
    expect(!bridge.flush_sms_digest(*snap, cfg, mock.now_sec, false), "turning Off stops all further SMS digests");

    // 6) Persistence round-trip: set 60m, save, reload fresh engine -> still 60m!
    expect(engine.execute_command(hoodwink::CmdSetSmsDigestInterval{60}).ok, "set 60m SMS digest");
    expect(engine.save_now(), "saved engine with 60m SMS digest");
    engine.shutdown();

    hoodwink::HoodwinkEngine reloaded;
    expect(reloaded.initialize(cfg_dir, temp_save, &bank), "reloaded engine from save");
    expect(reloaded.config_copy().notifications.sms_digest_interval_minutes == 60,
           "60m SMS digest interval persisted across restart");
    expect(reloaded.snapshot()->sms_digest_interval_minutes == 60,
           "reloaded snapshot exposes persisted 60m SMS digest interval");
    reloaded.shutdown();
    std::filesystem::remove(temp_save, ec);
}

void test_fib_call_answer_decline_and_timeout()
{
    const auto cfg_dir = std::filesystem::path(HOODWINK_SOURCE_DIR) / "config";
    auto bundle = hoodwink::load_config_bundle(cfg_dir);
    bundle.config.insider.fib_sms_and_calls_enabled = true;

    MockNotifyHost mock{};
    vise_host_api_v1 api = make_host_api(mock);
    hoodwink::ViseWorldBridge world{vise::Host(&api)};

    hoodwink::FibEscalationEvent ev{};
    ev.kind = hoodwink::FibEscalationKind::ScrutinyCall;
    ev.symbol = "RON";
    ev.heat = 74.0;

    // 1) Answering via gamepad D-Pad Up plays both FIB warning lines & hangs up cleanly!
    world.dispatch_fib_escalation(ev, bundle.config);
    expect(world.has_active_fib_call() && mock.call_phase == vise::phone::call_ringing,
           "FIB ScrutinyCall enters ringing state");

    world.tick_fib_call(0.6, false);
    mock.fake_just_pressed_hash = 0x4CF871D0u; // INPUT_PHONE (D-Pad Up)
    world.tick_fib_call(0.1, false);
    mock.fake_just_pressed_hash = 0u;
    expect(mock.answer_call_count == 1 && mock.call_phase == vise::phone::call_active && mock.subtitle_count == 1,
           "pressing D-Pad Up answers FIB call and shows warning subtitle");

    for (int i = 0; i < 10; ++i)
        world.tick_fib_call(1.0, false);
    expect(!world.has_active_fib_call() && mock.call_phase == vise::phone::call_idle &&
               mock.end_call_count == 1 && mock.subtitle_count == 2,
           "answered FIB call delivers second line and hangs up automatically");

    // 2) Ignoring a call auto-times-out after 12s (NEVER rings infinitely!) and sends missed-call SMS
    const size_t sms_before = mock.sms_messages.size();
    world.dispatch_fib_escalation(ev, bundle.config);
    expect(world.has_active_fib_call(), "second FIB call ringing");
    for (int i = 0; i < 13; ++i)
        world.tick_fib_call(1.0, false);
    expect(!world.has_active_fib_call() && mock.call_phase == vise::phone::call_idle &&
               mock.end_call_count == 2 && mock.sms_messages.size() == sms_before + 1u,
           "ignored FIB call auto-dismisses after 12s and sends follow-up missed-call SMS");
}

} // namespace

int main()
{
    test_strict_non_overlapping_breaking_and_fib();
    test_duplicate_banner_suppression();
    test_no_double_alert_on_option_writes_and_single_fib_attribution();
    test_continuous_fire_does_not_spam_catalysts();
    test_periodic_sms_digest_and_silent_mode();
    test_fib_call_answer_decline_and_timeout();

    if (g_failures > 0) {
        std::fprintf(stderr, "notification_bridge_tests: %d failure(s)\n", g_failures);
        return EXIT_FAILURE;
    }
    std::printf("notification_bridge_tests: ALL PASSED\n");
    return EXIT_SUCCESS;
}
