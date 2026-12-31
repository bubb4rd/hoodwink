#include "hoodwink/engine.hpp"
#include "hoodwink/json_lite.hpp"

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

void test_save_reload_and_ui_json_bridge()
{
    const auto cfg_dir = std::filesystem::path(HOODWINK_SOURCE_DIR) / "config";
    const auto tmp_dir = std::filesystem::temp_directory_path() / "hoodwink_test_run";
    std::filesystem::create_directories(tmp_dir);
    const auto save_file = tmp_dir / "test_save.json";
    const auto snap_file = tmp_dir / "test_snap.json";
    std::error_code ec;
    std::filesystem::remove(save_file, ec);
    std::filesystem::remove(snap_file, ec);

    double saved_cash = 0.0;
    double saved_ron_px = 0.0;

    // Session 1: trade via JSON UiCommand bridge, sabotage, save.
    {
        hoodwink::OfflineBankAdapter bank(25000.0);
        hoodwink::HoodwinkEngine eng;
        expect(eng.initialize(cfg_dir, save_file, &bank), "session 1 initialized");

        std::string err;
        expect(eng.enqueue_command_json(R"({"op":"buy_shares","symbol":"LTD","quantity":20})", &err),
               "parsed buy_shares JSON command");
        expect(eng.enqueue_command_json(
                   R"({"op":"buy_option","symbol":"RON","kind":"PUT","strike":46,"expiry_hours":24,"contracts":3})", &err),
               "parsed buy_option JSON command");
        expect(eng.enqueue_command_json(
                   R"({"op":"debug_sabotage","symbol":"RON","drop_fraction":0.14,"label":"Depot test"})", &err),
               "parsed debug_sabotage JSON command");

        eng.tick(2.5, nullptr);

        const auto snap = eng.snapshot();
        expect(snap != nullptr && snap->share_positions.size() == 1 && snap->option_positions.size() == 1,
               "snapshot reflects open shares and options");

        // Verify JSON snapshot export round-trips cleanly
        expect(eng.export_snapshot_json(snap_file, &err), "exported snapshot JSON atomically");
        auto parsed_snap = hoodwink::JsonValue::load_file(snap_file, &err);
        expect(parsed_snap.has_value() && parsed_snap->get_number("total_equity", 0.0) > 10000.0,
               "exported snapshot JSON parses cleanly");

        saved_cash = bank.get_balance();
        saved_ron_px = eng.market().state(eng.market().catalog().find_id("RON"))->price;
        expect(eng.save_now(&err), "saved full Hoodwink state atomically");
        eng.shutdown();
    }

    // Session 2: reload from save_file and verify exact continuity!
    {
        hoodwink::OfflineBankAdapter bank(saved_cash);
        hoodwink::HoodwinkEngine eng;
        expect(eng.initialize(cfg_dir, save_file, &bank), "session 2 loaded saved state");

        const auto snap = eng.snapshot();
        expect(snap->share_positions.size() == 1 && snap->share_positions[0].symbol == "LTD" &&
                   snap->share_positions[0].quantity == 20,
               "reloaded share position matches");
        expect(snap->option_positions.size() == 1 && snap->option_positions[0].symbol == "RON" &&
                   snap->option_positions[0].contracts == 3,
               "reloaded option position matches");
        const double reloaded_ron = eng.market().state(eng.market().catalog().find_id("RON"))->price;
        expect(std::abs(reloaded_ron - saved_ron_px) < 0.02, "reloaded ticker price matches saved state");
        expect(eng.insider().fib_heat() > 5.0, "reloaded FIB heat preserved across restart");
        eng.shutdown();
    }

    std::filesystem::remove_all(tmp_dir, ec);
}

} // namespace

int main()
{
    test_save_reload_and_ui_json_bridge();
    if (g_failures > 0) {
        std::fprintf(stderr, "persistence_ui_tests: %d failure(s)\n", g_failures);
        return EXIT_FAILURE;
    }
    std::printf("persistence_ui_tests: ALL PASSED\n");
    return EXIT_SUCCESS;
}
