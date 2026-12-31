#include "hoodwink/config.hpp"
#include "hoodwink/json_lite.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>

namespace hoodwink {

namespace {

bool parse_hex_u64(std::string_view s, uint64_t& out) noexcept
{
    if (s.size() <= 2u || s[0] != '0' || (s[1] != 'x' && s[1] != 'X'))
        return false;
    uint64_t val = 0;
    const auto res = std::from_chars(s.data() + 2, s.data() + s.size(), val, 16);
    if (res.ec != std::errc{} || res.ptr != s.data() + s.size())
        return false;
    out = val;
    return true;
}

double clamp_d(double v, double lo, double hi) noexcept
{
    if (!std::isfinite(v))
        return lo;
    return std::max(lo, std::min(hi, v));
}

void resolve_catalog_links(MarketCatalog& cat)
{
    cat.symbol_to_id.clear();
    for (size_t i = 0; i < cat.tickers.size(); ++i) {
        cat.tickers[i].id = static_cast<TickerId>(i);
        cat.symbol_to_id[cat.tickers[i].symbol] = cat.tickers[i].id;

        int32_t sec_idx = -1;
        for (size_t s = 0; s < cat.sectors.size(); ++s) {
            if (cat.sectors[s] == cat.tickers[i].sector) {
                sec_idx = static_cast<int32_t>(s);
                break;
            }
        }
        if (sec_idx < 0) {
            sec_idx = static_cast<int32_t>(cat.sectors.size());
            cat.sectors.push_back(cat.tickers[i].sector);
        }
        cat.tickers[i].sector_index = sec_idx;
    }

    for (auto& t : cat.tickers) {
        for (auto& r : t.rivals) {
            r.target_id = cat.find_id(r.symbol);
        }
        for (auto& d : t.downstream) {
            d.target_id = cat.find_id(d.symbol);
        }
        if (t.is_etf) {
            if (t.etf_all_equities) {
                t.etf_constituents.clear();
                double total_liq = 0.0;
                for (const auto& eq : cat.tickers) {
                    if (!eq.is_etf && eq.id != t.id && eq.sector != "Crypto")
                        total_liq += std::max(1.0, eq.liquidity_usd);
                }
                if (total_liq > 0.0) {
                    for (const auto& eq : cat.tickers) {
                        if (!eq.is_etf && eq.id != t.id && eq.sector != "Crypto") {
                            WeightedLink wl;
                            wl.symbol = eq.symbol;
                            wl.target_id = eq.id;
                            wl.weight = std::max(1.0, eq.liquidity_usd) / total_liq;
                            t.etf_constituents.push_back(std::move(wl));
                        }
                    }
                }
            } else {
                double wsum = 0.0;
                std::vector<WeightedLink> valid;
                valid.reserve(t.etf_constituents.size());
                for (auto& c : t.etf_constituents) {
                    c.target_id = cat.find_id(c.symbol);
                    if (c.target_id != kInvalidTicker && c.target_id != t.id &&
                        !cat.tickers[static_cast<size_t>(c.target_id)].is_etf && c.weight > 0.0) {
                        wsum += c.weight;
                        valid.push_back(std::move(c));
                    }
                }
                if (wsum > 0.0) {
                    for (auto& c : valid) {
                        c.weight /= wsum;
                    }
                }
                t.etf_constituents = std::move(valid);
            }
        }
    }
}

void index_world_catalysts(WorldCatalystCatalog& wcat)
{
    wcat.model64_to_group.clear();
    wcat.model32_to_group.clear();
    for (size_t i = 0; i < wcat.vehicle_groups.size(); ++i) {
        auto& grp = wcat.vehicle_groups[i];
        grp.model_hashes_64.clear();
        grp.model_hashes_32.clear();
        for (const auto& name : grp.model_names) {
            uint64_t explicit_hex = 0;
            if (parse_hex_u64(name, explicit_hex) && explicit_hex != 0u) {
                if (explicit_hex > 0xFFFFFFFFull) {
                    grp.model_hashes_64.push_back(explicit_hex);
                    wcat.model64_to_group[explicit_hex] = i;
                } else {
                    const auto h32 = static_cast<uint32_t>(explicit_hex);
                    grp.model_hashes_32.push_back(h32);
                    wcat.model32_to_group[h32] = i;
                }
                continue;
            }
            const uint64_t h64 = model_hash64(name);
            const uint32_t h32 = joaat32_lower(name);
            grp.model_hashes_64.push_back(h64);
            grp.model_hashes_32.push_back(h32);
            wcat.model64_to_group[h64] = i;
            wcat.model32_to_group[h32] = i;
        }
    }
    wcat.zone_hash_to_rule.clear();
    for (size_t i = 0; i < wcat.zone_affinities.size(); ++i) {
        auto& z = wcat.zone_affinities[i];
        if (z.zone_hash == 0u && !z.zone_name.empty()) {
            uint64_t explicit_hex = 0;
            if (parse_hex_u64(z.zone_name, explicit_hex)) {
                z.zone_hash = static_cast<uint32_t>(explicit_hex & 0xFFFFFFFFull);
            } else {
                z.zone_hash = joaat32_lower(z.zone_name);
            }
        }
        if (z.zone_hash != 0u)
            wcat.zone_hash_to_rule[z.zone_hash] = i;
    }
}

EngineConfig parse_engine_config(const JsonValue& root, const EngineConfig& base_cfg)
{
    EngineConfig cfg = base_cfg;
    if (const auto* s = root.find("simulation")) {
        cfg.sim.tick_interval_real_seconds = clamp_d(s->get_number("tick_interval_real_seconds", cfg.sim.tick_interval_real_seconds), 0.25, 30.0);
        cfg.sim.max_catchup_game_minutes = std::clamp(s->get_int32("max_catchup_game_minutes", cfg.sim.max_catchup_game_minutes), 10, 4320);
        cfg.sim.rng_seed = static_cast<uint64_t>(std::max<int64_t>(0, s->get_int64("rng_seed", 0)));
        cfg.sim.annualized_game_days = clamp_d(s->get_number("annualized_game_days", cfg.sim.annualized_game_days), 5.0, 365.0);
        cfg.sim.risk_free_rate = clamp_d(s->get_number("risk_free_rate", cfg.sim.risk_free_rate), 0.0, 0.25);
        cfg.sim.market_factor_vol = clamp_d(s->get_number("market_factor_vol", cfg.sim.market_factor_vol), 0.0002, 0.05);
        cfg.sim.sector_factor_vol = clamp_d(s->get_number("sector_factor_vol", cfg.sim.sector_factor_vol), 0.0002, 0.05);
        cfg.sim.regime_switch_prob_per_hour = clamp_d(s->get_number("regime_switch_prob_per_hour", cfg.sim.regime_switch_prob_per_hour), 0.0, 0.5);
        cfg.sim.panic_overshoot_multiplier = clamp_d(s->get_number("panic_overshoot_multiplier", cfg.sim.panic_overshoot_multiplier), 1.0, 2.2);
        cfg.sim.iv_drop_leverage = clamp_d(s->get_number("iv_drop_leverage", cfg.sim.iv_drop_leverage), 0.5, 6.0);
        cfg.sim.iv_decay_half_life_game_hours = clamp_d(s->get_number("iv_decay_half_life_game_hours", cfg.sim.iv_decay_half_life_game_hours), 1.0, 72.0);
        cfg.sim.min_operational_health = clamp_d(s->get_number("min_operational_health", cfg.sim.min_operational_health), 0.10, 0.75);
        cfg.sim.shock_diminishing_exponent = clamp_d(s->get_number("shock_diminishing_exponent", cfg.sim.shock_diminishing_exponent), 0.2, 1.0);
        cfg.sim.max_propagation_hops = std::clamp(s->get_int32("max_propagation_hops", cfg.sim.max_propagation_hops), 0, 3);
        cfg.sim.ambient_catalysts_enabled = s->get_bool("ambient_catalysts_enabled", cfg.sim.ambient_catalysts_enabled);
        cfg.sim.ambient_catalyst_interval_game_hours = clamp_d(s->get_number("ambient_catalyst_interval_game_hours", cfg.sim.ambient_catalyst_interval_game_hours), 0.5, 48.0);
    }
    if (const auto* o = root.find("options")) {
        cfg.options.contract_multiplier = std::clamp(o->get_int32("contract_multiplier", cfg.options.contract_multiplier), 1, 1000);
        cfg.options.enable_phase2_writing = o->get_bool("enable_phase2_writing", cfg.options.enable_phase2_writing);
        cfg.options.min_option_price_per_share = clamp_d(o->get_number("min_option_price_per_share", cfg.options.min_option_price_per_share), 0.01, 2.0);
        cfg.options.base_half_spread_pct = clamp_d(o->get_number("base_half_spread_pct", cfg.options.base_half_spread_pct), 0.0, 0.10);
        cfg.options.iv_spread_scaling = clamp_d(o->get_number("iv_spread_scaling", cfg.options.iv_spread_scaling), 0.0, 0.15);
        cfg.options.otm_put_skew = clamp_d(o->get_number("otm_put_skew", cfg.options.otm_put_skew), 0.0, 0.6);
        cfg.options.otm_call_skew = clamp_d(o->get_number("otm_call_skew", cfg.options.otm_call_skew), 0.0, 0.6);
        cfg.options.large_order_slippage_factor = clamp_d(o->get_number("large_order_slippage_factor", cfg.options.large_order_slippage_factor), 0.0, 0.25);
        cfg.options.unusual_flow_notional_usd = clamp_d(o->get_number("unusual_flow_notional_usd", cfg.options.unusual_flow_notional_usd), 100.0, 1e8);
        cfg.options.max_open_option_positions = std::clamp(o->get_int32("max_open_option_positions", cfg.options.max_open_option_positions), 4, 128);
        cfg.options.max_open_share_positions = std::clamp(o->get_int32("max_open_share_positions", cfg.options.max_open_share_positions), 4, 128);
        if (const auto* ex = o->find("expiry_hours"); ex && ex->is_array() && !ex->as_array().empty()) {
            std::vector<double> hrs;
            for (const auto& item : ex->as_array()) {
                const double h = clamp_d(item.as_number(24.0), 1.0, 720.0);
                hrs.push_back(h);
            }
            if (!hrs.empty())
                cfg.options.expiry_hours = std::move(hrs);
        }
    }
    if (const auto* w = root.find("world_events")) {
        cfg.world.poll_interval_real_seconds = clamp_d(w->get_number("poll_interval_real_seconds", cfg.world.poll_interval_real_seconds), 0.05, 5.0);
        cfg.world.rumor_lead_real_seconds = clamp_d(w->get_number("rumor_lead_real_seconds", cfg.world.rumor_lead_real_seconds), 1.0, 15.0);
        cfg.world.default_news_delay_real_seconds = clamp_d(w->get_number("default_news_delay_real_seconds", cfg.world.default_news_delay_real_seconds), 0.0, 300.0);
        cfg.world.min_news_delay_real_seconds = clamp_d(w->get_number("min_news_delay_real_seconds", cfg.world.min_news_delay_real_seconds), 0.0, 120.0);
        cfg.world.max_news_delay_real_seconds = clamp_d(w->get_number("max_news_delay_real_seconds", cfg.world.max_news_delay_real_seconds), cfg.world.min_news_delay_real_seconds, 600.0);
        cfg.world.per_ticker_shock_cooldown_real_seconds = clamp_d(w->get_number("per_ticker_shock_cooldown_real_seconds", cfg.world.per_ticker_shock_cooldown_real_seconds), 0.0, 600.0);
        cfg.world.max_active_shocks = std::clamp(w->get_int32("max_active_shocks", cfg.world.max_active_shocks), 4, 128);
        cfg.world.wallet_robbery_min_gain_usd = std::clamp<int64_t>(w->get_int64("wallet_robbery_min_gain_usd", cfg.world.wallet_robbery_min_gain_usd), 20, 100000);
        cfg.world.explosion_scan_radius_m = static_cast<float>(clamp_d(w->get_number("explosion_scan_radius_m", cfg.world.explosion_scan_radius_m), 10.0, 300.0));
        cfg.world.vehicle_scan_radius_m = static_cast<float>(clamp_d(w->get_number("vehicle_scan_radius_m", cfg.world.vehicle_scan_radius_m), 20.0, 400.0));
        cfg.world.poi_match_radius_m = static_cast<float>(clamp_d(w->get_number("poi_match_radius_m", cfg.world.poi_match_radius_m), 15.0, 500.0));
        cfg.world.log_world_catalysts = w->get_bool("log_world_catalysts", cfg.world.log_world_catalysts);
    }
    if (const auto* f = root.find("insider_and_fib")) {
        cfg.insider.enabled = f->get_bool("enabled", cfg.insider.enabled);
        cfg.insider.pre_event_lookback_game_hours = clamp_d(f->get_number("pre_event_lookback_game_hours", cfg.insider.pre_event_lookback_game_hours), 0.5, 48.0);
        cfg.insider.heat_decay_per_game_hour = clamp_d(f->get_number("heat_decay_per_game_hour", cfg.insider.heat_decay_per_game_hour), 0.1, 40.0);
        cfg.insider.heat_watchlist_threshold = clamp_d(f->get_number("heat_watchlist_threshold", cfg.insider.heat_watchlist_threshold), 10.0, 95.0);
        cfg.insider.heat_scrutiny_threshold = clamp_d(f->get_number("heat_scrutiny_threshold", cfg.insider.heat_scrutiny_threshold), cfg.insider.heat_watchlist_threshold, 98.0);
        cfg.insider.heat_raid_threshold = clamp_d(f->get_number("heat_raid_threshold", cfg.insider.heat_raid_threshold), cfg.insider.heat_scrutiny_threshold, 100.0);
        cfg.insider.heat_scrutiny_extra_spread_pct = clamp_d(f->get_number("heat_scrutiny_extra_spread_pct", cfg.insider.heat_scrutiny_extra_spread_pct), 0.0, 0.10);
        cfg.insider.heat_scrutiny_same_ticker_dampen = clamp_d(f->get_number("heat_scrutiny_same_ticker_dampen", cfg.insider.heat_scrutiny_same_ticker_dampen), 0.2, 1.0);
        cfg.insider.fib_heat_wanted_enabled = f->get_bool("fib_heat_wanted_enabled", cfg.insider.fib_heat_wanted_enabled);
        cfg.insider.fib_raid_wanted_stars = std::clamp(f->get_int32("fib_raid_wanted_stars", cfg.insider.fib_raid_wanted_stars), 1, 5);
        cfg.insider.fib_sms_and_calls_enabled = f->get_bool("fib_sms_and_calls_enabled", cfg.insider.fib_sms_and_calls_enabled);
        cfg.insider.fib_disgorgement_pct = clamp_d(f->get_number("fib_disgorgement_pct", cfg.insider.fib_disgorgement_pct), 0.0, 0.35);
        cfg.insider.fib_clean_trade_heat_relief = clamp_d(f->get_number("fib_clean_trade_heat_relief", cfg.insider.fib_clean_trade_heat_relief), 0.0, 25.0);
        cfg.insider.fib_raid_cooldown_real_seconds = clamp_d(f->get_number("fib_raid_cooldown_real_seconds", cfg.insider.fib_raid_cooldown_real_seconds), 15.0, 600.0);
        cfg.insider.allow_debug_hotkeys = f->get_bool("allow_debug_hotkeys", cfg.insider.allow_debug_hotkeys);
    }
    if (const auto* st = root.find("settlement")) {
        cfg.settlement.use_buckme_bank = st->get_bool("use_buckme_bank", cfg.settlement.use_buckme_bank);
        cfg.settlement.starting_offline_cash_usd = clamp_d(st->get_number("starting_offline_cash_usd", cfg.settlement.starting_offline_cash_usd), 100.0, 1e9);
        cfg.settlement.autosave_interval_real_seconds = clamp_d(st->get_number("autosave_interval_real_seconds", cfg.settlement.autosave_interval_real_seconds), 2.0, 300.0);
        cfg.settlement.export_ui_snapshot_json = st->get_bool("export_ui_snapshot_json", cfg.settlement.export_ui_snapshot_json);
        cfg.settlement.ui_snapshot_export_interval_seconds = clamp_d(st->get_number("ui_snapshot_export_interval_seconds", cfg.settlement.ui_snapshot_export_interval_seconds), 0.1, 10.0);
    }
    if (const auto* hr = root.find("hot_reload")) {
        cfg.hot_reload.enabled = hr->get_bool("enabled", cfg.hot_reload.enabled);
        cfg.hot_reload.check_interval_real_seconds = clamp_d(hr->get_number("check_interval_real_seconds", cfg.hot_reload.check_interval_real_seconds), 0.5, 60.0);
    }
    if (const auto* nt = root.find("notifications")) {
        cfg.notifications.live_hud_widget_enabled = nt->get_bool("live_hud_widget_enabled", cfg.notifications.live_hud_widget_enabled);
        cfg.notifications.sms_digest_interval_minutes = std::clamp(nt->get_int32("sms_digest_interval_minutes", cfg.notifications.sms_digest_interval_minutes), 0, 1440);
        cfg.notifications.native_phone_hud_enabled = nt->get_bool("native_phone_hud_enabled", cfg.notifications.native_phone_hud_enabled);
        cfg.notifications.play_phone_sound = nt->get_bool("play_phone_sound", cfg.notifications.play_phone_sound);
        cfg.notifications.duration_ms = static_cast<uint32_t>(std::clamp(nt->get_int32("duration_ms", static_cast<int32_t>(cfg.notifications.duration_ms)), 1500, 15000));
        cfg.notifications.min_interval_real_seconds = clamp_d(nt->get_number("min_interval_real_seconds", cfg.notifications.min_interval_real_seconds), 0.5, 30.0);
        cfg.notifications.notify_breaking = nt->get_bool("notify_breaking", cfg.notifications.notify_breaking);
        cfg.notifications.notify_rival_and_supply = nt->get_bool("notify_rival_and_supply", cfg.notifications.notify_rival_and_supply);
        cfg.notifications.notify_unusual_flow = nt->get_bool("notify_unusual_flow", cfg.notifications.notify_unusual_flow);
        cfg.notifications.notify_recovery = nt->get_bool("notify_recovery", cfg.notifications.notify_recovery);
        cfg.notifications.notify_fib_watch = nt->get_bool("notify_fib_watch", cfg.notifications.notify_fib_watch);
        cfg.notifications.notify_trade_fills = nt->get_bool("notify_trade_fills", cfg.notifications.notify_trade_fills);
        cfg.notifications.mirror_to_vise_social = nt->get_bool("mirror_to_vise_social", cfg.notifications.mirror_to_vise_social);
    }
    if (const auto* p3 = root.find("phone_3d")) {
        cfg.phone_3d.in_hand_rendering_enabled = p3->get_bool("in_hand_rendering_enabled", cfg.phone_3d.in_hand_rendering_enabled);
        cfg.phone_3d.d3d12_probe_enabled = p3->get_bool("d3d12_probe_enabled", cfg.phone_3d.d3d12_probe_enabled);
    }
    return cfg;
}

MarketCatalog parse_market_catalog(const JsonValue& root)
{
    MarketCatalog cat;
    if (const auto* secs = root.find("sectors"); secs && secs->is_array()) {
        for (const auto& s : secs->as_array()) {
            if (s.is_string() && !s.as_string().empty())
                cat.sectors.push_back(s.as_string());
        }
    }
    if (const auto* arr = root.find("tickers"); arr && arr->is_array()) {
        std::unordered_map<std::string, bool> seen_symbols;
        for (const auto& item : arr->as_array()) {
            if (!item.is_object())
                continue;
            TickerDefinition td;
            td.symbol = item.get_string("symbol", "");
            if (td.symbol.empty() || seen_symbols.count(td.symbol) > 0)
                continue;
            seen_symbols[td.symbol] = true;
            td.name = item.get_string("name", td.symbol);
            td.sector = item.get_string("sector", "General");
            td.accent_hex = item.get_string("accent", "#00C805");
            td.base_price = clamp_d(item.get_number("base_price", 50.0), 1.0, 50000.0);
            td.base_iv = clamp_d(item.get_number("base_iv", 0.35), 0.12, 1.80);
            td.market_beta = clamp_d(item.get_number("market_beta", 1.0), -1.0, 3.0);
            td.sector_beta = clamp_d(item.get_number("sector_beta", 1.0), 0.1, 3.0);
            td.liquidity_usd = clamp_d(item.get_number("liquidity_usd", 200000.0), 10000.0, 1e8);
            td.mean_reversion_rate = clamp_d(item.get_number("mean_reversion_rate", 0.08), 0.01, 0.80);
            td.recovery_half_life_hours = clamp_d(item.get_number("recovery_half_life_hours", 5.5), 1.0, 168.0);
            td.catalyst_hint = item.get_string("catalyst_hint", "");

            if (const auto* rivs = item.find("rivals"); rivs && rivs->is_array()) {
                for (const auto& r : rivs->as_array()) {
                    WeightedLink wl;
                    wl.symbol = r.get_string("symbol", "");
                    wl.weight = clamp_d(r.get_number("weight", 0.4), 0.0, 1.5);
                    if (!wl.symbol.empty() && wl.symbol != td.symbol && wl.weight > 0.0)
                        td.rivals.push_back(std::move(wl));
                }
            }
            if (const auto* ds = item.find("downstream"); ds && ds->is_array()) {
                for (const auto& d : ds->as_array()) {
                    WeightedLink wl;
                    wl.symbol = d.get_string("symbol", "");
                    wl.weight = clamp_d(d.get_number("weight", 0.2), 0.0, 1.0);
                    if (!wl.symbol.empty() && wl.symbol != td.symbol && wl.weight > 0.0)
                        td.downstream.push_back(std::move(wl));
                }
            }
            td.is_etf = item.get_bool("is_etf", false);
            td.etf_all_equities = item.get_bool("etf_all_equities", false);
            td.etf_intra_correlation = clamp_d(item.get_number("etf_intra_correlation", 0.55), 0.0, 1.0);
            if (const auto* ec = item.find("etf_constituents"); ec && ec->is_array()) {
                for (const auto& c : ec->as_array()) {
                    WeightedLink wl;
                    wl.symbol = c.get_string("symbol", "");
                    wl.weight = clamp_d(c.get_number("weight", 0.0), 0.0, 100.0);
                    if (!wl.symbol.empty() && wl.weight > 0.0)
                        td.etf_constituents.push_back(std::move(wl));
                }
            }
            if (td.etf_all_equities || !td.etf_constituents.empty())
                td.is_etf = true;
            cat.tickers.push_back(std::move(td));
        }
    }
    if (cat.tickers.empty())
        return default_market_catalog();
    resolve_catalog_links(cat);
    return cat;
}

WorldCatalystCatalog parse_world_catalysts(const JsonValue& root)
{
    WorldCatalystCatalog wcat;
    if (const auto* vg = root.find("vehicle_catalysts"); vg && vg->is_array()) {
        for (const auto& item : vg->as_array()) {
            VehicleCatalystGroup grp;
            grp.id = item.get_string("id", "");
            grp.label = item.get_string("label", "");
            grp.ticker = item.get_string("ticker", "");
            grp.secondary_ticker = item.get_string("secondary_ticker", "");
            grp.wreck_severity = clamp_d(item.get_number("wreck_severity", 0.10), 0.01, 0.35);
            grp.hijack_severity = clamp_d(item.get_number("hijack_severity", 0.05), 0.01, 0.25);
            grp.region_override_same_sector = item.get_bool("region_override_same_sector", false);
            if (const auto* pok = item.find("poi_override_kinds"); pok && pok->is_array()) {
                for (const auto& k : pok->as_array()) {
                    if (k.is_string() && !k.as_string().empty())
                        grp.poi_override_kinds.push_back(k.as_string());
                }
            }
            if (const auto* ms = item.find("models"); ms && ms->is_array()) {
                for (const auto& m : ms->as_array()) {
                    if (m.is_string() && !m.as_string().empty())
                        grp.model_names.push_back(m.as_string());
                }
            }
            if (!grp.ticker.empty() && !grp.model_names.empty())
                wcat.vehicle_groups.push_back(std::move(grp));
        }
    }
    if (const auto* za = root.find("zone_affinities"); za && za->is_array()) {
        for (const auto& item : za->as_array()) {
            ZoneAffinityRule z;
            z.zone_name = item.get_string("zone_name", "");
            const std::string zh_str = item.get_string("zone_hash", "");
            uint64_t parsed_zh = 0;
            if (!zh_str.empty() && parse_hex_u64(zh_str, parsed_zh)) {
                z.zone_hash = static_cast<uint32_t>(parsed_zh & 0xFFFFFFFFull);
            }
            z.explosion_ticker = item.get_string("explosion_ticker", "");
            z.robbery_ticker = item.get_string("robbery_ticker", "");
            z.gang_ticker = item.get_string("gang_ticker", "");
            z.label = item.get_string("label", z.zone_name);
            if (!z.zone_name.empty() || z.zone_hash != 0u)
                wcat.zone_affinities.push_back(std::move(z));
        }
    }
    if (const auto* ra = root.find("region_affinities"); ra && ra->is_array()) {
        for (const auto& item : ra->as_array()) {
            RegionAffinityRule r;
            r.id = item.get_string("id", "");
            r.label = item.get_string("label", r.id);
            r.min_x = static_cast<float>(item.get_number("min_x", 0.0));
            r.max_x = static_cast<float>(item.get_number("max_x", 0.0));
            r.min_y = static_cast<float>(item.get_number("min_y", 0.0));
            r.max_y = static_cast<float>(item.get_number("max_y", 0.0));
            r.explosion_ticker = item.get_string("explosion_ticker", "");
            r.robbery_ticker = item.get_string("robbery_ticker", "");
            r.gang_ticker = item.get_string("gang_ticker", "");
            if (r.min_x < r.max_x && r.min_y < r.max_y &&
                (!r.explosion_ticker.empty() || !r.robbery_ticker.empty() || !r.gang_ticker.empty())) {
                wcat.region_affinities.push_back(std::move(r));
            }
        }
    }
    if (const auto* pois = root.find("poi_anchors"); pois && pois->is_array()) {
        for (const auto& item : pois->as_array()) {
            PoiAnchor p;
            p.id = item.get_string("id", "");
            p.label = item.get_string("label", p.id);
            p.ticker = item.get_string("ticker", "");
            p.kind = item.get_string("kind", "facility");
            p.pos.x = static_cast<float>(item.get_number("x", 0.0));
            p.pos.y = static_cast<float>(item.get_number("y", 0.0));
            p.pos.z = static_cast<float>(item.get_number("z", 0.0));
            // Allow radius_m == 0 (or omitted) to defer to config.world.poi_match_radius_m.
            const double raw_r = item.get_number("radius_m", 0.0);
            p.radius_m = (raw_r > 0.0) ? static_cast<float>(clamp_d(raw_r, 10.0, 500.0)) : 0.0f;
            p.severity_mult = clamp_d(item.get_number("severity_mult", 1.0), 0.25, 2.5);
            if (!p.ticker.empty())
                wcat.poi_anchors.push_back(std::move(p));
        }
    }
    if (const auto* m = root.find("macro_event_rules")) {
        wcat.macro.pursuit_wanted_stars_min = std::clamp(m->get_int32("pursuit_wanted_stars_min", 3), 1, 6);
        wcat.macro.pursuit_duration_real_seconds = clamp_d(m->get_number("pursuit_duration_real_seconds", 18.0), 3.0, 180.0);
        wcat.macro.storm_duration_real_seconds = clamp_d(m->get_number("storm_duration_real_seconds", 30.0), 5.0, 300.0);
        wcat.macro.fallback_explosion_ticker = m->get_string("fallback_explosion_ticker", "ESP");
        wcat.macro.fallback_robbery_ticker = m->get_string("fallback_robbery_ticker", "PAWN");

        auto read_rules = [](const JsonValue* arr_v, std::vector<MacroDeltaRule>& out) {
            if (!arr_v || !arr_v->is_array())
                return;
            for (const auto& item : arr_v->as_array()) {
                MacroDeltaRule r;
                r.symbol = item.get_string("symbol", "");
                r.delta = clamp_d(item.get_number("delta", 0.0), -0.30, 0.30);
                if (!r.symbol.empty() && std::abs(r.delta) > 1e-6)
                    out.push_back(std::move(r));
            }
        };
        read_rules(m->find("pursuit_boost_tickers"), wcat.macro.pursuit_boost);
        read_rules(m->find("pursuit_hurt_tickers"), wcat.macro.pursuit_hurt);
        read_rules(m->find("storm_hurt_tickers"), wcat.macro.storm_hurt);
        read_rules(m->find("storm_boost_tickers"), wcat.macro.storm_boost);
    }

    if (wcat.vehicle_groups.empty() && wcat.poi_anchors.empty())
        return default_world_catalyst_catalog();
    index_world_catalysts(wcat);
    return wcat;
}

} // namespace

TickerId MarketCatalog::find_id(std::string_view sym) const noexcept
{
    const auto it = symbol_to_id.find(std::string(sym));
    return it == symbol_to_id.end() ? kInvalidTicker : it->second;
}

const TickerDefinition* MarketCatalog::find(std::string_view sym) const noexcept
{
    return by_id(find_id(sym));
}

const TickerDefinition* MarketCatalog::by_id(TickerId id) const noexcept
{
    if (id < 0 || static_cast<size_t>(id) >= tickers.size())
        return nullptr;
    return &tickers[static_cast<size_t>(id)];
}

EngineConfig default_engine_config()
{
    return EngineConfig{};
}

MarketCatalog default_market_catalog()
{
    MarketCatalog cat;
    cat.sectors = {"Fuel", "Banking", "Logistics", "Food", "Security", "Insurance", "Transport", "Crypto"};

    auto add = [&](const char* sym, const char* name, const char* sec, const char* hex,
                   double px, double iv, double mbeta, double sbeta, double liq, double hl,
                   std::vector<WeightedLink> rivs, std::vector<WeightedLink> ds, const char* hint) {
        TickerDefinition td;
        td.symbol = sym;
        td.name = name;
        td.sector = sec;
        td.accent_hex = hex;
        td.base_price = px;
        td.base_iv = iv;
        td.market_beta = mbeta;
        td.sector_beta = sbeta;
        td.liquidity_usd = liq;
        td.recovery_half_life_hours = hl;
        td.rivals = std::move(rivs);
        td.downstream = std::move(ds);
        td.catalyst_hint = hint;
        cat.tickers.push_back(std::move(td));
    };

    add("RON", "RON Oil & Fuel", "Fuel", "#F97316", 48.20, 0.36, 0.95, 1.15, 220000.0, 5.5,
        {{"LTD", kInvalidTicker, 0.62}}, {{"GP", kInvalidTicker, 0.24}, {"FLY", kInvalidTicker, 0.20}},
        "Blow up RON fuel tankers or depots to tank $RON and pump rival $LTD.");
    add("LTD", "LTD Gasoline", "Fuel", "#3B82F6", 62.50, 0.32, 0.85, 1.05, 240000.0, 5.0,
        {{"RON", kInvalidTicker, 0.58}}, {},
        "Rallies on RON shortages; store robberies hit $LTD.");
    add("FLC", "Fleeca Bank", "Banking", "#22C55E", 114.00, 0.28, 1.05, 1.10, 360000.0, 6.0,
        {{"GRP", kInvalidTicker, 0.55}, {"VIC", kInvalidTicker, 0.32}}, {{"ESP", kInvalidTicker, 0.28}},
        "Branch robberies slam $FLC while lifting security ($GRP) & $VIC.");
    add("GRP", "Gruppe Sechs", "Security", "#10B981", 84.40, 0.34, 0.65, 1.15, 260000.0, 5.5,
        {}, {},
        "Rallies on robberies & wanted heat; armored truck heists hit $GRP directly.");
    add("GP", "GoPostal", "Logistics", "#EAB308", 38.60, 0.38, 0.90, 1.15, 175000.0, 4.8,
        {}, {{"BSH", kInvalidTicker, 0.18}},
        "Hijacking or wrecking delivery vans drops $GP.");
    add("BSH", "Burger Shot", "Food", "#EF4444", 29.80, 0.40, 0.72, 1.10, 150000.0, 4.5,
        {}, {},
        "Store stickups and food-truck hits knock down $BSH.");
    add("ESP", "Esperanza Insurance", "Insurance", "#06B6D4", 96.20, 0.31, 0.86, 1.20, 275000.0, 6.0,
        {{"GRP", kInvalidTicker, 0.32}}, {},
        "Mass wrecks, fires, and storms weigh on $ESP.");
    add("FLY", "FlyUS Airlines", "Transport", "#38BDF8", 67.50, 0.39, 1.10, 1.15, 230000.0, 5.8,
        {}, {},
        "Airport chaos, storms, and fuel spikes pressure $FLY.");
    add("VIC", "ViceCoin", "Crypto", "#C084FC", 242.00, 0.68, 1.35, 1.30, 320000.0, 6.5,
        {}, {},
        "High-volatility token that pumps on bank heists & wanted heat.");

    resolve_catalog_links(cat);
    return cat;
}

WorldCatalystCatalog default_world_catalyst_catalog()
{
    WorldCatalystCatalog wcat;
    // Verified GTA VI 1.0.2.1 vehicle model names (MM3-64 hashed in index_world_catalysts).
    // Secondary exposure maps to insurer $ESP to avoid rival-boomerang shock loops.
    wcat.vehicle_groups.push_back(VehicleCatalystGroup{
        "fuel_tankers", "fuel tanker", "RON", "ESP", 0.135, 0.065,
        {"refinery", "gas_station", "airport", "warehouse", "port", "utility"}, true,
        {"trailerfuel", "trailerjetfuel", "tankercar", "hauler", "packer", "phantom3", "mb210"}, {}, {}
    });
    wcat.vehicle_groups.push_back(VehicleCatalystGroup{
        "armored_security", "armored security truck", "GRP", "", 0.14, 0.11,
        {"security"}, false,
        {"stockade", "riot", "apc", "brigade"}, {}, {}
    });
    wcat.vehicle_groups.push_back(VehicleCatalystGroup{
        "parcel_delivery", "delivery van", "GP", "ESP", 0.115, 0.06,
        {"warehouse", "refinery", "port", "airport", "convenience", "retail"}, false,
        {"boxville", "mule", "benson", "biff", "freighttrailer", "trailerbox", "trailers"}, {}, {}
    });
    // Verified GTA VI 1.0.2.1 Leonida POI anchors.
    wcat.poi_anchors.push_back(PoiAnchor{
        "ron_gas_balsero_west", "RON Gas - Balsero", "RON", "gas_station",
        {-2759.0f, 916.8f, 5.2f}, 95.0f, 1.25
    });
    wcat.poi_anchors.push_back(PoiAnchor{
        "ron_gas_little_cuba", "RON Gas - Little Cuba", "RON", "gas_station",
        {-1057.0f, 203.8f, 4.5f}, 90.0f, 1.20
    });
    wcat.poi_anchors.push_back(PoiAnchor{
        "fleeca_downtown", "Fleeca - Downtown Vice", "FLC", "bank",
        {-722.7f, -179.6f, 3.1f}, 85.0f, 1.35
    });
    wcat.poi_anchors.push_back(PoiAnchor{
        "vcia_central_terminal", "VCIA Central Terminal", "FLY", "airport",
        {-2337.4f, -763.5f, 10.1f}, 220.0f, 1.40
    });
    wcat.region_affinities.push_back(RegionAffinityRule{
        "vcia_airport", "Vice City International Airport",
        -2700.0f, -1550.0f, -1450.0f, -300.0f, "FLY", "FLY", "YAYO"
    });
    wcat.region_affinities.push_back(RegionAffinityRule{
        "downtown_vice", "Downtown Vice City",
        -1100.0f, 300.0f, -1300.0f, 450.0f, "FLC", "FLC", "YAYO"
    });
    wcat.macro.pursuit_boost = {{"GRP", 0.055}, {"VIC", 0.04}};
    wcat.macro.pursuit_hurt = {{"ESP", -0.06}};
    wcat.macro.storm_hurt = {{"FLY", -0.065}, {"ESP", -0.05}};
    wcat.macro.storm_boost = {{"RON", 0.025}};
    index_world_catalysts(wcat);
    return wcat;
}

LoadedBundle load_config_bundle(const std::filesystem::path& config_dir,
                                std::vector<std::string>* warnings)
{
    LoadedBundle out;
    out.config = default_engine_config();
    out.market = default_market_catalog();
    out.catalysts = default_world_catalyst_catalog();

    if (config_dir.empty() || !std::filesystem::exists(config_dir)) {
        if (warnings)
            warnings->push_back("Config directory missing; using built-in defaults.");
        return out;
    }

    auto load_part = [&](const char* filename, auto&& fn) {
        const auto p = config_dir / filename;
        if (!std::filesystem::exists(p)) {
            if (warnings)
                warnings->push_back(std::string("Missing ") + filename + "; using defaults.");
            return;
        }
        std::string err;
        auto parsed = JsonValue::load_file(p, &err);
        if (!parsed.has_value()) {
            if (warnings)
                warnings->push_back(std::string("Failed parsing ") + filename + ": " + err);
            return;
        }
        fn(*parsed);
    };

    load_part("hoodwink.json", [&](const JsonValue& v) { out.config = parse_engine_config(v, default_engine_config()); });
    // Optional user override file (never overwritten by mod updates).
    const auto user_cfg_path = config_dir / "hoodwink.user.json";
    if (std::filesystem::exists(user_cfg_path)) {
        std::string err;
        auto parsed = JsonValue::load_file(user_cfg_path, &err);
        if (parsed.has_value()) {
            out.config = parse_engine_config(*parsed, out.config);
        } else if (warnings) {
            warnings->push_back("Failed parsing hoodwink.user.json: " + err);
        }
    }
    load_part("market_catalog.json", [&](const JsonValue& v) { out.market = parse_market_catalog(v); });
    load_part("world_catalysts.json", [&](const JsonValue& v) { out.catalysts = parse_world_catalysts(v); });

    // Catalog integrity checks (warn on dangling symbol references, duplicate models, boomerangs, & uncovered POIs).
    if (warnings) {
        for (const auto& t : out.market.tickers) {
            for (const auto& r : t.rivals) {
                if (r.target_id == kInvalidTicker)
                    warnings->push_back("Catalog warning: rival '" + r.symbol + "' on $" + t.symbol + " not found");
            }
            for (const auto& d : t.downstream) {
                if (d.target_id == kInvalidTicker)
                    warnings->push_back("Catalog warning: downstream '" + d.symbol + "' on $" + t.symbol + " not found");
            }
        }

        auto are_rivals = [&](const std::string& a_sym, const std::string& b_sym) -> bool {
            if (a_sym.empty() || b_sym.empty())
                return false;
            if (const auto* a = out.market.find(a_sym)) {
                for (const auto& r : a->rivals)
                    if (r.symbol == b_sym)
                        return true;
            }
            if (const auto* b = out.market.find(b_sym)) {
                for (const auto& r : b->rivals)
                    if (r.symbol == a_sym)
                        return true;
            }
            return false;
        };

        std::unordered_map<uint64_t, std::string> seen_model64;
        for (const auto& vg : out.catalysts.vehicle_groups) {
            if (out.market.find_id(vg.ticker) == kInvalidTicker)
                warnings->push_back("Catalyst warning: vehicle group '" + vg.id + "' ticker '" + vg.ticker + "' not found");
            if (!vg.secondary_ticker.empty()) {
                if (out.market.find_id(vg.secondary_ticker) == kInvalidTicker)
                    warnings->push_back("Catalyst warning: vehicle group '" + vg.id + "' secondary_ticker '" + vg.secondary_ticker + "' not found");
                else if (vg.secondary_ticker == vg.ticker || are_rivals(vg.ticker, vg.secondary_ticker))
                    warnings->push_back("Catalyst warning: vehicle group '" + vg.id + "' has self/rival secondary_ticker '" + vg.secondary_ticker + "'");
            }
            for (const auto& m : vg.model_names) {
                uint64_t h = 0;
                if (!parse_hex_u64(m, h))
                    h = model_hash64(m);
                auto [it, inserted] = seen_model64.emplace(h, vg.id);
                if (!inserted) {
                    warnings->push_back("Catalyst warning: duplicate vehicle model '" + m + "' in '" + vg.id + "' (already in '" + it->second + "')");
                }
            }
        }
        for (const auto& z : out.catalysts.zone_affinities) {
            if (!z.explosion_ticker.empty() && out.market.find_id(z.explosion_ticker) == kInvalidTicker)
                warnings->push_back("Catalyst warning: zone '" + z.zone_name + "' explosion_ticker '" + z.explosion_ticker + "' not found");
            if (!z.robbery_ticker.empty() && out.market.find_id(z.robbery_ticker) == kInvalidTicker)
                warnings->push_back("Catalyst warning: zone '" + z.zone_name + "' robbery_ticker '" + z.robbery_ticker + "' not found");
            if (!z.gang_ticker.empty() && out.market.find_id(z.gang_ticker) == kInvalidTicker)
                warnings->push_back("Catalyst warning: zone '" + z.zone_name + "' gang_ticker '" + z.gang_ticker + "' not found");
        }
        for (const auto& r : out.catalysts.region_affinities) {
            if (!r.explosion_ticker.empty() && out.market.find_id(r.explosion_ticker) == kInvalidTicker)
                warnings->push_back("Catalyst warning: region '" + r.id + "' explosion_ticker '" + r.explosion_ticker + "' not found");
            if (!r.robbery_ticker.empty() && out.market.find_id(r.robbery_ticker) == kInvalidTicker)
                warnings->push_back("Catalyst warning: region '" + r.id + "' robbery_ticker '" + r.robbery_ticker + "' not found");
            if (!r.gang_ticker.empty() && out.market.find_id(r.gang_ticker) == kInvalidTicker)
                warnings->push_back("Catalyst warning: region '" + r.id + "' gang_ticker '" + r.gang_ticker + "' not found");
        }
        for (const auto& p : out.catalysts.poi_anchors) {
            if (out.market.find_id(p.ticker) == kInvalidTicker)
                warnings->push_back("Catalyst warning: POI '" + p.id + "' ticker '" + p.ticker + "' not found");
            bool in_region = false;
            for (const auto& r : out.catalysts.region_affinities) {
                if (p.pos.x >= r.min_x && p.pos.x <= r.max_x && p.pos.y >= r.min_y && p.pos.y <= r.max_y) {
                    in_region = true;
                    break;
                }
            }
            if (!in_region && !out.catalysts.region_affinities.empty())
                warnings->push_back("Catalyst warning: POI '" + p.id + "' is outside all region_affinities boxes");
        }
        auto check_macro_list = [&](const char* list_name, const std::vector<MacroDeltaRule>& rules) {
            for (const auto& r : rules) {
                if (out.market.find_id(r.symbol) == kInvalidTicker)
                    warnings->push_back(std::string("Catalyst warning: macro ") + list_name + " symbol '" + r.symbol + "' not found");
            }
        };
        check_macro_list("pursuit_boost", out.catalysts.macro.pursuit_boost);
        check_macro_list("pursuit_hurt", out.catalysts.macro.pursuit_hurt);
        check_macro_list("storm_hurt", out.catalysts.macro.storm_hurt);
        check_macro_list("storm_boost", out.catalysts.macro.storm_boost);
        if (!out.catalysts.macro.fallback_explosion_ticker.empty() &&
            out.market.find_id(out.catalysts.macro.fallback_explosion_ticker) == kInvalidTicker) {
            warnings->push_back("Catalyst warning: fallback_explosion_ticker '" + out.catalysts.macro.fallback_explosion_ticker + "' not found");
        }
        if (!out.catalysts.macro.fallback_robbery_ticker.empty() &&
            out.market.find_id(out.catalysts.macro.fallback_robbery_ticker) == kInvalidTicker) {
            warnings->push_back("Catalyst warning: fallback_robbery_ticker '" + out.catalysts.macro.fallback_robbery_ticker + "' not found");
        }
    }
    return out;
}

} // namespace hoodwink
