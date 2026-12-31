#include "hoodwink/market_engine.hpp"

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

void test_delayed_shock_rival_spillover_and_rebound()
{
    auto cfg = hoodwink::default_engine_config();
    cfg.sim.rng_seed = 42;
    cfg.sim.market_factor_vol = 0.0005; // keep noise tiny so deterministic dynamics shine
    cfg.sim.sector_factor_vol = 0.0004;
    cfg.sim.regime_switch_prob_per_hour = 0.0;

    auto cat = hoodwink::default_market_catalog();
    hoodwink::MarketEngine mkt;
    mkt.initialize(cfg, cat);

    const auto ron_id = cat.find_id("RON");
    const auto ltd_id = cat.find_id("LTD");
    const auto gp_id = cat.find_id("GP");
    expect(ron_id != hoodwink::kInvalidTicker && ltd_id != hoodwink::kInvalidTicker && gp_id != hoodwink::kInvalidTicker,
           "RON, LTD, GP exist in default catalog");

    const double ron_start = mkt.state(ron_id)->price;
    const double ltd_start = mkt.state(ltd_id)->price;
    const double ron_iv_start = mkt.state(ron_id)->current_iv;

    // Schedule sabotage with a 20s news delay.
    const uint64_t sid = mkt.schedule_catalyst_shock(
        ron_id, hoodwink::CatalystKind::Explosion, -0.16, 20.0, true, "RON depot destroyed");
    expect(sid > 0, "primary shock scheduled");
    expect(mkt.active_shocks().size() >= 3, "primary + rival ($LTD) + downstream ($GP/$FLY) shocks queued");

    // Advance 10 real seconds: delay has NOT expired yet -> no breaking headline yet!
    auto early_events = mkt.step(2.0, 10.0);
    expect(early_events.empty(), "shock waits cleanly through realistic news delay");

    // Advance past delay + deliver all shock ticks.
    bool saw_breaking = false;
    bool saw_rival = false;
    bool saw_supply = false;
    for (int i = 0; i < 16; ++i) {
        auto evs = mkt.step(2.0, 4.0);
        for (const auto& e : evs) {
            if (e.primary_ticker == ron_id && e.category == hoodwink::FeedCategory::Breaking)
                saw_breaking = true;
            if (e.primary_ticker == ltd_id && e.category == hoodwink::FeedCategory::RivalMove)
                saw_rival = true;
            if (e.primary_ticker == gp_id && e.category == hoodwink::FeedCategory::SupplyChain)
                saw_supply = true;
        }
    }

    expect(saw_breaking, "RON breaking headline emitted");
    expect(saw_rival, "LTD rival spillover headline emitted");
    expect(saw_supply, "GP downstream supply-chain headline emitted");

    const double ron_crashed = mkt.state(ron_id)->price;
    const double ltd_pumped = mkt.state(ltd_id)->price;
    const double ron_iv_spiked = mkt.state(ron_id)->current_iv;
    const double ron_health_hit = mkt.state(ron_id)->operational_health;

    expect(ron_crashed < ron_start * 0.90, "RON plunged > 10% after depot blast");
    expect(ltd_pumped > ltd_start * 1.04, "rival LTD rallied > 4% on RON disruption");
    expect(ron_iv_spiked > ron_iv_start + 0.18, "RON implied volatility surged on crash");
    expect(ron_health_hit < 0.92, "RON operational health impaired after blast");

    // Now advance ~36 in-game hours to verify natural operational healing & "Ride the Rebound"!
    bool saw_recovery = false;
    for (int h = 0; h < 36; ++h) {
        auto evs = mkt.step(60.0, 10.0);
        for (const auto& e : evs) {
            if (e.primary_ticker == ron_id && e.category == hoodwink::FeedCategory::Recovery)
                saw_recovery = true;
        }
    }

    const double ron_rebounded = mkt.state(ron_id)->price;
    const double ron_health_healed = mkt.state(ron_id)->operational_health;
    expect(saw_recovery, "RON emitted Recovery milestone headline during rebound");
    expect(ron_health_healed > ron_health_hit + 0.05, "RON operational health healed toward 1.0");
    expect(ron_rebounded > ron_crashed * 1.06, "RON rebounded meaningfully from crash low");
}

void test_cooldown_and_diminishing_returns()
{
    auto cfg = hoodwink::default_engine_config();
    cfg.sim.rng_seed = 7;
    cfg.world.per_ticker_shock_cooldown_real_seconds = 30.0;
    auto cat = hoodwink::default_market_catalog();
    hoodwink::MarketEngine mkt;
    mkt.initialize(cfg, cat);

    const auto ron_id = cat.find_id("RON");
    const uint64_t s1 = mkt.schedule_catalyst_shock(ron_id, hoodwink::CatalystKind::Explosion, -0.15, 0.0, true, "Hit 1");
    const uint64_t s2 = mkt.schedule_catalyst_shock(ron_id, hoodwink::CatalystKind::Explosion, -0.15, 0.0, true, "Spam Hit 2");
    expect(s1 > 0, "first hit accepted");
    expect(s2 == 0, "rapid spam hit on same ticker blocked by cooldown");

    // Repeated hits after cooldown respect minimum health floor and never drop price below $1.
    for (int k = 0; k < 8; ++k) {
        mkt.step(20.0, 40.0);
        mkt.schedule_catalyst_shock(ron_id, hoodwink::CatalystKind::Explosion, -0.22, 0.0, true, "Repeat hit");
        mkt.step(20.0, 40.0);
    }
    expect(mkt.state(ron_id)->operational_health >= cfg.sim.min_operational_health - 1e-6,
           "operational health respects configured floor");
    expect(mkt.state(ron_id)->price >= 1.0, "price never collapses below $1 floor");
}

void test_accurate_etf_nav_iv_and_catchall()
{
    const std::filesystem::path cfg_dir = std::filesystem::path(HOODWINK_SOURCE_DIR) / "config";
    auto bundle = hoodwink::load_config_bundle(cfg_dir);
    bundle.config.sim.rng_seed = 42;
    bundle.config.sim.ambient_catalysts_enabled = false;

    const auto& cat = bundle.market;
    expect(cat.tickers.size() == 61, "expanded Leonida catalog has 61 tickers");

    const auto vice_id = cat.find_id("VICE");
    const auto byte_id = cat.find_id("BYTE");
    const auto pawn_id = cat.find_id("PAWN");
    const auto grub_id = cat.find_id("GRUB");
    const auto gang_id = cat.find_id("GANG");
    const auto bikr_id = cat.find_id("BIKR");
    const auto vdl_id = cat.find_id("VOOD");
    const auto amu_id = cat.find_id("AMMU");
    const auto ctz_id = cat.find_id("CTZN");
    expect(vice_id != hoodwink::kInvalidTicker && cat.by_id(vice_id)->is_etf, "VICE is an ETF");
    expect(byte_id != hoodwink::kInvalidTicker && cat.by_id(byte_id)->is_etf, "BYTE is an ETF");
    expect(pawn_id != hoodwink::kInvalidTicker && cat.by_id(pawn_id)->is_etf, "PAWN is an ETF");
    expect(grub_id != hoodwink::kInvalidTicker && cat.by_id(grub_id)->is_etf, "GRUB is an ETF");
    expect(gang_id != hoodwink::kInvalidTicker && cat.by_id(gang_id)->is_etf, "GANG is an ETF");
    expect(amu_id != hoodwink::kInvalidTicker && cat.by_id(amu_id)->sector == "Defense", "AMU loaded under Defense");
    expect(ctz_id != hoodwink::kInvalidTicker && cat.by_id(ctz_id)->sector == "Utilities", "CTZ Citizen Holdings loaded");
    expect(cat.by_id(vice_id)->etf_constituents.size() == 51, "VICE auto-tracks all 51 non-Crypto Leonida equities");
    expect(cat.by_id(byte_id)->etf_constituents.size() == 5, "BYTE tracks 5 Tech/Media/Ent equities");
    expect(cat.by_id(grub_id)->etf_constituents.size() == 7, "GRUB tracks 7 Food & Beverage equities");
    expect(cat.by_id(gang_id)->etf_constituents.size() == 4, "GANG tracks all 4 Gang turf coins");

    // Verify constituent weights sum to 1.0 for every ETF.
    for (const auto id : {vice_id, byte_id, pawn_id, grub_id, gang_id}) {
        double wsum = 0.0;
        for (const auto& c : cat.by_id(id)->etf_constituents)
            wsum += c.weight;
        expect(std::abs(wsum - 1.0) < 1e-9, "ETF constituent weights sum to 1.0");
    }

    hoodwink::MarketEngine mkt;
    mkt.initialize(bundle.config, cat);

    // Step market and verify exact drift-free share-basket NAV & diversified portfolio IV on BYTE, VICE, GRUB, GANG.
    mkt.schedule_catalyst_shock(vdl_id, hoodwink::CatalystKind::Explosion, -0.18, 0.0, true, "Voodle datacenter blast");
    mkt.schedule_catalyst_shock(bikr_id, hoodwink::CatalystKind::Explosion, -0.18, 0.0, true, "Ambrosia biker stash raid");
    for (int i = 0; i < 12; ++i) {
        mkt.step(4.0, 2.0);
    }

    auto verify_exact_nav_and_iv = [&](hoodwink::TickerId etf_id, const char* name) {
        const auto* def = cat.by_id(etf_id);
        const auto* st = mkt.state(etf_id);
        double nav_ratio = 0.0;
        double sum_w_iv = 0.0;
        double sum_w2_iv2 = 0.0;
        for (const auto& c : def->etf_constituents) {
            const auto* cst = mkt.state(c.target_id);
            const auto* cdef = cat.by_id(c.target_id);
            nav_ratio += c.weight * (cst->price / cdef->base_price);
            const double wiv = c.weight * cst->current_iv;
            sum_w_iv += wiv;
            sum_w2_iv2 += wiv * wiv;
        }
        const double expected_px = std::max(1.0, std::round(def->base_price * nav_ratio * 100.0) / 100.0);
        const double rho = def->etf_intra_correlation;
        const double expected_iv = std::sqrt((1.0 - rho) * sum_w2_iv2 + rho * sum_w_iv * sum_w_iv);
        if (std::abs(st->price - expected_px) > 0.011) {
            std::fprintf(stderr, "[FAIL] %s NAV mismatch: got %.2f expected %.2f\n", name, st->price, expected_px);
            ++g_failures;
        }
        if (std::abs(st->current_iv - expected_iv) > 1e-4) {
            std::fprintf(stderr, "[FAIL] %s IV mismatch: got %.5f expected %.5f\n", name, st->current_iv, expected_iv);
            ++g_failures;
        }
        expect(st->current_iv < sum_w_iv, "ETF diversified IV is strictly lower than weighted average constituent IV");
    };

    verify_exact_nav_and_iv(vice_id, "VICE");
    verify_exact_nav_and_iv(byte_id, "BYTE");
    verify_exact_nav_and_iv(grub_id, "GRUB");
    verify_exact_nav_and_iv(gang_id, "GANG");

    // Verify hybrid catch-all shock on PAWN moves PAWN below pure NAV, then mean-reverts back toward NAV.
    const double pawn_before = mkt.state(pawn_id)->price;
    mkt.schedule_catalyst_shock(pawn_id, hoodwink::CatalystKind::Robbery, -0.14, 0.0, true, "Downtown jewelry & pawn heist");
    for (int i = 0; i < 8; ++i) {
        mkt.step(2.0, 2.0);
    }
    expect(mkt.state(pawn_id)->etf_direct_factor < 0.94, "PAWN direct catch-all factor drops on jewelry/pawn heist");
    expect(mkt.state(pawn_id)->price < pawn_before * 0.95, "PAWN price reacts to direct catch-all robbery");

    const double dipped_factor = mkt.state(pawn_id)->etf_direct_factor;
    for (int i = 0; i < 120; ++i) {
        mkt.step(10.0, 2.0);
    }
    expect(mkt.state(pawn_id)->etf_direct_factor > dipped_factor + 0.04,
           "PAWN direct catch-all factor mean-reverts cleanly back toward NAV");
}

} // namespace

int main()
{
    test_delayed_shock_rival_spillover_and_rebound();
    test_cooldown_and_diminishing_returns();
    test_accurate_etf_nav_iv_and_catchall();
    if (g_failures > 0) {
        std::fprintf(stderr, "market_rebound_tests: %d failure(s)\n", g_failures);
        return EXIT_FAILURE;
    }
    std::printf("market_rebound_tests: ALL PASSED\n");
    return EXIT_SUCCESS;
}
