#pragma once

#include "hoodwink/ui_overlay.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <string>
#include <string_view>
#include <vector>

namespace hoodwink::ui {

// ============================================================================
// Hoodwink V2 "After — Tells pass" Design Tokens (exact sRGB values)
// ============================================================================
struct Color {
    float r = 0.0f;
    float g = 0.0f;
    float b = 0.0f;
    float a = 1.0f;

    [[nodiscard]] constexpr Color with_alpha(float alpha) const noexcept {
        return {r, g, b, alpha};
    }
};

constexpr Color rgb_hex(uint32_t hex, float a = 1.0f) noexcept
{
    return {
        static_cast<float>((hex >> 16) & 0xFFu) / 255.0f,
        static_cast<float>((hex >> 8) & 0xFFu) / 255.0f,
        static_cast<float>(hex & 0xFFu) / 255.0f,
        a,
    };
}

inline Color parse_hex_color(std::string_view hex, Color fallback) noexcept
{
    if (!hex.empty() && hex.front() == '#')
        hex.remove_prefix(1);
    if (hex.size() != 6)
        return fallback;
    uint32_t v = 0;
    for (char c : hex) {
        v <<= 4;
        if (c >= '0' && c <= '9')
            v |= static_cast<uint32_t>(c - '0');
        else if (c >= 'a' && c <= 'f')
            v |= static_cast<uint32_t>(10 + (c - 'a'));
        else if (c >= 'A' && c <= 'F')
            v |= static_cast<uint32_t>(10 + (c - 'A'));
        else
            return fallback;
    }
    return rgb_hex(v);
}

inline constexpr Color kNight    = rgb_hex(0x08090B);
inline constexpr Color kPlate    = rgb_hex(0x141518);
inline constexpr Color kRaised   = rgb_hex(0x212327);
inline constexpr Color kHover    = rgb_hex(0x2A2D33);
inline constexpr Color kLine     = rgb_hex(0x292B30);
inline constexpr Color kTabBar   = rgb_hex(0x101114);
inline constexpr Color kWhite    = rgb_hex(0xF5F6F8);
inline constexpr Color kMist     = rgb_hex(0xA0A5AE);
inline constexpr Color kDim      = rgb_hex(0x818791);
inline constexpr Color kMint     = rgb_hex(0x45EBB0);
inline constexpr Color kCoral    = rgb_hex(0xFF6F79);
inline constexpr Color kBlue     = rgb_hex(0x7CAEFF);
inline constexpr Color kAmber    = rgb_hex(0xFFBB62);
inline constexpr Color kLilac    = rgb_hex(0xBD9CFF);
inline constexpr Color kPine     = rgb_hex(0x102D25);
inline constexpr Color kRust     = rgb_hex(0x321B21);
inline constexpr Color kAmberBg  = rgb_hex(0x332718);
inline constexpr Color kBlueBg   = rgb_hex(0x172334);
inline constexpr Color kGrid     = rgb_hex(0x22262A);
inline constexpr Color kBaseline = rgb_hex(0x43484D);
inline constexpr Color kBarOff   = rgb_hex(0x343539);

// ============================================================================
// 60-144fps Motion & Easing Toolkit
// ============================================================================
namespace anim {

[[nodiscard]] inline float clamp01(float t) noexcept
{
    return std::clamp(t, 0.0f, 1.0f);
}

[[nodiscard]] inline float damp(float cur, float target, float lambda, float dt) noexcept
{
    const float k = 1.0f - std::exp(-lambda * std::max(0.0f, dt));
    return cur + (target - cur) * k;
}

[[nodiscard]] inline double damp_d(double cur, double target, double lambda, float dt) noexcept
{
    const double k = 1.0 - std::exp(-lambda * static_cast<double>(std::max(0.0f, dt)));
    return cur + (target - cur) * k;
}

[[nodiscard]] inline float ease_out_cubic(float t) noexcept
{
    t = clamp01(t);
    const float u = 1.0f - t;
    return 1.0f - u * u * u;
}

[[nodiscard]] inline float ease_out_back(float t) noexcept
{
    t = clamp01(t);
    constexpr float c1 = 1.70158f;
    constexpr float c3 = c1 + 1.0f;
    const float u = t - 1.0f;
    return 1.0f + c3 * u * u * u + c1 * u * u;
}

[[nodiscard]] inline float ease_in_out_cubic(float t) noexcept
{
    t = clamp01(t);
    return (t < 0.5f)
               ? (4.0f * t * t * t)
               : (1.0f - std::pow(-2.0f * t + 2.0f, 3.0f) * 0.5f);
}

// ============================================================================
// Apple HIG Easing Curves & SwiftUI Harmonic Spring Integrator
// References:
//   - CAMediaTimingFunction.default   = cubic-bezier(0.25, 0.1, 0.25, 1.0)
//   - CAMediaTimingFunction.easeInOut = cubic-bezier(0.42, 0.0, 0.58, 1.0)
//   - CAMediaTimingFunction.easeOut   = cubic-bezier(0.0,  0.0, 0.58, 1.0)
//   - iOS Sheet / Snappy settle       = cubic-bezier(0.22, 1.0, 0.36, 1.0)
//   - SwiftUI .spring(response:dampingFraction:)
// ============================================================================
[[nodiscard]] inline float cubic_bezier(float x1, float y1, float x2, float y2, float t) noexcept
{
    t = clamp01(t);
    if (t <= 0.0f || t >= 1.0f)
        return t;

    auto sample_x = [x1, x2](float u) noexcept {
        const float iu = 1.0f - u;
        return 3.0f * iu * iu * u * x1 + 3.0f * iu * u * u * x2 + u * u * u;
    };
    auto sample_y = [y1, y2](float u) noexcept {
        const float iu = 1.0f - u;
        return 3.0f * iu * iu * u * y1 + 3.0f * iu * u * u * y2 + u * u * u;
    };
    auto sample_dx = [x1, x2](float u) noexcept {
        const float iu = 1.0f - u;
        return 3.0f * iu * iu * x1 + 6.0f * iu * u * (x2 - x1) + 3.0f * u * u * (1.0f - x2);
    };

    float u = t;
    for (int i = 0; i < 6; ++i) {
        const float err = sample_x(u) - t;
        const float dx = sample_dx(u);
        if (std::abs(err) < 1e-4f || std::abs(dx) < 1e-5f)
            break;
        u = clamp01(u - err / dx);
    }
    return sample_y(u);
}

[[nodiscard]] inline float apple_default(float t) noexcept
{
    return cubic_bezier(0.25f, 0.1f, 0.25f, 1.0f, t);
}

[[nodiscard]] inline float apple_ease_in_out(float t) noexcept
{
    return cubic_bezier(0.42f, 0.0f, 0.58f, 1.0f, t);
}

[[nodiscard]] inline float apple_ease_out(float t) noexcept
{
    return cubic_bezier(0.0f, 0.0f, 0.58f, 1.0f, t);
}

[[nodiscard]] inline float apple_snappy(float t) noexcept
{
    return cubic_bezier(0.22f, 1.0f, 0.36f, 1.0f, t);
}

// Semi-implicit Euler spring matching SwiftUI's .spring(response:dampingFraction:).
[[nodiscard]] inline float apple_spring_step(float cur, float target, float& vel,
                                             float response, float damping_fraction, float dt) noexcept
{
    dt = std::clamp(dt, 0.0f, 0.05f);
    if (dt <= 0.0f)
        return cur;
    const float w = 6.2831853f / std::max(0.08f, response);
    const float stiffness = w * w;
    const float damping = 2.0f * damping_fraction * w;
    const float acc = stiffness * (target - cur) - damping * vel;
    vel += acc * dt;
    const float next = cur + vel * dt;
    if (std::abs(target - next) < 0.0005f && std::abs(vel) < 0.0005f) {
        vel = 0.0f;
        return target;
    }
    return next;
}

[[nodiscard]] inline float shake_offset(float t, float amplitude = 9.0f) noexcept
{
    if (t <= 0.0001f)
        return 0.0f;
    return std::sin(t * 46.0f) * std::exp(-t * 7.5f) * amplitude;
}

[[nodiscard]] inline Color lerp_color(Color a, Color b, float t) noexcept
{
    t = clamp01(t);
    return {
        a.r + (b.r - a.r) * t,
        a.g + (b.g - a.g) * t,
        a.b + (b.b - a.b) * t,
        a.a + (b.a - a.a) * t,
    };
}

} // namespace anim

// ============================================================================
// Financial / Time Formatting Helpers
// ============================================================================
inline std::string fmt_commas_fixed(double abs_val, int decimals)
{
    char buf[64]{};
    std::snprintf(buf, sizeof(buf), "%.*f", decimals, abs_val);
    std::string raw(buf);
    const size_t dot = raw.find('.');
    const size_t int_len = (dot == std::string::npos) ? raw.size() : dot;
    std::string out;
    out.reserve(raw.size() + 8);
    for (size_t i = 0; i < int_len; ++i) {
        if (i > 0 && ((int_len - i) % 3 == 0))
            out.push_back(',');
        out.push_back(raw[i]);
    }
    if (dot != std::string::npos)
        out.append(raw, dot, std::string::npos);
    return out;
}

inline std::string fmt_money(double val, bool with_sign = false)
{
    if (!std::isfinite(val))
        val = 0.0;
    const bool neg = val < -0.0049;
    const bool pos = val > 0.0049;
    const double av = std::abs(val);
    std::string out;
    if (neg)
        out += "-$";
    else if (with_sign && pos)
        out += "+$";
    else
        out += "$";
    out += fmt_commas_fixed(av, 2);
    return out;
}

inline std::string fmt_money_whole(double val)
{
    if (!std::isfinite(val))
        val = 0.0;
    const bool neg = val < -0.5;
    std::string out = neg ? "-$" : "$";
    out += fmt_commas_fixed(std::round(std::abs(val)), 0);
    return out;
}

inline std::string fmt_strike(double strike)
{
    const double rounded = std::round(strike);
    if (std::abs(strike - rounded) < 0.01) {
        return "$" + fmt_commas_fixed(std::abs(rounded), 0);
    }
    return fmt_money(strike, false);
}

inline std::string fmt_pct(double pct_already_100, bool with_sign = true)
{
    if (!std::isfinite(pct_already_100))
        pct_already_100 = 0.0;
    char buf[32]{};
    if (pct_already_100 < -0.0049) {
        std::snprintf(buf, sizeof(buf), "-%.2f%%", std::abs(pct_already_100));
    } else if (with_sign && pct_already_100 > 0.0049) {
        std::snprintf(buf, sizeof(buf), "+%.2f%%", pct_already_100);
    } else {
        std::snprintf(buf, sizeof(buf), "%.2f%%", std::abs(pct_already_100));
    }
    return buf;
}

inline std::string fmt_expiry(double hours)
{
    if (hours >= 23.5) {
        const int days = static_cast<int>(std::round(hours / 24.0));
        return std::to_string(std::max(1, days)) + "D";
    }
    const int hrs = static_cast<int>(std::round(std::max(1.0, hours)));
    return std::to_string(hrs) + "H";
}

inline std::string fmt_game_clock(double game_minutes)
{
    // MarketEngine::game_minutes() already starts at 540.0 (09:00).
    int total = static_cast<int>(std::floor(game_minutes)) % 1440;
    if (total < 0)
        total += 1440;
    const int hh = (total / 60) % 24;
    const int mm = total % 60;
    char buf[16]{};
    std::snprintf(buf, sizeof(buf), "%02d:%02d", hh, mm);
    return buf;
}

inline std::string fmt_greek(double val, int decimals = 2)
{
    if (!std::isfinite(val))
        val = 0.0;
    char buf[32]{};
    std::snprintf(buf, sizeof(buf), "%+.*f", decimals, val);
    return buf;
}

inline const char* timeframe_delta_suffix(int32_t tf_idx) noexcept
{
    switch (tf_idx) {
    case 0: return "Past hour";
    case 1: return "Today";
    case 2: return "Past week";
    case 3: return "Past month";
    case 4: return "All time";
    default: return "Today";
    }
}

inline void timeframe_axis_labels(int32_t tf_idx, const char*& out_left, const char*& out_mid, const char*& out_right) noexcept
{
    switch (tf_idx) {
    case 0: out_left = "-1H";  out_mid = "-30m"; out_right = "Now"; break;
    case 1: out_left = "Open"; out_mid = "Mid";  out_right = "Now"; break;
    case 2: out_left = "7D";   out_mid = "3D";   out_right = "Now"; break;
    case 3: out_left = "1M";   out_mid = "2W";   out_right = "Now"; break;
    case 4: out_left = "All";  out_mid = "Mid";  out_right = "Now"; break;
    default: out_left = "Open"; out_mid = "Mid"; out_right = "Now"; break;
    }
}

inline std::vector<double> chart_series_for_timeframe(const UiTickerView& t, int32_t tf_idx, bool wide = false)
{
    std::vector<double> out;
    const std::vector<Candle>* src = &t.candles_1d;
    size_t max_pts = wide ? 52u : 48u;
    if (tf_idx == 0) {
        // 1H: 2-minute bars (~1 hour = 30 bars)
        src = &t.candles_1h;
        max_pts = wide ? 32u : 28u;
    } else if (tf_idx == 1) {
        // 1D: 30-minute bars (24 game hours = 48 bars)
        src = !t.candles_1d.empty() ? &t.candles_1d : &t.candles_1h;
        max_pts = wide ? 48u : 44u;
    } else if (tf_idx == 2) {
        // 1W: 4-hour bars (~7 game days = 42 bars)
        src = !t.candles_1w.empty() ? &t.candles_1w
                                    : (!t.candles_1d.empty() ? &t.candles_1d : &t.candles_1h);
        max_pts = wide ? 46u : 42u;
    } else if (tf_idx == 3) {
        // 1M: 12-hour bars (~30 game days = 60 bars)
        src = !t.candles_1m.empty() ? &t.candles_1m
                                    : (!t.candles_1w.empty() ? &t.candles_1w : &t.candles_1d);
        max_pts = wide ? 60u : 52u;
    } else {
        // ALL: full 12-hour history
        src = !t.candles_1m.empty() ? &t.candles_1m
                                    : (!t.candles_1w.empty() ? &t.candles_1w
                                                             : (!t.candles_1d.empty() ? &t.candles_1d : &t.candles_1h));
        max_pts = wide ? 72u : 64u;
    }

    if (!src->empty()) {
        const size_t start = src->size() > max_pts ? (src->size() - max_pts) : 0;
        out.reserve(src->size() - start + 1);
        for (size_t i = start; i < src->size(); ++i)
            out.push_back((*src)[i].close);
    } else if (!t.sparkline.empty()) {
        out = t.sparkline;
    }
    if (out.empty()) {
        out.push_back(t.session_open > 0.0 ? t.session_open : t.price);
        out.push_back(t.price);
    } else if (std::abs(out.back() - t.price) > 1e-4) {
        out.push_back(t.price);
    }
    return out;
}

inline void describe_catalyst_badge(const UiTickerView& t, std::string& out_label, Color& out_bg, Color& out_fg)
{
    const auto& cat = t.active_catalyst;
    if (cat.phase == ShockPhase::Rumor) {
        const int secs = std::max(1, static_cast<int>(std::ceil(cat.delay_remaining_sec)));
        const char* arrow = (cat.expected_move_pct < -0.5)
                                ? " \xE2\x96\xBC"
                                : ((cat.expected_move_pct > 0.5) ? " \xE2\x96\xB2" : "");
        out_label = "RUMOR · " + std::to_string(secs) + "s" + arrow;
        out_bg = kAmberBg;
        out_fg = kAmber;
        return;
    }
    if (cat.phase == ShockPhase::Breaking || cat.phase == ShockPhase::Delivering) {
        out_label = "BREAKING";
        out_bg = kRust;
        out_fg = kCoral;
        return;
    }
    if (cat.phase == ShockPhase::Rebounding) {
        out_label = "REBOUNDING";
        out_bg = kPine;
        out_fg = kMint;
        return;
    }
    const bool active_crash = t.is_disrupted && t.change_pct < -3.0;
    const bool active_rebound = t.rebound_opportunity && !active_crash;
    if (active_crash) {
        out_label = "Disrupted";
        out_bg = kRust;
        out_fg = kCoral;
    } else if (active_rebound) {
        out_label = "Rebound";
        out_bg = kPine;
        out_fg = kMint;
    } else {
        out_label = t.sector;
        out_bg = kRaised;
        out_fg = kMist;
    }
}

inline std::string fmt_rel_age(double now_gm, double post_gm)
{
    const double diff = std::max(0.0, now_gm - post_gm);
    if (diff < 1.5)
        return "Now";
    if (diff < 60.0)
        return std::to_string(static_cast<int>(std::round(diff))) + "m";
    const int hrs = static_cast<int>(std::round(diff / 60.0));
    return std::to_string(std::max(1, hrs)) + "h";
}

inline const char* feed_label_short(FeedCategory c) noexcept
{
    switch (c) {
    case FeedCategory::Breaking:    return "Breaking";
    case FeedCategory::FibWatch:    return "Watch";
    case FeedCategory::UnusualFlow: return "Flow";
    case FeedCategory::RivalMove:   return "Flow";
    case FeedCategory::SupplyChain: return "Supply";
    case FeedCategory::Recovery:    return "Rebound";
    case FeedCategory::TradeFill:   return "Fill";
    case FeedCategory::Market:      return "Market";
    }
    return "Market";
}

inline const char* feed_label_upper(FeedCategory c) noexcept
{
    switch (c) {
    case FeedCategory::Breaking:    return "BREAKING";
    case FeedCategory::FibWatch:    return "WATCH";
    case FeedCategory::UnusualFlow: return "FLOW";
    case FeedCategory::RivalMove:   return "FLOW";
    case FeedCategory::SupplyChain: return "SUPPLY";
    case FeedCategory::Recovery:    return "REBOUND";
    case FeedCategory::TradeFill:   return "FILL";
    case FeedCategory::Market:      return "MARKET";
    }
    return "MARKET";
}

inline Color feed_category_color(FeedCategory c) noexcept
{
    switch (c) {
    case FeedCategory::Breaking:    return kCoral;
    case FeedCategory::FibWatch:    return kAmber;
    case FeedCategory::UnusualFlow: return kMint;
    case FeedCategory::RivalMove:   return kMint;
    case FeedCategory::SupplyChain: return kAmber;
    case FeedCategory::Recovery:    return kMint;
    case FeedCategory::TradeFill:   return kBlue;
    case FeedCategory::Market:      return kBlue;
    }
    return kBlue;
}

inline std::string option_side_short_title(OptionKind kind, OptionSide side)
{
    if (side == OptionSide::ShortCovered)
        return "CC";
    if (side == OptionSide::ShortCashSecured)
        return "CSP";
    return (kind == OptionKind::Call) ? "call" : "put";
}

inline std::string fmt_pct_1dec(double pct_already_100, bool with_sign = true)
{
    if (!std::isfinite(pct_already_100))
        pct_already_100 = 0.0;
    char buf[32]{};
    if (pct_already_100 < -0.049) {
        std::snprintf(buf, sizeof(buf), "-%.1f%%", std::abs(pct_already_100));
    } else if (with_sign && pct_already_100 > 0.049) {
        std::snprintf(buf, sizeof(buf), "+%.1f%%", pct_already_100);
    } else {
        std::snprintf(buf, sizeof(buf), "%.1f%%", std::abs(pct_already_100));
    }
    return buf;
}

struct OptionPlainSummary {
    std::string goal_short;    // e.g. "Profits below $43.95"
    std::string home_cue;      // compact cue for Home rows e.g. "Below $43.95"
    std::string status_badge;  // e.g. "IN PROFIT", "NEEDS -3.2%", "EXPIRING!"
    Color status_bg = kRaised;
    Color status_fg = kMist;
    std::string detail_line;   // full plain-English sentence for PositionDetail
    double target_price = 0.0; // breakeven for long, strike for short
    float progress_01 = 0.5f;  // 0..1 where 0.5 = breakeven/target threshold
    bool favorable = false;
};

inline OptionPlainSummary explain_option_position(const UiOptionPositionView& op, double spot_price)
{
    OptionPlainSummary s{};
    const double spot = (spot_price > 1e-4) ? spot_price : op.strike;
    const double scale = std::max(spot * 0.14, 1.0);

    if (op.side == OptionSide::Long && op.kind == OptionKind::Call) {
        s.target_price = op.breakeven;
        s.goal_short = "Profits above " + fmt_money(op.breakeven, false);
        s.home_cue = "Above " + fmt_money(op.breakeven, false);
        const double diff = spot - op.breakeven; // >0 means past breakeven
        s.progress_01 = std::clamp(0.5f + static_cast<float>((diff / scale) * 0.5), 0.06f, 0.96f);
        s.favorable = (diff >= 0.0 || op.unrealized_pnl > 0.5);
        if (op.expiring_soon) {
            s.status_badge = "EXPIRING!";
            s.status_bg = kAmberBg;
            s.status_fg = kAmber;
        } else if (op.unrealized_pnl > 0.5 || diff >= 0.0) {
            s.status_badge = "IN PROFIT";
            s.status_bg = kPine;
            s.status_fg = kMint;
        } else {
            const double pct_need = ((op.breakeven - spot) / std::max(spot, 0.01)) * 100.0;
            s.status_badge = "NEEDS " + fmt_pct_1dec(std::max(0.1, pct_need), true);
            s.status_bg = kBlueBg;
            s.status_fg = kBlue;
        }
        if (diff >= 0.0) {
            s.detail_line = op.symbol + " is " + fmt_money(spot, false) + " (" +
                            fmt_money(diff, false) + " past breakeven) — cash out anytime.";
        } else if (op.unrealized_pnl > 0.5) {
            s.detail_line = "Up " + fmt_money(op.unrealized_pnl, true) + " early from rising price/IV — cash out anytime.";
        } else {
            const double pct_need = ((op.breakeven - spot) / std::max(spot, 0.01)) * 100.0;
            s.detail_line = "Needs " + op.symbol + " up " + fmt_pct_1dec(pct_need, true) +
                            " to " + fmt_money(op.breakeven, false) + " before expiry.";
        }
    } else if (op.side == OptionSide::Long && op.kind == OptionKind::Put) {
        s.target_price = op.breakeven;
        s.goal_short = "Profits below " + fmt_money(op.breakeven, false);
        s.home_cue = "Below " + fmt_money(op.breakeven, false);
        const double diff = op.breakeven - spot; // >0 means spot dropped below breakeven
        s.progress_01 = std::clamp(0.5f + static_cast<float>((diff / scale) * 0.5), 0.06f, 0.96f);
        s.favorable = (diff >= 0.0 || op.unrealized_pnl > 0.5);
        if (op.expiring_soon) {
            s.status_badge = "EXPIRING!";
            s.status_bg = kAmberBg;
            s.status_fg = kAmber;
        } else if (op.unrealized_pnl > 0.5 || diff >= 0.0) {
            s.status_badge = "IN PROFIT";
            s.status_bg = kPine;
            s.status_fg = kMint;
        } else {
            const double pct_need = ((spot - op.breakeven) / std::max(spot, 0.01)) * 100.0;
            s.status_badge = "NEEDS -" + fmt_pct_1dec(std::max(0.1, pct_need), false);
            s.status_bg = kRust;
            s.status_fg = kCoral;
        }
        if (diff >= 0.0) {
            s.detail_line = op.symbol + " dropped to " + fmt_money(spot, false) + " (" +
                            fmt_money(diff, false) + " below breakeven) — cash out anytime.";
        } else if (op.unrealized_pnl > 0.5) {
            s.detail_line = "Up " + fmt_money(op.unrealized_pnl, true) + " early from falling price/IV — cash out anytime.";
        } else {
            const double pct_need = ((spot - op.breakeven) / std::max(spot, 0.01)) * 100.0;
            s.detail_line = "Needs " + op.symbol + " down -" + fmt_pct_1dec(pct_need, false) +
                            " to " + fmt_money(op.breakeven, false) + " before expiry.";
        }
    } else if (op.side == OptionSide::ShortCovered) {
        s.target_price = op.strike;
        s.goal_short = "Keep cash if <= " + fmt_strike(op.strike);
        s.home_cue = "Stay <= " + fmt_strike(op.strike);
        const double cushion = op.strike - spot; // >0 means safe below strike
        s.progress_01 = std::clamp(0.5f + static_cast<float>((cushion / scale) * 0.5), 0.06f, 0.96f);
        s.favorable = !op.assignment_risk && cushion >= 0.0;
        if (op.assignment_risk) {
            s.status_badge = "ASSIGN RISK";
            s.status_bg = kAmberBg;
            s.status_fg = kAmber;
            s.detail_line = op.symbol + " is near/above " + fmt_strike(op.strike) +
                            " — shares sell at strike if it finishes higher.";
        } else if (op.expiring_soon) {
            s.status_badge = "EXPIRING!";
            s.status_bg = kAmberBg;
            s.status_fg = kAmber;
            s.detail_line = "Almost expired OTM — you keep all premium + your shares.";
        } else {
            s.status_badge = "KEEPING CASH";
            s.status_bg = kPine;
            s.status_fg = kMint;
            s.detail_line = op.symbol + " is " + fmt_money(spot, false) +
                            " — safe below " + fmt_strike(op.strike) + " strike.";
        }
    } else {
        // ShortCashSecured
        s.target_price = op.strike;
        s.goal_short = "Keep cash if >= " + fmt_strike(op.strike);
        s.home_cue = "Stay >= " + fmt_strike(op.strike);
        const double cushion = spot - op.strike; // >0 means safe above strike
        s.progress_01 = std::clamp(0.5f + static_cast<float>((cushion / scale) * 0.5), 0.06f, 0.96f);
        s.favorable = !op.assignment_risk && cushion >= 0.0;
        if (op.assignment_risk) {
            s.status_badge = "ASSIGN RISK";
            s.status_bg = kAmberBg;
            s.status_fg = kAmber;
            s.detail_line = op.symbol + " is near/below " + fmt_strike(op.strike) +
                            " — BuckMe buys shares at strike if it finishes lower.";
        } else if (op.expiring_soon) {
            s.status_badge = "EXPIRING!";
            s.status_bg = kAmberBg;
            s.status_fg = kAmber;
            s.detail_line = "Almost expired OTM — keep full cash premium & unlock collateral.";
        } else {
            s.status_badge = "KEEPING CASH";
            s.status_bg = kPine;
            s.status_fg = kMint;
            s.detail_line = op.symbol + " is " + fmt_money(spot, false) +
                            " — safe above " + fmt_strike(op.strike) + " strike.";
        }
    }
    return s;
}

inline void describe_closed_reason(std::string_view reason, double realized_pnl,
                                   std::string& out_label, Color& out_bg, Color& out_fg)
{
    if (reason == "sell_to_close") {
        out_label = "Cashed out";
        out_bg = (realized_pnl >= 0.0) ? kPine : kRust;
        out_fg = (realized_pnl >= 0.0) ? kMint : kCoral;
    } else if (reason == "buy_to_close") {
        out_label = "Bought back";
        out_bg = (realized_pnl >= 0.0) ? kPine : kRust;
        out_fg = (realized_pnl >= 0.0) ? kMint : kCoral;
    } else if (reason == "expiry_itm") {
        out_label = "Expired ITM";
        out_bg = kPine;
        out_fg = kMint;
    } else if (reason == "expiry_otm") {
        out_label = (realized_pnl >= 0.0) ? "Kept premium" : "Expired OTM";
        out_bg = (realized_pnl >= 0.0) ? kPine : kRaised;
        out_fg = (realized_pnl >= 0.0) ? kMint : kMist;
    } else if (reason == "assigned_call") {
        out_label = "Shares called";
        out_bg = kAmberBg;
        out_fg = kAmber;
    } else if (reason == "assigned_put") {
        out_label = "Assigned shares";
        out_bg = kBlueBg;
        out_fg = kBlue;
    } else if (reason == "sell") {
        out_label = "Sold shares";
        out_bg = kBlueBg;
        out_fg = kBlue;
    } else if (reason == "dividend") {
        out_label = "Dividend";
        out_bg = kPine;
        out_fg = kMint;
    } else if (reason == "turf_yield") {
        out_label = "Turf yield";
        out_bg = kAmberBg;
        out_fg = kAmber;
    } else {
        out_label = reason.empty() ? "Settled" : std::string(reason);
        out_bg = kRaised;
        out_fg = kMist;
    }
}

inline std::string strategy_plain_hint(OptionStrategy strat, std::string_view sym)
{
    const std::string s(sym);
    switch (strat) {
    case OptionStrategy::BuyCall:
        return "Bet " + s + " goes UP  ·  max loss = cost paid";
    case OptionStrategy::BuyPut:
        return "Bet " + s + " goes DOWN  ·  max loss = cost paid";
    case OptionStrategy::SellCoveredCall:
        return "Earn cash now  ·  locks 100 " + s + " sh/ct";
    case OptionStrategy::SellCashSecuredPut:
        return "Earn cash now  ·  locks BuckMe collateral";
    }
    return {};
}

inline int feed_burst_priority(FeedCategory c) noexcept
{
    switch (c) {
    case FeedCategory::Breaking:    return 0;
    case FeedCategory::FibWatch:    return 1;
    case FeedCategory::Recovery:    return 2;
    case FeedCategory::RivalMove:   return 3;
    case FeedCategory::UnusualFlow: return 4;
    case FeedCategory::TradeFill:   return 5;
    case FeedCategory::Market:      return 6;
    case FeedCategory::SupplyChain: return 7;
    }
    return 8;
}

// Keeps chronological order by ~5-minute buckets while surfacing headline Breaking/FIB/Rival
// posts ahead of secondary SupplyChain echoes fired on the same tick.
inline std::vector<const FeedPost*> order_feed_for_display(const std::vector<FeedPost>& feed)
{
    std::vector<const FeedPost*> out;
    out.reserve(feed.size());
    for (const auto& p : feed)
        out.push_back(&p);
    std::stable_sort(out.begin(), out.end(), [](const FeedPost* a, const FeedPost* b) {
        const int64_t ba = static_cast<int64_t>(std::floor(a->game_minutes / 5.0));
        const int64_t bb = static_cast<int64_t>(std::floor(b->game_minutes / 5.0));
        if (ba != bb)
            return ba > bb;
        const int pa = feed_burst_priority(a->category);
        const int pb = feed_burst_priority(b->category);
        if (pa != pb)
            return pa < pb;
        return a->id > b->id;
    });
    return out;
}

inline std::string strip_headline_tail(std::string_view hl)
{
    // Strip verbose " — $SYM -15.0%..." suffix on compact Breaking HUD card where pills show moves.
    const size_t pos = hl.find(" \xE2\x80\x94 ");
    if (pos != std::string_view::npos && pos >= 8)
        return std::string(hl.substr(0, pos));
    const size_t pos2 = hl.find(" - $");
    if (pos2 != std::string_view::npos && pos2 >= 8)
        return std::string(hl.substr(0, pos2));
    return std::string(hl);
}

inline std::vector<double> invert_sparkline(const std::vector<double>& pts)
{
    if (pts.empty())
        return {};
    std::vector<double> inv;
    inv.reserve(pts.size());
    const double base = pts.front();
    for (double v : pts)
        inv.push_back(base - (v - base));
    return inv;
}

inline int32_t resolve_default_strike_index(const UiOptionChainView& chain,
                                            OptionKind kind,
                                            int32_t current_idx,
                                            int32_t start_i,
                                            int32_t count)
{
    if (count <= 0 || chain.strikes.empty())
        return 0;
    if (current_idx >= start_i && current_idx < start_i + count)
        return current_idx;
    int32_t best = start_i + count / 2;
    for (int32_t i = start_i; i < start_i + count; ++i) {
        const double k = chain.strikes[static_cast<size_t>(i)].strike;
        if (kind == OptionKind::Put && k < chain.spot_price)
            best = i;
        if (kind == OptionKind::Call && k > chain.spot_price) {
            best = i;
            break;
        }
    }
    return best;
}

inline std::string fmt_distance_m(float meters)
{
    if (!std::isfinite(meters) || meters < 0.0f)
        meters = 0.0f;
    char buf[32]{};
    if (meters >= 1000.0f) {
        std::snprintf(buf, sizeof(buf), "%.1fkm", static_cast<double>(meters) / 1000.0);
    } else {
        std::snprintf(buf, sizeof(buf), "%dm", static_cast<int>(std::round(meters)));
    }
    return buf;
}

inline const char* poi_kind_short_label(std::string_view kind) noexcept
{
    if (kind == "bank")          return "Bank";
    if (kind == "gas_station")   return "Fuel";
    if (kind == "refinery")      return "Refinery";
    if (kind == "ev_charger")    return "EV Hub";
    if (kind == "tech")          return "Tech";
    if (kind == "telecom")       return "Telecom";
    if (kind == "media")         return "Media";
    if (kind == "crypto")        return "Crypto";
    if (kind == "office")        return "HQ";
    if (kind == "retail")        return "Retail";
    if (kind == "convenience")   return "Market";
    if (kind == "auto_dealer")   return "Auto";
    if (kind == "landmark")      return "Landmark";
    if (kind == "restaurant")    return "Food";
    if (kind == "warehouse")     return "Depot";
    if (kind == "port")          return "Port";
    if (kind == "airport")       return "Airport";
    if (kind == "transit")       return "Transit";
    if (kind == "utility")       return "Utility";
    if (kind == "security")      return "Security";
    if (kind == "defense")       return "Defense";
    if (kind == "hotel")         return "Hotel";
    if (kind == "entertainment") return "Venue";
    if (kind == "gang_turf")     return "Turf";
    return "Site";
}

inline constexpr int32_t kTargetFilterCount = 11;

inline const char* target_filter_label(int32_t idx) noexcept
{
    switch (idx) {
    case 0:  return "Nearby";
    case 1:  return "My Bets";
    case 2:  return "Shells";
    case 3:  return "Banks";
    case 4:  return "Fuel";
    case 5:  return "Tech";
    case 6:  return "Retail";
    case 7:  return "Food";
    case 8:  return "Freight";
    case 9:  return "Hotels";
    case 10: return "Turf";
    default: return "Nearby";
    }
}

inline bool poi_kind_matches_filter(std::string_view kind, int32_t filter_idx) noexcept
{
    switch (filter_idx) {
    case 3:  return kind == "bank";
    case 4:  return kind == "gas_station" || kind == "refinery" || kind == "ev_charger";
    case 5:  return kind == "tech" || kind == "telecom" || kind == "media" || kind == "crypto" || kind == "office";
    case 6:  return kind == "retail" || kind == "convenience" || kind == "auto_dealer" || kind == "landmark";
    case 7:  return kind == "restaurant";
    case 8:  return kind == "warehouse" || kind == "port" || kind == "airport" || kind == "transit" ||
                    kind == "utility" || kind == "security" || kind == "defense";
    case 9:  return kind == "hotel" || kind == "entertainment";
    case 10: return kind == "gang_turf";
    default: return true;
    }
}

// Summarizes a company's POIs into clean, non-redundant brand/branch text:
//   - Multi-brand holding ($CTZN): "Quick Buck (2), Bargain World"
//   - Single-chain ($POL):         "Downtown, Ocean Beach, VCIA (+2)"
inline std::string summarize_company_sites(const std::vector<const UiPoiView*>& sites)
{
    if (sites.empty())
        return {};
    struct BrandGroup {
        std::string name;
        int count = 0;
        std::vector<std::string> branches;
    };
    std::vector<BrandGroup> groups;
    for (const auto* p : sites) {
        std::string_view raw = p->label;
        std::string_view brand = raw;
        std::string_view branch;
        if (const size_t dash = raw.find(" - "); dash != std::string_view::npos) {
            brand = raw.substr(0, dash);
            branch = raw.substr(dash + 3);
        }
        if (const size_t paren = brand.find(" ("); paren != std::string_view::npos) {
            brand = brand.substr(0, paren);
        }
        BrandGroup* found = nullptr;
        for (auto& g : groups) {
            if (g.name == brand) {
                found = &g;
                break;
            }
        }
        if (!found) {
            groups.push_back(BrandGroup{std::string(brand), 0, {}});
            found = &groups.back();
        }
        ++found->count;
        if (!branch.empty())
            found->branches.emplace_back(branch);
    }

    if (groups.size() == 1 && !groups[0].branches.empty()) {
        std::string out;
        const auto& br = groups[0].branches;
        const size_t show = std::min<size_t>(3, br.size());
        for (size_t i = 0; i < show; ++i) {
            if (i > 0) out += ", ";
            out += br[i];
        }
        if (br.size() > show)
            out += " +" + std::to_string(br.size() - show);
        return out;
    }

    std::string out;
    const size_t show = std::min<size_t>(3, groups.size());
    for (size_t i = 0; i < show; ++i) {
        if (i > 0) out += ", ";
        out += groups[i].name;
        if (groups[i].count > 1)
            out += " (" + std::to_string(groups[i].count) + ")";
    }
    if (groups.size() > show)
        out += " +" + std::to_string(groups.size() - show);
    return out;
}

} // namespace hoodwink::ui

namespace hoodwink {

// ============================================================================
// Scaled Layout & Immediate-Mode Drawing Context over vise_draw_api_v1
// ============================================================================
struct HoodwinkOverlay::LayoutCtx {
    const vise_draw_api_v1& draw;
    OverlayInputState input;
    float ox = 0.0f;
    float oy = 0.0f;
    float scale = 1.0f;
    bool input_blocked = false; // true underneath modal popover
    bool is_live_mouse = true;  // false for synthetic test override_input
    bool suppress_list_click = false; // true after drag-scroll gesture
    float alpha_mul = 1.0f;     // multiplicative overlay/transition opacity

    [[nodiscard]] float sx(float x) const noexcept { return ox + x * scale; }
    [[nodiscard]] float sy(float y) const noexcept { return oy + y * scale; }
    [[nodiscard]] float sv(float v) const noexcept { return v * scale; }
    [[nodiscard]] float eff_alpha(float a) const noexcept { return a * std::clamp(alpha_mul, 0.0f, 1.0f); }
    [[nodiscard]] ui::Color apply_alpha(ui::Color c) const noexcept { return c.with_alpha(eff_alpha(c.a)); }

    [[nodiscard]] float local_mx() const noexcept { return (input.mouse_x - ox) / std::max(0.001f, scale); }
    [[nodiscard]] float local_my() const noexcept { return (input.mouse_y - oy) / std::max(0.001f, scale); }

    [[nodiscard]] bool hovered(float x, float y, float w, float h) const noexcept
    {
        if (input_blocked)
            return false;
        const float mx = local_mx();
        const float my = local_my();
        return mx >= x && mx <= (x + w) && my >= y && my <= (y + h);
    }

    [[nodiscard]] bool clicked(float x, float y, float w, float h) const noexcept
    {
        return hovered(x, y, w, h) && input.mouse_pressed;
    }

    // For items inside drag-scrollable lists: live mouse activates on clean mouse-up
    // (so click-and-drag scrolls cleanly without accidentally selecting a row);
    // synthetic single-frame tests activate immediately on mouse_pressed.
    [[nodiscard]] bool list_clicked(float x, float y, float w, float h) const noexcept
    {
        if (!hovered(x, y, w, h) || suppress_list_click)
            return false;
        return is_live_mouse ? input.mouse_released : input.mouse_pressed;
    }

    void focus_ring(float x, float y, float w, float h, float rounding) const noexcept
    {
        rect_outline(x, y, w, h, ui::kMint, rounding, 2.0f);
    }

    [[nodiscard]] bool has_text_px() const noexcept
    {
        const size_t need = offsetof(vise_draw_api_v1, measure_text_px) + sizeof(draw.measure_text_px);
        return draw.size >= need && draw.draw_text_px != nullptr && draw.measure_text_px != nullptr;
    }

    [[nodiscard]] bool has_gradient() const noexcept
    {
        const size_t need = offsetof(vise_draw_api_v1, draw_rect_gradient) + sizeof(draw.draw_rect_gradient);
        return draw.size >= need && draw.draw_rect_gradient != nullptr;
    }

    [[nodiscard]] bool has_clip() const noexcept
    {
        const size_t need = offsetof(vise_draw_api_v1, pop_clip_rect) + sizeof(draw.pop_clip_rect);
        return draw.size >= need && draw.push_clip_rect != nullptr && draw.pop_clip_rect != nullptr;
    }

    void rect(float x, float y, float w, float h, ui::Color c, float rounding = 0.0f) const noexcept
    {
        const ui::Color cc = apply_alpha(c);
        if (!draw.draw_rect || w <= 0.0f || h <= 0.0f || cc.a <= 0.001f)
            return;
        draw.draw_rect(draw.ctx, sx(x), sy(y), sv(w), sv(h), cc.r, cc.g, cc.b, cc.a, sv(rounding));
    }

    void rect_outline(float x, float y, float w, float h, ui::Color c, float rounding = 0.0f, float thickness = 1.0f) const noexcept
    {
        const ui::Color cc = apply_alpha(c);
        if (!draw.draw_rect_outline || w <= 0.0f || h <= 0.0f || cc.a <= 0.001f)
            return;
        draw.draw_rect_outline(draw.ctx, sx(x), sy(y), sv(w), sv(h), cc.r, cc.g, cc.b, cc.a, sv(rounding), std::max(1.0f, sv(thickness)));
    }

    void rect_grad_v(float x, float y, float w, float h, ui::Color top, ui::Color bot) const noexcept
    {
        if (w <= 0.0f || h <= 0.0f)
            return;
        const ui::Color t = apply_alpha(top);
        const ui::Color b = apply_alpha(bot);
        if (t.a <= 0.001f && b.a <= 0.001f)
            return;
        if (has_gradient()) {
            draw.draw_rect_gradient(draw.ctx, sx(x), sy(y), sv(w), sv(h),
                                    t.r, t.g, t.b, t.a,
                                    b.r, b.g, b.b, b.a,
                                    VISE_GRADIENT_VERTICAL);
        } else {
            ui::Color mid{(t.r + b.r) * 0.5f, (t.g + b.g) * 0.5f,
                          (t.b + b.b) * 0.5f, (t.a + b.a) * 0.5f};
            if (draw.draw_rect && mid.a > 0.001f)
                draw.draw_rect(draw.ctx, sx(x), sy(y), sv(w), sv(h), mid.r, mid.g, mid.b, mid.a, 0.0f);
        }
    }

    // Vertical gradient strictly bounded inside top-rounded corners (r > 0), preventing
    // rectangular draw_rect_gradient corners from bleeding outside rounded bezels/cards.
    void rect_grad_v_rounded(float x, float y, float w, float h, float rounding,
                             ui::Color top, ui::Color bot) const noexcept
    {
        if (w <= 0.0f || h <= 0.0f)
            return;
        const ui::Color t = apply_alpha(top);
        const ui::Color b = apply_alpha(bot);
        if (t.a <= 0.001f && b.a <= 0.001f)
            return;

        const float r = std::clamp(rounding, 0.0f, std::min(w * 0.5f, h));
        if (r < 0.75f) {
            rect_grad_v(x, y, w, h, top, bot);
            return;
        }

        // Top curved cap [y .. y + r]: exact 1-physical-pixel non-overlapping chord rows
        // strictly inside the circular arc (zero corner bleed AND zero double-alpha scanlines).
        const float px_top = std::floor(sy(y));
        const float px_cap_end = std::ceil(sy(y + r));
        const float px_r = std::max(1.0f, sv(r));
        const float px_h = std::max(1.0f, sv(h));
        if (draw.draw_rect) {
            for (float py = px_top; py < px_cap_end; py += 1.0f) {
                const float dy_px = py - px_top;
                const float d = std::max(0.0f, px_r - dy_px);
                const float dx = std::sqrt(std::max(0.0f, px_r * px_r - d * d));
                const float inset_px = std::max(1.0f, (px_r - dx) + 1.0f);
                const float sw_px = sv(w) - inset_px * 2.0f;
                if (sw_px <= 0.5f)
                    continue;
                const float frac = std::clamp((dy_px + 0.5f) / px_h, 0.0f, 1.0f);
                const ui::Color c = ui::anim::lerp_color(t, b, frac);
                if (c.a > 0.001f)
                    draw.draw_rect(draw.ctx, sx(x) + inset_px, py, sw_px, 1.0f, c.r, c.g, c.b, c.a, 0.0f);
            }
        }

        // Lower straight section [px_cap_end .. sy(y + h)]: single smooth vertical gradient.
        const float px_bot = sy(y + h);
        const float rem_px = px_bot - px_cap_end;
        if (rem_px > 0.5f) {
            const float frac = std::clamp((px_cap_end - px_top) / px_h, 0.0f, 1.0f);
            const ui::Color mid = ui::anim::lerp_color(t, b, frac);
            if (has_gradient()) {
                draw.draw_rect_gradient(draw.ctx, sx(x) + 1.0f, px_cap_end, sv(w) - 2.0f, rem_px,
                                        mid.r, mid.g, mid.b, mid.a,
                                        b.r, b.g, b.b, b.a,
                                        VISE_GRADIENT_VERTICAL);
            } else if (draw.draw_rect) {
                const ui::Color avg{(mid.r + b.r) * 0.5f, (mid.g + b.g) * 0.5f,
                                    (mid.b + b.b) * 0.5f, (mid.a + b.a) * 0.5f};
                if (avg.a > 0.001f)
                    draw.draw_rect(draw.ctx, sx(x) + 1.0f, px_cap_end, sv(w) - 2.0f, rem_px,
                                   avg.r, avg.g, avg.b, avg.a, 0.0f);
            }
        }
    }

    void line(float x1, float y1, float x2, float y2, ui::Color c, float thickness = 1.0f) const noexcept
    {
        const ui::Color cc = apply_alpha(c);
        if (!draw.draw_line || cc.a <= 0.001f)
            return;
        draw.draw_line(draw.ctx, sx(x1), sy(y1), sx(x2), sy(y2), cc.r, cc.g, cc.b, cc.a, std::max(1.0f, sv(thickness)));
    }

    void dashed_line(float x1, float y1, float x2, float y2, ui::Color c,
                     float dash = 3.0f, float gap = 5.0f, float thickness = 1.0f) const noexcept
    {
        const float dx = x2 - x1;
        const float dy = y2 - y1;
        const float len = std::hypot(dx, dy);
        if (len <= 0.5f)
            return;
        const float ux = dx / len;
        const float uy = dy / len;
        const float step = std::max(1.0f, dash + gap);
        for (float t = 0.0f; t < len; t += step) {
            const float t2 = std::min(len, t + dash);
            line(x1 + ux * t, y1 + uy * t, x1 + ux * t2, y1 + uy * t2, c, thickness);
        }
    }

    void circle(float cx, float cy, float radius, ui::Color c) const noexcept
    {
        if (radius <= 0.0f)
            return;
        rect(cx - radius, cy - radius, radius * 2.0f, radius * 2.0f, c, radius);
    }

    // Crisp scanline polygon fill (works identically on DX12 vise_draw_api_v1 and GDI+ preview).
    void fill_polygon(const float* xs, const float* ys, int n, ui::Color c) const noexcept
    {
        const ui::Color cc = apply_alpha(c);
        if (n < 3 || !draw.draw_rect || cc.a <= 0.001f)
            return;
        float min_y = ys[0];
        float max_y = ys[0];
        for (int i = 1; i < n; ++i) {
            min_y = std::min(min_y, ys[i]);
            max_y = std::max(max_y, ys[i]);
        }
        const float px_start = std::floor(sy(min_y));
        const float px_end = std::ceil(sy(max_y));
        float nodes[32]{};
        for (float py = px_start; py <= px_end; py += 1.0f) {
            const float ly = ((py + 0.5f) - oy) / std::max(0.001f, scale);
            int cnt = 0;
            for (int i = 0, j = n - 1; i < n && cnt < 32; j = i++) {
                if ((ys[i] < ly && ys[j] >= ly) || (ys[j] < ly && ys[i] >= ly)) {
                    const float dy = ys[j] - ys[i];
                    if (std::abs(dy) > 1e-6f)
                        nodes[cnt++] = xs[i] + (ly - ys[i]) / dy * (xs[j] - xs[i]);
                }
            }
            std::sort(nodes, nodes + cnt);
            for (int k = 0; k + 1 < cnt; k += 2) {
                const float x0 = sx(nodes[k]);
                const float x1 = sx(nodes[k + 1]);
                if (x1 > x0 + 0.1f)
                    draw.draw_rect(draw.ctx, x0, py - 0.35f, x1 - x0, 1.70f, cc.r, cc.g, cc.b, cc.a, 0.0f);
            }
        }
    }

    void star5(float cx, float cy, float r_outer, float r_inner, bool filled,
               ui::Color fill_col, ui::Color stroke_col, float stroke_w = 1.6f) const noexcept
    {
        float xs[10]{};
        float ys[10]{};
        constexpr float kPi = 3.14159265f;
        for (int i = 0; i < 10; ++i) {
            const float ang = -kPi * 0.5f + static_cast<float>(i) * (kPi / 5.0f);
            const float r = (i % 2 == 0) ? r_outer : r_inner;
            xs[i] = cx + std::cos(ang) * r;
            ys[i] = cy + std::sin(ang) * r;
        }
        if (filled) {
            fill_polygon(xs, ys, 10, fill_col);
        } else {
            fill_polygon(xs, ys, 10, fill_col);
            for (int i = 0; i < 10; ++i) {
                const int j = (i + 1) % 10;
                line(xs[i], ys[i], xs[j], ys[j], stroke_col, stroke_w);
            }
        }
    }

    void dashed_round_rect(float x, float y, float w, float h, float r,
                           ui::Color c, float dash = 6.0f, float gap = 5.0f, float thickness = 1.3f) const noexcept
    {
        r = std::clamp(r, 0.0f, std::min(w, h) * 0.5f);
        dashed_line(x + r, y, x + w - r, y, c, dash, gap, thickness);
        dashed_line(x + r, y + h, x + w - r, y + h, c, dash, gap, thickness);
        dashed_line(x, y + r, x, y + h - r, c, dash, gap, thickness);
        dashed_line(x + w, y + r, x + w, y + h - r, c, dash, gap, thickness);

        // Smooth dotted corner arcs
        constexpr float kHalfPi = 1.5707963f;
        const float cx[4] = {x + w - r, x + w - r, x + r, x + r};
        const float cy[4] = {y + r, y + h - r, y + h - r, y + r};
        const float a0[4] = {-kHalfPi, 0.0f, kHalfPi, kHalfPi * 2.0f};
        for (int q = 0; q < 4; ++q) {
            for (int s = 0; s < 5; ++s) {
                if (s % 2 == 1) continue;
                const float t0 = a0[q] + static_cast<float>(s) * (kHalfPi / 5.0f);
                const float t1 = a0[q] + static_cast<float>(s + 1) * (kHalfPi / 5.0f);
                line(cx[q] + std::cos(t0) * r, cy[q] + std::sin(t0) * r,
                     cx[q] + std::cos(t1) * r, cy[q] + std::sin(t1) * r, c, thickness);
            }
        }
    }

    void keycap(float x, float y, float w, float h, std::string_view label, float size_px = 11.5f) const noexcept
    {
        rect(x, y, w, h, ui::rgb_hex(0x16181C), 7.0f);
        rect_outline(x, y, w, h, ui::rgb_hex(0x3A3D44), 7.0f, 1.1f);
        text_in_box(x, y, w, h, label, size_px, VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_CENTER);
    }

    void push_clip(float x, float y, float w, float h) const noexcept
    {
        if (has_clip())
            draw.push_clip_rect(draw.ctx, sx(x), sy(y), sv(w), sv(h));
    }

    void pop_clip() const noexcept
    {
        if (has_clip())
            draw.pop_clip_rect(draw.ctx);
    }

    void measure_text(std::string_view text, float size_px, int32_t weight,
                      float& out_w, float& out_h) const noexcept
    {
        // Soft floor prevents 720p / docked-phone small-scale pill text from overflowing boxes.
        const float eff_px = std::max(11.0f, size_px);
        const float phys_px = std::max(9.0f, sv(eff_px));
        out_w = static_cast<float>(text.size()) * eff_px * 0.54f;
        out_h = eff_px * 1.25f;
        const vise_str_view_t sv_txt{text.data(), text.size()};
        if (has_text_px()) {
            float mw = 0.0f;
            float mh = 0.0f;
            draw.measure_text_px(draw.ctx, sv_txt, phys_px, weight, &mw, &mh);
            if (mw > 0.0f)
                out_w = mw / std::max(0.001f, scale);
            if (mh > 0.0f)
                out_h = mh / std::max(0.001f, scale);
        } else if (draw.measure_text) {
            float mw = 0.0f;
            float mh = 0.0f;
            draw.measure_text(draw.ctx, sv_txt, std::max(0.56f, phys_px / 16.0f), &mw, &mh);
            if (mw > 0.0f)
                out_w = mw / std::max(0.001f, scale);
            if (mh > 0.0f)
                out_h = mh / std::max(0.001f, scale);
        }
    }

    void text(float x, float y, std::string_view s, float size_px, int32_t weight,
              ui::Color c, int32_t align = VISE_TEXT_ALIGN_LEFT) const noexcept
    {
        const ui::Color cc = apply_alpha(c);
        if (s.empty() || cc.a <= 0.001f)
            return;
        const float eff_px = std::max(11.0f, size_px);
        const float phys_px = std::max(9.0f, sv(eff_px));
        const vise_str_view_t sv_txt{s.data(), s.size()};
        if (has_text_px()) {
            draw.draw_text_px(draw.ctx, sx(x), sy(y), sv_txt,
                              phys_px, weight,
                              cc.r, cc.g, cc.b, cc.a, align);
        } else if (draw.draw_text) {
            draw.draw_text(draw.ctx, sx(x), sy(y), sv_txt,
                           std::max(0.56f, phys_px / 16.0f),
                           cc.r, cc.g, cc.b, cc.a, align);
        }
    }

    // Draws text vertically centered inside box [x, y, w, h] with specified alignment.
    void text_in_box(float x, float y, float w, float h, std::string_view s,
                     float size_px, int32_t weight, ui::Color c,
                     int32_t align = VISE_TEXT_ALIGN_LEFT) const noexcept
    {
        float tw = 0.0f;
        float th = 0.0f;
        measure_text(s, size_px, weight, tw, th);
        float ax = x;
        if (align == VISE_TEXT_ALIGN_CENTER)
            ax = x + w * 0.5f;
        else if (align == VISE_TEXT_ALIGN_RIGHT)
            ax = x + w;
        const float ay = y + (h - th) * 0.5f;
        text(ax, ay, s, size_px, weight, c, align);
    }

    // Truncates text with "..." on UTF-8 codepoint boundaries so multi-byte glyphs are never corrupted.
    std::string ellipsize(std::string_view s, float max_w, float size_px, int32_t weight) const
    {
        float tw = 0.0f;
        float th = 0.0f;
        measure_text(s, size_px, weight, tw, th);
        if (tw <= max_w || s.size() <= 3)
            return std::string(s);
        std::string out(s);
        while (out.size() > 2) {
            // Step back one full UTF-8 codepoint (pop continuation bytes 10xxxxxx, then lead byte).
            do {
                out.pop_back();
            } while (!out.empty() && (static_cast<unsigned char>(out.back()) & 0xC0u) == 0x80u);
            if (out.empty())
                break;
            std::string cand = out + "...";
            measure_text(cand, size_px, weight, tw, th);
            if (tw <= max_w)
                return cand;
        }
        return "...";
    }

    // Word-wraps text into at most `max_lines` lines within `max_w` logical pixels.
    void text_wrapped(float x, float y, float max_w, float line_h, int max_lines,
                      std::string_view s, float size_px, int32_t weight, ui::Color c) const
    {
        if (s.empty() || max_lines <= 0)
            return;
        std::vector<std::string> words;
        size_t pos = 0;
        while (pos < s.size()) {
            while (pos < s.size() && s[pos] == ' ')
                ++pos;
            size_t end = pos;
            while (end < s.size() && s[end] != ' ')
                ++end;
            if (end > pos)
                words.emplace_back(s.substr(pos, end - pos));
            pos = end;
        }

        std::vector<std::string> lines;
        std::string cur;
        for (const auto& w : words) {
            // On the final permitted line, append all remaining words so ellipsize() cleanly truncates.
            if (static_cast<int>(lines.size()) >= max_lines - 1) {
                cur = cur.empty() ? w : (cur + " " + w);
                continue;
            }
            std::string cand = cur.empty() ? w : (cur + " " + w);
            float tw = 0.0f;
            float th = 0.0f;
            measure_text(cand, size_px, weight, tw, th);
            if (tw <= max_w || cur.empty()) {
                cur = std::move(cand);
            } else {
                lines.push_back(std::move(cur));
                cur = w;
            }
        }
        if (!cur.empty())
            lines.push_back(std::move(cur));

        if (static_cast<int>(lines.size()) > max_lines) {
            lines.resize(static_cast<size_t>(max_lines));
        }
        for (int i = 0; i < static_cast<int>(lines.size()); ++i) {
            std::string line_str = (i == static_cast<int>(lines.size()) - 1)
                                       ? ellipsize(lines[static_cast<size_t>(i)], max_w, size_px, weight)
                                       : lines[static_cast<size_t>(i)];
            text(x, y + static_cast<float>(i) * line_h, line_str, size_px, weight, c, VISE_TEXT_ALIGN_LEFT);
        }
    }

    // ========================================================================
    // Crisp Vector Icons (exact stroke style from Hoodwink V2 After pass)
    // ========================================================================
    void icon_back(float x, float y, ui::Color c) const noexcept
    {
        // Centered chevron inside 44x44 or 24x24
        line(x + 11.0f, y + 5.0f, x + 5.0f, y + 12.0f, c, 1.85f);
        line(x + 5.0f, y + 12.0f, x + 11.0f, y + 19.0f, c, 1.85f);
    }

    void icon_chevron_right(float x, float y, ui::Color c) const noexcept
    {
        line(x + 9.0f, y + 6.0f, x + 15.0f, y + 12.0f, c, 1.75f);
        line(x + 15.0f, y + 12.0f, x + 9.0f, y + 18.0f, c, 1.75f);
    }

    void icon_close(float x, float y, ui::Color c) const noexcept
    {
        line(x + 6.0f, y + 6.0f, x + 18.0f, y + 18.0f, c, 1.75f);
        line(x + 18.0f, y + 6.0f, x + 6.0f, y + 18.0f, c, 1.75f);
    }

    void icon_chevron_up(float cx, float cy, ui::Color c) const noexcept
    {
        line(cx - 4.5f, cy + 2.5f, cx, cy - 2.5f, c, 1.75f);
        line(cx, cy - 2.5f, cx + 4.5f, cy + 2.5f, c, 1.75f);
    }

    void icon_chevron_down(float cx, float cy, ui::Color c) const noexcept
    {
        line(cx - 4.5f, cy - 2.5f, cx, cy + 2.5f, c, 1.75f);
        line(cx, cy + 2.5f, cx + 4.5f, cy - 2.5f, c, 1.75f);
    }

    void icon_bell(float x, float y, ui::Color c, bool has_dot = false) const noexcept
    {
        rect_outline(x + 6.0f, y + 5.0f, 12.0f, 11.0f, c, 5.0f, 1.65f);
        line(x + 4.5f, y + 16.5f, x + 19.5f, y + 16.5f, c, 1.65f);
        line(x + 10.0f, y + 19.5f, x + 14.0f, y + 19.5f, c, 1.75f);
        if (has_dot)
            circle(x + 18.0f, y + 6.0f, 3.0f, ui::kCoral);
    }

    void icon_bolt(float x, float y, ui::Color c) const noexcept
    {
        line(x + 13.0f, y + 3.0f, x + 6.0f, y + 12.5f, c, 1.9f);
        line(x + 6.0f, y + 12.5f, x + 12.5f, y + 12.5f, c, 1.9f);
        line(x + 12.5f, y + 12.5f, x + 10.5f, y + 21.0f, c, 1.9f);
        line(x + 10.5f, y + 21.0f, x + 18.0f, y + 11.0f, c, 1.9f);
        line(x + 18.0f, y + 11.0f, x + 12.0f, y + 11.0f, c, 1.9f);
        line(x + 12.0f, y + 11.0f, x + 13.0f, y + 3.0f, c, 1.9f);
    }

    void icon_check(float cx, float cy, ui::Color c) const noexcept
    {
        line(cx - 7.5f, cy + 0.5f, cx - 2.0f, cy + 6.0f, c, 2.4f);
        line(cx - 2.0f, cy + 6.0f, cx + 8.0f, cy - 5.5f, c, 2.4f);
    }

    void icon_check_progress(float cx, float cy, ui::Color c, float progress) const noexcept
    {
        const float p = ui::anim::clamp01(progress);
        if (p <= 0.01f)
            return;
        const float p1 = std::min(1.0f, p / 0.42f);
        const float x0 = cx - 7.5f;
        const float y0 = cy + 0.5f;
        const float xm = cx - 2.0f;
        const float ym = cy + 6.0f;
        const float x2 = cx + 8.0f;
        const float y2 = cy - 5.5f;
        line(x0, y0, x0 + (xm - x0) * p1, y0 + (ym - y0) * p1, c, 2.5f);
        if (p > 0.42f) {
            const float p2 = std::min(1.0f, (p - 0.42f) / 0.58f);
            line(xm, ym, xm + (x2 - xm) * p2, ym + (y2 - ym) * p2, c, 2.5f);
        }
    }

    void icon_star(float cx, float cy, float r, ui::Color c, bool filled) const noexcept
    {
        constexpr float kPi = 3.14159265f;
        float px[10]{};
        float py[10]{};
        for (int i = 0; i < 10; ++i) {
            const float ang = -kPi * 0.5f + static_cast<float>(i) * (kPi / 5.0f);
            const float rad = (i % 2 == 0) ? r : (r * 0.44f);
            px[i] = cx + std::cos(ang) * rad;
            py[i] = cy + std::sin(ang) * rad;
        }
        if (filled) {
            circle(cx, cy, r * 0.42f, c);
            for (int i = 0; i < 10; i += 2) {
                line(cx, cy, px[i], py[i], c, 2.2f);
            }
        }
        for (int i = 0; i < 10; ++i) {
            const int j = (i + 1) % 10;
            line(px[i], py[i], px[j], py[j], c, filled ? 1.55f : 1.45f);
        }
    }

    void icon_pin(float cx, float cy, ui::Color c) const noexcept
    {
        rect_outline(cx - 4.5f, cy - 6.5f, 9.0f, 9.0f, c, 4.5f, 1.6f);
        circle(cx, cy - 2.0f, 1.6f, c);
        line(cx - 3.2f, cy + 1.5f, cx, cy + 7.0f, c, 1.6f);
        line(cx + 3.2f, cy + 1.5f, cx, cy + 7.0f, c, 1.6f);
    }

    void icon_tab_home(float cx, float cy, ui::Color c) const noexcept
    {
        line(cx - 8.5f, cy + 0.5f, cx, cy - 7.5f, c, 1.75f);
        line(cx, cy - 7.5f, cx + 8.5f, cy + 0.5f, c, 1.75f);
        line(cx - 6.0f, cy - 1.0f, cx - 6.0f, cy + 7.5f, c, 1.75f);
        line(cx + 6.0f, cy - 1.0f, cx + 6.0f, cy + 7.5f, c, 1.75f);
        line(cx - 6.0f, cy + 7.5f, cx + 6.0f, cy + 7.5f, c, 1.75f);
    }

    void icon_tab_markets(float cx, float cy, ui::Color c) const noexcept
    {
        line(cx - 8.5f, cy + 4.5f, cx - 2.5f, cy - 1.5f, c, 1.85f);
        line(cx - 2.5f, cy - 1.5f, cx + 2.0f, cy + 2.5f, c, 1.85f);
        line(cx + 2.0f, cy + 2.5f, cx + 8.5f, cy - 4.5f, c, 1.85f);
        line(cx + 4.5f, cy - 4.5f, cx + 8.5f, cy - 4.5f, c, 1.85f);
        line(cx + 8.5f, cy - 4.5f, cx + 8.5f, cy - 0.5f, c, 1.85f);
    }

    void icon_tab_options(float cx, float cy, ui::Color c) const noexcept
    {
        // Stacked layers / contract ladder mark
        line(cx - 8.0f, cy - 4.5f, cx + 8.0f, cy - 4.5f, c, 1.8f);
        line(cx - 8.0f, cy + 0.5f, cx + 8.0f, cy + 0.5f, c, 1.8f);
        line(cx - 8.0f, cy + 5.5f, cx + 3.0f, cy + 5.5f, c, 1.8f);
        circle(cx + 7.0f, cy + 5.5f, 1.6f, c);
    }

    void icon_tab_feed(float cx, float cy, ui::Color c) const noexcept
    {
        rect_outline(cx - 8.0f, cy - 7.0f, 16.0f, 14.0f, c, 3.0f, 1.65f);
        line(cx - 4.5f, cy - 2.5f, cx + 4.5f, cy - 2.5f, c, 1.6f);
        line(cx - 4.5f, cy + 2.0f, cx + 2.0f, cy + 2.0f, c, 1.6f);
    }

    // Crisp compact ticker pill (brand-tinted dark chip, returns total width in logical px).
    float draw_ticker_pill(float x, float y, std::string_view sym,
                           std::string_view accent_hex, float h = 17.0f, float font_px = 10.0f) const
    {
        const ui::Color acc = ui::parse_hex_color(accent_hex, ui::kMint);
        const ui::Color bg = ui::anim::lerp_color(ui::kRaised, acc, 0.14f);
        const ui::Color bd = acc.with_alpha(0.32f);
        const ui::Color fg = ui::anim::lerp_color(ui::kWhite, acc, 0.24f);
        float tw = 0.0f, th = 0.0f;
        measure_text(sym, font_px, VISE_TEXT_WEIGHT_BOLD, tw, th);
        const float pw = std::clamp(tw + 11.0f, 30.0f, 56.0f);
        rect(x, y, pw, h, bg, 5.0f);
        rect_outline(x, y, pw, h, bd, 5.0f, 0.9f);
        text_in_box(x, y, pw, h, sym, font_px, VISE_TEXT_WEIGHT_BOLD, fg, VISE_TEXT_ALIGN_CENTER);
        return pw;
    }
};

} // namespace hoodwink
