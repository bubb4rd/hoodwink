#include "hoodwink/engine.hpp"
#include "hoodwink/ui_overlay.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>

namespace {

int g_failures = 0;

void check(bool cond, const char* msg)
{
    if (!cond) {
        std::fprintf(stderr, "[FAIL] %s\n", msg);
        ++g_failures;
    }
}

struct CountingDraw {
    int rects = 0;
    int outlines = 0;
    int lines = 0;
    int texts = 0;
    int grads = 0;
    int canvases_created = 0;
    int canvases_drawn = 0;
    int clips_pushed = 0;
    int clips_popped = 0;
    uint32_t next_id = 1;
    bool fail_canvas_create = false;
};

void VISE_CALL c_rect(void* ctx, float, float, float, float, float, float, float, float, float) { ++static_cast<CountingDraw*>(ctx)->rects; }
void VISE_CALL c_outline(void* ctx, float, float, float, float, float, float, float, float, float, float) { ++static_cast<CountingDraw*>(ctx)->outlines; }
void VISE_CALL c_line(void* ctx, float, float, float, float, float, float, float, float, float) { ++static_cast<CountingDraw*>(ctx)->lines; }
void VISE_CALL c_text(void* ctx, float, float, vise_str_view_t, float, float, float, float, float, int32_t) { ++static_cast<CountingDraw*>(ctx)->texts; }
void VISE_CALL c_measure(void*, vise_str_view_t t, float s, float* w, float* h) {
    if (w) *w = static_cast<float>(t.len) * 8.0f * s;
    if (h) *h = 16.0f * s;
}
void VISE_CALL c_text_px(void* ctx, float, float, vise_str_view_t, float, int32_t, float, float, float, float, int32_t) { ++static_cast<CountingDraw*>(ctx)->texts; }
void VISE_CALL c_measure_px(void*, vise_str_view_t t, float px, int32_t, float* w, float* h) {
    if (w) *w = static_cast<float>(t.len) * px * 0.54f;
    if (h) *h = px * 1.25f;
}
void VISE_CALL c_grad(void* ctx, float, float, float, float, float, float, float, float, float, float, float, float, int32_t) { ++static_cast<CountingDraw*>(ctx)->grads; }
void VISE_CALL c_push_clip(void* ctx, float, float, float, float) { ++static_cast<CountingDraw*>(ctx)->clips_pushed; }
void VISE_CALL c_pop_clip(void* ctx) { ++static_cast<CountingDraw*>(ctx)->clips_popped; }
uint32_t VISE_CALL c_create_canvas(void* ctx, uint32_t, uint32_t) {
    auto* d = static_cast<CountingDraw*>(ctx);
    if (d->fail_canvas_create)
        return 0u;
    ++d->canvases_created;
    return d->next_id++;
}
int32_t VISE_CALL c_update_canvas(void*, uint32_t, const uint8_t*, size_t, uint32_t) { return 1; }
int32_t VISE_CALL c_draw_canvas(void* ctx, uint32_t, float, float, float, float, float, float, float, float) {
    ++static_cast<CountingDraw*>(ctx)->canvases_drawn;
    return 1;
}
void VISE_CALL c_destroy_canvas(void*, uint32_t) {}

vise_draw_api_v1 make_draw(CountingDraw& cd, float vw = 1920.0f, float vh = 1080.0f)
{
    vise_draw_api_v1 d{};
    d.size = sizeof(d);
    d.ctx = &cd;
    d.viewport_width = vw;
    d.viewport_height = vh;
    d.draw_rect = &c_rect;
    d.draw_rect_outline = &c_outline;
    d.draw_line = &c_line;
    d.draw_text = &c_text;
    d.measure_text = &c_measure;
    d.draw_text_px = &c_text_px;
    d.measure_text_px = &c_measure_px;
    d.draw_rect_gradient = &c_grad;
    d.push_clip_rect = &c_push_clip;
    d.pop_clip_rect = &c_pop_clip;
    d.create_canvas = &c_create_canvas;
    d.update_canvas = &c_update_canvas;
    d.draw_canvas = &c_draw_canvas;
    d.destroy_canvas = &c_destroy_canvas;
    return d;
}

} // namespace

int main()
{
    using namespace hoodwink;
    const std::filesystem::path root = HOODWINK_SOURCE_DIR;
    const std::filesystem::path cfg_dir = root / "config";
#ifdef _WIN32
    const auto logos_dir = std::filesystem::path(HOODWINK_FIXTURE_DIR) / "logos";
#else
    const auto logos_dir = root / "assets" / "logos";
#endif
    const std::filesystem::path save_path = std::filesystem::temp_directory_path() / "hoodwink_ui_test_save.json";
    std::error_code ec;
    std::filesystem::remove(save_path, ec);

    OfflineBankAdapter bank(27500.0);
    HoodwinkEngine engine;
    check(engine.initialize(cfg_dir, save_path, &bank), "engine initialized");

    (void)engine.execute_command(CmdBuyShares{"LTD", 40});
    (void)engine.execute_command(CmdBuyOption{"RON", OptionKind::Put, 46.0, 24.0, 3});
    (void)engine.execute_command(CmdTriggerDebugSabotage{"RON", 0.14, "RON depot hit in Vice Dale"});
    for (int i = 0; i < 3; ++i)
        (void)engine.tick(0.5);

    HoodwinkOverlay overlay;
    const size_t n_logos = overlay.initialize(logos_dir);
#ifdef _WIN32
    check(n_logos >= 30, "PNG fixtures loaded via WIC");
    {
        const auto snapshot = engine.snapshot();
        for (const auto& ticker : snapshot->tickers)
            check(overlay.logo_atlas().has_image(ticker.symbol), "ticker fixture loaded");
        LogoAtlas verify_atlas;
        check(verify_atlas.load_png_file("HOODWINK", logos_dir / "HOODWINK.png"), "HOODWINK.png loads");
        const auto* hw = verify_atlas.find_image("HOODWINK");
        check(hw != nullptr && hw->width == 128u && hw->height == 90u,
              "HOODWINK mark preserves true unpadded 128x90 W-Arrow aspect ratio");
        check(verify_atlas.load_png_file("HOODWINK_APP", logos_dir / "HOODWINK_APP.png"), "HOODWINK_APP.png loads");
        const auto* app = verify_atlas.find_image("HOODWINK_APP");
        check(app != nullptr && app->width == 256u && app->height == 256u,
              "HOODWINK_APP phone tile icon is crisp 256x256 RGBA");
    }
#else
    (void)n_logos;
#endif

    CountingDraw cd{};
    const vise_draw_api_v1 draw = make_draw(cd);
    const OverlayInputState idle_input{};

    // 1) By default, the top-right Live Activity HUD widget is OFF so free-roam stays clean!
    check(overlay.mode() == OverlayMode::Hidden, "starts in Hidden mode");
    check(!overlay.live_hud_enabled(), "top-right Live Activity HUD widget defaults to OFF");
    overlay.render(draw, engine, &idle_input);
    check(cd.rects == 0 && cd.texts == 0, "Hidden mode renders zero top-right widgets by default");

    // 1b) Opt-in Live Activity HUD: Breaking card shows at full alpha initially, then fades & auto-hides after 7.5s!
    overlay.set_live_hud_enabled(true);
    overlay.render(draw, engine, &idle_input);
    check(cd.rects > 10 && cd.texts > 8, "Opt-in Live Activity HUD rendered breaking & position cards");
    check(overlay.last_breaking_alpha() > 0.99f, "Breaking card starts at alpha=1.0");
    check(cd.clips_pushed == cd.clips_popped, "balanced clip stack on Live HUD");

    // Advance 6.75s -> mid-fade (~0.5 alpha)
    for (int i = 0; i < 9; ++i)
        (void)engine.tick(0.75);
    overlay.render(draw, engine, &idle_input);
    check(overlay.last_breaking_alpha() > 0.15f && overlay.last_breaking_alpha() < 0.85f,
          "Breaking card fades smoothly between 6.0s and 7.5s");

    // Advance another 1.5s -> completely auto-hidden (alpha == 0)
    for (int i = 0; i < 3; ++i)
        (void)engine.tick(0.5);
    overlay.render(draw, engine, &idle_input);
    check(overlay.last_breaking_alpha() <= 0.01f, "Breaking card auto-hides completely after 7.5s");
    overlay.set_live_hud_enabled(false);

    // 2) F6 / F7 open AND close semantics (#1, #9)
    overlay.on_key(0x75u, true, 0); // VK_F6 -> opens Phone
    check(overlay.mode() == OverlayMode::Phone, "F6 opens Phone");
    overlay.on_key(0x75u, true, 0); // VK_F6 -> closes Phone
    check(overlay.mode() == OverlayMode::Hidden, "second F6 closes Phone");

    overlay.on_key(0x76u, true, 0); // VK_F7 -> opens ExpandedF7
    check(overlay.mode() == OverlayMode::ExpandedF7, "F7 opens ExpandedF7");
    overlay.on_key(0x75u, true, 0); // VK_F6 closes ANY open overlay (including F7!)
    check(overlay.mode() == OverlayMode::Hidden, "F6 closes ExpandedF7 popup too");

    overlay.on_key(0x76u, true, 0); // F7 -> open
    overlay.on_key(0x76u, true, 0); // F7 again -> closes F7 cleanly!
    check(overlay.mode() == OverlayMode::Hidden, "second F7 closes ExpandedF7");

    // 3) Render all 8 Phone screens + verify balanced clips & GPU canvas upload
    overlay.set_mode(OverlayMode::Phone);
    overlay.set_phone_screen(PhoneScreen::Feed);
    overlay.on_nav_action(UiNavAction::Alt, false); // Cycles SMS digest Off -> 5m
    overlay.render(draw, engine, &idle_input);
    (void)engine.drain_commands();
    check(engine.config_copy().notifications.sms_digest_interval_minutes == 5,
          "Feed Alt action cycles SMS digest interval from Off -> 5 min");
    engine.execute_command(CmdSetSmsDigestInterval{0});
    const PhoneScreen screens[] = {
        PhoneScreen::Home, PhoneScreen::Portfolio, PhoneScreen::Markets, PhoneScreen::TickerDetail,
        PhoneScreen::SharesTicket, PhoneScreen::OrderFilled, PhoneScreen::OptionsChain,
        PhoneScreen::ReviewOption, PhoneScreen::Feed, PhoneScreen::PositionDetail
    };
    for (PhoneScreen sc : screens) {
        overlay.set_phone_screen(sc);
        overlay.render(draw, engine, &idle_input);
    }
    overlay.set_phone_screen(PhoneScreen::Portfolio);
    overlay.set_portfolio_subtab(1);
    overlay.render(draw, engine, &idle_input);
    check(cd.clips_pushed == cd.clips_popped, "balanced clip stack across all Phone screens including Portfolio Active & History");
#ifdef _WIN32
    check(cd.canvases_drawn >= 10, "real PNG logo canvases uploaded and drawn in DX12 mode");
#endif

    // 4) External D3D11 overlay fallback (create_canvas returns 0) -> real PNG 2D mosaic renders! (#5)
    CountingDraw ext_cd{};
    ext_cd.fail_canvas_create = true;
    const vise_draw_api_v1 ext_draw = make_draw(ext_cd);
    overlay.set_phone_screen(PhoneScreen::Markets);
    overlay.render(ext_draw, engine, &idle_input);
#ifdef _WIN32
    check(overlay.using_mosaic_logos(), "External D3D11 overlay activates real PNG 2D mosaic fallback");
    check(ext_cd.rects >= 500, "2D mosaic draws synthetic company logos via draw_rect");
#endif

    // 5) Multi-method scrolling on Markets across all 28 companies (#6)
    overlay.set_mode(OverlayMode::Phone);
    overlay.set_phone_screen(PhoneScreen::Markets);
    // Scroll down via gamepad / nav actions beyond row 8
    for (int i = 0; i < 12; ++i) {
        overlay.on_nav_action(UiNavAction::Down, false);
        overlay.render(draw, engine, &idle_input);
    }
    check(overlay.markets_scroll() >= 4, "Markets scrolls smoothly past top 8 companies via nav Down");
    overlay.on_nav_action(UiNavAction::PageDown, false);
    overlay.render(draw, engine, &idle_input);
    check(overlay.markets_scroll() >= 9, "PageDown jumps smoothly further down 28-company list");

    // Verify wheel scroll also works (Phone is centered in Focused App Takeover on 1920x1080)
    const int32_t before_wheel = overlay.markets_scroll();
    OverlayInputState wheel_up{};
    wheel_up.mouse_x = 960.0f;
    wheel_up.mouse_y = 650.0f;
    wheel_up.wheel_delta = 1.0f;
    overlay.render(draw, engine, &wheel_up);
    check(overlay.markets_scroll() < before_wheel, "Mouse wheel scrolls Markets cleanly");

    // 6) Full Gamepad / Controller trading flow (#7): Markets -> Ticker -> Options -> Review -> Submit!
    overlay.on_nav_action(UiNavAction::Accept, false); // opens focused ticker detail
    overlay.render(draw, engine, &idle_input);
    check(overlay.phone_screen() == PhoneScreen::TickerDetail, "Controller A opens TickerDetail from Markets");

    overlay.on_nav_action(UiNavAction::Accept, false); // focused CTA 0 = Trade options
    overlay.render(draw, engine, &idle_input);
    check(overlay.phone_screen() == PhoneScreen::OptionsChain, "Controller A opens OptionsChain from TickerDetail");

    overlay.on_nav_action(UiNavAction::Accept, false); // Review option order
    overlay.render(draw, engine, &idle_input);
    check(overlay.phone_screen() == PhoneScreen::ReviewOption, "Controller A opens ReviewOption");

    overlay.on_nav_action(UiNavAction::Accept, false); // Submit order -> OrderFilled!
    overlay.render(draw, engine, &idle_input);
    check(overlay.phone_screen() == PhoneScreen::OrderFilled, "Controller A submits order to OrderFilled");

    // 6b) Phone Portfolio (Active + Past History) & Gamepad Edge-Case Regression Checks
    (void)engine.execute_command(CmdBuyOption{"LTD", OptionKind::Call, 64.0, 24.0, 2});
    (void)engine.execute_command(CmdBuyOption{"FLC", OptionKind::Put, 108.0, 24.0, 2});
    (void)engine.execute_command(CmdSellShares{"LTD", 10}); // populates snap.trade_history!
    (void)engine.tick(0.5);

    overlay.set_mode(OverlayMode::Phone);
    overlay.set_phone_screen(PhoneScreen::Portfolio);
    overlay.set_portfolio_subtab(0);
    overlay.render(draw, engine, &idle_input);
    // Switch Active -> History via gamepad Right, then back via Left
    overlay.on_nav_action(UiNavAction::Right, false);
    overlay.render(draw, engine, &idle_input);
    check(overlay.portfolio_subtab() == 1, "Portfolio gamepad Right switches to Past Transactions History");
    overlay.on_nav_action(UiNavAction::Left, false);
    overlay.render(draw, engine, &idle_input);
    check(overlay.portfolio_subtab() == 0, "Portfolio gamepad Left switches back to Active Positions");

    // Open PositionDetail from Portfolio, verify Close Half (focus 2) reachable & Back returns to Portfolio!
    overlay.on_nav_action(UiNavAction::Accept, false);
    overlay.render(draw, engine, &idle_input);
    check(overlay.phone_screen() == PhoneScreen::PositionDetail, "Portfolio Accept opens PositionDetail");
    overlay.on_nav_action(UiNavAction::Right, false);
    overlay.render(draw, engine, &idle_input);
    check(overlay.focus_index() == 2, "PositionDetail gamepad Right reaches Close Half button");
    overlay.on_nav_action(UiNavAction::Back, false);
    overlay.render(draw, engine, &idle_input);
    check(overlay.phone_screen() == PhoneScreen::Portfolio, "PositionDetail Back returns to Portfolio (not hardcoded Home)");

    // OptionsChain LB/RB is no longer trapped: TabRight moves smoothly to Portfolio (Trades)!
    overlay.set_phone_screen(PhoneScreen::OptionsChain);
    overlay.render(draw, engine, &idle_input);
    overlay.on_nav_action(UiNavAction::TabRight, false);
    overlay.render(draw, engine, &idle_input);
    check(overlay.phone_screen() == PhoneScreen::Portfolio, "OptionsChain RB switches bottom tabs without trapping controller");

    // SharesTicket: Accept on qty chip row (focus 1) advances safely to Confirm (focus 2) without accidental buy!
    overlay.select_symbol("RON");
    overlay.set_phone_screen(PhoneScreen::SharesTicket);
    overlay.render(draw, engine, &idle_input);
    overlay.on_nav_action(UiNavAction::Down, false);   // focus 0 -> 1 (qty chips)
    overlay.on_nav_action(UiNavAction::Accept, false); // should move to focus 2, NOT submit!
    overlay.render(draw, engine, &idle_input);
    check(overlay.phone_screen() == PhoneScreen::SharesTicket && overlay.focus_index() == 2,
          "SharesTicket Accept on qty chips advances cleanly to Confirm without accidental purchase");

    const double before_limit = bank.get_balance();
    overlay.set_share_quantity(3);
    overlay.on_nav_action(UiNavAction::PageDown, false);
    overlay.render(draw, engine, &idle_input);
    overlay.on_nav_action(UiNavAction::Accept, false);
    overlay.render(draw, engine, &idle_input);
    const auto limit_result = engine.drain_commands();
    const auto& orders = engine.portfolio().pending_orders();
    check(limit_result.size() == 1 && limit_result.front().ok && orders.size() == 1 &&
              orders.front().kind == PendingOrderKind::ShareLimitBuy && orders.front().quantity == 3 &&
              orders.front().symbol == "RON" && bank.get_balance() == before_limit &&
              overlay.phone_screen() == PhoneScreen::Portfolio,
          "Confirm on the phone limit ticket queues a resting order without a market purchase");
    if (!orders.empty())
        engine.execute_command(CmdCancelPendingOrder{orders.front().id});

    // Home focus never wanders past visible items!
    overlay.set_phone_screen(PhoneScreen::Home);
    overlay.render(draw, engine, &idle_input);
    int32_t max_home_focus = 0;
    for (int i = 0; i < 12; ++i) {
        overlay.on_nav_action(UiNavAction::Down, false);
        overlay.render(draw, engine, &idle_input);
        max_home_focus = std::max(max_home_focus, overlay.focus_index());
    }
    check(max_home_focus <= 5, "Home focus wraps strictly over visible items (never highlights clipped Watchlist rows)");

    // 6c) Dynamic Wealth-Aware Caps (>50 contracts / >100 shares) + Accelerating Hold-to-Repeat!
    {
        OfflineBankAdapter whale_bank(250000.0);
        HoodwinkEngine whale_eng;
        check(whale_eng.initialize(cfg_dir, {}, &whale_bank), "whale engine initialized");
        HoodwinkOverlay whale_ov;
        whale_ov.initialize(logos_dir);
        whale_ov.set_mode(OverlayMode::Phone);
        whale_ov.select_symbol("RON");
        whale_ov.set_option_strategy(OptionStrategy::BuyCall);
        whale_ov.set_order_contracts(1);
        whale_ov.set_phone_screen(PhoneScreen::OptionsChain);
        whale_ov.render(draw, whale_eng, &idle_input);

        // Simulate holding Right for 16 repeat ticks -> accelerates smoothly past old 50-contract cap!
        for (int i = 0; i < 16; ++i) {
            whale_ov.on_nav_action(UiNavAction::Right, false);
            whale_ov.render(draw, whale_eng, &idle_input);
        }
        check(whale_ov.order_contracts() > 50,
              "OptionsChain holding Right accelerates smoothly past old 50-contract cap with big bankroll");

        // SharesTicket: holding Right accelerates smoothly past old 100-share cap!
        whale_ov.set_share_quantity(10);
        whale_ov.set_phone_screen(PhoneScreen::SharesTicket);
        whale_ov.render(draw, whale_eng, &idle_input);
        whale_ov.on_nav_action(UiNavAction::Down, false); // focus qty slider/stepper
        whale_ov.render(draw, whale_eng, &idle_input);
        for (int i = 0; i < 16; ++i) {
            whale_ov.on_nav_action(UiNavAction::Right, false);
            whale_ov.render(draw, whale_eng, &idle_input);
        }
        check(whale_ov.share_quantity() > 100,
              "SharesTicket holding Right accelerates smoothly past old 100-share cap with big bankroll");

        // ReviewOption: X (Alt) jumps straight to wealth-affordable MAX (>50)
        whale_ov.set_order_contracts(1);
        whale_ov.set_phone_screen(PhoneScreen::ReviewOption);
        whale_ov.render(draw, whale_eng, &idle_input);
        whale_ov.on_nav_action(UiNavAction::Alt, false);
        whale_ov.render(draw, whale_eng, &idle_input);
        check(whale_ov.order_contracts() > 100,
              "ReviewOption X jumps directly to full BuckMe wealth-affordable MAX contracts");

        whale_ov.shutdown(&draw);
        whale_eng.shutdown();
    }

    // Controller Y (Extra) toggles Phone <-> ExpandedF7
    overlay.on_nav_action(UiNavAction::Extra, false);
    check(overlay.mode() == OverlayMode::ExpandedF7, "Controller Y switches Phone to ExpandedF7");

    // Controller scrolling on F7 Markets
    for (int i = 0; i < 10; ++i) {
        overlay.on_nav_action(UiNavAction::Down, false);
        overlay.render(draw, engine, &idle_input);
    }
    check(overlay.f7_markets_scroll() >= 3, "F7 Markets column auto-scrolls with controller D-Pad");

    // Controller X opens Company Brief popover; Back closes popover, second Back closes F7
    overlay.on_nav_action(UiNavAction::Alt, false);
    overlay.render(draw, engine, &idle_input);
    overlay.on_nav_action(UiNavAction::Back, false);
    check(overlay.mode() == OverlayMode::ExpandedF7, "Controller B closes Company preview popover first");
    overlay.on_nav_action(UiNavAction::Back, false);
    check(overlay.mode() == OverlayMode::Hidden, "second Controller B closes ExpandedF7");

    // 7) Native GTA VI Smartphone App docking & auto-close (#2)
    overlay.open_from_native_phone(PhoneDockRect{true, 1488.0f, 480.0f, 336.0f, 524.0f});
    check(overlay.mode() == OverlayMode::Phone, "open_from_native_phone opens Phone overlay");
    overlay.render(draw, engine, &idle_input);
    overlay.close_if_from_native_phone();
    check(overlay.mode() == OverlayMode::Hidden, "stowing GTA VI phone closes docked Hoodwink cleanly");

    // 8) High-DPI / Multi-Aspect / Portrait Scaling (#8)
    overlay.set_mode(OverlayMode::Phone);
    const vise_draw_api_v1 draw_1080 = make_draw(cd, 1920.0f, 1080.0f);
    const vise_draw_api_v1 draw_1440 = make_draw(cd, 2560.0f, 1440.0f);
    const vise_draw_api_v1 draw_4k   = make_draw(cd, 3840.0f, 2160.0f);
    const vise_draw_api_v1 draw_port = make_draw(cd, 1080.0f, 1920.0f);

    overlay.render(draw_1080, engine, &idle_input);
    const float s1080 = overlay.last_render_scale();
    overlay.render(draw_1440, engine, &idle_input);
    const float s1440 = overlay.last_render_scale();
    overlay.render(draw_4k, engine, &idle_input);
    const float s4k = overlay.last_render_scale();
    overlay.render(draw_port, engine, &idle_input);
    const float sport = overlay.last_render_scale();

    check(s1440 > s1080 + 0.25f, "1440p scales substantially larger than 1080p");
    check(s4k > s1440 + 0.25f, "4K scales substantially larger than 1440p");
    check(sport >= 1.50f, "Portrait 1080x1920 scales comfortably without shrinking tiny");

    // 9) Regression checks for Polish Pass:
    //    a) Short option (CSP) flips Greeks sign so Net Theta is positive income
    //    b) Passive PriceAlertBelow triggers alert cleanly without altering positions
    //    c) FIB Compliance Cooling-Off & Counsel commands work cleanly
    //    d) Honest has_poi flag distinguishes mapped vs mobile-fleet tickers
    {
        auto snap_check = engine.snapshot();
        bool found_ron_poi = false;
        bool found_ecl_no_poi = false;
        bool found_ron_div = false;
        for (const auto& tk : snap_check->tickers) {
            if (tk.symbol == "RON") {
                found_ron_poi = tk.has_poi;
                found_ron_div = (tk.weekly_dividend_yield_pct > 0.1);
            }
            if (tk.symbol == "ECL") {
                found_ecl_no_poi = !tk.has_poi;
            }
        }
        check(found_ron_poi, "RON reports has_poi=true");
        check(found_ecl_no_poi, "Mobile-fleet ticker ECL reports has_poi=false");
        check(found_ron_div, "Blue-chip RON exposes weekly dividend yield pct");

        // Short CSP positive Theta check on clean fresh engine
        HoodwinkEngine pol_eng;
        OfflineBankAdapter pol_bank(100000.0);
        const auto pol_save = std::filesystem::temp_directory_path() / "hoodwink_polish_reg.json";
        std::filesystem::remove(pol_save, ec);
        check(pol_eng.initialize(cfg_dir, pol_save, &pol_bank), "polish regression engine init");
        auto csp_res = pol_eng.execute_command(CmdSellCashSecuredPut{"RON", 44.0, 24.0, 2});
        check(csp_res.ok, "write CSP for Greeks sign test");
        auto psnap = pol_eng.snapshot();
        check(!psnap->option_positions.empty() && psnap->option_positions.front().greeks.theta > 0.0,
              "Short CSP option displays positive Theta income");
        check(psnap->analytics.net_theta_per_day > 0.0,
              "Portfolio analytics net Theta is positive for short CSP");

        // Passive PriceAlertAbove triggers immediately when set below current price
        auto al_res = pol_eng.execute_command(CmdPlacePendingOrder{
            PendingOrderKind::PriceAlertAbove, "RON", 0, 0, 1.0, 0});
        check(al_res.ok, "place passive PriceAlertAbove");
        check(pol_eng.snapshot()->pending_orders.size() == 1u, "PriceAlertAbove queued in pending_orders");
        for (int i = 0; i < 6; ++i)
            (void)pol_eng.tick(0.5);
        check(pol_eng.snapshot()->pending_orders.empty(), "PriceAlertAbove fired and cleared without touching positions");
        check(pol_eng.snapshot()->share_positions.empty(), "Passive price alert does not execute share trades");

        // FIB Cooling-off & Counsel commands
        auto cool_res = pol_eng.execute_command(CmdStartFibCoolingOff{});
        check(cool_res.ok && pol_eng.snapshot()->fib_cooling_remaining_min > 100.0,
              "CmdStartFibCoolingOff activates 2H cooling-off timer in UiSnapshot");

        pol_eng.shutdown();
        std::filesystem::remove(pol_save, ec);
    }

    // 10) Event Thumbnail Catalog (29 GTA VI game-cam photos + 3-tier day/night resolver + News Brief)
    {
        const auto& thumbs = overlay.event_thumbnails();
        check(thumbs.loaded(), "config/event_thumbnails.json loaded cleanly");
        check(thumbs.rule_count() >= 80u, "event thumbnail catalog holds full 3-tier mapping rules");

        // Tier 1 day vs night clock routing (14:00 day vs 22:00 night)
        check(thumbs.resolve_key("RON", CatalystKind::Explosion, "refinery", 14.0 * 60.0) == "EVT_RON_DEPOT_BLAST",
              "RON Explosion daytime resolves to EVT_RON_DEPOT_BLAST");
        check(thumbs.resolve_key("RON", CatalystKind::Explosion, "refinery", 22.0 * 60.0) == "EVT_RON_DEPOT_NIGHT",
              "RON Explosion nighttime resolves to EVT_RON_DEPOT_NIGHT");
        check(thumbs.resolve_key("FLC", CatalystKind::Robbery, "bank", 15.0 * 60.0) == "EVT_FLEECA_BANK_HEIST",
              "FLC Robbery daytime resolves to EVT_FLEECA_BANK_HEIST");
        check(thumbs.resolve_key("FLC", CatalystKind::Robbery, "bank", 23.0 * 60.0) == "EVT_FLEECA_HEIST_NIGHT",
              "FLC Robbery nighttime resolves to EVT_FLEECA_HEIST_NIGHT");
        check(thumbs.resolve_key("UNKNOWN", CatalystKind::PursuitChaos, "", 2.0 * 60.0) == "EVT_VCPD_PURSUIT_NIGHT",
              "PursuitChaos at 02:00 resolves to EVT_VCPD_PURSUIT_NIGHT");
        // Tier 2 POI fallback + bullish patronage promotion
        check(thumbs.resolve_key("UNKNOWN", CatalystKind::Fire, "ev_charger", 13.0 * 60.0) == "EVT_COIL_EV_CHARGER_FIRE",
              "POI kind ev_charger:Fire resolves to EVT_COIL_EV_CHARGER_FIRE");
        check(thumbs.resolve_key("LTD", CatalystKind::AmbientNews, "gas_station", 13.0 * 60.0, true) == "EVT_LTD_STATION_BUSY",
              "Positive LTD move resolves to bullish EVT_LTD_STATION_BUSY");
        check(thumbs.resolve_for_feed(FeedCategory::FibWatch, "RON", -5.0, 14.0 * 60.0) == "EVT_FIB_OFFICE_RAID",
              "FIB Watch feed post resolves to EVT_FIB_OFFICE_RAID");

#ifdef _WIN32
        const auto& atlas = overlay.logo_atlas();
        check(atlas.has_image("EVT_RON_DEPOT_BLAST"), "EVT_RON_DEPOT_BLAST loaded into LogoAtlas");
        check(atlas.has_image("EVT_FLEECA_BANK_HEIST"), "EVT_FLEECA_BANK_HEIST loaded into LogoAtlas");
        check(atlas.has_image("EVT_FIB_OFFICE_RAID"), "EVT_FIB_OFFICE_RAID loaded into LogoAtlas");
        const auto* ron_ev = atlas.find_image("EVT_RON_DEPOT_BLAST");
        check(ron_ev != nullptr && ron_ev->width == 192u && ron_ev->height == 176u,
              "Event thumbnails pre-formatted to 192x176 (2x retina for 96x88 News Brief card)");
        if (ron_ev && ron_ev->valid()) {
            const uint8_t corner_a = ron_ev->rgba[3u];
            const size_t mid = (static_cast<size_t>(88u) * 192u + 96u) * 4u + 3u;
            const uint8_t center_a = ron_ev->rgba[mid];
            check(corner_a == 0u && center_a == 255u,
                  "Event thumbnail bakes transparent rounded corners with opaque interior");
        }
#endif

        // Render Phone TickerDetail (RON crash) & Feed with live event thumbnails
        CountingDraw ev_cd{};
        const vise_draw_api_v1 ev_draw = make_draw(ev_cd, 1920.0f, 1080.0f);
        overlay.set_mode(OverlayMode::Phone);
        overlay.select_symbol("RON");
        overlay.set_phone_screen(PhoneScreen::TickerDetail);
        overlay.render(ev_draw, engine, &idle_input);
        check(ev_cd.canvases_drawn >= 2, "TickerDetail renders brand logos + News Brief event thumbnail");

        overlay.set_phone_screen(PhoneScreen::Feed);
        overlay.render(ev_draw, engine, &idle_input);
        check(ev_cd.canvases_drawn >= 3, "Feed tab renders event thumbnails on breaking/catalyst posts");

        // Hoodwink Desk GTA VI SMS bubble + dark-ink wordmarks + proportional Fleeca wordmark
#ifdef _WIN32
        check(atlas.has_image("WM_FLC") && atlas.has_image("WM_FLC_DARK"),
              "Fleeca wordmark + dark-ink variant loaded");
        check(atlas.has_image("WM_RON_DARK") && atlas.has_image("WM_XRO_DARK") &&
                  atlas.has_image("WM_YHT_DARK") && atlas.has_image("WM_BKM_DARK"),
              "Dark-ink transparent wordmarks loaded for light GTA VI SMS bubble");
        const auto* flc_wm = atlas.find_image("WM_FLC");
        check(flc_wm != nullptr && flc_wm->valid() &&
                  (static_cast<float>(flc_wm->width) / static_cast<float>(flc_wm->height)) >= 2.8f,
              "Fleeca wordmark has proportional un-squished aspect ratio");
#endif
        // Frame-generation safe mode draws the bubble with rectangles only.
        // Sample the antialiased bottom edge from the tip through the body at half fade.
        struct BubbleProbe {
            float row[255]{};
            bool overlap = false;
        } probe;
        vise_draw_api_v1 external{};
        external.size = sizeof(external);
        external.ctx = &probe;
        external.draw_rect = [](void* ctx, float x, float y, float w, float h,
                                float, float, float, float alpha, float) {
            if (y > 104.5f || y + h <= 104.5f)
                return;
            auto& p = *static_cast<BubbleProbe*>(ctx);
            for (int i = 0; i < 255; ++i) {
                const float px = static_cast<float>(i) + 0.5f;
                if (px >= x && px < x + w) {
                    p.overlap |= p.row[i] > 0.0f;
                    p.row[i] = alpha;
                }
            }
        };
        LogoAtlas bubble_atlas;
        const auto bubble = bubble_atlas.ensure_gta_sms_bubble(510u, 212u);
        check(bubble_atlas.draw_logo(external, bubble, 0.0f, 0.0f, 255.0f, 106.0f, 0.5f, true),
              "External overlay renders the SMS silhouette without canvas support");
        const auto* texture = bubble_atlas.find_image(bubble);
        bool connected = !probe.overlap && texture && texture->valid() && probe.row[2] > 0.3f;
        for (int i = 2; connected && i < 245; ++i) {
            // Each displayed pixel covers a 2x2 patch of the source texture.
            float alpha_sum = 0.0f;
            for (int y = 208; y < 210; ++y)
                for (int x = i * 2; x < i * 2 + 2; ++x)
                    alpha_sum += texture->rgba[(y * texture->width + x) * 4u + 3u];
            connected = std::abs(probe.row[i] - 0.5f * alpha_sum / (4.0f * 255.0f)) < 0.01f;
        }
        check(connected, "SMS tail joins the body with no gaps or doubled opacity during fade");

        CountingDraw sms_cd{};
        const vise_draw_api_v1 sms_draw = make_draw(sms_cd, 1920.0f, 1080.0f);
        overlay.set_live_hud_enabled(false);
        overlay.set_mode(OverlayMode::Hidden);
        DeskSmsMessage dm{};
        dm.kind = DeskSmsKind::PortfolioDigest;
        dm.equity_usd = 2725775.0;
        dm.pnl_usd = 328000.0;
        dm.open_count = 1;
        dm.lead_symbol = "XRO";
        dm.lead_pnl_usd = 328000.0;
        dm.top1_symbol = "YHT";
        dm.top1_pct = 21.5;
        dm.fib_heat_pct = 76;
        overlay.push_desk_sms(dm);
        check(overlay.has_active_desk_sms(), "Hoodwink Desk SMS queued");
        overlay.render(sms_draw, engine, &idle_input);
        check(sms_cd.texts >= 6 && sms_cd.canvases_drawn >= 4,
              "Hoodwink Desk GTA VI text bubble renders seamless bubble canvas, circular sender, inline wordmarks, and numbers while HUD widget is off");

        // QA Test Lab menu toggle via F8 + trigger actions
        overlay.set_debug_hotkeys_enabled(true);
        overlay.on_key(0x77u, true, 0u); // F8 opens Test Lab
        check(overlay.test_lab_open(), "F8 toggles Hoodwink Test Lab menu open");
        overlay.trigger_test_action(1, engine); // Market Check SMS (RON / LTD / purple BuckMe)
        CountingDraw lab_cd{};
        const vise_draw_api_v1 lab_draw = make_draw(lab_cd, 1920.0f, 1080.0f);
        overlay.render(lab_draw, engine, &idle_input);
        check(lab_cd.rects >= 18 && lab_cd.texts >= 20,
              "Test Lab floating panel + bottom-right Desk SMS bubble render cleanly together");
        overlay.on_key(0x77u, true, 0u); // F8 closes Test Lab
        check(!overlay.test_lab_open(), "F8 toggles Hoodwink Test Lab menu closed");

        // Targets & Places directory + exact poi_id routing + Gamepad navigation (Phone + F7)
        {
            auto snap = engine.snapshot();
            check(snap != nullptr && snap->pois.size() >= 100,
                  "Snapshot exposes full routable POI directory");

            const UiTickerView* vood_tv = nullptr;
            const UiTickerView* ctzn_tv = nullptr;
            const UiTickerView* byte_tv = nullptr;
            for (const auto& t : snap->tickers) {
                if (t.symbol == "VOOD") vood_tv = &t;
                else if (t.symbol == "CTZN") ctzn_tv = &t;
                else if (t.symbol == "BYTE") byte_tv = &t;
            }
            check(vood_tv != nullptr && vood_tv->poi_count == 4 && vood_tv->is_multi_brand,
                  "VOOD exposes all 4 mapped sites and multi-brand flag");
            check(ctzn_tv != nullptr && ctzn_tv->poi_count == 3 && ctzn_tv->is_multi_brand,
                  "CTZN exposes all 3 shell locations and multi-brand flag");
            check(byte_tv != nullptr && byte_tv->is_etf && byte_tv->etf_constituents.size() == 5 && byte_tv->poi_count >= 5,
                  "BYTE ETF exposes constituents and aggregated routable POI count");

            // Exact poi_id waypoint routes to Tech Point - Ocean Beach even when player is at origin
            (void)engine.drain_waypoint_requests();
            const auto exact_res = engine.execute_command(CmdSetTargetWaypoint{"VOOD", "tech_point_ocean_beach"});
            check(exact_res.ok, "CmdSetTargetWaypoint succeeds with explicit poi_id");
            const auto wps = engine.drain_waypoint_requests();
            check(wps.size() == 1 && wps[0].symbol == "VOOD" &&
                      wps[0].label.find("Ocean Beach") != std::string::npos,
                  "Explicit poi_id routes directly to Tech Point - Ocean Beach");

            // Phone Markets: Stocks <-> Places + Gamepad Filter & Exact Route & Back
            CountingDraw tgt_cd{};
            const vise_draw_api_v1 tgt_draw = make_draw(tgt_cd, 1920.0f, 1080.0f);
            overlay.set_mode(OverlayMode::Phone);
            overlay.set_phone_screen(PhoneScreen::Markets);
            overlay.set_phone_markets_places_mode(false);
            overlay.set_gamepad_mode_for_preview(true, 0);
            overlay.on_nav_action(UiNavAction::Alt, false); // X toggles Stocks -> Places
            overlay.render(tgt_draw, engine, &idle_input);
            check(overlay.phone_markets_places_mode(), "Gamepad X switches Phone Markets to Places mode");
            check(tgt_cd.rects >= 20 && tgt_cd.texts >= 20, "Phone Places mode renders cleanly");

            overlay.on_nav_action(UiNavAction::Right, false); // Nearby -> My Bets
            overlay.on_nav_action(UiNavAction::Right, false); // My Bets -> Shells
            overlay.on_nav_action(UiNavAction::Accept, false); // A routes focused place
            overlay.render(tgt_draw, engine, &idle_input);
            engine.tick(0.05);
            const auto place_wps = engine.drain_waypoint_requests();
            check(!place_wps.empty(), "Gamepad A in Phone Places enqueues exact target waypoint");

            // Gamepad X on a focused place opens that place's stock for shares/options trading,
            // and Options -> Back -> Back returns cleanly all the way to Markets (Places)!
            const std::string routed_sym = place_wps.front().symbol;
            overlay.on_nav_action(UiNavAction::Alt, false); // X opens TickerDetail for focused place
            overlay.render(tgt_draw, engine, &idle_input);
            check(overlay.phone_screen() == PhoneScreen::TickerDetail &&
                      overlay.selected_symbol() == routed_sym &&
                      !overlay.phone_targets_sheet_open(),
                  "Gamepad X in Phone Places opens focused place's stock TickerDetail cleanly");

            overlay.on_nav_action(UiNavAction::Accept, false); // A opens OptionsChain (focus_idx 0 = Trade options)
            overlay.render(tgt_draw, engine, &idle_input);
            check(overlay.phone_screen() == PhoneScreen::OptionsChain &&
                      overlay.selected_symbol() == routed_sym,
                  "Gamepad A from Places -> TickerDetail opens OptionsChain for that stock");

            overlay.on_nav_action(UiNavAction::Back, false); // B returns OptionsChain -> TickerDetail
            overlay.render(tgt_draw, engine, &idle_input);
            check(overlay.phone_screen() == PhoneScreen::TickerDetail,
                  "Gamepad B from OptionsChain returns to TickerDetail");

            overlay.on_nav_action(UiNavAction::Back, false); // B returns TickerDetail -> Markets (still Places)
            overlay.render(tgt_draw, engine, &idle_input);
            check(overlay.phone_screen() == PhoneScreen::Markets && overlay.phone_markets_places_mode(),
                  "Gamepad B from TickerDetail returns to Markets in Places mode without trapping");

            overlay.on_nav_action(UiNavAction::Back, false); // B returns Places -> Stocks
            overlay.render(tgt_draw, engine, &idle_input);
            check(!overlay.phone_markets_places_mode() && overlay.mode() == OverlayMode::Phone,
                  "Gamepad B backs out of Places to Stocks without closing Phone");

            // Pure D-Pad reachability: Up from row 0 focuses Stocks|Places (-1), Right switches to Places,
            // Down drops straight into Places row 0 (where L/R cycles Nearby/My Bets/Shells/Types)
            overlay.on_nav_action(UiNavAction::Up, false);
            overlay.render(tgt_draw, engine, &idle_input);
            check(overlay.focus_index() == -1, "D-Pad Up from row 0 focuses Stocks|Places header toggle");
            overlay.on_nav_action(UiNavAction::Right, false);
            overlay.render(tgt_draw, engine, &idle_input);
            check(overlay.phone_markets_places_mode(), "D-Pad Right on header switches Markets to Places");
            overlay.on_nav_action(UiNavAction::Down, false);
            overlay.render(tgt_draw, engine, &idle_input);
            check(overlay.focus_index() == 0, "D-Pad Down from Stocks|Places enters Places list at row 0");
            overlay.on_nav_action(UiNavAction::Back, false);
            overlay.render(tgt_draw, engine, &idle_input);

            // Phone Ticker Detail: Targets Sheet via Gamepad X -> Down -> Accept
            overlay.select_symbol("VOOD");
            overlay.set_phone_screen(PhoneScreen::TickerDetail);
            overlay.on_nav_action(UiNavAction::Alt, false); // X opens Targets Sheet
            overlay.render(tgt_draw, engine, &idle_input);
            check(overlay.phone_targets_sheet_open(), "Gamepad X on VOOD TickerDetail opens Targets Sheet");

            overlay.on_nav_action(UiNavAction::Down, false);   // Select 2nd VOOD site
            overlay.on_nav_action(UiNavAction::Accept, false); // Route to 2nd site & close sheet
            overlay.render(tgt_draw, engine, &idle_input);
            engine.tick(0.05);
            check(!overlay.phone_targets_sheet_open(), "Selecting a target site closes Phone Targets Sheet");
            const auto sheet_wps = engine.drain_waypoint_requests();
            check(sheet_wps.size() == 1 && sheet_wps[0].symbol == "VOOD",
                  "Phone Targets Sheet routes to selected VOOD site");

            // F7 Terminal: LB/RB cycles to Targets tab, X toggles Companies mode, A enters Pane 1 Dossier
            overlay.set_mode(OverlayMode::ExpandedF7);
            overlay.set_f7_tab(F7CenterTab::ChartIntel);
            overlay.on_nav_action(UiNavAction::TabRight, false); // Chart -> Options
            overlay.on_nav_action(UiNavAction::TabRight, false); // Options -> Targets
            overlay.render(tgt_draw, engine, &idle_input);
            check(overlay.f7_tab() == F7CenterTab::Targets, "Gamepad RB cycles F7 into Targets tab");

            overlay.on_nav_action(UiNavAction::Alt, false); // Places -> Companies
            overlay.render(tgt_draw, engine, &idle_input);
            check(overlay.f7_targets_company_mode(), "Gamepad X toggles F7 Targets into Companies mode");

            overlay.on_nav_action(UiNavAction::Accept, false); // Enter Pane 1 (Dossier Sites)
            overlay.on_nav_action(UiNavAction::Accept, false); // Set GPS on focused site
            overlay.render(tgt_draw, engine, &idle_input);
            engine.tick(0.05);
            const auto f7_wps = engine.drain_waypoint_requests();
            check(!f7_wps.empty(), "F7 Targets Pane 1 gamepad A sets exact POI waypoint");

            overlay.on_nav_action(UiNavAction::Back, false); // Return Pane 1 -> Pane 0 without closing F7
            overlay.render(tgt_draw, engine, &idle_input);
            check(overlay.mode() == OverlayMode::ExpandedF7 && overlay.f7_tab() == F7CenterTab::Targets,
                  "Gamepad B from F7 Targets Pane 1 returns to Pane 0 without closing F7");
        }
    }

    overlay.shutdown(&draw);
    engine.shutdown();
    std::filesystem::remove(save_path, ec);

    if (g_failures == 0) {
        std::printf("ui_overlay_tests: ALL PASSED (logos=%zu, canvases=%d, ext_rects=%d, s1080=%.2f, s1440=%.2f, s4k=%.2f)\n",
                    n_logos, cd.canvases_created, ext_cd.rects, s1080, s1440, s4k);
        return EXIT_SUCCESS;
    }
    std::fprintf(stderr, "ui_overlay_tests: %d FAILED\n", g_failures);
    return EXIT_FAILURE;
}
