#include "hoodwink/engine.hpp"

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

void test_full_insider_crash_and_ride_back_up_loop()
{
    hoodwink::OfflineBankAdapter bank(30000.0);
    hoodwink::HoodwinkEngine engine;

    const std::filesystem::path cfg_dir = std::filesystem::path(HOODWINK_SOURCE_DIR) / "config";
    expect(engine.initialize(cfg_dir, {}, &bank), "engine initializes cleanly with config bundle");

    const auto snap0 = engine.snapshot();
    expect(snap0 != nullptr && snap0->tickers.size() == 61, "all 61 Leonida-grounded tickers (51 equities + 5 crypto + 5 ETFs) loaded");
    expect(std::abs(snap0->cash_available - 30000.0) < 1.0, "starting BuckMe balance matches");

    // -------------------------------------------------------------------------
    // Step 1: Scout $RON option chain while calm & buy OTM Puts + Rival $LTD Calls!
    // -------------------------------------------------------------------------
    const auto ron_chain = engine.option_chain("RON", hoodwink::OptionKind::Put, 24.0, 3);
    expect(ron_chain.strikes.size() == 7, "RON option chain returns 7 strikes");

    // Pick a strike slightly below spot (1 step OTM Put)
    const double put_strike = ron_chain.strikes[2].strike;
    const auto buy_puts = engine.execute_command(
        hoodwink::CmdBuyOption{"RON", hoodwink::OptionKind::Put, put_strike, 24.0, 12});
    expect(buy_puts.ok && buy_puts.position_id > 0, "bought 12x RON OTM Puts");

    const auto ltd_chain = engine.option_chain("LTD", hoodwink::OptionKind::Call, 24.0, 3);
    const double call_strike = ltd_chain.strikes[4].strike;
    const auto buy_rival_calls = engine.execute_command(
        hoodwink::CmdBuyOption{"LTD", hoodwink::OptionKind::Call, call_strike, 24.0, 3});
    expect(buy_rival_calls.ok && buy_rival_calls.position_id > 0, "bought 3x rival LTD Calls");

    // Verify Unusual Options Activity post landed in X Feed if notional >= threshold
    bool saw_unusual = false;
    for (const auto& p : engine.insider().feed()) {
        if (p.category == hoodwink::FeedCategory::UnusualFlow && p.primary_symbol == "RON")
            saw_unusual = true;
    }
    expect(saw_unusual, "large pre-crime RON Put sweep posted to @ViceOptionsFlow");

    // -------------------------------------------------------------------------
    // Step 2: Execute world sabotage -> Blow up RON Gas - Balsero West (1.0.2.1)!
    // -------------------------------------------------------------------------
    hoodwink::WorldObservation obs{};
    obs.game_ready = true;
    obs.real_seconds = 1.0;
    obs.game_minutes = 540.0;
    obs.player_pos = {-2759.0f, 916.8f, 5.2f}; // Verified 1.0.2.1 RON Gas - Balsero West
    engine.tick(1.0, &obs); // prime detector baseline

    obs.real_seconds = 5.0;
    obs.game_minutes = 541.0;
    obs.explosion_near_player = true;
    engine.tick(4.0, &obs);

    // Advance past news delay & shock delivery ticks (~60 real seconds)
    obs.explosion_near_player = false;
    for (int i = 0; i < 30; ++i) {
        obs.real_seconds += 3.0;
        obs.game_minutes += 2.0;
        engine.tick(3.0, &obs);
    }

    const auto snap_post_crash = engine.snapshot();
    expect(snap_post_crash->fib_heat > 10.0, "FIB Insider Engine detected pre-crime positioning and raised heat");

    bool saw_fib_post = false;
    for (const auto& p : snap_post_crash->feed) {
        if (p.category == hoodwink::FeedCategory::FibWatch && p.primary_symbol == "RON")
            saw_fib_post = true;
    }
    expect(saw_fib_post, "X Feed received @FIBMarketWatch insider post");

    // Find RON Put position and verify huge profit!
    double put_pnl = -999999.0;
    for (const auto& op : snap_post_crash->option_positions) {
        if (op.id == buy_puts.position_id)
            put_pnl = op.unrealized_pnl;
    }
    expect(put_pnl > 1000.0, "RON OTM Puts printed big unrealized profit after depot explosion");

    // -------------------------------------------------------------------------
    // Step 3: Sell-to-Close Puts & Rival Calls, then flip LONG for the Rebound!
    // -------------------------------------------------------------------------
    const auto close_puts = engine.execute_command(hoodwink::CmdCloseOption{buy_puts.position_id, 0});
    expect(close_puts.ok && close_puts.realized_pnl > 1000.0, "closed RON Puts for massive realized profit");

    const auto close_ltd = engine.execute_command(hoodwink::CmdCloseOption{buy_rival_calls.position_id, 0});
    expect(close_ltd.ok, "closed rival LTD Calls cleanly");

    // Verify RON is flagged as a rebound opportunity in UiSnapshot!
    bool ron_rebound_flag = false;
    double ron_dip_price = 0.0;
    for (const auto& t : engine.snapshot()->tickers) {
        if (t.symbol == "RON") {
            ron_rebound_flag = t.rebound_opportunity;
            ron_dip_price = t.price;
        }
    }
    expect(ron_rebound_flag, "UiSnapshot flags disrupted RON as a rebound_opportunity");

    // Buy the dip: both Dip Shares AND Rebound Calls on $RON!
    const auto dip_shares = engine.execute_command(hoodwink::CmdBuyShares{"RON", 100});
    expect(dip_shares.ok, "bought 100 dip shares of RON");

    const auto rebound_chain = engine.option_chain("RON", hoodwink::OptionKind::Call, 72.0, 3);
    const double rebound_call_k = rebound_chain.strikes[3].strike; // ATM Call
    const auto dip_calls = engine.execute_command(
        hoodwink::CmdBuyOption{"RON", hoodwink::OptionKind::Call, rebound_call_k, 72.0, 4});
    expect(dip_calls.ok, "bought 4x RON Rebound Calls");

    // -------------------------------------------------------------------------
    // Step 4: Ride the Rebound back up!
    // -------------------------------------------------------------------------
    const auto reb = engine.execute_command(hoodwink::CmdTriggerDebugRebound{0.80});
    expect(reb.ok, "rebound recovery pulse succeeded");

    double ron_rebounded_price = 0.0;
    for (const auto& t : engine.snapshot()->tickers) {
        if (t.symbol == "RON")
            ron_rebounded_price = t.price;
    }
    expect(ron_rebounded_price > ron_dip_price * 1.07, "RON bounced strongly on recovery");

    const auto sell_dip_shares = engine.execute_command(hoodwink::CmdSellShares{"RON", 0});
    const auto sell_dip_calls = engine.execute_command(hoodwink::CmdCloseOption{dip_calls.position_id, 0});
    expect(sell_dip_shares.ok && sell_dip_shares.realized_pnl > 200.0, "dip shares banked positive rebound profit");
    expect(sell_dip_calls.ok && sell_dip_calls.realized_pnl > 200.0, "rebound Calls banked positive rebound profit");

    const double final_cash = engine.portfolio().cash_available();
    expect(final_cash > 32000.0, "two-way insider crash + rebound play grew bankroll significantly");
    std::printf("[INFO] Full crash-and-rebound run: $30,000 -> $%.2f (realized P&L %+.2f, FIB heat %.1f)\n",
                final_cash, engine.portfolio().realized_pnl_total(), engine.insider().fib_heat());
}

void test_option_expiry_auto_cash_settlement()
{
    hoodwink::OfflineBankAdapter bank(20000.0);
    hoodwink::HoodwinkEngine engine;
    engine.initialize({}, {}, &bank);

    // Buy a deep ITM 6H Call on RON so it settles ITM at expiry.
    const auto buy = engine.execute_command(
        hoodwink::CmdBuyOption{"RON", hoodwink::OptionKind::Call, 40.0, 6.0, 1});
    expect(buy.ok, "bought 6H ITM call");
    const double cash_after_buy = engine.portfolio().cash_available();

    // Advance 7 in-game hours via world clock ticks.
    hoodwink::WorldObservation obs{};
    obs.game_ready = true;
    obs.real_seconds = 1.0;
    obs.game_minutes = engine.market().game_minutes();
    engine.tick(1.0, &obs);

    for (int i = 0; i < 14; ++i) {
        obs.real_seconds += 3.0;
        obs.game_minutes += 35.0; // 490 game minutes > 360 min (6H)
        engine.tick(3.0, &obs);
    }

    expect(engine.portfolio().option_positions().empty(), "expired option cleared automatically");
    expect(engine.portfolio().cash_available() > cash_after_buy + 300.0,
           "ITM option automatically cash-settled into BuckMe");
}

} // namespace

int main()
{
    test_full_insider_crash_and_ride_back_up_loop();
    test_option_expiry_auto_cash_settlement();
    if (g_failures > 0) {
        std::fprintf(stderr, "insider_loop_tests: %d failure(s)\n", g_failures);
        return EXIT_FAILURE;
    }
    std::printf("insider_loop_tests: ALL PASSED\n");
    return EXIT_SUCCESS;
}
