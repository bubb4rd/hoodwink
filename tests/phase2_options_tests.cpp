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

void test_covered_call_collateral_and_buy_to_close()
{
    hoodwink::OfflineBankAdapter bank(25000.0);
    hoodwink::HoodwinkEngine engine;
    const auto cfg_dir = std::filesystem::path(HOODWINK_SOURCE_DIR) / "config";
    expect(engine.initialize(cfg_dir, {}, &bank), "engine initialized with Phase-2 enabled");
    expect(engine.snapshot()->phase2_writing_enabled, "UiSnapshot reports phase2_writing_enabled");

    // Trying to write a Covered Call without shares must fail cleanly.
    const auto fail_no_shares = engine.execute_command(
        hoodwink::CmdSellCoveredCall{"RON", 52.0, 24.0, 1});
    expect(!fail_no_shares.ok, "Covered Call rejected when player holds 0 shares");

    // Buy 200 shares of RON -> allows up to 2 Covered Calls.
    const auto buy_sh = engine.execute_command(hoodwink::CmdBuyShares{"RON", 200});
    expect(buy_sh.ok, "bought 200 shares of RON");
    expect(engine.snapshot()->share_positions[0].max_covered_calls == 2,
           "200 unlocked shares enable 2 Covered Call contracts");

    const double cash_before_cc = engine.portfolio().cash_available();
    const auto sell_cc = engine.execute_command(
        hoodwink::CmdSellCoveredCall{"RON", 52.0, 24.0, 1});
    expect(sell_cc.ok && sell_cc.position_id > 0 && sell_cc.cash_delta > 0.0,
           "wrote 1x RON $52 Covered Call and collected upfront premium");
    expect(engine.portfolio().cash_available() > cash_before_cc,
           "Covered Call premium credited to BuckMe immediately");

    const auto snap = engine.snapshot();
    expect(snap->share_positions[0].locked_for_calls == 100 &&
               snap->share_positions[0].unlocked_quantity == 100 &&
               snap->share_positions[0].max_covered_calls == 1,
           "100 shares locked as Covered Call collateral, 100 remain unlocked");
    expect(snap->option_positions.size() == 1 &&
               snap->option_positions[0].side == hoodwink::OptionSide::ShortCovered &&
               snap->option_positions[0].greeks.theta > 0.0 &&
               snap->option_positions[0].greeks.delta < 0.0,
           "short Covered Call exposes positive Theta and negative Delta");

    // Selling all shares can only liquidate the 100 unlocked shares!
    const auto sell_unlocked = engine.execute_command(hoodwink::CmdSellShares{"RON", 0});
    expect(sell_unlocked.ok, "sold 100 unlocked shares");
    expect(engine.portfolio().share_positions()[0].quantity == 100 &&
               engine.portfolio().share_positions()[0].locked_for_calls == 100,
           "100 collateralized shares remain protected");

    const auto sell_locked_fail = engine.execute_command(hoodwink::CmdSellShares{"RON", 10});
    expect(!sell_locked_fail.ok, "cannot sell shares locked as Covered Call collateral");

    // Crash RON -> Covered Call drops in value -> Buy-to-Close for profit & unlock shares!
    const auto sab = engine.execute_command(
        hoodwink::CmdTriggerDebugSabotage{"RON", 0.14, "Covered Call test drop"});
    expect(sab.ok, "triggered drop");

    const auto btc = engine.execute_command(hoodwink::CmdCloseOption{sell_cc.position_id, 0});
    expect(btc.ok && btc.realized_pnl > 0.0, "Buy-to-Close on Covered Call banked positive profit");
    expect(engine.portfolio().option_positions().empty(), "short Covered Call removed after Buy-to-Close");
    expect(engine.portfolio().share_positions()[0].locked_for_calls == 0,
           "100 shares unlocked cleanly after Buy-to-Close");
}

void test_covered_call_itm_physical_assignment()
{
    hoodwink::OfflineBankAdapter bank(25000.0);
    hoodwink::HoodwinkEngine engine;
    const auto cfg_dir = std::filesystem::path(HOODWINK_SOURCE_DIR) / "config";
    expect(engine.initialize(cfg_dir, {}, &bank), "engine initialized");

    expect(engine.execute_command(hoodwink::CmdBuyShares{"RON", 100}).ok, "bought 100 shares of RON");
    // Write a deep ITM 6H Covered Call at $42 strike so it expires ITM and gets called away!
    const auto sell_cc = engine.execute_command(
        hoodwink::CmdSellCoveredCall{"RON", 42.0, 6.0, 1});
    expect(sell_cc.ok, "wrote 1x 6H ITM Covered Call at $42");

    const double cash_before_exp = engine.portfolio().cash_available();

    // Advance 7 in-game hours to expire the Covered Call.
    hoodwink::WorldObservation obs{};
    obs.game_ready = true;
    obs.real_seconds = 1.0;
    obs.game_minutes = engine.market().game_minutes();
    engine.tick(1.0, &obs);
    for (int i = 0; i < 14; ++i) {
        obs.real_seconds += 3.0;
        obs.game_minutes += 35.0;
        engine.tick(3.0, &obs);
    }

    expect(engine.portfolio().option_positions().empty(), "expired Covered Call cleared");
    expect(engine.portfolio().share_positions().empty(), "100 RON shares called away on ITM Covered Call expiry");
    expect(std::abs((engine.portfolio().cash_available() - cash_before_exp) - 4200.0) < 1.5,
           "received $4,200 strike proceeds into BuckMe on Covered Call assignment");

    bool saw_assigned_call = false;
    for (const auto& rec : engine.portfolio().trade_history()) {
        if (rec.reason == "assigned_call" && rec.option_side == hoodwink::OptionSide::ShortCovered)
            saw_assigned_call = true;
    }
    expect(saw_assigned_call, "trade history recorded assigned_call");
}

void test_csp_rebound_harvest_and_wheel_assignment()
{
    hoodwink::OfflineBankAdapter bank(35000.0);
    hoodwink::HoodwinkEngine engine;
    const auto cfg_dir = std::filesystem::path(HOODWINK_SOURCE_DIR) / "config";
    expect(engine.initialize(cfg_dir, {}, &bank), "engine initialized");

    // Step 1: Sabotage RON so price drops AND IV surges -> ideal Cash-Secured Put setup!
    expect(engine.execute_command(
               hoodwink::CmdTriggerDebugSabotage{"RON", 0.16, "RON depot blast for CSP IV harvest"})
               .ok,
           "sabotaged RON to spike IV");

    const double spot_dip = engine.market().state(engine.market().catalog().find_id("RON"))->price;
    const double put_strike = std::floor(spot_dip * 0.94); // OTM Cash-Secured Put
    const double equity_before = engine.portfolio().total_equity(engine.market());

    const auto sell_csp = engine.execute_command(
        hoodwink::CmdSellCashSecuredPut{"RON", put_strike, 24.0, 2});
    expect(sell_csp.ok && sell_csp.position_id > 0, "wrote 2x Cash-Secured Puts at peak IV");

    const double expected_collateral = put_strike * 100.0 * 2.0;
    const double premium_collected = sell_csp.fill_price * 2.0;
    expect(std::abs(engine.portfolio().locked_collateral_usd() - expected_collateral) < 0.05,
           "exact strike collateral escrowed for Cash-Secured Puts");
    expect(premium_collected > 100.0, "collected meaningful premium selling elevated IV");

    const double equity_after_open = engine.portfolio().total_equity(engine.market());
    // Equity only shifts by the small bid/ask spread + slippage at open (no phantom gain/loss!)
    expect(std::abs(equity_after_open - equity_before) < premium_collected * 0.35 + 10.0,
           "total equity conserved across Cash-Secured Put escrow open");

    // Verify CSP Greeks show bullish positive Delta, positive Theta, and negative Vega!
    const auto snap_csp = engine.snapshot();
    expect(snap_csp->option_positions.size() == 1 &&
               snap_csp->option_positions[0].side == hoodwink::OptionSide::ShortCashSecured &&
               snap_csp->option_positions[0].greeks.delta > 0.0 &&
               snap_csp->option_positions[0].greeks.theta > 0.0 &&
               snap_csp->option_positions[0].greeks.vega < 0.0,
           "Cash-Secured Put exposes positive Delta, positive Theta, and negative Vega");

    // Step 2: Ride the Rebound -> price heals & IV crushes -> CSP prints big profit!
    expect(engine.execute_command(hoodwink::CmdTriggerDebugRebound{0.82}).ok, "rebound pulse");
    const auto snap_rebound = engine.snapshot();
    expect(snap_rebound->option_positions[0].unrealized_pnl > 50.0,
           "Cash-Secured Put gained strong unrealized profit as RON rebounded & IV crushed");

    // Step 3: Partial Buy-to-Close 1 contract, then let 2nd contract expire OTM!
    const auto close_one = engine.execute_command(hoodwink::CmdCloseOption{sell_csp.position_id, 1});
    expect(close_one.ok && close_one.realized_pnl > 25.0, "partial Buy-to-Close banked rebound profit");
    expect(std::abs(engine.portfolio().locked_collateral_usd() - (put_strike * 100.0)) < 0.05,
           "half collateral released on partial CSP Buy-to-Close");

    // Advance 25 in-game hours to let remaining OTM CSP expire worthless and release collateral.
    hoodwink::WorldObservation obs{};
    obs.game_ready = true;
    obs.real_seconds = 1.0;
    obs.game_minutes = engine.market().game_minutes();
    engine.tick(1.0, &obs);
    for (int i = 0; i < 40; ++i) {
        obs.real_seconds += 3.0;
        obs.game_minutes += 40.0;
        engine.tick(3.0, &obs);
    }
    expect(engine.portfolio().option_positions().empty(), "OTM CSP expired cleanly");
    expect(engine.portfolio().locked_collateral_usd() < 0.01, "full CSP collateral released back to BuckMe");

    // Step 4: Test ITM Cash-Secured Put physical assignment -> Full "Wheel" into Covered Call!
    const double cur_spot = engine.market().state(engine.market().catalog().find_id("RON"))->price;
    const double deep_itm_strike = std::ceil(cur_spot + 12.0);
    const auto sell_itm_csp = engine.execute_command(
        hoodwink::CmdSellCashSecuredPut{"RON", deep_itm_strike, 6.0, 1});
    expect(sell_itm_csp.ok, "wrote 1x 6H ITM Cash-Secured Put");

    for (int i = 0; i < 14; ++i) {
        obs.real_seconds += 3.0;
        obs.game_minutes += 35.0;
        engine.tick(3.0, &obs);
    }

    expect(engine.portfolio().option_positions().empty(), "ITM CSP expired");
    expect(engine.portfolio().locked_collateral_usd() < 0.01, "escrowed cash converted to assigned shares");
    expect(engine.portfolio().share_positions().size() == 1 &&
               engine.portfolio().share_positions()[0].quantity == 100 &&
               std::abs(engine.portfolio().share_positions()[0].avg_cost - deep_itm_strike) < 0.02,
           "ITM Cash-Secured Put physically assigned 100 RON shares at strike price");

    // Complete "The Wheel": immediately write a Covered Call on the newly assigned shares!
    const auto wheel_cc = engine.execute_command(
        hoodwink::CmdSellCoveredCall{"RON", deep_itm_strike + 4.0, 24.0, 1});
    expect(wheel_cc.ok, "Wheel transition: wrote Covered Call immediately against CSP-assigned shares");
}

void test_phase2_json_commands_and_persistence_roundtrip()
{
    const auto cfg_dir = std::filesystem::path(HOODWINK_SOURCE_DIR) / "config";
    const auto tmp_dir = std::filesystem::temp_directory_path() / "hoodwink_phase2_test";
    std::filesystem::create_directories(tmp_dir);
    const auto save_file = tmp_dir / "phase2_save.json";
    std::error_code ec;
    std::filesystem::remove(save_file, ec);

    double saved_cash = 0.0;
    double saved_collateral = 0.0;

    {
        hoodwink::OfflineBankAdapter bank(40000.0);
        hoodwink::HoodwinkEngine eng;
        expect(eng.initialize(cfg_dir, save_file, &bank), "phase2 session 1 initialized");

        std::string err;
        expect(eng.enqueue_command_json(R"({"op":"buy_shares","symbol":"RON","quantity":100})", &err),
               "queued buy_shares");
        expect(eng.enqueue_command_json(
                   R"({"op":"sell_covered_call","symbol":"RON","strike":52,"expiry_hours":24,"contracts":1})", &err),
               "parsed sell_covered_call JSON");
        expect(eng.enqueue_command_json(
                   R"({"op":"sell_cash_secured_put","symbol":"LTD","strike":58,"expiry_hours":24,"contracts":1})", &err),
               "parsed sell_cash_secured_put JSON");
        expect(eng.enqueue_command_json(
                   R"({"op":"write_option","side":"CASH_SECURED_PUT","symbol":"BSH","strike":28,"expiry_hours":24,"contracts":1})", &err),
               "parsed unified write_option JSON alias");

        eng.tick(2.5, nullptr);

        const auto snap = eng.snapshot();
        expect(snap->option_positions.size() == 3, "all 3 short option positions opened via JSON bridge");
        expect(snap->share_positions[0].locked_for_calls == 100, "RON shares locked for Covered Call");
        expect(snap->locked_collateral_usd > 8000.0, "locked_collateral_usd tracks LTD + BSH CSP escrow");

        // Verify JSON serialization exposes Phase-2 fields cleanly
        const auto j = hoodwink::snapshot_to_json(*snap);
        expect(j.get_number("locked_collateral_usd", 0.0) > 8000.0,
               "snapshot JSON includes locked_collateral_usd");
        expect(j.get_bool("phase2_writing_enabled", false),
               "snapshot JSON includes phase2_writing_enabled");

        saved_cash = bank.get_balance();
        saved_collateral = snap->locked_collateral_usd;
        expect(eng.save_now(&err), "saved Phase-2 state atomically");
        eng.shutdown();
    }

    {
        hoodwink::OfflineBankAdapter bank(saved_cash);
        hoodwink::HoodwinkEngine eng;
        expect(eng.initialize(cfg_dir, save_file, &bank), "phase2 session 2 reloaded state");

        const auto snap = eng.snapshot();
        expect(snap->option_positions.size() == 3, "all 3 short positions restored from save");
        expect(snap->share_positions.size() == 1 && snap->share_positions[0].locked_for_calls == 100,
               "locked_for_calls preserved across save/reload");
        expect(std::abs(snap->locked_collateral_usd - saved_collateral) < 0.05,
               "locked_collateral_usd preserved identically across save/reload");
        eng.shutdown();
    }

    std::filesystem::remove_all(tmp_dir, ec);
}

} // namespace

int main()
{
    test_covered_call_collateral_and_buy_to_close();
    test_covered_call_itm_physical_assignment();
    test_csp_rebound_harvest_and_wheel_assignment();
    test_phase2_json_commands_and_persistence_roundtrip();
    if (g_failures > 0) {
        std::fprintf(stderr, "phase2_options_tests: %d failure(s)\n", g_failures);
        return EXIT_FAILURE;
    }
    std::printf("phase2_options_tests: ALL PASSED\n");
    return EXIT_SUCCESS;
}
