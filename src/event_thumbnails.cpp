#include "hoodwink/event_thumbnails.hpp"

#include "hoodwink/json_lite.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <fstream>
#include <sstream>

namespace hoodwink {

namespace {

bool parse_pair(const JsonValue& val, EventThumbnailCatalog::DayNightPair& out)
{
    if (val.is_string()) {
        out.day_key = EventThumbnailCatalog::filename_to_atlas_key(val.as_string());
        out.night_key.clear();
        return !out.day_key.empty();
    }
    if (val.is_object()) {
        if (const auto* d = val.find("day"); d && d->is_string()) {
            out.day_key = EventThumbnailCatalog::filename_to_atlas_key(d->as_string());
        }
        if (const auto* n = val.find("night"); n && n->is_string()) {
            out.night_key = EventThumbnailCatalog::filename_to_atlas_key(n->as_string());
        }
        if (out.day_key.empty() && !out.night_key.empty()) {
            out.day_key = out.night_key;
        }
        return !out.day_key.empty();
    }
    return false;
}

} // namespace

std::string EventThumbnailCatalog::to_upper_ascii(std::string_view s)
{
    std::string out;
    out.reserve(s.size());
    for (char c : s) {
        out.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(c))));
    }
    return out;
}

std::string EventThumbnailCatalog::to_lower_ascii(std::string_view s)
{
    std::string out;
    out.reserve(s.size());
    for (char c : s) {
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    return out;
}

std::string EventThumbnailCatalog::filename_to_atlas_key(std::string_view filename)
{
    if (filename.empty())
        return {};
    const size_t slash = filename.find_last_of("/\\");
    if (slash != std::string_view::npos)
        filename.remove_prefix(slash + 1u);
    const size_t dot = filename.find_last_of('.');
    if (dot != std::string_view::npos)
        filename = filename.substr(0, dot);
    if (filename.empty())
        return {};
    return "EVT_" + to_upper_ascii(filename);
}

std::string EventThumbnailCatalog::catalyst_json_name(CatalystKind kind)
{
    switch (kind) {
    case CatalystKind::Explosion:     return "Explosion";
    case CatalystKind::Fire:          return "Fire";
    case CatalystKind::Robbery:       return "Robbery";
    case CatalystKind::VehicleWreck:  return "VehicleWreck";
    case CatalystKind::VehicleHijack: return "VehicleHijack";
    case CatalystKind::PursuitChaos:  return "PursuitChaos";
    case CatalystKind::SevereWeather: return "SevereWeather";
    case CatalystKind::Patronage:     return "Patronage";
    case CatalystKind::DebugInjected: return "Explosion";
    case CatalystKind::AmbientNews:   return "AmbientNews";
    case CatalystKind::Shootout:      return "Shootout";
    }
    return "AmbientNews";
}

const std::string& EventThumbnailCatalog::pick_pair(const DayNightPair& pair, bool night) noexcept
{
    if (night && !pair.night_key.empty())
        return pair.night_key;
    return pair.day_key;
}

bool EventThumbnailCatalog::is_night_hour(double game_minutes) const noexcept
{
    if (!std::isfinite(game_minutes) || game_minutes < 0.0)
        return false;
    const double mod_min = std::fmod(game_minutes, 1440.0);
    const int hour = static_cast<int>(std::floor(mod_min / 60.0));
    if (night_start_hour_ > night_end_hour_) {
        return hour >= night_start_hour_ || hour < night_end_hour_;
    }
    return hour >= night_start_hour_ && hour < night_end_hour_;
}

bool EventThumbnailCatalog::load_from_file(const std::filesystem::path& path)
{
    auto parsed = JsonValue::load_file(path);
    if (!parsed || !parsed->is_object())
        return false;
    const JsonValue& root = *parsed;

    ticker_event_.clear();
    poi_kind_event_.clear();
    catalyst_kind_.clear();
    night_start_hour_ = 19;
    night_end_hour_ = 6;
    default_key_ = "EVT_WEAZEL_NEWS_VAN";

    if (const auto* nh = root.find("night_hours"); nh && nh->is_object()) {
        if (const auto* s = nh->find("start"); s && s->is_number())
            night_start_hour_ = std::clamp(static_cast<int>(std::lround(s->as_number())), 0, 23);
        if (const auto* e = nh->find("end"); e && e->is_number())
            night_end_hour_ = std::clamp(static_cast<int>(std::lround(e->as_number())), 0, 23);
    }

    if (const auto* def = root.find("default"); def && def->is_string()) {
        const std::string k = filename_to_atlas_key(def->as_string());
        if (!k.empty())
            default_key_ = k;
    }

    auto load_map = [](const JsonValue* obj, std::unordered_map<std::string, DayNightPair>& dst, bool lower_prefix) {
        if (!obj || !obj->is_object())
            return;
        for (const auto& [k, v] : obj->as_object()) {
            DayNightPair pair;
            if (!parse_pair(v, pair))
                continue;
            const size_t colon = k.find(':');
            std::string norm_k = k;
            if (colon != std::string::npos) {
                const std::string lhs = lower_prefix
                                            ? to_lower_ascii(std::string_view(k).substr(0, colon))
                                            : to_upper_ascii(std::string_view(k).substr(0, colon));
                const std::string rhs = k.substr(colon + 1u);
                norm_k = lhs + ":" + rhs;
            }
            dst[std::move(norm_k)] = std::move(pair);
        }
    };

    load_map(root.find("ticker_event"), ticker_event_, false);
    load_map(root.find("poi_kind_event"), poi_kind_event_, true);
    load_map(root.find("catalyst_kind"), catalyst_kind_, false);

    loaded_ = true;
    return true;
}

std::string EventThumbnailCatalog::resolve_key(std::string_view symbol,
                                               CatalystKind kind,
                                               std::string_view poi_kind,
                                               double game_minutes,
                                               bool positive_move) const
{
    const bool night = is_night_hour(game_minutes);
    const std::string sym = to_upper_ascii(symbol);
    const std::string kind_str = catalyst_json_name(kind);

    // 1) Exact ticker + catalyst_kind
    if (!sym.empty()) {
        if (auto it = ticker_event_.find(sym + ":" + kind_str); it != ticker_event_.end()) {
            return pick_pair(it->second, night);
        }
        // Positive/rebound promotion: if stock is moving up on ambient/patronage/recovery, prefer bullish brand photo
        if (positive_move) {
            if (auto it = ticker_event_.find(sym + ":Patronage"); it != ticker_event_.end()) {
                return pick_pair(it->second, night);
            }
        }
        // Cross-kind fallback for same ticker (e.g., Fire vs Explosion on RON/LTD/COIL)
        if (kind == CatalystKind::Fire || kind == CatalystKind::Explosion) {
            const std::string alt = (kind == CatalystKind::Fire) ? "Explosion" : "Fire";
            if (auto it = ticker_event_.find(sym + ":" + alt); it != ticker_event_.end()) {
                return pick_pair(it->second, night);
            }
        }
    }

    // 2) POI kind + catalyst_kind
    if (!poi_kind.empty()) {
        const std::string pk = to_lower_ascii(poi_kind);
        if (auto it = poi_kind_event_.find(pk + ":" + kind_str); it != poi_kind_event_.end()) {
            return pick_pair(it->second, night);
        }
        if (positive_move) {
            if (auto it = poi_kind_event_.find(pk + ":Patronage"); it != poi_kind_event_.end()) {
                return pick_pair(it->second, night);
            }
        }
    }

    // 3) Catalyst kind fallback
    if (positive_move && kind == CatalystKind::AmbientNews) {
        if (auto it = catalyst_kind_.find("Patronage"); it != catalyst_kind_.end()) {
            return pick_pair(it->second, night);
        }
    }
    if (auto it = catalyst_kind_.find(kind_str); it != catalyst_kind_.end()) {
        return pick_pair(it->second, night);
    }

    return default_key_;
}

std::string EventThumbnailCatalog::resolve_for_feed(FeedCategory category,
                                                    std::string_view symbol,
                                                    double observed_move_pct,
                                                    double game_minutes) const
{
    const bool night = is_night_hour(game_minutes);
    if (category == FeedCategory::FibWatch) {
        if (auto it = catalyst_kind_.find("FibRaid"); it != catalyst_kind_.end()) {
            return pick_pair(it->second, night);
        }
        return "EVT_FIB_OFFICE_RAID";
    }
    if (category == FeedCategory::Recovery) {
        return resolve_key(symbol, CatalystKind::Patronage, {}, game_minutes, true);
    }
    if (category == FeedCategory::RivalMove) {
        return resolve_key(symbol, CatalystKind::Patronage, {}, game_minutes, observed_move_pct >= 0.0);
    }
    if (category == FeedCategory::Breaking) {
        const CatalystKind k = (observed_move_pct >= 0.0) ? CatalystKind::Patronage : CatalystKind::Explosion;
        return resolve_key(symbol, k, {}, game_minutes, observed_move_pct >= 0.0);
    }
    if (category == FeedCategory::SupplyChain) {
        return resolve_key(symbol, CatalystKind::VehicleWreck, {}, game_minutes, observed_move_pct >= 0.0);
    }
    return resolve_key(symbol, CatalystKind::AmbientNews, {}, game_minutes, observed_move_pct > 1.0);
}

} // namespace hoodwink
