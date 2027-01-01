#include "hoodwink/engine.hpp"
#include "hoodwink/world_events.hpp"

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

void test_gta6_1021_model_hash64_verification()
{
    // Verify Hoodwink's model_hash64 matches binary-verified GTA VI 1.0.2.1 MM3-64 hashes bit-for-bit!
    expect(hoodwink::model_hash64("stockade") == 0xBD6121AD56729DC4ULL, "stockade MM3-64 hash matches 1.0.2.1");
    expect(hoodwink::model_hash64("STOCKADE") == 0xBD6121AD56729DC4ULL, "model_hash64 is case-insensitive");
    expect(hoodwink::model_hash64("trailerfuel") == 0x4B07DB8965F39AB4ULL, "trailerfuel MM3-64 hash matches 1.0.2.1");
    expect(hoodwink::model_hash64("boxville") == 0xEFBDE46D13A6E565ULL, "boxville MM3-64 hash matches 1.0.2.1");
    expect(hoodwink::model_hash64("tempesta") == 0xC5DFEB180225A12AULL, "tempesta MM3-64 hash matches 1.0.2.1");
    expect(hoodwink::model_hash64("raiden") == 0xF2126B1FE8E6E83CULL, "raiden MM3-64 hash matches 1.0.2.1");
    expect(hoodwink::model_hash64("jet") == 0x719E595BD68E4625ULL, "jet MM3-64 hash matches 1.0.2.1");
    expect(hoodwink::model_hash64("dominator") == 0x01A1AE9AB2380F78ULL, "dominator MM3-64 hash matches 1.0.2.1");
    expect(hoodwink::model_hash64("taco") == 0x17CBD2686317A450ULL, "taco MM3-64 hash matches 1.0.2.1");
    expect(hoodwink::model_hash64("mobilityscooter") == 0x3CBD42C50F146E14ULL, "mobilityscooter MM3-64 hash matches 1.0.2.1");
}

void test_vehicle_wreck_and_hijack_detection()
{
    const auto cfg_dir = std::filesystem::path(HOODWINK_SOURCE_DIR) / "config";
    auto bundle = hoodwink::load_config_bundle(cfg_dir);
    expect(bundle.catalysts.vehicle_groups.size() >= 12, "all 12 verified 1.0.2.1 vehicle fleet groups loaded");
    expect(bundle.catalysts.poi_anchors.size() >= 80, "expanded Leonida 1.0.2.1 POI catalog loaded");
    expect(bundle.catalysts.region_affinities.size() >= 8, "Leonida region bounding boxes loaded");

    hoodwink::WorldEventDetector det;
    det.initialize(bundle.config, bundle.market, bundle.catalysts);

    // Frame 1: Observe real GTA VI 1.0.2.1 64-bit MM3-64 vehicle models (trailerfuel, stockade, mobilityscooter)
    hoodwink::WorldObservation obs{};
    obs.game_ready = true;
    obs.real_seconds = 1.0;
    obs.player_pos = {-1102.2f, 789.8f, 4.4f}; // Vice City Central Coast
    obs.nearby_vehicles = {
        {101, 0x4B07DB8965F39AB4ULL, {-1090.0f, 790.0f, 4.4f}, 1000, false, false, false, true}, // trailerfuel
        {202, 0xBD6121AD56729DC4ULL, {-1080.0f, 790.0f, 4.4f}, 1000, false, false, false, true}, // stockade
        {303, 0x3CBD42C50F146E14ULL, {-1075.0f, 790.0f, 4.4f}, 1000, false, false, false, true}, // mobilityscooter
    };
    expect(det.process(obs).empty(), "initial observation establishes baseline with zero false positives");

    // Frame 2: Fuel trailer explodes, player hijacks Stockade, and wrecks a Scooter Bros mobilityscooter!
    obs.real_seconds = 3.0;
    obs.nearby_vehicles[0].is_dead = true;
    obs.nearby_vehicles[0].health = 0;
    obs.nearby_vehicles[1].player_driving = true;
    obs.nearby_vehicles[1].had_npc_driver = false;
    obs.nearby_vehicles[2].is_on_fire = true;

    const auto hits = det.process(obs);
    expect(hits.size() == 3, "detected fuel trailer wreck, armored Stockade hijack, and mobilityscooter wreck");

    bool saw_ron_wreck = false;
    bool saw_grp_hijack = false;
    bool saw_sco_wreck = false;
    for (const auto& h : hits) {
        if (h.ticker == bundle.market.find_id("RON") && h.kind == hoodwink::CatalystKind::VehicleWreck)
            saw_ron_wreck = true;
        if (h.ticker == bundle.market.find_id("GRP") && h.kind == hoodwink::CatalystKind::VehicleHijack)
            saw_grp_hijack = true;
        if (h.ticker == bundle.market.find_id("SCO") && h.kind == hoodwink::CatalystKind::VehicleWreck)
            saw_sco_wreck = true;
    }
    expect(saw_ron_wreck, "1.0.2.1 trailerfuel wreck attributed to $RON");
    expect(saw_grp_hijack, "1.0.2.1 stockade hijack attributed to $GRP");
    expect(saw_sco_wreck, "1.0.2.1 mobilityscooter wreck attributed to $SCO");

    // Frame 3: Same wrecked/hijacked vehicles must NOT double-trigger!
    obs.real_seconds = 5.0;
    expect(det.process(obs).empty(), "already-reported vehicle events do not double fire");
}

void test_leonida_poi_region_robbery_pursuit_and_storm()
{
    const auto cfg_dir = std::filesystem::path(HOODWINK_SOURCE_DIR) / "config";
    auto bundle = hoodwink::load_config_bundle(cfg_dir);

    hoodwink::WorldEventDetector det;
    det.initialize(bundle.config, bundle.market, bundle.catalysts);

    // Baseline near verified 1.0.2.1 Fleeca Bank - Downtown Vice (-722.7, -179.6, 3.1)
    hoodwink::WorldObservation obs{};
    obs.game_ready = true;
    obs.real_seconds = 1.0;
    obs.player_pos = {-722.7f, -179.6f, 3.1f};
    obs.wallet_valid = true;
    obs.wallet_cash_usd = 500;
    obs.wanted_level = 0;
    det.process(obs);

    // Robbery cash gain + wanted star near Fleeca Downtown!
    obs.real_seconds = 4.0;
    obs.wallet_cash_usd = 4200; // +$3,700 loot haul
    obs.wanted_level = 3;
    obs.law_incident_active = true;
    const auto rob_hits = det.process(obs);
    expect(rob_hits.size() == 1, "robbery near 1.0.2.1 Fleeca Downtown detected");
    expect(rob_hits[0].ticker == bundle.market.find_id("FLC") &&
               rob_hits[0].kind == hoodwink::CatalystKind::Robbery &&
               rob_hits[0].signed_return_impact < -0.10,
           "Fleeca Downtown robbery produced strong negative shock on $FLC");

    // Test Tier-3 Leonida region bounding-box fallback (Port Gellhorn industrial area, no POI within radius, zone_hash == 0)
    obs.real_seconds = 20.0;
    obs.player_pos = {-7000.0f, 4100.0f, 12.0f}; // Inside Port Gellhorn Industrial Belt region box
    obs.current_zone_hash = 0;
    obs.explosion_near_player = true;
    const auto region_hits = det.process(obs);
    bool saw_gellhorn_blg = false;
    for (const auto& h : region_hits) {
        if (h.ticker == bundle.market.find_id("BLG") && h.kind == hoodwink::CatalystKind::Explosion)
            saw_gellhorn_blg = true;
    }
    expect(saw_gellhorn_blg, "Port Gellhorn region fallback attributed explosion to $BLG even without zone hash");
    obs.explosion_near_player = false;

    // Test mission/cutscene suppression of robbery false positives
    obs.real_seconds = 45.0;
    obs.player_pos = {-722.7f, -179.6f, 3.1f};
    obs.in_mission_or_cutscene = true;
    obs.wallet_cash_usd = 9000;
    const auto suppressed = det.process(obs);
    bool saw_robbery_in_mission = false;
    for (const auto& h : suppressed) {
        if (h.kind == hoodwink::CatalystKind::Robbery)
            saw_robbery_in_mission = true;
    }
    expect(!saw_robbery_in_mission, "story mission cash rewards do not trigger false robbery shocks");
    obs.in_mission_or_cutscene = false;

    // Sustain 3-star pursuit + thunderstorm to verify macro catalysts
    obs.weather_hash = 0xB677829Fu; // THUNDER
    bool saw_pursuit = false;
    bool saw_storm = false;
    for (int i = 0; i < 20; ++i) {
        obs.real_seconds += 2.5;
        auto macro = det.process(obs);
        for (const auto& m : macro) {
            if (m.kind == hoodwink::CatalystKind::PursuitChaos)
                saw_pursuit = true;
            if (m.kind == hoodwink::CatalystKind::SevereWeather)
                saw_storm = true;
        }
    }
    expect(saw_pursuit, "sustained 3-star pursuit emitted macro PursuitChaos catalysts");
    expect(saw_storm, "sustained thunderstorm emitted SevereWeather catalysts");
}

void test_draper_island_xero_refinery_and_multibrand_hardening()
{
    const auto cfg_dir = std::filesystem::path(HOODWINK_SOURCE_DIR) / "config";
    std::vector<std::string> warnings;
    auto bundle = hoodwink::load_config_bundle(cfg_dir, &warnings);
    if (!warnings.empty()) {
        for (const auto& w : warnings)
            std::fprintf(stderr, "  [CFG WARN] %s\n", w.c_str());
    }
    expect(warnings.empty(), "production config bundle loads with zero integrity warnings");
    expect(bundle.catalysts.macro.fallback_explosion_ticker == "ESP",
           "fallback_explosion_ticker routes rural blasts to ESP instead of arbitrarily blaming RON");

    const auto xro_id = bundle.market.find_id("XRO");
    const auto ron_id = bundle.market.find_id("RON");
    const auto acl_id = bundle.market.find_id("ACL");
    const auto ltd_id = bundle.market.find_id("LTD");
    const auto glo_id = bundle.market.find_id("GLO");
    const auto dth_id = bundle.market.find_id("DTH");
    const auto ala_id = bundle.market.find_id("ALA");
    const auto jts_id = bundle.market.find_id("JTS");
    const auto bvs_id = bundle.market.find_id("BVS");
    const auto pol_id = bundle.market.find_id("POL");
    const auto mega_id = bundle.market.find_id("MEGA");
    const auto vap_id = bundle.market.find_id("VAP");
    const auto grp_id = bundle.market.find_id("GRP");
    const auto esp_id = bundle.market.find_id("ESP");

    // 1) Exact Draper Island Xero Refinery repro: tankers + trucks + refinery blast -> ONLY XRO, NEVER RON!
    {
        hoodwink::WorldEventDetector det;
        det.initialize(bundle.config, bundle.market, bundle.catalysts);

        hoodwink::WorldObservation obs{};
        obs.game_ready = true;
        obs.real_seconds = 1.0;
        obs.player_pos = {-7501.5f, 5389.5f, 6.3f}; // Xero Draper Refinery
        obs.nearby_vehicles = {
            // Note: trailerfuel with is_driveable=false tests unhitched trailer tracking hardening too!
            {1001, hoodwink::model_hash64("trailerfuel"), {-7510.0f, 5400.0f, 6.3f}, 1000, false, false, false, false, 0.0f, false, false},
            {1002, hoodwink::model_hash64("hauler"), {-7515.0f, 5402.0f, 6.3f}, 1000, false, false, false, true, 1.0f, true, false},
            {1003, hoodwink::model_hash64("phantom3"), {-7490.0f, 5380.0f, 6.3f}, 1000, false, false, false, true, 1.0f, true, false},
            {1004, hoodwink::model_hash64("boxville"), {-7485.0f, 5375.0f, 6.3f}, 1000, false, false, false, true, 1.0f, true, false},
            {1005, hoodwink::model_hash64("biff"), {-7480.0f, 5370.0f, 6.3f}, 1000, false, false, false, true, 1.0f, true, false},
            {1006, hoodwink::model_hash64("dump"), {-7475.0f, 5365.0f, 6.3f}, 1000, false, false, false, true, 1.0f, true, false},
        };
        expect(det.process(obs).empty(), "Draper Refinery baseline emits zero events");

        obs.real_seconds = 3.0;
        obs.explosion_near_player = true;
        obs.player_shooting = true;
        for (auto& v : obs.nearby_vehicles) {
            v.is_dead = true;
            v.health = 0;
            v.engine_health = 0.0f;
            v.is_driveable = false;
        }
        const auto hits = det.process(obs);
        expect(hits.size() == 1, "6 destroyed tankers/trucks + refinery blast coalesce into 1 unified shock (no macro spree false trigger)");
        expect(!hits.empty() && hits[0].ticker == xro_id, "Draper Island refinery tankers/trucks attribute to $XRO, NOT $RON");
        expect(!hits.empty() && hits[0].label.find("Xero Draper Refinery") != std::string::npos,
               "coalesced shock preserves Xero Draper Refinery label");
        expect(!hits.empty() && hits[0].signed_return_impact <= -0.18,
               "multi-asset refinery blast carries strong negative impact on $XRO");
    }

    // 2) Draper Island north/outer yard (outside 320m POI radius, inside draper_island_refinery region box)
    //    AND Nearby Target Radar check inside 320m radius (at 260m from refinery center)
    {
        hoodwink::WorldEventDetector det;
        det.initialize(bundle.config, bundle.market, bundle.catalysts);

        hoodwink::WorldObservation obs{};
        obs.game_ready = true;
        obs.real_seconds = 1.0;
        obs.player_pos = {-7501.5f, 5389.5f + 260.0f, 6.3f}; // 260m N: inside 320m POI radius!
        det.process(obs);
        const auto radar = det.nearest_poi_info();
        expect(radar.valid && radar.symbol == "XRO",
               "Nearby Target Radar detects Xero Draper Refinery across its full 320m footprint");

        // Move 450m N of refinery center (outside 320m POI, still inside draper_island_refinery region box)
        obs.real_seconds = 5.0;
        obs.player_pos = {-7501.5f, 5840.0f, 6.3f};
        obs.nearby_vehicles = {
            {2001, hoodwink::model_hash64("trailerfuel"), {-7501.5f, 5845.0f, 6.3f}, 1000, false, false, false, false, 0.0f, false, false}
        };
        det.process(obs);

        obs.real_seconds = 7.0;
        obs.nearby_vehicles[0].is_dead = true;
        obs.nearby_vehicles[0].health = 0;
        const auto hits = det.process(obs);
        expect(hits.size() == 1 && hits[0].ticker == xro_id,
               "fuel tanker destroyed on outer Draper Island attributes to $XRO via same-sector region rule");
    }

    // 3) Sniping a tanker INSIDE Xero Draper Refinery from outside the 320m perimeter uses vehicle pos!
    {
        hoodwink::WorldEventDetector det;
        det.initialize(bundle.config, bundle.market, bundle.catalysts);

        hoodwink::WorldObservation obs{};
        obs.game_ready = true;
        obs.real_seconds = 1.0;
        obs.player_pos = {-7501.5f, 5389.5f - 360.0f, 6.3f}; // 360m S (outside 320m POI)
        obs.nearby_vehicles = {
            {2050, hoodwink::model_hash64("trailerfuel"), {-7501.5f, 5389.5f - 280.0f, 6.3f}, 1000, false, false, false, false, 1.0f, true, false}
        };
        det.process(obs);

        obs.real_seconds = 3.0;
        obs.player_shooting = true;
        obs.nearby_vehicles[0].is_dead = true;
        obs.nearby_vehicles[0].health = 0;
        const auto hits = det.process(obs);
        expect(hits.size() == 1 && hits[0].ticker == xro_id && hits[0].player_caused,
               "tanker wrecked inside refinery while player shoots from outside gate still attributes to $XRO");
    }

    // 4) End-to-end engine check: Draper Island sabotage crashes $XRO and lifts rival $RON (never the reverse!)
    {
        hoodwink::OfflineBankAdapter bank(50000.0);
        hoodwink::HoodwinkEngine eng;
        expect(eng.initialize(cfg_dir, {}, &bank), "engine init for Draper Island end-to-end check");
        const double xro_px0 = eng.market().state(xro_id)->price;
        const double ron_px0 = eng.market().state(ron_id)->price;

        hoodwink::WorldObservation obs{};
        obs.game_ready = true;
        obs.real_seconds = 1.0;
        obs.game_minutes = eng.market().game_minutes();
        obs.player_pos = {-7501.5f, 5389.5f, 6.3f};
        obs.nearby_vehicles = {
            {3001, hoodwink::model_hash64("trailerfuel"), {-7505.0f, 5392.0f, 6.3f}, 1000, false, false, false, false, 1.0f, true, false}
        };
        eng.tick(1.0, &obs);

        obs.real_seconds = 3.0;
        obs.game_minutes += 0.5;
        obs.explosion_near_player = true;
        obs.nearby_vehicles[0].is_dead = true;
        obs.nearby_vehicles[0].health = 0;
        eng.tick(2.0, &obs);

        // Advance past news delay + rival spillover delivery
        obs.explosion_near_player = false;
        for (int i = 0; i < 20; ++i) {
            obs.real_seconds += 2.5;
            obs.game_minutes += 1.0;
            eng.tick(2.5, &obs);
        }

        const double xro_px1 = eng.market().state(xro_id)->price;
        const double ron_px1 = eng.market().state(ron_id)->price;
        expect(xro_px1 < xro_px0 * 0.90, "end-to-end Draper Island sabotage drops $XRO sharply");
        expect(ron_px1 > ron_px0 * 1.02, "end-to-end Draper Island sabotage lifts rival $RON (not crashes it!)");

        bool saw_xro_breaking = false;
        bool saw_ron_breaking = false;
        for (const auto& p : eng.insider().feed()) {
            if (p.category == hoodwink::FeedCategory::Breaking && p.primary_symbol == "XRO")
                saw_xro_breaking = true;
            if (p.category == hoodwink::FeedCategory::Breaking && p.primary_symbol == "RON")
                saw_ron_breaking = true;
        }
        expect(saw_xro_breaking && !saw_ron_breaking,
               "Breaking feed reports $XRO disruption at Draper Refinery with zero false $RON breaking alert");
    }

    // 5) Multi-brand facility context checks across Leonida + brand-locked automaker preservation
    auto check_vehicle_at = [&](const char* model, hoodwink::Vec3 pos, hoodwink::TickerId expected_tid,
                                const char* msg, bool expect_no_esp_sec = false) {
        hoodwink::WorldEventDetector det;
        det.initialize(bundle.config, bundle.market, bundle.catalysts);
        hoodwink::WorldObservation obs{};
        obs.game_ready = true;
        obs.real_seconds = 1.0;
        obs.player_pos = pos;
        obs.nearby_vehicles = {
            {5001, hoodwink::model_hash64(model), pos, 1000, false, false, false, true, 1.0f, true, false}
        };
        det.process(obs);

        obs.real_seconds = 3.0;
        obs.nearby_vehicles[0].is_dead = true;
        obs.nearby_vehicles[0].health = 0;
        const auto hits = det.process(obs);
        const bool ok = (hits.size() == 1 && hits[0].ticker == expected_tid &&
                         (!expect_no_esp_sec || hits[0].secondary_ticker != esp_id));
        expect(ok, msg);
    };

    check_vehicle_at("trailerfuel", {-2994.9f, 3407.5f, 15.9f}, acl_id,
                     "fuel tanker wrecked at A.C. Refinery attributes to $ACL");
    check_vehicle_at("trailerfuel", {-755.5f, 669.5f, 4.8f}, glo_id,
                     "fuel tanker wrecked at Globe Oil Crosstown attributes to $GLO");
    // Ocean Beach overlap check: closer to Fleeca Bank (1679.6, 57.4) than LTD Gas (1625.2, 132.9),
    // but still inside LTD Gas 90m radius -> kind-filtered POI match picks LTD, not FLC!
    check_vehicle_at("trailerfuel", {1660.0f, 92.0f, 3.3f}, ltd_id,
                     "fuel tanker near overlapping Fleeca & LTD Gas attributes to $LTD (kind-filtered)");
    check_vehicle_at("boxville", {-1848.3f, -1080.1f, 4.5f}, dth_id,
                     "boxville wrecked at DTH Parcel Depot VCIA attributes to $DTH");
    check_vehicle_at("jet", {-2056.1f, -482.4f, 5.8f}, ala_id,
                     "aircraft wrecked at VCIA Allied Air Hangar attributes to $ALA");
    check_vehicle_at("squalo", {559.3f, -850.0f, 16.2f}, jts_id,
                     "vessel wrecked at Jetsam Arielle Cargo Ship attributes to $JTS");
    check_vehicle_at("stockade", {-868.4f, 6826.2f, 6.7f}, bvs_id,
                     "armored truck wrecked at Dock Security Command attributes to $BVS (no ESP boomerang)", true);
    check_vehicle_at("burrito", {-217.0f, -39.8f, 4.0f}, pol_id,
                     "food van wrecked at Pollo Diablo Downtown attributes to $POL");
    check_vehicle_at("rumpo", {-1247.9f, 0.8f, 1.6f}, mega_id,
                     "broadcast van wrecked at Steamy Broadcast Studios attributes to $MEGA");
    check_vehicle_at("dominator", {-7501.5f, 5389.5f, 6.3f}, vap_id,
                     "brand-locked Vapid Dominator at Xero Refinery stays $VAP");

    // 6) Stray regional explosion suppression on street vehicle wreck + hijack non-boomerang guard
    {
        hoodwink::WorldEventDetector det;
        det.initialize(bundle.config, bundle.market, bundle.catalysts);

        hoodwink::WorldObservation obs{};
        obs.game_ready = true;
        obs.real_seconds = 1.0;
        obs.player_pos = {0.0f, 0.0f, 5.0f}; // Downtown Vice Core, outside every POI
        obs.nearby_vehicles = {
            {6001, hoodwink::model_hash64("stockade"), {10.0f, 0.0f, 5.0f}, 1000, false, false, false, true, 1.0f, true, false},
            {6002, hoodwink::model_hash64("stockade"), {18.0f, 0.0f, 5.0f}, 1000, false, false, false, true, 1.0f, true, false},
        };
        det.process(obs);

        obs.real_seconds = 3.0;
        obs.explosion_near_player = true;
        obs.nearby_vehicles[0].is_dead = true;
        obs.nearby_vehicles[0].health = 0;
        obs.nearby_vehicles[1].player_driving = true;
        obs.nearby_vehicles[1].had_npc_driver = false;
        const auto hits = det.process(obs);
        expect(hits.size() == 1 && hits[0].ticker == grp_id && hits[0].secondary_ticker == hoodwink::kInvalidTicker,
               "street Stockade wreck + hijack suppresses stray LMB regional explosion and emits zero ESP boomerang");
    }

    // 7) Arcadia Towers ($ESP) explosion & Transport Security ($GRP) robbery emit zero self-hit secondary
    {
        hoodwink::WorldEventDetector det;
        det.initialize(bundle.config, bundle.market, bundle.catalysts);
        hoodwink::WorldObservation obs{};
        obs.game_ready = true;
        obs.real_seconds = 1.0;
        obs.player_pos = {-624.0f, 71.5f, 3.0f}; // Arcadia Towers ($ESP)
        det.process(obs);

        obs.real_seconds = 3.0;
        obs.explosion_near_player = true;
        const auto esp_hits = det.process(obs);
        expect(esp_hits.size() == 1 && esp_hits[0].ticker == esp_id &&
                   esp_hits[0].secondary_ticker == hoodwink::kInvalidTicker,
               "explosion at Arcadia Towers ($ESP) does not self-target $ESP as secondary");

        obs.explosion_near_player = false;
        obs.real_seconds = 20.0;
        obs.player_pos = {-1861.1f, -1011.8f, 4.6f}; // Transport Security HQ ($GRP)
        obs.wallet_valid = true;
        obs.wallet_cash_usd = 500;
        det.process(obs);

        obs.real_seconds = 23.0;
        obs.wallet_cash_usd = 1500;
        obs.wanted_level = 2;
        obs.law_incident_active = true;
        const auto grp_hits = det.process(obs);
        expect(grp_hits.size() == 1 && grp_hits[0].ticker == grp_id &&
                   grp_hits[0].secondary_ticker == hoodwink::kInvalidTicker,
               "robbery at Transport Security HQ ($GRP) does not self-boost $GRP as secondary");
    }

    // 8) Zero dead zones across the entire Leonida playable rectangle [-8150..2350] x [-7500..8600]
    int grid_gaps = 0;
    for (int x = -8150; x <= 2350; x += 500) {
        for (int y = -7500; y <= 8600; y += 500) {
            bool covered = false;
            for (const auto& r : bundle.catalysts.region_affinities) {
                if (static_cast<float>(x) >= r.min_x && static_cast<float>(x) <= r.max_x &&
                    static_cast<float>(y) >= r.min_y && static_cast<float>(y) <= r.max_y) {
                    covered = true;
                    break;
                }
            }
            if (!covered)
                ++grid_gaps;
        }
    }
    expect(grid_gaps == 0, "zero Leonida region bounding-box dead zones across [-8150..2350] x [-7500..8600]");
}

void test_gang_hideout_shootouts_pileups_and_engine_upgrades()
{
    const auto cfg_dir = std::filesystem::path(HOODWINK_SOURCE_DIR) / "config";
    std::vector<std::string> warnings;
    auto bundle = hoodwink::load_config_bundle(cfg_dir, &warnings);
    expect(warnings.empty(), "upgraded config bundle loads with zero integrity warnings");

    const auto gell_id = bundle.market.find_id("GELL");
    const auto bikr_id = bundle.market.find_id("BIKR");
    const auto ammu_id = bundle.market.find_id("AMMU");
    const auto yht_id = bundle.market.find_id("YHT");
    const auto grp_id = bundle.market.find_id("GRP");
    const auto esp_id = bundle.market.find_id("ESP");
    const auto amt_id = bundle.market.find_id("AMT");
    const auto wzl_id = bundle.market.find_id("WZL");
    const auto tfs_id = bundle.market.find_id("TFS");
    const auto ecl_id = bundle.market.find_id("ECL");
    const auto spk_id = bundle.market.find_id("SPK");
    const auto pis_id = bundle.market.find_id("PIS");
    const auto gang_id = bundle.market.find_id("GANG");

    // 1) Exact Port Gellhorn unmapped gang hideout raid (guns only, 0 wanted stars, no explosions!)
    {
        hoodwink::OfflineBankAdapter bank(50000.0);
        hoodwink::HoodwinkEngine eng;
        expect(eng.initialize(cfg_dir, {}, &bank), "engine init for Port Gellhorn gang hideout raid");
        expect(eng.market().upcoming_catalysts().size() == 5, "expanded 5-event earnings & turf calendar populated");

        const double gell_px0 = eng.market().state(gell_id)->price;
        const double ammu_px0 = eng.market().state(ammu_id)->price;
        const double bikr_px0 = eng.market().state(bikr_id)->price;
        const double gang_px0 = eng.market().state(gang_id)->price;

        hoodwink::WorldObservation obs{};
        obs.game_ready = true;
        obs.real_seconds = 1.0;
        obs.game_minutes = eng.market().game_minutes();
        obs.player_pos = {-6700.0f, 3200.0f, 10.0f}; // Port Gellhorn hideout, outside every POI!
        obs.wanted_level = 0;
        obs.nearby_peds = {
            {9001, {-6692.0f, 3205.0f, 10.0f}, 100, false, true, true},
            {9002, {-6688.0f, 3208.0f, 10.0f}, 100, false, true, true},
            {9003, {-6684.0f, 3210.0f, 10.0f}, 100, false, true, false},
            {9004, {-6680.0f, 3212.0f, 10.0f}, 100, false, true, true},
        };
        eng.tick(1.0, &obs);

        // Player eliminates 4 armed gang members with firearms (zero explosions, zero wanted level)
        obs.real_seconds = 4.0;
        obs.game_minutes += 0.5;
        obs.player_shooting = true;
        for (auto& p : obs.nearby_peds) {
            p.is_dead = true;
            p.health = 0;
            p.is_armed = false; // dropped weapon on death — detector remembers was_armed!
            p.is_shooting = false;
        }
        eng.tick(3.0, &obs);

        // Advance past news delay + rival spillover
        obs.player_shooting = false;
        for (int i = 0; i < 20; ++i) {
            obs.real_seconds += 2.5;
            obs.game_minutes += 1.0;
            eng.tick(2.5, &obs);
        }

        const double gell_px1 = eng.market().state(gell_id)->price;
        const double ammu_px1 = eng.market().state(ammu_id)->price;
        const double bikr_px1 = eng.market().state(bikr_id)->price;
        const double gang_px1 = eng.market().state(gang_id)->price;
        bool saw_gell_breaking = false;
        for (const auto& p : eng.insider().feed()) {
            if (p.category == hoodwink::FeedCategory::Breaking && p.primary_symbol == "GELL")
                saw_gell_breaking = true;
        }
        expect(saw_gell_breaking && gell_px1 < gell_px0 * 0.92,
               "Port Gellhorn gang hideout raid emits Breaking $GELL headline and sharply drops $GELL");
        expect(ammu_px1 > ammu_px0 * 1.02, "Port Gellhorn gang hideout raid boosts $AMMU arms demand");
        expect(bikr_px1 > bikr_px0 * 1.01, "Port Gellhorn gang hideout raid lifts rival $BIKR");
        expect(gang_px1 != gang_px0, "GANG ETF reacts live to Port Gellhorn gang hideout raid");
    }

    // 2) Mapped gang_turf POI (Hog Stars Garage - Ambrosia): 2 armed kills suffice -> $BIKR
    {
        hoodwink::WorldEventDetector det;
        det.initialize(bundle.config, bundle.market, bundle.catalysts);
        hoodwink::WorldObservation obs{};
        obs.game_ready = true;
        obs.real_seconds = 1.0;
        obs.player_pos = {-2761.0f, 4040.0f, 24.0f}; // Hog Stars Garage - Ambrosia
        obs.nearby_peds = {
            {9101, {-2756.0f, 4042.0f, 24.0f}, 100, false, true, true},
            {9102, {-2753.0f, 4044.0f, 24.0f}, 100, false, true, false},
        };
        det.process(obs);

        obs.real_seconds = 3.0;
        obs.player_shooting = true;
        obs.nearby_peds[0].is_dead = true; obs.nearby_peds[0].health = 0;
        obs.nearby_peds[1].is_dead = true; obs.nearby_peds[1].health = 0;
        const auto hits = det.process(obs);
        expect(hits.size() == 1 && hits[0].ticker == bikr_id &&
                   hits[0].kind == hoodwink::CatalystKind::Shootout &&
                   hits[0].secondary_ticker == ammu_id,
               "2 armed kills at Hog Stars Garage - Ambrosia emit $BIKR Shootout + $AMMU lift");
    }

    // 3) Corporate facility shootout (guns only at Y Hotel Vice Beach -> $YHT + $GRP)
    {
        hoodwink::WorldEventDetector det;
        det.initialize(bundle.config, bundle.market, bundle.catalysts);
        hoodwink::WorldObservation obs{};
        obs.game_ready = true;
        obs.real_seconds = 1.0;
        obs.player_pos = {1960.4f, 1571.3f, 4.5f}; // Y Hotel & Resort
        obs.nearby_peds = {
            {9201, {1965.0f, 1572.0f, 4.5f}, 100, false, false, false},
            {9202, {1968.0f, 1575.0f, 4.5f}, 100, false, false, false},
        };
        det.process(obs);

        obs.real_seconds = 3.0;
        obs.player_shooting = true;
        obs.nearby_peds[0].is_dead = true; obs.nearby_peds[0].health = 0;
        obs.nearby_peds[1].is_dead = true; obs.nearby_peds[1].health = 0;
        const auto hits = det.process(obs);
        expect(hits.size() == 1 && hits[0].ticker == yht_id &&
                   hits[0].kind == hoodwink::CatalystKind::Shootout &&
                   hits[0].secondary_ticker == grp_id,
               "armed shootout at Y Hotel disrupts $YHT and lifts $GRP security");
    }

    // 4) Unmapped civilian 3-car pileup -> $ESP + $AMT auto insurance claims surge
    {
        hoodwink::WorldEventDetector det;
        det.initialize(bundle.config, bundle.market, bundle.catalysts);
        hoodwink::WorldObservation obs{};
        obs.game_ready = true;
        obs.real_seconds = 1.0;
        obs.player_pos = {0.0f, 0.0f, 5.0f};
        obs.nearby_vehicles = {
            {9301, 0x1111222233334444ULL, {10.0f, 0.0f, 5.0f}, 1000, false, false, false, true, 1.0f, true, false},
            {9302, 0x1111222233334445ULL, {14.0f, 2.0f, 5.0f}, 1000, false, false, false, true, 1.0f, true, false},
            {9303, 0x1111222233334446ULL, {18.0f, -2.0f, 5.0f}, 1000, false, false, false, true, 1.0f, true, false},
        };
        det.process(obs);

        obs.real_seconds = 4.0;
        for (auto& v : obs.nearby_vehicles) {
            v.is_dead = true;
            v.health = 0;
        }
        const auto hits = det.process(obs);
        bool saw_esp = false;
        bool saw_amt = false;
        for (const auto& h : hits) {
            if (h.ticker == esp_id && h.signed_return_impact < 0.0) saw_esp = true;
            if (h.ticker == amt_id && h.signed_return_impact < 0.0) saw_amt = true;
        }
        expect(saw_esp && saw_amt, "3-car civilian pileup triggers $ESP and $AMT insurance claims shock");
    }

    // 5) Sustained 2-star local police chase (20s with >=2 pursuers) lifts $GRP & $WZL
    {
        hoodwink::WorldEventDetector det;
        det.initialize(bundle.config, bundle.market, bundle.catalysts);
        hoodwink::WorldObservation obs{};
        obs.game_ready = true;
        obs.real_seconds = 1.0;
        obs.player_pos = {0.0f, 0.0f, 5.0f};
        obs.wanted_level = 2;
        obs.law_pursuers = 2;
        det.process(obs);

        bool saw_local_grp = false;
        bool saw_local_wzl = false;
        for (int i = 0; i < 12; ++i) {
            obs.real_seconds += 2.0;
            for (const auto& h : det.process(obs)) {
                if (h.ticker == grp_id && h.signed_return_impact > 0.0) saw_local_grp = true;
                if (h.ticker == wzl_id && h.signed_return_impact > 0.0) saw_local_wzl = true;
            }
        }
        expect(saw_local_grp && saw_local_wzl, "sustained 2-star police chase lifts $GRP and $WZL");
    }

    // 6) Small $65 register holdup at 24/7 Market triggers $TFS robbery
    {
        hoodwink::WorldEventDetector det;
        det.initialize(bundle.config, bundle.market, bundle.catalysts);
        hoodwink::WorldObservation obs{};
        obs.game_ready = true;
        obs.real_seconds = 1.0;
        obs.player_pos = {-896.9f, 105.8f, 12.8f}; // 24/7 Market Downtown
        obs.wallet_valid = true;
        obs.wallet_cash_usd = 200;
        det.process(obs);

        obs.real_seconds = 4.0;
        obs.wallet_cash_usd = 265; // +$65 small register haul
        obs.wanted_level = 1;
        obs.witnesses_active = true;
        const auto hits = det.process(obs);
        expect(hits.size() == 1 && hits[0].ticker == tfs_id &&
                   hits[0].kind == hoodwink::CatalystKind::Robbery,
               "$65 register holdup inside 24/7 Market triggers $TFS robbery shock");
    }

    // 7) Beverage fleets (ECL, SPK, PIS) now directly reachable in world_catalysts.json
    {
        auto model_ticker = [&](const char* model) -> hoodwink::TickerId {
            const auto it = bundle.catalysts.model64_to_group.find(hoodwink::model_hash64(model));
            return (it != bundle.catalysts.model64_to_group.end())
                       ? bundle.market.find_id(bundle.catalysts.vehicle_groups[it->second].ticker)
                       : hoodwink::kInvalidTicker;
        };
        expect(model_ticker("pony") == ecl_id, "pony beverage van maps to $ECL");
        expect(model_ticker("burrito2") == spk_id, "burrito2 distributor van maps to $SPK");
        expect(model_ticker("surfer") == pis_id, "surfer brewery van maps to $PIS");
    }
}

void test_diagnostics_district_radar_missions_parked_theft_and_gps()
{
    const auto cfg_dir = std::filesystem::path(HOODWINK_SOURCE_DIR) / "config";
    auto bundle = hoodwink::load_config_bundle(cfg_dir);
    bundle.config.world.log_world_catalysts = true;

    const auto sin_id = bundle.market.find_id("SIN");
    const auto grp_id = bundle.market.find_id("GRP");
    const auto fly_id = bundle.market.find_id("FLY");
    const auto blg_id = bundle.market.find_id("BLG");
    const auto gell_id = bundle.market.find_id("GELL");
    const auto peg_id = bundle.market.find_id("PEG");

    // 1) District/Turf radar fallback + Diagnostic logger for unmapped vehicle hash & emitted catalyst
    {
        hoodwink::WorldEventDetector det;
        det.initialize(bundle.config, bundle.market, bundle.catalysts);

        hoodwink::WorldObservation obs{};
        obs.game_ready = true;
        obs.real_seconds = 1.0;
        obs.player_pos = {-6700.0f, 3200.0f, 10.0f}; // Port Gellhorn outside any corporate POI
        obs.nearby_vehicles = {
            {7101, 0xDEADBEEF12345678ULL, {-6690.0f, 3200.0f, 10.0f}, 1000, false, false, false, true, 1.0f, true, false}
        };
        det.process(obs);

        const auto dist_radar = det.nearest_poi_info();
        expect(dist_radar.valid && dist_radar.is_district_fallback &&
                   dist_radar.symbol == "GELL" && dist_radar.gang_symbol == "GELL",
               "Nearby Radar falls back to Port Gellhorn district & $GELL turf outside corporate POIs");

        obs.real_seconds = 3.0;
        obs.explosion_near_player = true;
        obs.nearby_vehicles[0].is_dead = true;
        obs.nearby_vehicles[0].health = 0;
        (void)det.process(obs);

        const auto logs = det.drain_diagnostic_logs();
        bool saw_unmapped_hash = false;
        bool saw_catalyst_log = false;
        for (const auto& line : logs) {
            if (line.find("0xDEADBEEF12345678") != std::string::npos) saw_unmapped_hash = true;
            if (line.find("[Hoodwink World] Catalyst") != std::string::npos) saw_catalyst_log = true;
        }
        expect(saw_unmapped_hash, "diagnostic logger records exact 64-bit hash of wrecked unmapped vehicle");
        expect(saw_catalyst_log, "diagnostic logger records emitted catalyst attribution & coordinates");
    }

    // 2) Story mission-specific spillover across Bank, Aviation, Maritime & Gang missions
    auto check_mission = [&](const char* mid, const char* mtitle, hoodwink::Vec3 pos,
                             hoodwink::TickerId expected_primary, const char* msg) {
        hoodwink::WorldEventDetector det;
        det.initialize(bundle.config, bundle.market, bundle.catalysts);

        hoodwink::WorldObservation obs{};
        obs.game_ready = true;
        obs.real_seconds = 1.0;
        obs.player_pos = pos;
        obs.in_mission_or_cutscene = true;
        obs.active_mission_node = 0x12345678u;
        obs.active_mission_id = mid;
        obs.active_mission_title = mtitle;
        det.process(obs);

        obs.real_seconds = 10.0;
        obs.in_mission_or_cutscene = false;
        obs.active_mission_node = 0;
        obs.active_mission_id.clear();
        obs.active_mission_title.clear();
        const auto hits = det.process(obs);
        expect(hits.size() == 1 && hits[0].ticker == expected_primary && !hits[0].player_caused, msg);
    };

    check_mission("ban_final", "The Cartel Heist", {-700.0f, -200.0f, 5.0f}, sin_id,
                  "Cartel bank heist mission spillover hits $SIN with player_caused=false");
    check_mission("air_scope", "Too Much Baggage", {-2200.0f, -700.0f, 10.0f}, fly_id,
                  "VCIA aviation mission spillover hits $FLY with player_caused=false");
    check_mission("coa_ship", "Operation Savage Glory", {400.0f, -800.0f, 10.0f}, blg_id,
                  "Maritime raid mission spillover hits $BLG with player_caused=false");
    check_mission("air_gang", "Dirty Work", {-6700.0f, 3200.0f, 10.0f}, gell_id,
                  "Port Gellhorn gang mission spillover hits $GELL with player_caused=false");

    // 3) Parked exotic theft triggers under wanted/witness scrutiny, never peacefully away from POIs
    {
        hoodwink::WorldEventDetector det;
        det.initialize(bundle.config, bundle.market, bundle.catalysts);

        hoodwink::WorldObservation obs{};
        obs.game_ready = true;
        obs.real_seconds = 1.0;
        obs.player_pos = {0.0f, 0.0f, 5.0f}; // Downtown outside POIs
        obs.nearby_vehicles = {
            {7201, hoodwink::model_hash64("tempesta"), {5.0f, 0.0f, 5.0f}, 1000, false, false, false, false, 1.0f, true, false},
            {7202, hoodwink::model_hash64("tempesta"), {8.0f, 0.0f, 5.0f}, 1000, false, false, false, false, 1.0f, true, false},
        };
        det.process(obs);

        // Peaceful entry into parked car #1 with 0 stars & no witnesses -> zero fake theft!
        obs.real_seconds = 3.0;
        obs.nearby_vehicles[0].player_driving = true;
        expect(det.process(obs).empty(), "peacefully entering parked supercar away from POIs triggers zero false theft");

        // Witnessed/wanted theft of parked car #2 -> triggers $PEG VehicleHijack!
        obs.real_seconds = 5.0;
        obs.nearby_vehicles[0].player_driving = false;
        obs.nearby_vehicles[1].player_driving = true;
        obs.witnesses_active = true;
        const auto hits = det.process(obs);
        expect(hits.size() == 1 && hits[0].ticker == peg_id &&
                   hits[0].kind == hoodwink::CatalystKind::VehicleHijack,
               "witnessed theft of parked Pegassi Tempesta triggers $PEG VehicleHijack");
    }

    // 4) All 61 tickers succeed on CmdSetTargetWaypoint via direct + partner GPS fallback
    {
        hoodwink::OfflineBankAdapter bank(25000.0);
        hoodwink::HoodwinkEngine eng;
        expect(eng.initialize(cfg_dir, {}, &bank), "engine init for 61-ticker GPS check");
        int routed_ok = 0;
        for (const auto& def : bundle.market.tickers) {
            if (eng.execute_command(hoodwink::CmdSetTargetWaypoint{def.symbol}).ok)
                ++routed_ok;
        }
        expect(routed_ok == static_cast<int>(bundle.market.tickers.size()),
               "all 61 tickers support GPS routing via direct, ETF, or partner facility fallback");
        (void)grp_id;
    }
}

} // namespace

int main()
{
    test_gta6_1021_model_hash64_verification();
    test_vehicle_wreck_and_hijack_detection();
    test_leonida_poi_region_robbery_pursuit_and_storm();
    test_draper_island_xero_refinery_and_multibrand_hardening();
    test_gang_hideout_shootouts_pileups_and_engine_upgrades();
    test_diagnostics_district_radar_missions_parked_theft_and_gps();
    if (g_failures > 0) {
        std::fprintf(stderr, "world_events_tests: %d failure(s)\n", g_failures);
        return EXIT_FAILURE;
    }
    std::printf("world_events_tests: ALL PASSED\n");
    return EXIT_SUCCESS;
}
