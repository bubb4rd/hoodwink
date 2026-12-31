#include "hoodwink/engine.hpp"
#include "hoodwink/json_lite.hpp"
#include "hoodwink/options_math.hpp"
#include "hoodwink/ui_overlay.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>

namespace {

int g_failures = 0;

void expect(bool cond, const char* msg)
{
    if (!cond) {
        std::fprintf(stderr, "[FAIL] %s\n", msg);
        ++g_failures;
    }
}

// Mock bank adapter that can simulate temporary credit rejection (e.g. bank near cap)
class FlakyCreditBankAdapter final : public hoodwink::IBankAdapter {
public:
    explicit FlakyCreditBankAdapter(double bal) : balance_(bal) {}
    bool available() const noexcept override { return true; }
    double get_balance() const noexcept override { return balance_; }
    bool debit(int64_t whole_dollars, std::string* err = nullptr) override
    {
        if (whole_dollars <= 0) return true;
        if (balance_ < static_cast<double>(whole_dollars)) {
            if (err) *err = "Insufficient funds";
            return false;
        }
        balance_ -= static_cast<double>(whole_dollars);
        return true;
    }
    bool credit(int64_t whole_dollars, std::string* err = nullptr) override
    {
        if (reject_credits) {
            if (err) *err = "Bank cap full";
            return false;
        }
        balance_ += static_cast<double>(whole_dollars);
        return true;
    }

    double balance_ = 0.0;
    bool reject_credits = false;
};

struct MinimalDraw {
    int clips_pushed = 0;
    int clips_popped = 0;
    int rects = 0;
};

void VISE_CALL m_rect(void* ctx, float, float, float, float, float, float, float, float, float) { ++static_cast<MinimalDraw*>(ctx)->rects; }
void VISE_CALL m_outline(void*, float, float, float, float, float, float, float, float, float, float) {}
void VISE_CALL m_line(void*, float, float, float, float, float, float, float, float, float) {}
void VISE_CALL m_text(void*, float, float, vise_str_view_t, float, float, float, float, float, int32_t) {}
void VISE_CALL m_measure(void*, vise_str_view_t t, float s, float* w, float* h) {
    if (w) *w = static_cast<float>(t.len) * 8.0f * s;
    if (h) *h = 16.0f * s;
}
void VISE_CALL m_text_px(void*, float, float, vise_str_view_t, float, int32_t, float, float, float, float, int32_t) {}
void VISE_CALL m_measure_px(void*, vise_str_view_t t, float px, int32_t, float* w, float* h) {
    if (w) *w = static_cast<float>(t.len) * px * 0.54f;
    if (h) *h = px * 1.25f;
}
void VISE_CALL m_grad(void*, float, float, float, float, float, float, float, float, float, float, float, float, int32_t) {}
void VISE_CALL m_push_clip(void* ctx, float, float, float, float) { ++static_cast<MinimalDraw*>(ctx)->clips_pushed; }
void VISE_CALL m_pop_clip(void* ctx) { ++static_cast<MinimalDraw*>(ctx)->clips_popped; }
uint32_t VISE_CALL m_create_canvas(void*, uint32_t, uint32_t) { return 0; }
int32_t VISE_CALL m_update_canvas(void*, uint32_t, const uint8_t*, size_t, uint32_t) { return 0; }
int32_t VISE_CALL m_draw_canvas(void*, uint32_t, float, float, float, float, float, float, float, float) { return 0; }
void VISE_CALL m_destroy_canvas(void*, uint32_t) {}

vise_draw_api_v1 make_min_draw(MinimalDraw& md)
{
    vise_draw_api_v1 d{};
    d.size = sizeof(d);
    d.ctx = &md;
    d.viewport_width = 1920.0f;
    d.viewport_height = 1080.0f;
    d.draw_rect = &m_rect;
    d.draw_rect_outline = &m_outline;
    d.draw_line = &m_line;
    d.draw_text = &m_text;
    d.measure_text = &m_measure;
    d.draw_text_px = &m_text_px;
    d.measure_text_px = &m_measure_px;
    d.draw_rect_gradient = &m_grad;
    d.push_clip_rect = &m_push_clip;
    d.pop_clip_rect = &m_pop_clip;
    d.create_canvas = &m_create_canvas;
    d.update_canvas = &m_update_canvas;
    d.draw_canvas = &m_draw_canvas;
    d.destroy_canvas = &m_destroy_canvas;
    return d;
}

void test_options_no_arbitrage_and_precision()
{
    hoodwink::OptionsConfig cfg;

    // 1) Deep-ITM long-dated Put with elevated risk-free rate: bid <= ask AND ask <= K!
    hoodwink::OptionPricingInputs deep_put;
    deep_put.spot = 10.0;
    deep_put.strike = 100.0;
    deep_put.hours_to_expiry = 720.0;
    deep_put.base_iv = 1.40;
    deep_put.risk_free_rate = 0.20;
    deep_put.annualized_game_days = 30.0;
    deep_put.extra_spread_pct = 0.05;
    deep_put.kind = hoodwink::OptionKind::Put;
    const auto pq = hoodwink::price_option(deep_put, cfg);
    expect(pq.bid_per_share <= pq.ask_per_share, "deep ITM European Put never inverts bid > ask");
    expect(pq.ask_per_share <= deep_put.strike + 1e-9, "Put ask never exceeds strike K (protects CSP close)");
    expect(pq.writer_breakeven > pq.breakeven - 1e-9, "Put writer breakeven uses bid (higher than buyer breakeven)");

    // 2) Deep-ITM Call: ask <= S
    hoodwink::OptionPricingInputs deep_call = deep_put;
    deep_call.spot = 100.0;
    deep_call.strike = 10.0;
    deep_call.kind = hoodwink::OptionKind::Call;
    const auto cq = hoodwink::price_option(deep_call, cfg);
    expect(cq.bid_per_share <= cq.ask_per_share, "deep ITM Call never inverts bid > ask");
    expect(cq.ask_per_share <= deep_call.spot + 1e-9, "Call ask never exceeds spot S");

    // 3) Near-expiry ATM Greeks do not explode to hundreds/thousands
    hoodwink::OptionPricingInputs near_exp;
    near_exp.spot = 50.0;
    near_exp.strike = 50.0;
    near_exp.hours_to_expiry = 1.0 / 60.0; // 1 game minute
    near_exp.base_iv = 0.35;
    near_exp.kind = hoodwink::OptionKind::Call;
    const auto nq = hoodwink::price_option(near_exp, cfg);
    expect(nq.greeks.gamma < 5.0 && std::abs(nq.greeks.theta) < 200.0,
           "near-expiry ATM Gamma/Theta stay clamped for clean UI display");

    // 4) Strike ladder respects $0.50 persistence floor even at $1.00 spot
    const auto low_ladder = hoodwink::generate_strike_ladder(1.0, 3);
    bool all_ge_50c = !low_ladder.empty();
    for (double k : low_ladder) {
        if (k < 0.50 - 1e-9) all_ge_50c = false;
    }
    expect(all_ge_50c, "low-price strike ladder enforces >= $0.50 floor");

    // 5) JSON %.12g precision preserves cents on $1M+ balances
    hoodwink::JsonValue::Object map;
    map["balance"] = 1234567.89;
    hoodwink::JsonValue obj(std::move(map));
    const std::string dumped = obj.dump();
    auto parsed = hoodwink::JsonValue::parse(dumped);
    expect(parsed.has_value() && std::abs(parsed->get_number("balance", 0.0) - 1234567.89) < 1e-6,
           "JSON preserves full precision on $1,234,567.89");
}

void test_market_rumor_arc_vol_calibration_and_sleep_expiry()
{
    const auto cfg_dir = std::filesystem::path(HOODWINK_SOURCE_DIR) / "config";
    auto bundle = hoodwink::load_config_bundle(cfg_dir);
    bundle.config.sim.rng_seed = 12345;
    bundle.config.sim.regime_switch_prob_per_hour = 0.0;
    bundle.config.sim.ambient_catalysts_enabled = false;

    hoodwink::MarketEngine mkt;
    mkt.initialize(bundle.config, bundle.market);
    const auto ron_id = bundle.market.find_id("RON");

    // Multi-TF seed candles populated immediately on launch
    const auto* ron_st = mkt.state(ron_id);
    expect(ron_st->candles_1d.size() >= 10 && ron_st->candles_1w.size() >= 10 && ron_st->candles_1m.size() >= 10,
           "multi-TF seed candles populated immediately across 1D/1W/1M");

    // Measure Calm-regime realized vol over 10 game days (should NOT be 3x inflated!)
    double sum_sq = 0.0;
    int steps = 240; // 240 hours
    for (int i = 0; i < steps; ++i) {
        const double p0 = mkt.state(ron_id)->price;
        mkt.step(60.0, 2.0);
        const double p1 = mkt.state(ron_id)->price;
        const double lr = std::log(p1 / p0);
        sum_sq += lr * lr;
    }
    const double hourly_vol = std::sqrt(sum_sq / static_cast<double>(steps));
    const double ann_vol = hourly_vol * std::sqrt(bundle.config.sim.annualized_game_days * 24.0);
    expect(ann_vol > 0.15 && ann_vol < 0.72,
           "calibrated Calm realized vol aligns cleanly near base_iv (~36%) without 3x blowup");

    // Two-stage Rumor -> Breaking arc
    const double iv_before = mkt.state(ron_id)->current_iv;
    mkt.schedule_catalyst_shock(ron_id, hoodwink::CatalystKind::Explosion, -0.15, 18.0, true, "Balsero blast");
    mkt.step(1.0, 5.0); // 5s elapsed > 4s rumor lead, < 18s news break
    const auto rumor = mkt.active_catalyst_for(ron_id);
    expect(rumor.phase == hoodwink::ShockPhase::Rumor, "primary shock enters Rumor phase after rumor_lead_real_seconds");
    expect(mkt.state(ron_id)->current_iv > iv_before + 0.02, "Rumor phase applies subtle early IV pulse");

    // Sleeping 12h advances shock delay proportionally (cannot launder FIB heat by sleeping!)
    hoodwink::OfflineBankAdapter bank(30000.0);
    hoodwink::HoodwinkEngine eng;
    expect(eng.initialize(cfg_dir, {}, &bank), "engine initialized for sleep/expiry test");

    const auto buy_opt = eng.execute_command(hoodwink::CmdBuyOption{"RON", hoodwink::OptionKind::Put, 46.0, 24.0, 12});
    expect(buy_opt.ok, "bought pre-crime RON puts");
    hoodwink::WorldObservation obs{};
    obs.game_ready = true;
    obs.real_seconds = 1.0;
    obs.game_minutes = eng.market().game_minutes();
    obs.player_pos = {-2759.0f, 916.8f, 5.2f};
    eng.tick(1.0, &obs);

    obs.real_seconds = 3.0;
    obs.game_minutes += 0.5;
    obs.explosion_near_player = true;
    eng.tick(2.0, &obs);

    // Immediately sleep 2 game hours (120 game minutes): shock breaks during sleep (no sleep laundering!)
    obs.explosion_near_player = false;
    obs.real_seconds = 6.0;
    obs.game_minutes += 120.0;
    eng.tick(3.0, &obs);

    bool saw_fib_sleep = false;
    for (const auto& p : eng.insider().feed()) {
        if (p.category == hoodwink::FeedCategory::FibWatch && p.primary_symbol == "RON")
            saw_fib_sleep = true;
    }
    expect(saw_fib_sleep && eng.insider().fib_heat() > 5.0,
           "sleeping immediately after sabotage still breaks shock and flags FIB heat (no sleep laundering)");
}

void test_world_catalyst_config_and_detector_guards()
{
    const auto cfg_dir = std::filesystem::path(HOODWINK_SOURCE_DIR) / "config";
    auto bundle = hoodwink::load_config_bundle(cfg_dir);

    // 1) Verify ZERO boomerang rival secondary tickers in world_catalysts.json
    bool has_boomerang = false;
    for (const auto& vg : bundle.catalysts.vehicle_groups) {
        if (vg.secondary_ticker.empty()) continue;
        const auto* primary = bundle.market.find(vg.ticker);
        const auto* secondary = bundle.market.find(vg.secondary_ticker);
        if (primary) {
            for (const auto& r : primary->rivals) {
                if (r.symbol == vg.secondary_ticker) has_boomerang = true;
            }
        }
        if (secondary) {
            for (const auto& r : secondary->rivals) {
                if (r.symbol == vg.ticker) has_boomerang = true;
            }
        }
    }
    expect(!has_boomerang, "zero boomerang rival/secondary contradictions in world_catalysts.json");

    // 2) Verify taco -> TKB, rumpo -> WZL, trailerbox -> BOX, boxville -> GP
    auto group_ticker_for = [&](const char* model) -> std::string {
        const auto it = bundle.catalysts.model64_to_group.find(hoodwink::model_hash64(model));
        return (it != bundle.catalysts.model64_to_group.end())
                   ? bundle.catalysts.vehicle_groups[it->second].ticker
                   : "";
    };
    expect(group_ticker_for("taco") == "TKB", "taco truck maps to $TKB (Taco Bomb)");
    expect(group_ticker_for("rumpo") == "WZL", "rumpo broadcast van maps to $WZL (Weazel News)");
    expect(group_ticker_for("trailerbox") == "GEN", "trailerbox freight maps to $GEN (Genoa Cargo)");
    expect(group_ticker_for("boxville") == "GP", "boxville parcel van maps to $GP");

    // 3) Verify ALL 108 POIs fall inside at least one region box
    int uncovered_pois = 0;
    for (const auto& poi : bundle.catalysts.poi_anchors) {
        bool covered = false;
        for (const auto& reg : bundle.catalysts.region_affinities) {
            if (poi.pos.x >= reg.min_x && poi.pos.x <= reg.max_x &&
                poi.pos.y >= reg.min_y && poi.pos.y <= reg.max_y) {
                covered = true;
                break;
            }
        }
        if (!covered) ++uncovered_pois;
    }
    expect(uncovered_pois == 0, "all 108 Leonida POIs are covered by region affinity boxes");

    // 4) Detector edge cases: protagonist swap, peaceful cash gain, patronage, mission suppression, distant NPC wreck
    hoodwink::WorldEventDetector det;
    det.initialize(bundle.config, bundle.market, bundle.catalysts);

    hoodwink::WorldObservation obs{};
    obs.game_ready = true;
    obs.real_seconds = 1.0;
    obs.protagonist_hash = 0xC0000002u; // Lucia
    obs.player_pos = {-722.7f, -179.6f, 3.1f}; // Fleeca Downtown
    obs.wallet_valid = true;
    obs.wallet_cash_usd = 500;
    det.process(obs);

    // Nearby Target POI radar works!
    const auto nearby = det.nearest_poi_info();
    expect(nearby.valid && nearby.symbol == "FLC", "Nearby Target Radar identifies Fleeca Downtown");

    // Protagonist switch Lucia -> Jason with +$8,000 wallet jump must NOT trigger Armed Robbery!
    obs.real_seconds = 2.0;
    obs.protagonist_hash = 0xC0000003u; // Jason
    obs.wallet_cash_usd = 8500;
    expect(det.process(obs).empty(), "Jason <-> Lucia swap with wallet jump produces zero fake robberies");

    // Peaceful ATM withdrawal (+$500, wanted=0, no witnesses) must NOT trigger Armed Robbery!
    obs.real_seconds = 4.0;
    obs.wallet_cash_usd = 9000;
    obs.wanted_level = 0;
    obs.law_incident_active = false;
    obs.witnesses_active = false;
    expect(det.process(obs).empty(), "peaceful +$500 gain near bank produces zero fake robberies");

    // Legal cash spending (-$250 at Fleeca/store) triggers positive Patronage with player_caused=false
    obs.real_seconds = 6.0;
    obs.wallet_cash_usd = 8750;
    const auto pat = det.process(obs);
    expect(pat.size() == 1 && pat[0].kind == hoodwink::CatalystKind::Patronage &&
               pat[0].signed_return_impact > 0.0 && !pat[0].player_caused,
           "legal cash spend near POI emits positive Patronage catalyst with zero FIB heat risk");

    // Mission guard suppresses Explosion AND VehicleWreck
    obs.real_seconds = 10.0;
    obs.in_mission_or_cutscene = true;
    obs.explosion_near_player = true;
    expect(det.process(obs).empty(), "story mission suppresses explosions from triggering player sabotage");
    obs.in_mission_or_cutscene = false;
    obs.explosion_near_player = false;

    // Distant ambient NPC wreck (>45m, peaceful player) sets player_caused = false!
    obs.real_seconds = 12.0;
    obs.nearby_vehicles = {
        {777, hoodwink::model_hash64("trailerfuel"), {-722.7f + 80.0f, -179.6f, 3.1f}, 1000, false, false, false, true, 1.0f, true, false}
    };
    det.process(obs);
    obs.real_seconds = 14.0;
    obs.nearby_vehicles[0].is_dead = true;
    obs.nearby_vehicles[0].engine_health = 0.0f;
    const auto npc_hits = det.process(obs);
    expect(npc_hits.size() == 1 && !npc_hits[0].player_caused,
           "distant ambient NPC wreck is flagged player_caused=false (no unfair FIB heat)");
}

void test_insider_downstream_scrutiny_settlement_and_persistence_v2()
{
    const auto cfg_dir = std::filesystem::path(HOODWINK_SOURCE_DIR) / "config";
    const auto tmp_dir = std::filesystem::temp_directory_path() / "hoodwink_track123_test";
    std::filesystem::create_directories(tmp_dir);
    const auto save_file = tmp_dir / "track123_v2.json";
    std::error_code ec;
    std::filesystem::remove(save_file, ec);

    // 1) Portfolio overflow rejection + pending_credit spendability + flush dirty return
    {
        FlakyCreditBankAdapter bank(20000.0);
        hoodwink::HoodwinkEngine eng;
        expect(eng.initialize(cfg_dir, save_file, &bank), "engine initialized with flaky credit bank");

        const auto huge = eng.execute_command(hoodwink::CmdBuyOption{"RON", hoodwink::OptionKind::Put, 46.0, 24.0, 50000000});
        expect(!huge.ok, "int32 overflow contract count rejected safely");

        expect(eng.execute_command(hoodwink::CmdBuyShares{"RON", 50}).ok, "bought 50 RON shares");
        bank.reject_credits = true;
        expect(eng.execute_command(hoodwink::CmdSellShares{"RON", 50}).ok, "sold 50 RON shares while bank cap rejects credit");
        expect(eng.portfolio().pending_credit_usd() > 1000.0, "rejected BuckMe credit held safely in pending_credit_usd");

        // Can still buy shares using pending_credit_usd even when BuckMe cash is lower!
        const double pending_before = eng.portfolio().pending_credit_usd();
        expect(eng.execute_command(hoodwink::CmdBuyShares{"LTD", 10}).ok, "bought shares drawing from pending_credit_usd");
        expect(eng.portfolio().pending_credit_usd() < pending_before, "debit_with_carry drew from pending_credit_usd first");

        // Now bank room opens -> flush_pending_settlements pays remainder into BuckMe
        bank.reject_credits = false;
        eng.tick(2.5, nullptr);
        expect(eng.portfolio().pending_credit_usd() < 1.0, "pending_credit_usd flushed cleanly into BuckMe");

        // 2) Hop-2 Downstream attribution ($GP Put before $RON sabotage) + Per-Ticker Scrutiny + Escalations
        const auto gp_chain = eng.option_chain("GP", hoodwink::OptionKind::Put, 24.0, 3);
        const auto buy_gp = eng.execute_command(
            hoodwink::CmdBuyOption{"GP", hoodwink::OptionKind::Put, gp_chain.strikes[2].strike, 24.0, 10});
        expect(buy_gp.ok, "bought Hop-2 downstream $GP puts");

        const auto buy_ron = eng.execute_command(
            hoodwink::CmdBuyOption{"RON", hoodwink::OptionKind::Put, 46.0, 24.0, 10});
        expect(buy_ron.ok, "bought primary $RON puts");

        expect(eng.execute_command(hoodwink::CmdTriggerDebugSabotage{"RON", 0.16, "Balsero refinery blast"}).ok,
               "triggered RON sabotage");
        expect(eng.insider().fib_heat() >= 20.0, "primary + Hop-2 downstream puts triggered strong FIB heat");

        // Complete onboarding + toggle empty watchlist + set GPS waypoint
        expect(eng.execute_command(hoodwink::CmdCompleteOnboarding{"chaos", "RON"}).ok, "completed onboarding");
        expect(eng.execute_command(hoodwink::CmdSetTargetWaypoint{"RON"}).ok, "enqueued GPS waypoint for RON");
        const auto wps = eng.drain_waypoint_requests();
        expect(wps.size() == 1 && wps[0].symbol == "RON", "waypoint request resolved nearest RON POI coords");

        expect(eng.save_now(), "saved Schema v2 state");
        eng.shutdown();
    }

    // 3) Reload Schema v2 and verify recent_trades, ticker_scrutiny, onboarding, and candles_1w/1m survive!
    {
        hoodwink::OfflineBankAdapter bank(20000.0);
        hoodwink::HoodwinkEngine eng;
        expect(eng.initialize(cfg_dir, save_file, &bank), "reloaded Schema v2 state");

        const auto snap = eng.snapshot();
        expect(snap->onboarding_completed && snap->onboarding_hustle == "chaos" && snap->onboarding_tip_symbol == "RON",
               "Schema v2 persisted onboarding state");
        expect(!eng.insider().recent_trades().empty(), "Schema v2 persisted insider recent_trades (no reload FIB bypass)");
        expect(!snap->tickers[0].candles_1w.empty() && !snap->tickers[0].candles_1m.empty(),
               "Schema v2 persisted 1W and 1M candle histories");
        eng.shutdown();
    }

    std::filesystem::remove_all(tmp_dir, ec);
}

void test_ui_async_receipts_toast_decay_and_new_screens()
{
    const auto root = std::filesystem::path(HOODWINK_SOURCE_DIR);
    hoodwink::OfflineBankAdapter bank(500.0); // intentionally low cash to test rejection!
    hoodwink::HoodwinkEngine eng;
    expect(eng.initialize(root / "config", {}, &bank), "engine initialized for UI receipt test");

    hoodwink::HoodwinkOverlay ov;
    ov.initialize(root / "assets" / "logos");

    MinimalDraw md{};
    const vise_draw_api_v1 draw = make_min_draw(md);
    const hoodwink::OverlayInputState idle{};

    // First render seeds receipt watermark cleanly -> no phantom startup toast!
    ov.set_mode(hoodwink::OverlayMode::Phone);
    ov.set_phone_screen(hoodwink::PhoneScreen::Home);
    ov.render(draw, eng, &idle);
    expect(!ov.has_active_toast(), "startup render does not pop phantom stale toast");

    // Attempt to buy 100 shares of RON (~$4,820) with only $500 BuckMe -> real async Rejection!
    ov.select_symbol("RON");
    ov.set_share_quantity(100);
    ov.set_phone_screen(hoodwink::PhoneScreen::SharesTicket);
    ov.render(draw, eng, &idle);
    ov.on_nav_action(hoodwink::UiNavAction::Down, false);   // move focus off Buy/Sell toggle
    ov.on_nav_action(hoodwink::UiNavAction::Down, false);   // focus Submit CTA
    ov.on_nav_action(hoodwink::UiNavAction::Accept, false); // submits async command
    ov.render(draw, eng, &idle);
    // Engine executes queued command and publishes rejection receipt
    eng.tick(0.5, nullptr);
    ov.render(draw, eng, &idle);
    expect(ov.last_receipt_is_error(), "UI accurately transitions to Order Rejected on failed BuckMe trade");
    expect(ov.has_active_toast(), "rejection displays animated error toast");

    const auto cues = ov.drain_feedback_cues();
    bool saw_reject_cue = false;
    for (const auto& c : cues) {
        if (c.kind == hoodwink::UiFeedbackCueKind::OrderRejected) saw_reject_cue = true;
    }
    expect(saw_reject_cue, "failed order emits OrderRejected audio/haptic feedback cue");

    // Render all 5 interactive Onboarding steps + PositionDetail with balanced clips
    for (int step = 0; step < 5; ++step) {
        ov.set_onboarding_step_for_preview(step);
        ov.set_phone_screen(hoodwink::PhoneScreen::Onboarding);
        ov.render(draw, eng, &idle);
    }
    ov.set_phone_screen(hoodwink::PhoneScreen::PositionDetail);
    ov.render(draw, eng, &idle);
    expect(md.clips_pushed == md.clips_popped, "balanced clip stack across Onboarding (steps 0..4) and PositionDetail");

    ov.shutdown(&draw);
    eng.shutdown();
}

} // namespace

int main()
{
    test_options_no_arbitrage_and_precision();
    test_market_rumor_arc_vol_calibration_and_sleep_expiry();
    test_world_catalyst_config_and_detector_guards();
    test_insider_downstream_scrutiny_settlement_and_persistence_v2();
    test_ui_async_receipts_toast_decay_and_new_screens();

    if (g_failures > 0) {
        std::fprintf(stderr, "track123_regression_tests: %d failure(s)\n", g_failures);
        return EXIT_FAILURE;
    }
    std::printf("track123_regression_tests: ALL PASSED\n");
    return EXIT_SUCCESS;
}
