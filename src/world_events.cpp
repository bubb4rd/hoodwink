#include "hoodwink/world_events.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>

namespace hoodwink {

namespace {

constexpr uint32_t kWeatherThunder = 0xB677829Fu;
constexpr uint32_t kWeatherHail = 0x75A9E268u;
constexpr uint32_t kWeatherRain = 0x54A69840u;
constexpr uint32_t kWeatherFog = 0xD61BDE01u;
constexpr uint32_t kWeatherWind = 0x35369828u;

[[nodiscard]] bool is_vehicle_intact(const ObservedVehicle& v, bool require_driveable) noexcept
{
    if (v.is_dead || v.is_on_fire)
        return false;
    if (require_driveable && !v.is_driveable)
        return false;
    return (v.health > 0 || v.engine_health > 0.05f);
}

std::string humanize_group_label(const VehicleCatalystGroup& grp)
{
    if (!grp.label.empty())
        return grp.label;
    std::string out = grp.id;
    for (char& ch : out) {
        if (ch == '_')
            ch = ' ';
    }
    return out.empty() ? std::string("corporate vehicle") : out;
}

std::string capitalize_first(std::string s)
{
    if (!s.empty() && s[0] >= 'a' && s[0] <= 'z') {
        s[0] = static_cast<char>(s[0] - 'a' + 'A');
    }
    return s;
}

int catalyst_priority(CatalystKind k) noexcept
{
    switch (k) {
    case CatalystKind::Explosion:     return 5;
    case CatalystKind::Robbery:       return 4;
    case CatalystKind::Shootout:      return 4;
    case CatalystKind::VehicleWreck:  return 3;
    case CatalystKind::Fire:          return 2;
    case CatalystKind::VehicleHijack: return 1;
    default:                          return 0;
    }
}

[[nodiscard]] bool is_ped_alive(const ObservedPed& p) noexcept
{
    return !p.is_dead && p.health > 0;
}

std::string to_lower_copy(std::string_view s)
{
    std::string out;
    out.reserve(s.size());
    for (char ch : s) {
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(ch))));
    }
    return out;
}

bool contains_any(std::string_view haystack, std::initializer_list<std::string_view> needles) noexcept
{
    for (std::string_view n : needles) {
        if (!n.empty() && haystack.find(n) != std::string_view::npos)
            return true;
    }
    return false;
}

} // namespace

void WorldEventDetector::initialize(const EngineConfig& config,
                                    const MarketCatalog& market,
                                    const WorldCatalystCatalog& catalysts)
{
    config_ = config;
    market_ = market;
    catalysts_ = catalysts;
    reset();
}

void WorldEventDetector::update_config(const EngineConfig& config,
                                       const MarketCatalog& market,
                                       const WorldCatalystCatalog& catalysts)
{
    config_ = config;
    market_ = market;
    catalysts_ = catalysts;
}

void WorldEventDetector::reset() noexcept
{
    has_prev_obs_ = false;
    has_wallet_baseline_ = false;
    prev_fire_active_ = false;
    prev_in_mission_ = false;
    last_mission_node_ = 0;
    last_mission_id_.clear();
    last_mission_title_.clear();
    last_mission_spillover_sec_ = -999.0;
    prev_protagonist_hash_ = 0;
    prev_wallet_cash_ = 0;
    prev_wanted_level_ = 0;
    last_explosion_emit_sec_ = -999.0;
    last_fire_emit_sec_ = -999.0;
    last_vehicle_wreck_real_sec_ = -999.0;
    last_pileup_emit_sec_ = -999.0;
    last_shootout_emit_sec_ = -999.0;
    last_robbery_emit_sec_ = -999.0;
    last_patronage_emit_sec_ = -999.0;
    pursuit_accum_sec_ = 0.0;
    last_pursuit_emit_sec_ = -999.0;
    local_pursuit_accum_sec_ = 0.0;
    last_local_pursuit_emit_sec_ = -999.0;
    storm_accum_sec_ = 0.0;
    last_storm_emit_sec_ = -999.0;
    mild_weather_accum_sec_ = 0.0;
    last_mild_weather_emit_sec_ = -999.0;
    last_player_shot_real_sec_ = -999.0;
    last_obs_real_sec_ = 0.0;
    recent_civilian_wrecks_.clear();
    recent_armed_kills_.clear();
    recent_total_kills_.clear();
    last_combat_kill_pos_ = Vec3{};
    has_last_combat_kill_pos_ = false;
    recent_fuel_port_hits_.clear();
    recent_gang_hits_.clear();
    last_fuel_crunch_sec_ = -999.0;
    last_turf_war_sec_ = -999.0;
    last_nearby_poi_ = NearbyPoiInfo{};
    diagnostic_logs_.clear();
    tracked_vehicles_.clear();
    tracked_peds_.clear();
}

std::vector<std::string> WorldEventDetector::drain_diagnostic_logs()
{
    std::vector<std::string> out;
    out.swap(diagnostic_logs_);
    return out;
}

TickerId WorldEventDetector::resolve_ticker(std::string_view sym) const noexcept
{
    return market_.find_id(sym);
}

const PoiAnchor* WorldEventDetector::find_nearest_poi(const Vec3& pos) const noexcept
{
    const PoiAnchor* best = nullptr;
    float best_dist_sq = 1e20f;
    for (const auto& poi : catalysts_.poi_anchors) {
        if (std::abs(pos.z - poi.pos.z) > 65.0f)
            continue;
        const float radius = (poi.radius_m > 0.0f) ? poi.radius_m : config_.world.poi_match_radius_m;
        const float d2 = pos.dist_sq_2d(poi.pos);
        if (d2 <= radius * radius && d2 < best_dist_sq) {
            best = &poi;
            best_dist_sq = d2;
        }
    }
    return best;
}

const PoiAnchor* WorldEventDetector::find_nearest_poi_for_kinds(
    const Vec3& pos, const std::vector<std::string>& kinds) const noexcept
{
    if (kinds.empty())
        return nullptr;
    const PoiAnchor* best = nullptr;
    float best_dist_sq = 1e20f;
    for (const auto& poi : catalysts_.poi_anchors) {
        if (std::abs(pos.z - poi.pos.z) > 65.0f)
            continue;
        const bool kind_ok = std::find(kinds.begin(), kinds.end(), poi.kind) != kinds.end();
        if (!kind_ok)
            continue;
        const float radius = (poi.radius_m > 0.0f) ? poi.radius_m : config_.world.poi_match_radius_m;
        const float d2 = pos.dist_sq_2d(poi.pos);
        if (d2 <= radius * radius && d2 < best_dist_sq) {
            best = &poi;
            best_dist_sq = d2;
        }
    }
    return best;
}

WorldEventDetector::VehicleAttribution WorldEventDetector::resolve_vehicle_attribution(
    const VehicleCatalystGroup& grp,
    const ObservedVehicle& veh,
    const WorldObservation& obs) const noexcept
{
    VehicleAttribution attr{};
    const TickerId default_tid = resolve_ticker(grp.ticker);
    attr.ticker = default_tid;

    const float player_veh_d2 = obs.player_pos.dist_sq_2d(veh.pos);
    const bool near_player = (player_veh_d2 <= 160.0f * 160.0f);

    // 1) Compatible facility POI override (check vehicle's exact coordinates first, then player's).
    if (!grp.poi_override_kinds.empty()) {
        const PoiAnchor* poi = find_nearest_poi_for_kinds(veh.pos, grp.poi_override_kinds);
        if (!poi && near_player) {
            poi = find_nearest_poi_for_kinds(obs.player_pos, grp.poi_override_kinds);
        }
        if (poi) {
            const TickerId poi_tid = resolve_ticker(poi->ticker);
            if (poi_tid != kInvalidTicker) {
                attr.ticker = poi_tid;
                attr.matched_poi = poi;
                return attr;
            }
        }
    }

    // 2) Optional same-sector zone/region override for generic regional fleets (e.g. Fuel tankers
    //    operating around Draper Island / Ambrosia / South Coast outside a facility gate).
    if (grp.region_override_same_sector) {
        if (const auto* default_def = market_.by_id(default_tid)) {
            if (near_player) {
                if (const ZoneAffinityRule* zr = find_zone_rule(obs.current_zone_hash);
                    zr && !zr->explosion_ticker.empty()) {
                    if (const auto* z_def = market_.find(zr->explosion_ticker);
                        z_def && z_def->sector == default_def->sector) {
                        attr.ticker = z_def->id;
                        attr.matched_zone = zr;
                        return attr;
                    }
                }
            }
            if (const RegionAffinityRule* rr = find_region_rule(veh.pos);
                rr && !rr->explosion_ticker.empty()) {
                if (const auto* r_def = market_.find(rr->explosion_ticker);
                    r_def && r_def->sector == default_def->sector) {
                    attr.ticker = r_def->id;
                    attr.matched_region = rr;
                    return attr;
                }
            }
        }
    }

    return attr;
}

TickerId WorldEventDetector::resolve_safe_secondary(TickerId primary_tid,
                                                    std::string_view sec_sym,
                                                    double secondary_impact) const noexcept
{
    if (primary_tid == kInvalidTicker || sec_sym.empty())
        return kInvalidTicker;
    const TickerId sec_tid = resolve_ticker(sec_sym);
    if (sec_tid == kInvalidTicker || sec_tid == primary_tid)
        return kInvalidTicker;

    const auto* primary = market_.by_id(primary_tid);
    const auto* secondary = market_.by_id(sec_tid);
    if (!primary || !secondary)
        return kInvalidTicker;

    const bool primary_rivals_sec = std::any_of(
        primary->rivals.begin(), primary->rivals.end(),
        [sec_tid](const WeightedLink& r) { return r.target_id == sec_tid; });
    const bool sec_rivals_primary = std::any_of(
        secondary->rivals.begin(), secondary->rivals.end(),
        [primary_tid](const WeightedLink& r) { return r.target_id == primary_tid; });

    // Never hurt a direct rival as a secondary shock (eliminates boomerang contradictions).
    if (secondary_impact < 0.0 && (primary_rivals_sec || sec_rivals_primary))
        return kInvalidTicker;

    // If MarketEngine already lifts sec_tid via Hop-1 rival spillover on primary_tid, avoid
    // scheduling a redundant positive secondary shock that collides with cooldowns.
    if (secondary_impact > 0.0 && primary_rivals_sec)
        return kInvalidTicker;

    return sec_tid;
}

std::optional<PoiAnchor> WorldEventDetector::find_poi_by_id(std::string_view poi_id) const
{
    if (poi_id.empty())
        return std::nullopt;
    for (const auto& poi : catalysts_.poi_anchors) {
        if (poi.id == poi_id)
            return poi;
    }
    return std::nullopt;
}

std::optional<PoiAnchor> WorldEventDetector::find_nearest_poi_for_symbol(
    std::string_view sym, const Vec3& from_pos) const
{
    if (sym.empty())
        return std::nullopt;

    const TickerId target_tid = resolve_ticker(sym);
    const PoiAnchor* best = nullptr;
    float best_dist_sq = 1e30f;

    for (const auto& poi : catalysts_.poi_anchors) {
        const bool match = (target_tid != kInvalidTicker)
                               ? (resolve_ticker(poi.ticker) == target_tid)
                               : (poi.ticker == sym);
        if (!match)
            continue;
        const float d2 = from_pos.dist_sq_2d(poi.pos);
        if (d2 < best_dist_sq) {
            best_dist_sq = d2;
            best = &poi;
        }
    }
    if (best)
        return *best;

    // For ETFs without direct POIs, route to the nearest facility of their top constituents.
    if (target_tid != kInvalidTicker) {
        if (const auto* def = market_.by_id(target_tid); def && def->is_etf && !def->etf_constituents.empty()) {
            const PoiAnchor* etf_best = nullptr;
            float etf_best_d2 = 1e30f;
            for (const auto& c : def->etf_constituents) {
                for (const auto& poi : catalysts_.poi_anchors) {
                    if (resolve_ticker(poi.ticker) != c.target_id)
                        continue;
                    const float d2 = from_pos.dist_sq_2d(poi.pos);
                    if (d2 < etf_best_d2) {
                        etf_best_d2 = d2;
                        etf_best = &poi;
                    }
                }
            }
            if (etf_best)
                return *etf_best;
        }
    }
    return std::nullopt;
}

std::optional<PoiAnchor> WorldEventDetector::find_nearest_route_poi_for_symbol(
    std::string_view sym, const Vec3& from_pos) const
{
    if (auto direct = find_nearest_poi_for_symbol(sym, from_pos); direct.has_value())
        return direct;

    const TickerId target_tid = resolve_ticker(sym);
    const auto* def = market_.by_id(target_tid);
    if (!def)
        return std::nullopt;

    auto nearest_for_links = [&](const std::vector<WeightedLink>& links) -> std::optional<PoiAnchor> {
        const PoiAnchor* best = nullptr;
        float best_d2 = 1e30f;
        for (const auto& lk : links) {
            for (const auto& poi : catalysts_.poi_anchors) {
                if (resolve_ticker(poi.ticker) != lk.target_id)
                    continue;
                const float d2 = from_pos.dist_sq_2d(poi.pos);
                if (d2 < best_d2) {
                    best_d2 = d2;
                    best = &poi;
                }
            }
        }
        if (best) {
            PoiAnchor out = *best;
            out.label = "Partner: " + out.label;
            return out;
        }
        return std::nullopt;
    };

    if (auto ds = nearest_for_links(def->downstream); ds.has_value())
        return ds;
    if (auto rv = nearest_for_links(def->rivals); rv.has_value())
        return rv;

    // Sector-kind fallback (e.g. Auto -> auto_dealer, Beverages -> restaurant/convenience)
    std::vector<std::string> kinds;
    if (def->sector == "Auto")
        kinds = {"auto_dealer", "landmark"};
    else if (def->sector == "Beverages")
        kinds = {"restaurant", "convenience", "entertainment"};
    else if (def->sector == "Entertainment")
        kinds = {"entertainment", "hotel"};
    else if (def->sector == "Logistics")
        kinds = {"warehouse", "port"};
    if (!kinds.empty()) {
        const PoiAnchor* best = nullptr;
        float best_d2 = 1e30f;
        for (const auto& poi : catalysts_.poi_anchors) {
            if (std::find(kinds.begin(), kinds.end(), poi.kind) == kinds.end())
                continue;
            const float d2 = from_pos.dist_sq_2d(poi.pos);
            if (d2 < best_d2) {
                best_d2 = d2;
                best = &poi;
            }
        }
        if (best) {
            PoiAnchor out = *best;
            out.label = "Sector Hub: " + out.label;
            return out;
        }
    }
    return std::nullopt;
}

const ZoneAffinityRule* WorldEventDetector::find_zone_rule(uint32_t zone_hash) const noexcept
{
    if (zone_hash == 0u)
        return nullptr;
    const auto it = catalysts_.zone_hash_to_rule.find(zone_hash);
    if (it == catalysts_.zone_hash_to_rule.end())
        return nullptr;
    return &catalysts_.zone_affinities[it->second];
}

const RegionAffinityRule* WorldEventDetector::find_region_rule(const Vec3& pos) const noexcept
{
    // Prefer the tightest (smallest area) matching Leonida region when boxes overlap.
    const RegionAffinityRule* best = nullptr;
    float best_area = 1e30f;
    for (const auto& reg : catalysts_.region_affinities) {
        if (pos.x >= reg.min_x && pos.x <= reg.max_x &&
            pos.y >= reg.min_y && pos.y <= reg.max_y) {
            const float area = (reg.max_x - reg.min_x) * (reg.max_y - reg.min_y);
            if (area < best_area) {
                best = &reg;
                best_area = area;
            }
        }
    }
    return best;
}

const VehicleCatalystGroup* WorldEventDetector::find_vehicle_group(uint64_t model_hash) const noexcept
{
    if (model_hash == 0u)
        return nullptr;
    // Primary lookup: exact GTA VI 1.0.2.1 64-bit MurmurHash3_x64_128 model hash.
    if (const auto it64 = catalysts_.model64_to_group.find(model_hash);
        it64 != catalysts_.model64_to_group.end()) {
        return &catalysts_.vehicle_groups[it64->second];
    }
    // Secondary fallback: legacy 32-bit JOAAT32 hash (e.g. unit tests or 32-bit custom hashes).
    if ((model_hash >> 32u) == 0u) {
        const uint32_t low32 = static_cast<uint32_t>(model_hash & 0xFFFFFFFFull);
        if (const auto it32 = catalysts_.model32_to_group.find(low32);
            it32 != catalysts_.model32_to_group.end()) {
            return &catalysts_.vehicle_groups[it32->second];
        }
    }
    return nullptr;
}

std::vector<DetectedCatalyst> WorldEventDetector::process(const WorldObservation& obs)
{
    std::vector<DetectedCatalyst> out;
    if (!obs.game_ready || obs.game_paused)
        return out;

    // Update nearby corporate facility & district/turf radar on every valid observation.
    {
        constexpr float kRadarRadiusM = 180.0f;
        const PoiAnchor* radar_best = nullptr;
        float radar_best_d2 = 1e20f;
        for (const auto& poi : catalysts_.poi_anchors) {
            if (std::abs(obs.player_pos.z - poi.pos.z) > 85.0f)
                continue;
            const float eff_r = std::max(kRadarRadiusM, poi.radius_m);
            const float d2 = obs.player_pos.dist_sq_2d(poi.pos);
            if (d2 <= eff_r * eff_r && d2 < radar_best_d2) {
                radar_best = &poi;
                radar_best_d2 = d2;
            }
        }
        const RegionAffinityRule* radar_reg = find_region_rule(obs.player_pos);
        if (radar_best) {
            last_nearby_poi_.valid = true;
            last_nearby_poi_.is_district_fallback = false;
            last_nearby_poi_.poi_id = radar_best->id;
            last_nearby_poi_.label = radar_best->label;
            last_nearby_poi_.symbol = radar_best->ticker;
            last_nearby_poi_.kind = radar_best->kind;
            last_nearby_poi_.region_label = radar_reg ? radar_reg->label : "";
            last_nearby_poi_.gang_symbol = radar_reg ? radar_reg->gang_ticker : "";
            last_nearby_poi_.pos = radar_best->pos;
            last_nearby_poi_.distance_m = std::sqrt(radar_best_d2);
        } else if (radar_reg) {
            last_nearby_poi_.valid = true;
            last_nearby_poi_.is_district_fallback = true;
            last_nearby_poi_.poi_id = radar_reg->id;
            last_nearby_poi_.label = radar_reg->label;
            last_nearby_poi_.symbol = !radar_reg->gang_ticker.empty()
                                          ? radar_reg->gang_ticker
                                          : radar_reg->explosion_ticker;
            last_nearby_poi_.kind = "district";
            last_nearby_poi_.region_label = radar_reg->label;
            last_nearby_poi_.gang_symbol = radar_reg->gang_ticker;
            last_nearby_poi_.pos = obs.player_pos;
            last_nearby_poi_.distance_m = 0.0f;
        } else {
            last_nearby_poi_ = NearbyPoiInfo{};
        }
    }

    // Protagonist switch guard (Jason <-> Lucia): re-baseline cash/wanted/vehicles to avoid fake robberies.
    const bool protagonist_swapped =
        obs.character_swap_active ||
        (obs.protagonist_hash != 0u && prev_protagonist_hash_ != 0u &&
         obs.protagonist_hash != prev_protagonist_hash_);
    if (protagonist_swapped) {
        if (obs.wallet_valid) {
            prev_wallet_cash_ = obs.wallet_cash_usd;
            has_wallet_baseline_ = true;
        }
        prev_wanted_level_ = obs.wanted_level;
        prev_in_mission_ = obs.in_mission_or_cutscene;
        if (obs.in_mission_or_cutscene) {
            last_mission_node_ = obs.active_mission_node;
            last_mission_id_ = obs.active_mission_id;
            last_mission_title_ = obs.active_mission_title;
        }
        tracked_vehicles_.clear();
        tracked_peds_.clear();
        recent_civilian_wrecks_.clear();
        recent_armed_kills_.clear();
        recent_total_kills_.clear();
        has_last_combat_kill_pos_ = false;
        pursuit_accum_sec_ = 0.0;
        local_pursuit_accum_sec_ = 0.0;
        if (obs.protagonist_hash != 0u)
            prev_protagonist_hash_ = obs.protagonist_hash;
        last_obs_real_sec_ = obs.real_seconds;
        return out;
    }
    if (obs.protagonist_hash != 0u) {
        prev_protagonist_hash_ = obs.protagonist_hash;
    }

    const double dt = has_prev_obs_ ? std::clamp(obs.real_seconds - last_obs_real_sec_, 0.0, 5.0) : 0.0;
    last_obs_real_sec_ = obs.real_seconds;

    if (!has_prev_obs_) {
        has_prev_obs_ = true;
        if (obs.wallet_valid) {
            prev_wallet_cash_ = obs.wallet_cash_usd;
            has_wallet_baseline_ = true;
        }
        prev_wanted_level_ = obs.wanted_level;
        prev_in_mission_ = obs.in_mission_or_cutscene;
        if (obs.in_mission_or_cutscene) {
            last_mission_node_ = obs.active_mission_node;
            last_mission_id_ = obs.active_mission_id;
            last_mission_title_ = obs.active_mission_title;
        }
        for (const auto& v : obs.nearby_vehicles) {
            TrackedVehicleState tv;
            tv.model_hash = v.model_hash;
            tv.started_driveable = v.is_driveable;
            tv.was_alive = is_vehicle_intact(v, tv.started_driveable);
            tv.was_player_driving = v.player_driving;
            tv.had_npc_driver = v.had_npc_driver;
            tv.last_seen_real_sec = obs.real_seconds;
            tracked_vehicles_[v.handle_id] = tv;
        }
        for (const auto& p : obs.nearby_peds) {
            TrackedPedState tp;
            tp.was_alive = is_ped_alive(p);
            tp.was_armed = p.is_armed || p.is_shooting;
            tp.was_shooting = p.is_shooting;
            tp.last_seen_real_sec = obs.real_seconds;
            tracked_peds_[p.handle_id] = tp;
        }
        return out;
    }

    const bool crime_allowed = !obs.in_mission_or_cutscene && !obs.player_dead && !obs.player_arrested;
    const PoiAnchor* near_poi = find_nearest_poi(obs.player_pos);
    const ZoneAffinityRule* zone_rule = find_zone_rule(obs.current_zone_hash);
    const RegionAffinityRule* region_rule = find_region_rule(obs.player_pos);
    const double base_delay = std::clamp(
        config_.world.default_news_delay_real_seconds,
        config_.world.min_news_delay_real_seconds,
        config_.world.max_news_delay_real_seconds);
    auto clamp_delay = [&](double mult) noexcept -> double {
        return std::clamp(
            base_delay * mult,
            config_.world.min_news_delay_real_seconds,
            config_.world.max_news_delay_real_seconds);
    };

    if (obs.in_mission_or_cutscene) {
        if (obs.active_mission_node != 0u)
            last_mission_node_ = obs.active_mission_node;
        if (!obs.active_mission_id.empty())
            last_mission_id_ = obs.active_mission_id;
        if (!obs.active_mission_title.empty())
            last_mission_title_ = obs.active_mission_title;
    }

    if (crime_allowed && (obs.player_shooting || obs.explosion_near_player)) {
        last_player_shot_real_sec_ = obs.real_seconds;
    }
    const bool recently_engaged = crime_allowed && (obs.real_seconds - last_player_shot_real_sec_) <= 6.0;

    // -------------------------------------------------------------------------
    // 1) Vehicle Wreck & Corporate Hijack Detection (Pool Delta Tracking)
    // -------------------------------------------------------------------------
    bool player_vehicle_wreck_this_tick = false;
    const float engaged_wreck_radius = std::max(125.0f, config_.world.vehicle_scan_radius_m);

    for (const auto& v : obs.nearby_vehicles) {
        auto it = tracked_vehicles_.find(v.handle_id);

        if (it == tracked_vehicles_.end()) {
            TrackedVehicleState tv;
            tv.model_hash = v.model_hash;
            tv.started_driveable = v.is_driveable;
            tv.was_alive = is_vehicle_intact(v, tv.started_driveable);
            tv.was_player_driving = v.player_driving;
            tv.had_npc_driver = v.had_npc_driver;
            tv.last_seen_real_sec = obs.real_seconds;

            // Detect fast carjacking even on the very first observed frame!
            const bool fast_hijack = v.player_jacking || (obs.player_jacking && v.player_driving);
            if (fast_hijack) {
                tv.hijack_reported = true;
                if (crime_allowed) {
                    const VehicleCatalystGroup* grp = find_vehicle_group(v.model_hash);
                    if (grp) {
                        const VehicleAttribution attr = resolve_vehicle_attribution(*grp, v, obs);
                        if (attr.ticker != kInvalidTicker) {
                            const std::string fl = humanize_group_label(*grp);
                            const double sec_imp = -0.025;
                            DetectedCatalyst c;
                            c.ticker = attr.ticker;
                            c.secondary_ticker = resolve_safe_secondary(attr.ticker, grp->secondary_ticker, sec_imp);
                            c.kind = CatalystKind::VehicleHijack;
                            c.signed_return_impact = -grp->hijack_severity;
                            c.secondary_impact = (c.secondary_ticker != kInvalidTicker) ? sec_imp : 0.0;
                            c.news_delay_seconds = clamp_delay(0.85);
                            c.player_caused = true;
                            c.label = attr.matched_poi
                                          ? (capitalize_first(fl) + " hijacked at " + attr.matched_poi->label)
                                          : ("Hijacking reported involving " + fl);
                            out.push_back(std::move(c));
                        }
                    }
                }
            }

            tracked_vehicles_[v.handle_id] = tv;
            continue;
        }

        auto& tv = it->second;
        tv.last_seen_real_sec = obs.real_seconds;
        const bool alive_now = is_vehicle_intact(v, tv.started_driveable);

        const VehicleCatalystGroup* grp = find_vehicle_group(v.model_hash);

        // Transition: observed alive -> destroyed / engulfed in fire / disabled!
        if (tv.was_alive && !alive_now && !tv.wreck_reported) {
            tv.wreck_reported = true;
            if (crime_allowed) {
                const float dist_sq_2d = obs.player_pos.dist_sq_2d(v.pos);
                const bool likely_player_caused =
                    (dist_sq_2d <= 45.0f * 45.0f) ||
                    (recently_engaged && dist_sq_2d <= engaged_wreck_radius * engaged_wreck_radius) ||
                    obs.player_shooting || obs.explosion_near_player ||
                    obs.wanted_level >= 1 || tv.was_player_driving || v.player_driving;

                if (grp) {
                    const VehicleAttribution attr = resolve_vehicle_attribution(*grp, v, obs);
                    if (attr.ticker != kInvalidTicker) {
                        const std::string fl = humanize_group_label(*grp);
                        const double sec_imp = -grp->wreck_severity * 0.35;
                        const TickerId default_tid = resolve_ticker(grp->ticker);

                        DetectedCatalyst c;
                        c.ticker = attr.ticker;
                        c.secondary_ticker = resolve_safe_secondary(attr.ticker, grp->secondary_ticker, sec_imp);
                        c.kind = CatalystKind::VehicleWreck;
                        c.signed_return_impact = -grp->wreck_severity;
                        c.secondary_impact = (c.secondary_ticker != kInvalidTicker) ? sec_imp : 0.0;
                        c.news_delay_seconds = base_delay;
                        c.player_caused = likely_player_caused;
                        if (attr.matched_poi) {
                            c.label = capitalize_first(fl) + " destroyed at " + attr.matched_poi->label;
                        } else if (attr.matched_zone) {
                            c.label = capitalize_first(fl) + " destroyed in " + attr.matched_zone->label;
                        } else if (attr.matched_region && attr.ticker != default_tid) {
                            c.label = capitalize_first(fl) + " destroyed in " + attr.matched_region->label;
                        } else {
                            c.label = "Corporate fleet loss reported — " + fl + " destroyed";
                        }
                        out.push_back(std::move(c));

                        if (likely_player_caused) {
                            player_vehicle_wreck_this_tick = true;
                            last_vehicle_wreck_real_sec_ = obs.real_seconds;
                        }
                    }
                } else if (likely_player_caused) {
                    // Unmapped civilian vehicle wreck: track for multi-car highway pileup insurance claims!
                    recent_civilian_wrecks_.push_back(obs.real_seconds);
                    if (config_.world.log_world_catalysts && v.model_hash != 0u) {
                        char dbuf[256];
                        std::snprintf(
                            dbuf, sizeof(dbuf),
                            "[Hoodwink World] Unmapped vehicle wrecked: hash=0x%016llX pos=(%.1f,%.1f,%.1f) poi=%s reg=%s",
                            static_cast<unsigned long long>(v.model_hash),
                            v.pos.x, v.pos.y, v.pos.z,
                            near_poi ? near_poi->id.c_str() : "none",
                            region_rule ? region_rule->id.c_str() : "none");
                        diagnostic_logs_.emplace_back(dbuf);
                    }
                }
            }
        }

        // Transition: NPC-operated corporate vehicle -> hijacked by player, OR parked
        // high-value/corporate vehicle stolen under wanted/witness/facility-lot scrutiny!
        const bool npc_hijack_now =
            ((!tv.was_player_driving && v.player_driving && tv.had_npc_driver) ||
             v.player_jacking ||
             (obs.player_jacking && v.player_driving && !tv.was_player_driving));
        const bool parked_theft_now =
            (!npc_hijack_now && !tv.was_player_driving && v.player_driving &&
             (obs.wanted_level >= 1 || obs.law_incident_active || obs.witnesses_active || near_poi != nullptr));
        if ((npc_hijack_now || parked_theft_now) && !tv.hijack_reported) {
            tv.hijack_reported = true;
            if (grp && crime_allowed) {
                const VehicleAttribution attr = resolve_vehicle_attribution(*grp, v, obs);
                if (attr.ticker != kInvalidTicker) {
                    const std::string fl = humanize_group_label(*grp);
                    const double sec_imp = -0.025;
                    const double sev = parked_theft_now ? (grp->hijack_severity * 0.75) : grp->hijack_severity;
                    DetectedCatalyst c;
                    c.ticker = attr.ticker;
                    c.secondary_ticker = resolve_safe_secondary(attr.ticker, grp->secondary_ticker, sec_imp);
                    c.kind = CatalystKind::VehicleHijack;
                    c.signed_return_impact = -sev;
                    c.secondary_impact = (c.secondary_ticker != kInvalidTicker) ? sec_imp : 0.0;
                    c.news_delay_seconds = clamp_delay(0.85);
                    c.player_caused = true;
                    if (parked_theft_now) {
                        c.label = attr.matched_poi
                                      ? (capitalize_first(fl) + " stolen from " + attr.matched_poi->label)
                                      : ("Parked " + fl + " stolen in commercial theft");
                    } else {
                        c.label = attr.matched_poi
                                      ? (capitalize_first(fl) + " hijacked at " + attr.matched_poi->label)
                                      : ("Hijacking reported involving " + fl);
                    }
                    out.push_back(std::move(c));
                }
            }
        }

        tv.was_alive = alive_now;
        tv.was_player_driving = v.player_driving;
        if (v.had_npc_driver)
            tv.had_npc_driver = true;
    }

    // Prune stale vehicles not seen for > 45 seconds.
    for (auto it = tracked_vehicles_.begin(); it != tracked_vehicles_.end();) {
        if ((obs.real_seconds - it->second.last_seen_real_sec) > 45.0) {
            it = tracked_vehicles_.erase(it);
        } else {
            ++it;
        }
    }

    // Multi-vehicle civilian pileup detector (3+ unmapped cars wrecked within 45s -> auto insurer hit).
    recent_civilian_wrecks_.erase(
        std::remove_if(recent_civilian_wrecks_.begin(), recent_civilian_wrecks_.end(),
                       [&](double t) { return (obs.real_seconds - t) > 45.0; }),
        recent_civilian_wrecks_.end());
    if (crime_allowed && recent_civilian_wrecks_.size() >= 3 &&
        (obs.real_seconds - last_pileup_emit_sec_) >= 30.0) {
        last_pileup_emit_sec_ = obs.real_seconds;
        recent_civilian_wrecks_.clear();

        const TickerId esp_tid = resolve_ticker("ESP");
        const TickerId amt_tid = resolve_ticker("AMT");
        if (esp_tid != kInvalidTicker) {
            DetectedCatalyst c;
            c.ticker = esp_tid;
            c.kind = CatalystKind::VehicleWreck;
            c.signed_return_impact = -0.075;
            c.news_delay_seconds = clamp_delay(0.95);
            c.player_caused = true;
            c.label = "Multi-vehicle pileup drives Leonida auto insurance claims surge";
            out.push_back(std::move(c));
        }
        if (amt_tid != kInvalidTicker) {
            DetectedCatalyst c2;
            c2.ticker = amt_tid;
            c2.kind = CatalystKind::VehicleWreck;
            c2.signed_return_impact = -0.045;
            c2.news_delay_seconds = clamp_delay(1.05);
            c2.player_caused = true;
            c2.label = "Mass traffic carnage raises commercial auto claims";
            out.push_back(std::move(c2));
        }
    }

    // -------------------------------------------------------------------------
    // 1b) Gunfight, Gang Hideout Raid & Commercial Shootout Detection (Ped Pool)
    // -------------------------------------------------------------------------
    for (const auto& p : obs.nearby_peds) {
        const bool alive_now = is_ped_alive(p);
        auto it = tracked_peds_.find(p.handle_id);
        if (it == tracked_peds_.end()) {
            TrackedPedState tp;
            tp.was_alive = alive_now;
            tp.was_armed = p.is_armed || p.is_shooting;
            tp.was_shooting = p.is_shooting;
            tp.last_seen_real_sec = obs.real_seconds;
            tracked_peds_[p.handle_id] = tp;
            continue;
        }
        auto& tp = it->second;
        tp.last_seen_real_sec = obs.real_seconds;
        if (alive_now) {
            if (p.is_armed || p.is_shooting)
                tp.was_armed = true;
            if (p.is_shooting)
                tp.was_shooting = true;
        } else if (tp.was_alive && !tp.death_reported) {
            tp.death_reported = true;
            if (crime_allowed) {
                const float d2 = obs.player_pos.dist_sq_2d(p.pos);
                const bool combat_relevant =
                    recently_engaged || obs.player_shooting || obs.explosion_near_player ||
                    obs.wanted_level >= 1 || obs.law_incident_active ||
                    tp.was_shooting || (tp.was_armed && d2 <= 55.0f * 55.0f) ||
                    (d2 <= 30.0f * 30.0f);
                if (combat_relevant) {
                    recent_total_kills_.push_back(obs.real_seconds);
                    if (tp.was_armed || tp.was_shooting) {
                        recent_armed_kills_.push_back(obs.real_seconds);
                    }
                    last_combat_kill_pos_ = p.pos;
                    has_last_combat_kill_pos_ = true;
                }
            }
        }
        tp.was_alive = alive_now;
    }

    for (auto it = tracked_peds_.begin(); it != tracked_peds_.end();) {
        if ((obs.real_seconds - it->second.last_seen_real_sec) > 45.0) {
            it = tracked_peds_.erase(it);
        } else {
            ++it;
        }
    }

    auto prune_combat = [&](std::vector<double>& ts) {
        ts.erase(std::remove_if(ts.begin(), ts.end(),
                                [&](double t) { return (obs.real_seconds - t) > 45.0; }),
                 ts.end());
    };
    prune_combat(recent_armed_kills_);
    prune_combat(recent_total_kills_);

    if (crime_allowed && (obs.real_seconds - last_shootout_emit_sec_) >= 30.0) {
        const Vec3 combat_pos = has_last_combat_kill_pos_ ? last_combat_kill_pos_ : obs.player_pos;
        const PoiAnchor* combat_poi = find_nearest_poi(combat_pos);
        if (!combat_poi)
            combat_poi = near_poi;
        const RegionAffinityRule* combat_region = find_region_rule(combat_pos);
        if (!combat_region)
            combat_region = region_rule;

        const bool at_gang_poi = (combat_poi != nullptr && combat_poi->kind == "gang_turf");
        const bool is_heavy_police_battle = (obs.law_pursuers >= 3 || obs.wanted_level >= 3);
        const bool gang_raid_triggered =
            (at_gang_poi && recent_armed_kills_.size() >= 2) ||
            (recent_armed_kills_.size() >= 3 && !is_heavy_police_battle &&
             (combat_poi == nullptr || at_gang_poi));
        const bool facility_shootout_triggered =
            !gang_raid_triggered && combat_poi != nullptr && !at_gang_poi &&
            (recent_total_kills_.size() >= 2 ||
             (recent_armed_kills_.size() >= 1 && (obs.wanted_level >= 1 || obs.law_incident_active)));
        const bool police_gunbattle_triggered =
            !gang_raid_triggered && !facility_shootout_triggered &&
            is_heavy_police_battle && recent_armed_kills_.size() >= 3;
        const bool street_shootout_triggered =
            !gang_raid_triggered && !facility_shootout_triggered && !police_gunbattle_triggered &&
            recent_total_kills_.size() >= 4;

        const std::string district_label =
            zone_rule ? zone_rule->label
                      : (combat_region ? combat_region->label : std::string("Leonida"));

        if (gang_raid_triggered) {
            TickerId tid = kInvalidTicker;
            std::string label;
            if (at_gang_poi) {
                tid = resolve_ticker(combat_poi->ticker);
                label = "Armed turf raid hits " + combat_poi->label;
            } else if (zone_rule && !zone_rule->gang_ticker.empty()) {
                tid = resolve_ticker(zone_rule->gang_ticker);
                label = "Gang hideout shootout rocks " + zone_rule->label;
            } else if (combat_region && !combat_region->gang_ticker.empty()) {
                tid = resolve_ticker(combat_region->gang_ticker);
                label = "Gang hideout shootout rocks " + combat_region->label;
            } else {
                tid = resolve_ticker("YAYO");
                label = "Gang hideout shootout erupts across Leonida";
            }

            if (tid != kInvalidTicker) {
                last_shootout_emit_sec_ = obs.real_seconds;
                const size_t kills = std::clamp<size_t>(recent_armed_kills_.size(), 2, 7);
                const double sev = std::clamp(0.110 + 0.018 * static_cast<double>(kills - 2), 0.11, 0.19);
                const double ammu_boost = 0.045;
                recent_armed_kills_.clear();
                recent_total_kills_.clear();

                DetectedCatalyst c;
                c.ticker = tid;
                c.secondary_ticker = resolve_safe_secondary(tid, "AMMU", ammu_boost);
                c.kind = CatalystKind::Shootout;
                c.signed_return_impact = -sev;
                c.secondary_impact = (c.secondary_ticker != kInvalidTicker) ? ammu_boost : 0.0;
                c.news_delay_seconds = clamp_delay(0.85);
                c.player_caused = true;
                c.label = std::move(label);
                out.push_back(std::move(c));
            }
        } else if (facility_shootout_triggered) {
            const TickerId tid = resolve_ticker(combat_poi->ticker);
            if (tid != kInvalidTicker) {
                last_shootout_emit_sec_ = obs.real_seconds;
                const double sev = std::clamp(0.085 * combat_poi->severity_mult, 0.06, 0.16);
                const double grp_boost = 0.035;
                recent_armed_kills_.clear();
                recent_total_kills_.clear();

                DetectedCatalyst c;
                c.ticker = tid;
                c.secondary_ticker = resolve_safe_secondary(tid, "GRP", grp_boost);
                c.kind = CatalystKind::Shootout;
                c.signed_return_impact = -sev;
                c.secondary_impact = (c.secondary_ticker != kInvalidTicker) ? grp_boost : 0.0;
                c.news_delay_seconds = clamp_delay(0.85);
                c.player_caused = true;
                c.label = "Armed shootout disrupts " + combat_poi->label;
                out.push_back(std::move(c));
            }
        } else if (police_gunbattle_triggered) {
            last_shootout_emit_sec_ = obs.real_seconds;
            recent_armed_kills_.clear();
            recent_total_kills_.clear();

            const TickerId esp_tid = resolve_ticker("ESP");
            const TickerId wzl_tid = resolve_ticker("WZL");
            if (esp_tid != kInvalidTicker) {
                const double ammu_boost = 0.045;
                DetectedCatalyst c;
                c.ticker = esp_tid;
                c.secondary_ticker = resolve_safe_secondary(esp_tid, "AMMU", ammu_boost);
                c.kind = CatalystKind::Shootout;
                c.signed_return_impact = -0.085;
                c.secondary_impact = (c.secondary_ticker != kInvalidTicker) ? ammu_boost : 0.0;
                c.news_delay_seconds = clamp_delay(0.80);
                c.player_caused = true;
                c.label = "Heavy police gunbattle rattles " + district_label;
                out.push_back(std::move(c));
            }
            if (wzl_tid != kInvalidTicker) {
                DetectedCatalyst w;
                w.ticker = wzl_tid;
                w.kind = CatalystKind::Shootout;
                w.signed_return_impact = 0.030;
                w.news_delay_seconds = clamp_delay(0.80);
                w.player_caused = true;
                w.label = "Breaking coverage of " + district_label + " gunbattle lifts ratings";
                out.push_back(std::move(w));
            }
        } else if (street_shootout_triggered) {
            TickerId tid = kInvalidTicker;
            if (zone_rule && !zone_rule->robbery_ticker.empty())
                tid = resolve_ticker(zone_rule->robbery_ticker);
            else if (combat_region && !combat_region->robbery_ticker.empty())
                tid = resolve_ticker(combat_region->robbery_ticker);
            else
                tid = resolve_ticker("ESP");

            if (tid != kInvalidTicker) {
                last_shootout_emit_sec_ = obs.real_seconds;
                const double grp_boost = 0.035;
                recent_armed_kills_.clear();
                recent_total_kills_.clear();

                DetectedCatalyst c;
                c.ticker = tid;
                c.secondary_ticker = resolve_safe_secondary(tid, "GRP", grp_boost);
                c.kind = CatalystKind::Shootout;
                c.signed_return_impact = -0.080;
                c.secondary_impact = (c.secondary_ticker != kInvalidTicker) ? grp_boost : 0.0;
                c.news_delay_seconds = clamp_delay(0.85);
                c.player_caused = true;
                c.label = "Deadly street shootout disrupts " + district_label;
                out.push_back(std::move(c));
            }
        }
    }

    // -------------------------------------------------------------------------
    // 2) Explosions & Major Fires near Mapped Facilities / Zones
    // -------------------------------------------------------------------------
    const bool fire_active_now = (obs.fires_near_player >= 3);
    const double fire_cooldown = prev_fire_active_ ? 65.0 : 20.0;
    const bool suppress_generic_explosion =
        (near_poi == nullptr) &&
        (player_vehicle_wreck_this_tick || (obs.real_seconds - last_vehicle_wreck_real_sec_) <= 2.5);
    const bool suppress_generic_fire =
        (near_poi == nullptr) &&
        (player_vehicle_wreck_this_tick || (obs.real_seconds - last_vehicle_wreck_real_sec_) <= 4.0);

    if (crime_allowed && obs.explosion_near_player && !suppress_generic_explosion &&
        (obs.real_seconds - last_explosion_emit_sec_) >= 12.0) {
        last_explosion_emit_sec_ = obs.real_seconds;

        TickerId tid = kInvalidTicker;
        double severity = 0.11;
        std::string label = "Explosion reported in commercial district";

        if (near_poi) {
            tid = resolve_ticker(near_poi->ticker);
            severity = 0.125 * near_poi->severity_mult;
            label = "Major explosion reported at " + near_poi->label;
        } else if (zone_rule && !zone_rule->explosion_ticker.empty()) {
            tid = resolve_ticker(zone_rule->explosion_ticker);
            severity = 0.095;
            label = "Blast reported in " + zone_rule->label;
        } else if (region_rule && !region_rule->explosion_ticker.empty()) {
            tid = resolve_ticker(region_rule->explosion_ticker);
            severity = 0.090;
            label = "Explosion reported in " + region_rule->label;
        } else {
            tid = resolve_ticker(catalysts_.macro.fallback_explosion_ticker);
            severity = 0.075;
            label = "Major blast triggers regional property claims";
        }

        if (tid != kInvalidTicker) {
            const double sec_imp = -0.025;
            DetectedCatalyst c;
            c.ticker = tid;
            c.secondary_ticker = resolve_safe_secondary(tid, "ESP", sec_imp);
            c.kind = CatalystKind::Explosion;
            c.signed_return_impact = -std::clamp(severity, 0.04, 0.22);
            c.secondary_impact = (c.secondary_ticker != kInvalidTicker) ? sec_imp : 0.0;
            c.news_delay_seconds = base_delay;
            c.player_caused = true;
            c.label = std::move(label);
            out.push_back(std::move(c));
        }
    } else if (crime_allowed && fire_active_now && !suppress_generic_fire &&
               (obs.real_seconds - last_fire_emit_sec_) >= fire_cooldown) {
        last_fire_emit_sec_ = obs.real_seconds;
        TickerId tid = kInvalidTicker;
        std::string fire_label;
        if (near_poi) {
            tid = resolve_ticker(near_poi->ticker);
            fire_label = "Active fire damaging " + near_poi->label;
        } else if (zone_rule && !zone_rule->explosion_ticker.empty()) {
            tid = resolve_ticker(zone_rule->explosion_ticker);
            fire_label = "Commercial blaze reported in " + zone_rule->label;
        } else if (region_rule && !region_rule->explosion_ticker.empty()) {
            tid = resolve_ticker(region_rule->explosion_ticker);
            fire_label = "Commercial blaze reported in " + region_rule->label;
        } else {
            tid = resolve_ticker(catalysts_.macro.fallback_explosion_ticker);
            fire_label = "Uncontained fire triggers regional property claims";
        }
        if (tid != kInvalidTicker) {
            const double sec_imp = -0.02;
            DetectedCatalyst c;
            c.ticker = tid;
            c.secondary_ticker = resolve_safe_secondary(tid, "ESP", sec_imp);
            c.kind = CatalystKind::Fire;
            c.signed_return_impact = -0.085;
            c.secondary_impact = (c.secondary_ticker != kInvalidTicker) ? sec_imp : 0.0;
            c.news_delay_seconds = clamp_delay(1.1);
            c.player_caused = true;
            c.label = std::move(fire_label);
            out.push_back(std::move(c));
        }
    }

    // -------------------------------------------------------------------------
    // 3) Robbery Detection, Post-Mission Spillover & Legal Patronage Micro-Catalyst
    // -------------------------------------------------------------------------
    const bool wallet_ready = obs.wallet_valid && has_wallet_baseline_;
    const int64_t wallet_delta = wallet_ready ? (obs.wallet_cash_usd - prev_wallet_cash_) : 0;
    const bool wanted_jumped = obs.wanted_level > prev_wanted_level_;
    const bool mission_just_ended = prev_in_mission_ && !obs.in_mission_or_cutscene;
    const int64_t robbery_min_gain =
        (near_poi != nullptr)
            ? std::max<int64_t>(50, config_.world.wallet_robbery_min_gain_usd / 2)
            : config_.world.wallet_robbery_min_gain_usd;
    const bool cash_robbery_clue =
        wallet_ready && !mission_just_ended &&
        wallet_delta >= robbery_min_gain &&
        (obs.wanted_level >= 1 || obs.law_incident_active || obs.witnesses_active);
    const bool armed_holdup_clue =
        near_poi != nullptr && wanted_jumped && (obs.player_shooting || obs.law_incident_active);

    const bool has_mission_identity =
        (last_mission_node_ != 0u) || !last_mission_id_.empty() || !last_mission_title_.empty();
    if (mission_just_ended && !obs.player_dead && !obs.player_arrested &&
        (obs.real_seconds - last_mission_spillover_sec_) >= 60.0 &&
        (has_mission_identity || (wallet_ready && wallet_delta >= 5000))) {
        // Post-mission spillover: emit lore-accurate market reaction based on the completed
        // GTA VI story mission (or high-profile score payout) without adding FIB heat!
        const std::string key = to_lower_copy(last_mission_id_ + " " + last_mission_title_);
        TickerId primary_tid = kInvalidTicker;
        TickerId secondary_tid = kInvalidTicker;
        double primary_delta = 0.0;
        double secondary_delta = 0.0;
        std::string m_label;

        if (contains_any(key, {"ban_", "bank", "cartel heist", "credit check", "buck me"})) {
            primary_tid = resolve_ticker(contains_any(key, {"sinfrontera", "ban_"}) ? "SIN" : "FLC");
            secondary_tid = resolve_ticker("GRP");
            primary_delta = -0.055;
            secondary_delta = 0.045;
            m_label = "Major Leonida vault breach rattles regional banking desks";
        } else if (contains_any(key, {"air_gang", "com_kbos_", "bil_", "dirty work"})) {
            const std::string gsym =
                (zone_rule && !zone_rule->gang_ticker.empty())
                    ? zone_rule->gang_ticker
                    : ((region_rule && !region_rule->gang_ticker.empty()) ? region_rule->gang_ticker : std::string("YAYO"));
            primary_tid = resolve_ticker(gsym);
            secondary_tid = resolve_ticker("AMMU");
            primary_delta = -0.060;
            secondary_delta = 0.040;
            m_label = "Underworld turf shakeup sends Leonida street coins swinging";
        } else if (contains_any(key, {"air_", "vcia", "plane", "clear skies", "swamped", "dodo", "heli"})) {
            primary_tid = resolve_ticker("FLY");
            secondary_tid = resolve_ticker("ALA");
            primary_delta = -0.055;
            secondary_delta = 0.035;
            m_label = "Airspace security incident at VCIA disrupts carrier schedules";
        } else if (contains_any(key, {"coa_ship", "coa_raid", "maritime", "fishing"})) {
            primary_tid = resolve_ticker("BLG");
            secondary_tid = resolve_ticker("JTS");
            primary_delta = -0.050;
            secondary_delta = 0.035;
            m_label = "Offshore maritime raid slows Leonida shipping lanes";
        } else if (contains_any(key, {"clb_", "mny_hotel", "mny_party", "ocean beach", "party", "headliners"})) {
            primary_tid = resolve_ticker("VVE");
            secondary_tid = resolve_ticker("WZL");
            primary_delta = -0.045;
            secondary_delta = 0.030;
            m_label = "High-profile Vice Beach nightlife incident rattles hospitality stocks";
        } else if (contains_any(key, {"rob_veh", "mny_car", "csc_drt_", "trial by tire", "driver"})) {
            primary_tid = resolve_ticker("ESP");
            secondary_tid = resolve_ticker("VAP");
            primary_delta = -0.045;
            secondary_delta = -0.030;
            m_label = "High-speed Leonida auto theft wave raises insurer claim estimates";
        } else if (contains_any(key, {"cellerichain"})) {
            primary_tid = resolve_ticker("CEL");
            secondary_tid = resolve_ticker("VOOD");
            primary_delta = -0.050;
            secondary_delta = 0.030;
            m_label = "Leonida telecom infrastructure snag weighs on Cellerica";
        } else if (wallet_ready && wallet_delta >= 5000) {
            primary_tid = resolve_ticker("GRP");
            secondary_tid = resolve_ticker("DAC");
            primary_delta = 0.045;
            secondary_delta = 0.035;
            m_label = "High-profile Leonida score boosts commercial security demand";
        }

        if (primary_tid != kInvalidTicker) {
            last_mission_spillover_sec_ = obs.real_seconds;
            DetectedCatalyst c;
            c.ticker = primary_tid;
            c.secondary_ticker = (secondary_tid != primary_tid) ? secondary_tid : kInvalidTicker;
            c.kind = CatalystKind::AmbientNews;
            c.signed_return_impact = primary_delta;
            c.secondary_impact = (c.secondary_ticker != kInvalidTicker) ? secondary_delta : 0.0;
            c.news_delay_seconds = clamp_delay(0.85);
            c.player_caused = false;
            c.label = std::move(m_label);
            out.push_back(std::move(c));
        }
        last_mission_node_ = 0;
        last_mission_id_.clear();
        last_mission_title_.clear();
    } else if (crime_allowed &&
        (cash_robbery_clue || armed_holdup_clue) &&
        (obs.real_seconds - last_robbery_emit_sec_) >= 18.0) {
        last_robbery_emit_sec_ = obs.real_seconds;

        TickerId tid = kInvalidTicker;
        double severity = 0.095;
        std::string label = "Armed robbery reported";

        if (near_poi) {
            tid = resolve_ticker(near_poi->ticker);
            severity = 0.115 * near_poi->severity_mult;
            label = "Armed robbery reported at " + near_poi->label;
        } else if (zone_rule && !zone_rule->robbery_ticker.empty()) {
            tid = resolve_ticker(zone_rule->robbery_ticker);
            severity = 0.085;
            label = "Commercial robbery reported in " + zone_rule->label;
        } else if (region_rule && !region_rule->robbery_ticker.empty()) {
            tid = resolve_ticker(region_rule->robbery_ticker);
            severity = 0.082;
            label = "Commercial robbery reported in " + region_rule->label;
        } else {
            tid = resolve_ticker(catalysts_.macro.fallback_robbery_ticker);
            severity = 0.075;
            label = "Convenience store holdup reported";
        }

        // Bigger cash haul -> bigger market panic!
        if (wallet_delta >= 2500)
            severity *= 1.35;
        else if (wallet_delta >= 750)
            severity *= 1.15;

        if (tid != kInvalidTicker) {
            const double sec_imp = 0.04;
            DetectedCatalyst c;
            c.ticker = tid;
            c.secondary_ticker = resolve_safe_secondary(tid, "GRP", sec_imp);
            c.kind = CatalystKind::Robbery;
            c.signed_return_impact = -std::clamp(severity, 0.04, 0.20);
            c.secondary_impact = (c.secondary_ticker != kInvalidTicker) ? sec_imp : 0.0; // Security benefits from robberies!
            c.news_delay_seconds = clamp_delay(0.85);
            c.player_caused = true;
            c.label = std::move(label);
            out.push_back(std::move(c));
        }
    } else if (crime_allowed &&
               wallet_ready && wallet_delta <= -150 &&
               near_poi != nullptr &&
               obs.wanted_level == 0 && !obs.player_shooting &&
               (obs.real_seconds - last_patronage_emit_sec_) >= 180.0) {
        const TickerId tid = resolve_ticker(near_poi->ticker);
        if (tid != kInvalidTicker) {
            last_patronage_emit_sec_ = obs.real_seconds;
            const double spend_usd = static_cast<double>(-wallet_delta);
            // Kept modest (+0.8%..+1.5% on 180s cooldown) so ATM/shop spam cannot pump Calls risk-free.
            const double impact = std::clamp(0.008 + (spend_usd / 2500.0) * 0.007, 0.008, 0.015);

            DetectedCatalyst c;
            c.ticker = tid;
            c.kind = CatalystKind::Patronage;
            c.signed_return_impact = impact;
            c.news_delay_seconds = clamp_delay(0.85);
            c.player_caused = false; // Legal spending never adds FIB Heat!
            c.label = "Steady foot traffic at " + near_poi->label;
            out.push_back(std::move(c));
        }
    }

    // -------------------------------------------------------------------------
    // 4) Sustained High-Wanted Pursuit Chaos (Scaled by live law_pursuers count!)
    // -------------------------------------------------------------------------
    if (crime_allowed && obs.wanted_level >= catalysts_.macro.pursuit_wanted_stars_min) {
        pursuit_accum_sec_ += dt;
        if (pursuit_accum_sec_ >= catalysts_.macro.pursuit_duration_real_seconds &&
            (obs.real_seconds - last_pursuit_emit_sec_) >= 65.0) {
            last_pursuit_emit_sec_ = obs.real_seconds;
            pursuit_accum_sec_ = 0.0;

            const double pursuer_mult =
                1.0 + 0.08 * static_cast<double>(std::clamp(obs.law_pursuers - 2, 0, 6));

            for (const auto& r : catalysts_.macro.pursuit_boost) {
                const TickerId tid = resolve_ticker(r.symbol);
                if (tid == kInvalidTicker)
                    continue;
                DetectedCatalyst c;
                c.ticker = tid;
                c.kind = CatalystKind::PursuitChaos;
                c.signed_return_impact = std::clamp(r.delta * pursuer_mult, -0.22, 0.22);
                c.news_delay_seconds = clamp_delay(0.75);
                c.player_caused = true;
                c.label = (obs.law_pursuers >= 5)
                              ? "Massive multi-unit police chase grips Vice metro — demand surges"
                              : "Live police pursuit grips Vice metro — demand surges";
                out.push_back(std::move(c));
            }
            for (const auto& r : catalysts_.macro.pursuit_hurt) {
                const TickerId tid = resolve_ticker(r.symbol);
                if (tid == kInvalidTicker)
                    continue;
                DetectedCatalyst c;
                c.ticker = tid;
                c.kind = CatalystKind::PursuitChaos;
                c.signed_return_impact = std::clamp(r.delta * pursuer_mult, -0.22, 0.22);
                c.news_delay_seconds = clamp_delay(0.75);
                c.player_caused = true;
                c.label = "Citywide pursuit chaos drives claims & cancellations";
                out.push_back(std::move(c));
            }
        }
    } else {
        pursuit_accum_sec_ = std::max(0.0, pursuit_accum_sec_ - dt * 0.5);
    }

    // Lighter 2-star sustained local police response (bridges the gap below 3-star citywide chaos).
    if (crime_allowed &&
        obs.wanted_level >= 2 &&
        obs.wanted_level < catalysts_.macro.pursuit_wanted_stars_min &&
        obs.law_pursuers >= 2) {
        local_pursuit_accum_sec_ += dt;
        if (local_pursuit_accum_sec_ >= 20.0 &&
            (obs.real_seconds - last_local_pursuit_emit_sec_) >= 90.0 &&
            (obs.real_seconds - last_pursuit_emit_sec_) >= 65.0) {
            last_local_pursuit_emit_sec_ = obs.real_seconds;
            local_pursuit_accum_sec_ = 0.0;
            const std::pair<const char*, double> local_moves[] = {
                {"GRP", 0.028}, {"WZL", 0.022}, {"ESP", -0.025}
            };
            for (const auto& [sym, delta] : local_moves) {
                const TickerId tid = resolve_ticker(sym);
                if (tid == kInvalidTicker)
                    continue;
                DetectedCatalyst c;
                c.ticker = tid;
                c.kind = CatalystKind::PursuitChaos;
                c.signed_return_impact = delta;
                c.news_delay_seconds = clamp_delay(0.85);
                c.player_caused = true;
                c.label = (delta > 0.0)
                              ? "Active police pursuit lifts security & local media chatter"
                              : "Active street chase triggers minor auto claims";
                out.push_back(std::move(c));
            }
        }
    } else {
        local_pursuit_accum_sec_ = std::max(0.0, local_pursuit_accum_sec_ - dt * 0.5);
    }

    // -------------------------------------------------------------------------
    // 5) Granular Weather Catalysts: Severe Storms vs Rain / Fog / High Wind
    // -------------------------------------------------------------------------
    const bool severe_storm =
        (obs.weather_hash == kWeatherThunder || obs.weather_hash == kWeatherHail);
    const bool mild_weather =
        (obs.weather_hash == kWeatherRain || obs.weather_hash == kWeatherFog ||
         obs.weather_hash == kWeatherWind);
    if (severe_storm) {
        storm_accum_sec_ += dt;
        if (storm_accum_sec_ >= catalysts_.macro.storm_duration_real_seconds &&
            (obs.real_seconds - last_storm_emit_sec_) >= 120.0) {
            last_storm_emit_sec_ = obs.real_seconds;
            storm_accum_sec_ = 0.0;

            for (const auto& r : catalysts_.macro.storm_hurt) {
                const TickerId tid = resolve_ticker(r.symbol);
                if (tid == kInvalidTicker)
                    continue;
                DetectedCatalyst c;
                c.ticker = tid;
                c.kind = CatalystKind::SevereWeather;
                c.signed_return_impact = r.delta;
                c.news_delay_seconds = clamp_delay(0.80);
                c.player_caused = false;
                c.label = "Severe tropical storm disrupts Vice transit & coastal assets";
                out.push_back(std::move(c));
            }
            for (const auto& r : catalysts_.macro.storm_boost) {
                const TickerId tid = resolve_ticker(r.symbol);
                if (tid == kInvalidTicker)
                    continue;
                DetectedCatalyst c;
                c.ticker = tid;
                c.kind = CatalystKind::SevereWeather;
                c.signed_return_impact = r.delta;
                c.news_delay_seconds = clamp_delay(0.80);
                c.player_caused = false;
                c.label = "Storm coverage and generator demand lift shares";
                out.push_back(std::move(c));
            }
        }
    } else {
        storm_accum_sec_ = std::max(0.0, storm_accum_sec_ - dt * 0.5);
    }

    if (mild_weather) {
        mild_weather_accum_sec_ += dt;
        if (mild_weather_accum_sec_ >= std::max(25.0, catalysts_.macro.storm_duration_real_seconds) &&
            (obs.real_seconds - last_mild_weather_emit_sec_) >= 180.0) {
            last_mild_weather_emit_sec_ = obs.real_seconds;
            mild_weather_accum_sec_ = 0.0;
            if (obs.weather_hash == kWeatherFog) {
                const TickerId fly_id = resolve_ticker("FLY");
                if (fly_id != kInvalidTicker) {
                    DetectedCatalyst c;
                    c.ticker = fly_id;
                    c.kind = CatalystKind::SevereWeather;
                    c.signed_return_impact = -0.032;
                    c.news_delay_seconds = clamp_delay(0.85);
                    c.player_caused = false;
                    c.label = "Dense coastal fog delays VCIA departures";
                    out.push_back(std::move(c));
                }
            } else if (obs.weather_hash == kWeatherWind) {
                const TickerId blg_id = resolve_ticker("BLG");
                if (blg_id != kInvalidTicker) {
                    DetectedCatalyst c;
                    c.ticker = blg_id;
                    c.secondary_ticker = resolve_ticker("FLY");
                    c.kind = CatalystKind::SevereWeather;
                    c.signed_return_impact = -0.028;
                    c.secondary_impact = -0.022;
                    c.news_delay_seconds = clamp_delay(0.85);
                    c.player_caused = false;
                    c.label = "High coastal winds slow port cranes & flights";
                    out.push_back(std::move(c));
                }
            } else if (obs.weather_hash == kWeatherRain) {
                const TickerId rme_id = resolve_ticker("RYDE");
                const TickerId sco_id = resolve_ticker("SCO");
                if (rme_id != kInvalidTicker) {
                    DetectedCatalyst c;
                    c.ticker = rme_id;
                    c.secondary_ticker = sco_id;
                    c.kind = CatalystKind::SevereWeather;
                    c.signed_return_impact = 0.024;
                    c.secondary_impact = -0.024;
                    c.news_delay_seconds = clamp_delay(0.85);
                    c.player_caused = false;
                    c.label = "Vice rainstorm drives ride-hail surge as scooters stall";
                    out.push_back(std::move(c));
                }
            }
        }
    } else {
        mild_weather_accum_sec_ = std::max(0.0, mild_weather_accum_sec_ - dt * 0.5);
    }

    // -------------------------------------------------------------------------
    // 5b) Coalesce same-tick negative catalysts targeting the same ticker
    //     (e.g., blowing up a tanker + truck + refinery blast at Xero Draper Refinery
    //      merges into one unified, highest-priority shock so cooldown never drops the POI blast)
    // -------------------------------------------------------------------------
    if (out.size() > 1) {
        std::vector<DetectedCatalyst> merged;
        merged.reserve(out.size());
        std::vector<int> merged_extra_count;
        merged_extra_count.reserve(out.size());
        std::vector<bool> merged_had_fleet;
        merged_had_fleet.reserve(out.size());

        for (auto& ev : out) {
            bool combined = false;
            if (ev.signed_return_impact < 0.0) {
                for (size_t mi = 0; mi < merged.size(); ++mi) {
                    auto& dst = merged[mi];
                    if (dst.ticker != ev.ticker || dst.signed_return_impact >= 0.0)
                        continue;

                    const bool dst_is_fleet = (dst.kind == CatalystKind::VehicleWreck || dst.kind == CatalystKind::VehicleHijack);
                    const bool ev_is_fleet = (ev.kind == CatalystKind::VehicleWreck || ev.kind == CatalystKind::VehicleHijack);
                    merged_had_fleet[mi] = merged_had_fleet[mi] || dst_is_fleet || ev_is_fleet;
                    merged_extra_count[mi] += 1;

                    const double strongest = std::min(dst.signed_return_impact, ev.signed_return_impact);
                    if (catalyst_priority(ev.kind) > catalyst_priority(dst.kind) ||
                        (catalyst_priority(ev.kind) == catalyst_priority(dst.kind) &&
                         ev.signed_return_impact < dst.signed_return_impact)) {
                        dst.kind = ev.kind;
                        dst.label = ev.label;
                    }
                    dst.signed_return_impact = strongest;
                    dst.player_caused = dst.player_caused || ev.player_caused;
                    dst.news_delay_seconds = std::min(dst.news_delay_seconds, ev.news_delay_seconds);
                    if (dst.secondary_ticker == kInvalidTicker && ev.secondary_ticker != kInvalidTicker) {
                        dst.secondary_ticker = ev.secondary_ticker;
                        dst.secondary_impact = ev.secondary_impact;
                    }
                    combined = true;
                    break;
                }
            }
            if (!combined) {
                const bool is_fleet = (ev.kind == CatalystKind::VehicleWreck || ev.kind == CatalystKind::VehicleHijack);
                merged.push_back(std::move(ev));
                merged_extra_count.push_back(0);
                merged_had_fleet.push_back(is_fleet);
            }
        }

        for (size_t mi = 0; mi < merged.size(); ++mi) {
            if (merged_extra_count[mi] > 0 && merged[mi].signed_return_impact < 0.0) {
                const double bonus_mult = 1.0 + 0.10 * static_cast<double>(std::min(merged_extra_count[mi], 3));
                merged[mi].signed_return_impact = std::clamp(merged[mi].signed_return_impact * bonus_mult, -0.22, -0.04);
                if (merged[mi].kind == CatalystKind::Explosion && merged_had_fleet[mi]) {
                    const std::string prefix = "Major explosion reported at ";
                    if (merged[mi].label.rfind(prefix, 0) == 0) {
                        merged[mi].label = "Major explosion & fleet loss at " + merged[mi].label.substr(prefix.size());
                    }
                }
            }
        }
        out = std::move(merged);
    }

    // -------------------------------------------------------------------------
    // 6) Citywide Macro Escalation Arcs (3+ distinct fuel/port or gang strikes within 5 min)
    // -------------------------------------------------------------------------
    const size_t base_out_count = out.size();
    bool fuel_port_hit_this_tick = false;
    bool gang_hit_this_tick = false;
    for (size_t i = 0; i < base_out_count; ++i) {
        const auto& ev = out[i];
        if (!ev.player_caused || ev.signed_return_impact >= 0.0)
            continue;
        const auto* def = market_.by_id(ev.ticker);
        if (!def)
            continue;
        if (def->sector == "Fuel" || def->symbol == "ACL" ||
            def->symbol == "BLG" || def->symbol == "GEN" || def->symbol == "JTS") {
            fuel_port_hit_this_tick = true;
        } else if (def->symbol == "BIKR" || def->symbol == "YAYO" ||
                   def->symbol == "GATR" || def->symbol == "GELL") {
            gang_hit_this_tick = true;
        }
    }

    if (fuel_port_hit_this_tick &&
        (recent_fuel_port_hits_.empty() || (obs.real_seconds - recent_fuel_port_hits_.back()) >= 12.0)) {
        recent_fuel_port_hits_.push_back(obs.real_seconds);
    }
    if (gang_hit_this_tick &&
        (recent_gang_hits_.empty() || (obs.real_seconds - recent_gang_hits_.back()) >= 12.0)) {
        recent_gang_hits_.push_back(obs.real_seconds);
    }

    auto prune_window = [&](std::vector<double>& ts) {
        ts.erase(std::remove_if(ts.begin(), ts.end(),
                                [&](double t) { return (obs.real_seconds - t) > 300.0; }),
                 ts.end());
    };
    prune_window(recent_fuel_port_hits_);
    prune_window(recent_gang_hits_);

    if (recent_fuel_port_hits_.size() >= 3 && (obs.real_seconds - last_fuel_crunch_sec_) >= 180.0) {
        last_fuel_crunch_sec_ = obs.real_seconds;
        recent_fuel_port_hits_.clear();
        const std::pair<const char*, double> crunch[] = {
            {"FLY", -0.060}, {"GEN", -0.050}, {"RYDE", -0.040}, {"COIL", 0.065}
        };
        for (const auto& [sym, delta] : crunch) {
            const TickerId tid = resolve_ticker(sym);
            if (tid == kInvalidTicker)
                continue;
            DetectedCatalyst mc;
            mc.ticker = tid;
            mc.kind = CatalystKind::Explosion;
            mc.signed_return_impact = delta;
            mc.news_delay_seconds = clamp_delay(0.80);
            mc.player_caused = true;
            mc.label = (delta > 0.0)
                ? "Leonida Fuel Crunch accelerates EV switch — $COIL demand spikes"
                : "Leonida Fuel Crunch squeezes freight & transit margins";
            out.push_back(std::move(mc));
        }
    }

    if (recent_gang_hits_.size() >= 3 && (obs.real_seconds - last_turf_war_sec_) >= 180.0) {
        last_turf_war_sec_ = obs.real_seconds;
        recent_gang_hits_.clear();
        const std::pair<const char*, double> turf[] = {
            {"AMMU", 0.065}, {"GRP", 0.050}, {"ESP", -0.055}, {"YHT", -0.040}
        };
        for (const auto& [sym, delta] : turf) {
            const TickerId tid = resolve_ticker(sym);
            if (tid == kInvalidTicker)
                continue;
            DetectedCatalyst mc;
            mc.ticker = tid;
            mc.kind = CatalystKind::PursuitChaos;
            mc.signed_return_impact = delta;
            mc.news_delay_seconds = clamp_delay(0.80);
            mc.player_caused = true;
            mc.label = (delta > 0.0)
                ? "Citywide Leonida Turf War drives arms & security surge"
                : "Citywide Leonida Turf War rattles tourism & claims";
            out.push_back(std::move(mc));
        }
    }

    if (config_.world.log_world_catalysts && !out.empty()) {
        for (const auto& ev : out) {
            const auto* def = market_.by_id(ev.ticker);
            const char* sym = def ? def->symbol.c_str() : "?";
            char lbuf[320];
            std::snprintf(
                lbuf, sizeof(lbuf),
                "[Hoodwink World] Catalyst %s -> $%s (%+.1f%%) pos=(%.1f,%.1f,%.1f) poi=%s reg=%s | %s",
                catalyst_kind_str(ev.kind), sym, ev.signed_return_impact * 100.0,
                obs.player_pos.x, obs.player_pos.y, obs.player_pos.z,
                near_poi ? near_poi->id.c_str() : "none",
                region_rule ? region_rule->id.c_str() : "none",
                ev.label.c_str());
            diagnostic_logs_.emplace_back(lbuf);
        }
        while (diagnostic_logs_.size() > 64) {
            diagnostic_logs_.erase(diagnostic_logs_.begin());
        }
    }

    if (obs.wallet_valid) {
        prev_wallet_cash_ = obs.wallet_cash_usd;
        has_wallet_baseline_ = true;
    }
    prev_wanted_level_ = obs.wanted_level;
    prev_fire_active_ = fire_active_now;
    prev_in_mission_ = obs.in_mission_or_cutscene;
    return out;
}

} // namespace hoodwink
