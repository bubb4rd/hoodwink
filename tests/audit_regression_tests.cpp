#include "hoodwink/engine.hpp"
#include "hoodwink/json_lite.hpp"
#include "hoodwink/options_math.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>

namespace {

int g_failures = 0;

void expect(bool cond, const char* msg)
{
    if (!cond) {
        std::fprintf(stderr, "[FAIL] %s\n", msg);
        ++g_failures;
    }
}

void test_exploit_fixes_and_pricing_invariants()
{
    const auto cfg_dir = std::filesystem::path(HOODWINK_SOURCE_DIR) / "config";
    hoodwink::OfflineBankAdapter bank(500000.0);
    hoodwink::HoodwinkEngine eng;
    expect(eng.initialize(cfg_dir, {}, &bank), "engine initialized for exploit tests");

    // 1) Spot split-tranche buy + lump sell must NEVER yield positive EV!
    const double cash0 = eng.portfolio().cash_available();
    for (int i = 0; i < 8; ++i) {
        const auto b = eng.execute_command(hoodwink::CmdBuyShares{"DAC", 40});
        expect(b.ok, "bought tranche of VIC");
    }
    const auto s = eng.execute_command(hoodwink::CmdSellShares{"DAC", 0});
    expect(s.ok, "sold all VIC shares");
    expect(eng.portfolio().cash_available() <= cash0 + 0.01,
           "split-tranche spot buy + lump sell cannot generate positive-EV infinite money");

    // 2) Writing CSPs in tranches must NEVER self-inflate IV!
    const auto ron_id = eng.market().catalog().find_id("RON");
    const double iv_before_write = eng.market().state(ron_id)->current_iv;
    for (int i = 0; i < 3; ++i) {
        const auto w = eng.execute_command(hoodwink::CmdSellCashSecuredPut{"RON", 44.0, 24.0, 5});
        expect(w.ok, "wrote CSP tranche");
    }
    const double iv_after_write = eng.market().state(ron_id)->current_iv;
    expect(iv_after_write <= iv_before_write + 1e-6,
           "option writing does not self-inflate implied volatility");

    // 3) Merging 1 contract into a 100-contract position must NOT roll full stack forward!
    const auto big = eng.execute_command(hoodwink::CmdBuyOption{"LTD", hoodwink::OptionKind::Call, 64.0, 6.0, 100});
    expect(big.ok, "opened 100x LTD 6H Call");
    double exp_before = 0.0;
    for (const auto& op : eng.portfolio().option_positions()) {
        if (op.id == big.position_id) exp_before = op.expiry_game_minutes;
    }
    // Advance 10 game minutes and buy 1 contract
    hoodwink::WorldObservation obs{};
    obs.game_ready = true;
    obs.real_seconds = 1.0;
    obs.game_minutes = eng.market().game_minutes();
    eng.tick(1.0, &obs);
    obs.real_seconds = 4.0;
    obs.game_minutes += 10.0;
    eng.tick(3.0, &obs);

    const auto tiny = eng.execute_command(hoodwink::CmdBuyOption{"LTD", hoodwink::OptionKind::Call, 64.0, 6.0, 1});
    expect(tiny.ok, "merged 1x LTD 6H Call");
    double exp_after = 0.0;
    for (const auto& op : eng.portfolio().option_positions()) {
        if (op.id == big.position_id) exp_after = op.expiry_game_minutes;
    }
    expect(exp_after < exp_before + 1.0,
           "adding 1 contract to 100-contract stack cannot roll full stack forward by 10m");

    // 4) 0-DTE OTM option quotes at $0 bid (no $4.90 salvage floor) & deep-ITM Put bid <= mid <= ask
    hoodwink::OptionsConfig ocfg;
    hoodwink::OptionPricingInputs dead_otm{};
    dead_otm.spot = 50.0;
    dead_otm.strike = 40.0;
    dead_otm.hours_to_expiry = 0.0;
    dead_otm.base_iv = 0.40;
    dead_otm.kind = hoodwink::OptionKind::Put;
    const auto dq = hoodwink::price_option(dead_otm, ocfg);
    expect(dq.bid_per_share == 0.0 && dq.mid_per_share == 0.0,
           "0-DTE dead OTM option has $0.00 bid/mid (no salvage floor exploit)");

    hoodwink::OptionPricingInputs deep_itm_put{};
    deep_itm_put.spot = 20.0;
    deep_itm_put.strike = 100.0;
    deep_itm_put.hours_to_expiry = 168.0;
    deep_itm_put.base_iv = 0.35;
    deep_itm_put.risk_free_rate = 0.04;
    deep_itm_put.kind = hoodwink::OptionKind::Put;
    const auto pq = hoodwink::price_option(deep_itm_put, ocfg);
    expect(pq.bid_per_share <= pq.mid_per_share + 1e-9 && pq.mid_per_share <= pq.ask_per_share + 1e-9,
           "deep-ITM European Put maintains bid <= mid <= ask invariant");
}

void test_json_surrogates_50k_persistence_and_pause_freeze()
{
    // 1) Unpaired high surrogate followed by valid escape must not swallow next char
    auto parsed = hoodwink::JsonValue::parse(R"({"s":"\uD800\u0041"})");
    expect(parsed.has_value(), "JSON with unpaired high surrogate parses cleanly");
    const std::string s = parsed->get_string("s", "");
    expect(!s.empty() && s.back() == 'A', "unpaired high surrogate does not consume following \\u0041 ('A')");

    // 2) 6,000-contract option survives save/load without 5,000 clamp truncation
    const auto cfg_dir = std::filesystem::path(HOODWINK_SOURCE_DIR) / "config";
    const auto tmp_dir = std::filesystem::temp_directory_path() / "hoodwink_audit_tests";
    std::filesystem::create_directories(tmp_dir);
    const auto save_file = tmp_dir / "audit_save.json";
    std::error_code ec;
    std::filesystem::remove(save_file, ec);

    {
        hoodwink::OfflineBankAdapter bank(50000000.0);
        hoodwink::HoodwinkEngine eng;
        expect(eng.initialize(cfg_dir, save_file, &bank), "init 6000-ct test");
        const auto buy = eng.execute_command(hoodwink::CmdBuyOption{"BSH", hoodwink::OptionKind::Call, 34.0, 24.0, 6000});
        expect(buy.ok, "bought 6,000 contracts");
        expect(eng.save_now(), "saved 6,000-contract position");
        eng.shutdown();
    }
    {
        hoodwink::OfflineBankAdapter bank(50000000.0);
        hoodwink::HoodwinkEngine eng;
        expect(eng.initialize(cfg_dir, save_file, &bank), "reloaded 6000-ct save");
        expect(eng.portfolio().option_positions().size() == 1 &&
                   eng.portfolio().option_positions()[0].contracts == 6000,
               "6,000-contract position preserved intact across save/reload (no 5,000 truncation)");

        // 3) Pause freeze persists across non-poll (nullptr) ticks!
        hoodwink::WorldObservation obs{};
        obs.game_ready = true;
        obs.game_paused = true;
        obs.real_seconds = 1.0;
        obs.game_minutes = eng.market().game_minutes();
        eng.tick(0.5, &obs);
        const double gm_paused = eng.market().game_minutes();
        for (int i = 0; i < 10; ++i) {
            eng.tick(0.5, nullptr); // non-poll frames while paused!
        }
        expect(std::abs(eng.market().game_minutes() - gm_paused) < 1e-6,
               "market stays frozen across non-poll ticks while GTA VI is paused");
        eng.shutdown();
    }
    std::filesystem::remove_all(tmp_dir, ec);
}

void test_second_rebound_arc_and_poi_coverage()
{
    const auto cfg_dir = std::filesystem::path(HOODWINK_SOURCE_DIR) / "config";
    auto bundle = hoodwink::load_config_bundle(cfg_dir);
    bundle.config.sim.rng_seed = 99;
    bundle.config.sim.market_factor_vol = 0.0005;
    bundle.config.sim.sector_factor_vol = 0.0004;
    bundle.config.sim.regime_switch_prob_per_hour = 0.0;
    bundle.config.sim.ambient_catalysts_enabled = false;

    hoodwink::MarketEngine mkt;
    mkt.initialize(bundle.config, bundle.market);
    const auto ron_id = bundle.market.find_id("RON");

    // Hit #1: deep drop -> heal all the way to 1.0
    mkt.schedule_catalyst_shock(ron_id, hoodwink::CatalystKind::Explosion, -0.20, 0.0, true, "Hit 1");
    for (int i = 0; i < 12; ++i) mkt.step(2.0, 2.0);
    for (int h = 0; h < 72; ++h) mkt.step(60.0, 2.0);
    expect(mkt.state(ron_id)->operational_health >= 0.999 &&
               mkt.state(ron_id)->worst_health_since_hit >= 0.999,
           "organic recovery resets worst_health_since_hit back to 1.0");

    // Hit #2: smaller hit -> must NOT announce Recovery on tick 1; must wait until midpoint heals!
    mkt.schedule_catalyst_shock(ron_id, hoodwink::CatalystKind::Explosion, -0.14, 0.0, true, "Hit 2");
    bool early_recovery = false;
    for (int i = 0; i < 2; ++i) {
        for (const auto& ev : mkt.step(1.0, 2.0)) {
            if (ev.primary_ticker == ron_id && ev.category == hoodwink::FeedCategory::Recovery)
                early_recovery = true;
        }
    }
    expect(!early_recovery, "2nd sabotage hit does not fire premature Recovery on tick 1");

    // SCO and VIC now have valid GPS POI anchors!
    hoodwink::OfflineBankAdapter bank(25000.0);
    hoodwink::HoodwinkEngine eng;
    expect(eng.initialize(cfg_dir, {}, &bank), "engine init for POI coverage check");
    expect(eng.execute_command(hoodwink::CmdSetTargetWaypoint{"SCO"}).ok, "SCO has mapped POI for GPS routing");
    expect(eng.execute_command(hoodwink::CmdSetTargetWaypoint{"DAC"}).ok, "DAC has mapped POI for GPS routing");
}

void test_resting_orders_roll_calendar_and_analytics()
{
    const auto cfg_dir = std::filesystem::path(HOODWINK_SOURCE_DIR) / "config";
    hoodwink::OfflineBankAdapter bank(50000.0);
    hoodwink::HoodwinkEngine eng;
    expect(eng.initialize(cfg_dir, {}, &bank), "engine init for Step 3 feature tests");

    // 1) Scheduled Earnings / Macro Calendar populated
    const auto snap0 = eng.snapshot();
    expect(!snap0->upcoming_catalysts.empty(), "upcoming_catalysts calendar is populated on startup");
    expect(!snap0->sectors.empty(), "UiSnapshot exposes dynamic catalog sectors");

    // 2) Resting Share Take-Profit order triggers cleanly on rebound / price rise
    expect(eng.execute_command(hoodwink::CmdBuyShares{"RON", 50}).ok, "bought 50 RON shares");
    const double cur_ron = eng.market().state(eng.market().catalog().find_id("RON"))->price;
    const auto tp = eng.execute_command(
        hoodwink::CmdPlacePendingOrder{hoodwink::PendingOrderKind::ShareTakeProfit, "RON", 0, 50, cur_ron - 1.0, 0});
    expect(tp.ok && eng.snapshot()->pending_orders.size() == 1, "resting ShareTakeProfit order placed");

    eng.tick(2.5, nullptr);
    expect(eng.portfolio().pending_orders().empty(), "ShareTakeProfit triggered and cleared on market tick");
    expect(eng.portfolio().share_positions().empty(), "ShareTakeProfit liquidated 50 RON shares");

    // 3) 1-Tap Option Roll atomically closes old leg and opens new strike/expiry
    const auto opt = eng.execute_command(hoodwink::CmdBuyOption{"FLC", hoodwink::OptionKind::Call, 115.0, 24.0, 2});
    expect(opt.ok, "opened FLC 24H Call");
    const auto rolled = eng.execute_command(hoodwink::CmdRollOption{opt.position_id, 120.0, 72.0, 0});
    expect(rolled.ok && rolled.position_id != opt.position_id, "CmdRollOption rolled to new position cleanly");
    expect(eng.portfolio().option_positions().size() == 1 &&
               std::abs(eng.portfolio().option_positions()[0].strike - 120.0) < 0.01,
           "rolled option sits at new $120 strike");

    // 4) Portfolio Analytics exposes net Delta & closed trade win stats
    const auto snap1 = eng.snapshot();
    expect(snap1->analytics.net_delta_shares > 0.0, "net_delta_shares reflects long Call exposure");
    expect(snap1->analytics.total_closed_trades >= 2, "analytics counts settled trades");

    // 5) Interactive FIB SMS reply cools heat cleanly
    expect(eng.execute_command(hoodwink::CmdBuyOption{"RON", hoodwink::OptionKind::Put, 46.0, 24.0, 12}).ok, "bought RON puts");
    expect(eng.execute_command(hoodwink::CmdTriggerDebugSabotage{"RON", 0.14, "Audit test hit"}).ok, "triggered sabotage");
    const double heat_before = eng.insider().fib_heat();
    expect(heat_before > 10.0, "FIB heat rose after insider sabotage");
    std::string ack;
    expect(eng.handle_fib_sms_reply(0, &ack) && eng.insider().fib_heat() < heat_before,
           "interactive FIB SMS reply ('Laying low') reduced FIB heat");
}

void test_gangs_etfs_straddle_dividends_and_macro_arcs()
{
    hoodwink::OfflineBankAdapter bank(250000.0);
    hoodwink::HoodwinkEngine eng;
    const std::filesystem::path cfg_dir = std::filesystem::path(HOODWINK_SOURCE_DIR) / "config";
    expect(eng.initialize(cfg_dir, {}, &bank), "engine initialized for gang/ETF audit");

    // 1) All 4 Gang Coins have dedicated Leonida POIs
    auto bundle = hoodwink::load_config_bundle(cfg_dir);
    hoodwink::WorldEventDetector det;
    det.initialize(bundle.config, bundle.market, bundle.catalysts);
    for (const char* sym : {"BIKR", "YAYO", "GATR", "GELL"}) {
        const auto poi = det.find_nearest_poi_for_symbol(sym, hoodwink::Vec3{0.0f, 0.0f, 0.0f});
        expect(poi.has_value(), "gang coin has dedicated Leonida turf POI");
    }

    // 2) One-Tap Straddle opens both Call + Put legs atomically
    const auto strad = eng.execute_command(hoodwink::CmdBuyStraddle{"GANG", 100.0, 24.0, 2, 77});
    expect(strad.ok && strad.filled_quantity == 2, "CmdBuyStraddle succeeded on GANG ETF");
    expect(eng.portfolio().option_positions().size() == 2, "Straddle created both Call and Put positions");

    // 3) Intraday session spread: after-hours widens equities, never Crypto/GANG
    hoodwink::MarketEngine mkt;
    mkt.initialize(bundle.config, bundle.market);
    mkt.restore_clock_and_regime(22.0 * 60.0, hoodwink::MarketRegime::Calm); // 22:00 night
    expect(mkt.is_after_hours(), "22:00 is after-hours");
    expect(mkt.session_spread_adjustment(bundle.market.find_id("RON")) > 0.0,
           "equity RON widens spread after-hours");
    expect(mkt.session_spread_adjustment(bundle.market.find_id("YAYO")) == 0.0,
           "Crypto YAYO has 0 after-hours spread penalty");
    expect(mkt.session_spread_adjustment(bundle.market.find_id("GANG")) == 0.0,
           "GANG ETF has 0 after-hours spread penalty");

    // 4) Pass-through ETF dividends (VICE) + Gang Coin Turf Staking Yield (BIKR)
    hoodwink::OfflineBankAdapter div_bank(100000.0);
    hoodwink::PortfolioEngine pf;
    pf.initialize(bundle.config, &div_bank);
    expect(pf.buy_shares(mkt, bundle.market.find_id("VICE"), 20).ok, "bought 20 VICE ETF shares");
    expect(pf.buy_shares(mkt, bundle.market.find_id("BIKR"), 100).ok, "bought 100 BIKR gang coins");
    const auto payouts = pf.pay_weekly_dividends(mkt);
    bool paid_vice = false;
    bool paid_bikr = false;
    for (const auto& p : payouts) {
        if (p.symbol == "VICE" && p.payout_usd > 0.0) paid_vice = true;
        if (p.symbol == "BIKR" && p.payout_usd > 0.0) paid_bikr = true;
    }
    expect(paid_vice, "VICE ETF pays weighted pass-through blue-chip dividends");
    expect(paid_bikr, "healthy BIKR pays Turf Staking Yield");

    // 5) ETF direct catch-all factor persists across save/reload
    const auto pawn_id = bundle.market.find_id("PAWN");
    mkt.mutable_state(pawn_id)->etf_direct_factor = 0.88;
    mkt.mutable_state(pawn_id)->etf_direct_iv_bump = 0.14;
    const auto tmp_save = std::filesystem::temp_directory_path() / "hoodwink_etf_persist_test.json";
    std::string save_err;
    hoodwink::InsiderEngine ins;
    ins.initialize(bundle.config, bundle.market);
    expect(hoodwink::PersistenceManager::save_state(tmp_save, mkt, pf, ins, &save_err), "saved ETF direct state");
    hoodwink::MarketEngine mkt2;
    mkt2.initialize(bundle.config, bundle.market);
    hoodwink::PortfolioEngine pf2;
    pf2.initialize(bundle.config, &div_bank);
    hoodwink::InsiderEngine ins2;
    ins2.initialize(bundle.config, bundle.market);
    expect(hoodwink::PersistenceManager::load_state(tmp_save, mkt2, pf2, ins2, &save_err), "reloaded ETF direct state");
    expect(std::abs(mkt2.state(pawn_id)->etf_direct_factor - 0.88) < 1e-4, "etf_direct_factor persisted cleanly");
    expect(std::abs(mkt2.state(pawn_id)->etf_direct_iv_bump - 0.14) < 1e-4, "etf_direct_iv_bump persisted cleanly");
    std::error_code ec;
    std::filesystem::remove(tmp_save, ec);

    // 6) FIB Heat Asymmetry: Gang Coin sabotage adds more heat than identical-size ETF sabotage
    hoodwink::InsiderEngine ins_etf;
    hoodwink::InsiderEngine ins_gang;
    ins_etf.initialize(bundle.config, bundle.market);
    ins_gang.initialize(bundle.config, bundle.market);
    const auto yayo_id = bundle.market.find_id("YAYO");
    const double trade_min = mkt.game_minutes() - 10.0;
    ins_etf.record_player_open(trade_min, 10.0, pawn_id, true, hoodwink::OptionKind::Put, 110.0, 24.0, 5, 2500.0);
    ins_gang.record_player_open(trade_min, 10.0, yayo_id, true, hoodwink::OptionKind::Put, 30.0, 24.0, 5, 2500.0);
    hoodwink::MarketHeadlineEvent he_etf{pawn_id, hoodwink::kInvalidTicker, hoodwink::FeedCategory::Breaking, hoodwink::CatalystKind::Robbery, "Pawn heist", -12.0, true};
    hoodwink::MarketHeadlineEvent he_gang{yayo_id, hoodwink::kInvalidTicker, hoodwink::FeedCategory::Breaking, hoodwink::CatalystKind::Explosion, "Cartel hit", -12.0, true};
    const auto a_etf = ins_etf.process_headline(he_etf, mkt, 15.0);
    const auto a_gang = ins_gang.process_headline(he_gang, mkt, 15.0);
    expect(a_etf.is_insider_play && a_gang.is_insider_play, "both ETF and Gang Coin insider plays detected");
    expect(a_gang.heat_added > a_etf.heat_added * 2.0, "Gang Coin insider heat is significantly higher than camouflaged ETF heat");
}

void test_straddle_rejection_preserves_existing_call()
{
    using namespace hoodwink;
    OfflineBankAdapter bank(50000.0);
    HoodwinkEngine eng;
    eng.initialize(std::filesystem::path(HOODWINK_SOURCE_DIR) / "config", {}, &bank);
    const auto call = eng.execute_command(CmdBuyOption{"RON", OptionKind::Call, 80.0, 24.0, 3});
    expect(call.ok, "opened existing calls for straddle test");
    bank.set_balance(100.0); // Enough for the cheap call, insufficient for the deep ITM put.
    const double before_rejection = eng.portfolio().cash_available();
    const auto id = eng.market().catalog().find_id("RON");
    const auto volume = eng.market().state(id)->pending_trade_volume;
    const auto rejected = eng.execute_command(CmdBuyStraddle{"RON", 80.0, 24.0, 1, 91});
    const auto after = eng.snapshot();
    expect(!rejected.ok && rejected.client_order_id == 91 && after->option_positions.size() == 1 &&
               after->option_positions.front().id == call.position_id && after->option_positions.front().contracts == 3,
           "rejected straddle keeps the existing call position and echoes the client ID");
    expect(after->cash_available == before_rejection && after->trade_history.empty() &&
               eng.market().state(id)->pending_trade_volume == volume,
           "failed straddle leaves no cash movement, sell history or order flow");
    bank.set_balance(50000.0);
    const double before_purchase = eng.portfolio().cash_available();
    const auto accepted = eng.execute_command(CmdBuyStraddle{"RON", 80.0, 24.0, 1, 92});
    const auto filled = eng.snapshot();
    expect(accepted.ok && accepted.position_id == call.position_id && filled->option_positions.size() == 2 &&
               filled->option_positions.front().contracts == 4 && filled->option_positions.back().contracts == 1,
           "funded straddle merges the call and adds exactly one put");
    expect(std::abs(filled->cash_available - (before_purchase + accepted.cash_delta)) < 0.01,
           "combined straddle receipt matches the exact balance change");

    auto config = eng.config_copy();
    config.options.max_open_option_positions = 1;
    MarketEngine market;
    market.initialize(config, eng.market().catalog());
    PortfolioEngine portfolio;
    portfolio.initialize(config, &bank);
    const double cash = bank.get_balance();
    const auto no_room = portfolio.buy_straddle(market, id, 48.0, 24.0, 1, 0.0);
    expect(!no_room.combined.ok && portfolio.option_positions().empty() && bank.get_balance() == cash &&
               portfolio.next_id() == 1, "one slot cannot fund a two-slot straddle or consume IDs");
}

void test_limit_buy_execution_price()
{
    using namespace hoodwink;
    const auto bundle = load_config_bundle(std::filesystem::path(HOODWINK_SOURCE_DIR) / "config");
    MarketEngine market;
    market.initialize(bundle.config, bundle.market);
    const auto ron = bundle.market.find_id("RON");
    OfflineBankAdapter bank(50000.0);
    PortfolioEngine portfolio;
    portfolio.initialize(bundle.config, &bank);
    market.mutable_state(ron)->price = 50.0;
    expect(portfolio.place_pending_order(market, PendingOrderKind::ShareLimitBuy, ron, 0, 10, 50.0).ok,
           "placed a limit buy at spot");
    expect(portfolio.process_pending_orders(market, 0.04).empty() &&
               portfolio.pending_orders().size() == 1 && portfolio.share_positions().empty() &&
               bank.get_balance() == 50000.0,
           "spread above the limit leaves order and cash untouched");
    market.mutable_state(ron)->price = 49.0;
    const auto fills = portfolio.process_pending_orders(market, 0.04);
    expect(fills.size() == 1 && fills.front().result.ok && fills.front().result.fill_price == 49.49 &&
               portfolio.pending_orders().empty() && portfolio.cash_available() == 49505.10,
           "limit fills once at the better executable price when the market falls");
    bank.set_balance(100000000.0);
    portfolio.place_pending_order(market, PendingOrderKind::ShareLimitBuy, ron, 0, 1000000, 49.0);
    expect(portfolio.process_pending_orders(market).empty() && portfolio.pending_orders().size() == 1 &&
               bank.get_balance() == 100000000.0, "large-order slippage alone can prevent an above-limit fill");
    bank.set_balance(50000.0);

    HoodwinkEngine eng;
    eng.initialize(std::filesystem::path(HOODWINK_SOURCE_DIR) / "config", {}, &bank);
    eng.execute_command(CmdPlacePendingOrder{PendingOrderKind::ShareLimitBuy, "RON", 0, 1, 1000.0, 0});
    eng.tick(2.5);
    const auto& trades = eng.insider().recent_trades();
    expect(trades.size() == 1 && trades.front().symbol == "RON" && !trades.front().is_option,
           "a filled limit buy counts as a share purchase for insider tracking");
    bank.set_balance(0.0);
    eng.execute_command(CmdPlacePendingOrder{PendingOrderKind::ShareLimitBuy, "RON", 0, 100, 1000.0, 0});
    eng.tick(2.5);
    const auto snap = eng.snapshot();
    expect(snap->pending_orders.empty() && !snap->recent_alerts.empty() &&
               snap->recent_alerts.front().message.find("canceled") != std::string::npos && trades.size() == 1,
           "unfunded limit produces a cancellation alert instead of a phantom trade");
}

void test_counsel_payment()
{
    using namespace hoodwink;
    OfflineBankAdapter bank(75.0);
    HoodwinkEngine eng;
    expect(eng.initialize(std::filesystem::path(HOODWINK_SOURCE_DIR) / "config", {}, &bank),
           "engine initialized for counsel payment");
    eng.execute_command(CmdSetDebugFibHeat{50.0, true});
    expect(!eng.execute_command(CmdRetainFibCounsel{}).ok && bank.get_balance() == 75.0 &&
               eng.portfolio().realized_pnl_total() == 0.0, "rejected counsel never takes a partial payment");
    bank.set_balance(1499.0);
    expect(!eng.handle_fib_sms_reply(1) && bank.get_balance() == 1499.0 && eng.snapshot()->fib_heat == 50.0,
           "SMS counsel requires the full minimum fee");
    bank.set_balance(1500.0);
    expect(eng.handle_fib_sms_reply(1) && bank.get_balance() == 0.0 && eng.snapshot()->fib_heat == 20.0,
           "exact minimum pays counsel and cools heat once");
    eng.execute_command(CmdSetDebugFibHeat{0.0, true});
    bank.set_balance(50000.0);
    expect(!eng.handle_fib_sms_reply(1) && bank.get_balance() == 50000.0,
           "stale counsel reply cannot charge a clean ledger");
}

void test_one_shot_capped_bank_settlement()
{
    // Simulates GTA VI's BuckMe bank story cap ($1,000,000): verifies payouts credit
    // the full remaining room in ONE single transaction (no $50k drip chunks).
    class CappedBankAdapter final : public hoodwink::IBankAdapter {
    public:
        CappedBankAdapter(int64_t bal, int64_t cap) : balance_(bal), cap_(cap) {}
        bool available() const noexcept override { return true; }
        double get_balance() const noexcept override { return static_cast<double>(balance_); }
        bool debit(int64_t whole_dollars, std::string* err = nullptr) override
        {
            if (whole_dollars <= 0) return true;
            if (balance_ < whole_dollars) {
                if (err) *err = "Insufficient funds";
                return false;
            }
            balance_ -= whole_dollars;
            return true;
        }
        bool credit(int64_t whole_dollars, std::string* err = nullptr) override
        {
            if (whole_dollars <= 0) return true;
            if (balance_ + whole_dollars > cap_) {
                if (err) *err = "Bank cap exceeded";
                return false;
            }
            balance_ += whole_dollars;
            ++credit_calls;
            last_credit = whole_dollars;
            return true;
        }
        int64_t credit_up_to(int64_t whole_dollars, std::string* err = nullptr) override
        {
            if (whole_dollars <= 0) return 0;
            const int64_t room = std::max<int64_t>(0, cap_ - balance_);
            if (room <= 0) {
                if (err) *err = "Bank full";
                return 0;
            }
            const int64_t accepted = std::min(whole_dollars, room);
            balance_ += accepted;
            ++credit_calls;
            last_credit = accepted;
            return accepted;
        }

        int64_t balance_ = 0;
        int64_t cap_ = 1000000;
        int credit_calls = 0;
        int64_t last_credit = 0;
    };

    const auto cfg_dir = std::filesystem::path(HOODWINK_SOURCE_DIR) / "config";
    auto bundle = hoodwink::load_config_bundle(cfg_dir);
    hoodwink::MarketEngine mkt;
    mkt.initialize(bundle.config, bundle.market);

    CappedBankAdapter bank(950000, 1000000);
    hoodwink::PortfolioEngine pf;
    pf.initialize(bundle.config, &bank);

    const auto ron_id = bundle.market.find_id("RON");
    // Buy ~$300k worth of RON shares (balance drops from $950k to ~$650k), then jump price +100%
    // so selling yields ~$600k when bank room is ~$350k!
    const auto buy = pf.buy_shares(mkt, ron_id, 6000);
    expect(buy.ok, "bought 6000 RON shares on capped bank");
    const int64_t room_before_sell = bank.cap_ - bank.balance_;
    expect(room_before_sell > 150000, "bank has >$150k room before cashout");

    mkt.mutable_state(ron_id)->price *= 2.0;
    bank.credit_calls = 0;
    const auto sell = pf.sell_shares(mkt, ron_id, 6000);
    expect(sell.ok, "sold 6000 RON shares for large profit");
    expect(bank.credit_calls == 1, "one single credit_up_to call filled entire bank room (no $50k chunks)");
    expect(bank.balance_ == bank.cap_, "bank immediately filled to exact cap in one shot");
    expect(bank.last_credit == room_before_sell, "single deposit matched exact remaining room");
    expect(pf.pending_credit_usd() > 100000.0, "only true over-cap excess remained in pending_credit_usd");

    // Calling flush while full makes zero partial drips
    bank.credit_calls = 0;
    expect(!pf.flush_pending_settlements(), "flush is a clean no-op when bank is at cap");
    expect(bank.credit_calls == 0, "no wasted credit retries when full");

    // Free $180,000 of room -> next flush settles the full $180,000 (or all remaining) in ONE shot!
    const int64_t pending_before = static_cast<int64_t>(std::floor(pf.pending_credit_usd()));
    expect(bank.debit(180000), "freed $180k bank room");
    const int64_t expected_flush = std::min<int64_t>(pending_before, 180000);
    expect(pf.flush_pending_settlements(), "flush settled opened room");
    expect(bank.credit_calls == 1 && bank.last_credit == expected_flush,
           "flush settled full available room in one single transaction");
}

} // namespace

int main()
{
    test_exploit_fixes_and_pricing_invariants();
    test_json_surrogates_50k_persistence_and_pause_freeze();
    test_second_rebound_arc_and_poi_coverage();
    test_resting_orders_roll_calendar_and_analytics();
    test_gangs_etfs_straddle_dividends_and_macro_arcs();
    test_one_shot_capped_bank_settlement();
    test_limit_buy_execution_price();
    test_straddle_rejection_preserves_existing_call();
    test_counsel_payment();
    if (g_failures > 0) {
        std::fprintf(stderr, "audit_regression_tests: %d failure(s)\n", g_failures);
        return EXIT_FAILURE;
    }
    std::printf("audit_regression_tests: ALL PASSED\n");
    return EXIT_SUCCESS;
}
