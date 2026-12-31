#include "hoodwink/options_math.hpp"

#include <algorithm>
#include <cmath>

namespace hoodwink {

namespace {

constexpr double kInvSqrt2Pi = 0.39894228040143267794;
constexpr double kInvSqrt2 = 0.70710678118654752440;

} // namespace

double normal_pdf(double x) noexcept
{
    return kInvSqrt2Pi * std::exp(-0.5 * x * x);
}

double normal_cdf(double x) noexcept
{
    return 0.5 * std::erfc(-x * kInvSqrt2);
}

double compute_skewed_iv(double spot,
                         double strike,
                         double base_iv,
                         OptionKind kind,
                         const OptionsConfig& cfg) noexcept
{
    const double s = std::max(spot, 0.01);
    const double k = std::max(strike, 0.01);
    const double vol = std::clamp(base_iv, 0.12, 2.20);
    const double log_m = std::log(k / s);

    // Classic asymmetric volatility smirk: OTM puts carry stronger crash skew than OTM calls.
    // During panic IV spikes (vol > 0.45), upside OTM Calls attenuate excess crash volatility
    // (negative spot-vol correlation) so crashing a stock reliably drops OTM Call values.
    double skew_mult = 1.0;
    if (log_m < 0.0) {
        // Strike below spot (OTM Put / ITM Call)
        const double dist = std::min(std::abs(log_m), 0.65);
        skew_mult += cfg.otm_put_skew * dist * (kind == OptionKind::Put ? 1.15 : 0.85);
    } else if (log_m > 0.0) {
        // Strike above spot (OTM Call / ITM Put)
        const double dist = std::min(log_m, 0.65);
        skew_mult += cfg.otm_call_skew * dist;
        if (kind == OptionKind::Call && cfg.otm_put_skew > 0.0 && vol > 0.45) {
            const double excess = vol - 0.45;
            const double dampened = 0.45 + excess / (1.0 + 4.5 * dist);
            return std::clamp(dampened * skew_mult, 0.12, 2.50);
        }
    }
    return std::clamp(vol * skew_mult, 0.12, 2.50);
}

OptionQuote price_option(const OptionPricingInputs& in,
                         const OptionsConfig& cfg,
                         TickerId ticker,
                         double expiry_game_minutes) noexcept
{
    OptionQuote q{};
    q.ticker = ticker;
    q.kind = in.kind;
    q.strike = std::max(in.strike, 0.01);
    q.expiry_game_minutes = expiry_game_minutes;
    q.hours_to_expiry = std::max(in.hours_to_expiry, 0.0);

    const double S = std::max(in.spot, 0.01);
    const double K = q.strike;
    const double mult = static_cast<double>(std::max(in.multiplier, 1));
    const double r = std::clamp(in.risk_free_rate, 0.0, 0.25);
    const double ann_days = std::max(in.annualized_game_days, 5.0);
    const double days_left = q.hours_to_expiry / 24.0;
    const double T = days_left / ann_days;

    q.effective_iv = compute_skewed_iv(S, K, in.base_iv, in.kind, cfg);
    q.in_the_money = (in.kind == OptionKind::Call) ? (S > K) : (S < K);

    const double intrinsic = (in.kind == OptionKind::Call) ? std::max(0.0, S - K)
                                                           : std::max(0.0, K - S);

    double mid = intrinsic;
    if (T > 1e-5) {
        const double sigma = q.effective_iv;
        const double sqrtT = std::sqrt(T);
        const double vol_sqrtT = sigma * sqrtT;
        const double d1 = (std::log(S / K) + (r + 0.5 * sigma * sigma) * T) / vol_sqrtT;
        const double d2 = d1 - vol_sqrtT;
        const double disc = std::exp(-r * T);

        if (in.kind == OptionKind::Call) {
            mid = S * normal_cdf(d1) - K * disc * normal_cdf(d2);
        } else {
            mid = K * disc * normal_cdf(-d2) - S * normal_cdf(-d1);
        }

        // Clamp near-expiry Gamma/Theta display blowups (~5 game minutes floor)
        // while keeping exact Black-Scholes price at T and exact analytic Greeks for T >= min_T_greeks.
        const double min_T_greeks = (5.0 / 60.0 / 24.0) / ann_days;
        double sqrtTg = sqrtT;
        double vol_sqrtTg = vol_sqrtT;
        double d1g = d1;
        double d2g = d2;
        double disc_g = disc;
        if (T < min_T_greeks) {
            const double T_greeks = min_T_greeks;
            sqrtTg = std::sqrt(T_greeks);
            vol_sqrtTg = sigma * sqrtTg;
            d1g = (std::log(S / K) + (r + 0.5 * sigma * sigma) * T_greeks) / vol_sqrtTg;
            d2g = d1g - vol_sqrtTg;
            disc_g = std::exp(-r * T_greeks);
        }

        if (in.kind == OptionKind::Call) {
            q.greeks.delta = normal_cdf(d1g);
        } else {
            q.greeks.delta = normal_cdf(d1g) - 1.0;
        }

        const double pdf_d1g = normal_pdf(d1g);
        q.greeks.gamma = pdf_d1g / (S * vol_sqrtTg);

        // Theta expressed per 1 in-game day (readable for players).
        const double theta_annual = (in.kind == OptionKind::Call)
            ? (-(S * pdf_d1g * sigma) / (2.0 * sqrtTg) - r * K * disc_g * normal_cdf(d2g))
            : (-(S * pdf_d1g * sigma) / (2.0 * sqrtTg) + r * K * disc_g * normal_cdf(-d2g));
        q.greeks.theta = theta_annual / ann_days;

        // Vega expressed per +1% (+0.01) IV move.
        q.greeks.vega = S * pdf_d1g * sqrtTg * 0.01;
    } else {
        q.greeks.delta = q.in_the_money ? (in.kind == OptionKind::Call ? 1.0 : -1.0) : 0.0;
    }

    // Strict upper no-arbitrage bound: Call <= S, Put <= K.
    const double max_price = (in.kind == OptionKind::Call) ? S : K;

    if (T <= 1e-5) {
        // Expired / 0-DTE option: settle strictly at intrinsic (no artificial $0.05 floor for dead OTM options).
        q.mid_per_share = std::clamp(intrinsic, 0.0, max_price);
        q.bid_per_share = q.mid_per_share;
        q.ask_per_share = (q.mid_per_share > 0.0)
                              ? std::min(max_price, q.mid_per_share + 0.01)
                              : std::min(max_price, 0.01);
    } else {
        // Smoothly taper minimum floor to $0.00 in the final 15 game minutes so dead OTM lottos
        // decay naturally toward $0 rather than retaining a $5/contract salvage floor.
        const double expiry_taper = std::clamp(q.hours_to_expiry / 0.25, 0.0, 1.0);
        const double min_floor = std::min(cfg.min_option_price_per_share * expiry_taper, max_price);
        q.mid_per_share = std::clamp(mid, min_floor, max_price);

        // Bid/ask half-spread widens realistically with IV and FIB scrutiny.
        const double half_spread = std::clamp(
            cfg.base_half_spread_pct + cfg.iv_spread_scaling * std::max(0.0, q.effective_iv - 0.30) +
                std::max(0.0, in.extra_spread_pct),
            0.005, 0.18);

        const double bid_floor = (q.mid_per_share > 0.005) ? 0.01 : 0.0;
        q.bid_per_share = std::max(bid_floor, q.mid_per_share * (1.0 - half_spread));
        // Never let bid fall below intrinsic value minus tiny friction when ITM.
        if (intrinsic > 0.0) {
            q.bid_per_share = std::max(q.bid_per_share, intrinsic * 0.99);
        }
        q.bid_per_share = std::min(q.bid_per_share, max_price);

        // Guarantee non-inverted spread (ask >= max(bid + 0.01, intrinsic)) capped at no-arbitrage ceiling.
        q.ask_per_share = std::max(q.mid_per_share * (1.0 + half_spread),
                                   std::max(q.bid_per_share + 0.01, intrinsic));
        q.ask_per_share = std::min(q.ask_per_share, max_price);
        if (q.bid_per_share > q.ask_per_share) {
            q.bid_per_share = q.ask_per_share;
        }
        // Keep mid strictly inside [bid, ask] (handles deep-ITM European Put where K*e^-rT - S < 0.99*(K - S)).
        if (q.mid_per_share < q.bid_per_share) {
            q.mid_per_share = std::min(max_price, 0.5 * (q.bid_per_share + q.ask_per_share));
        }
    }

    q.contract_ask = std::round(q.ask_per_share * mult * 100.0) / 100.0;
    q.contract_bid = std::round(q.bid_per_share * mult * 100.0) / 100.0;
    q.breakeven = (in.kind == OptionKind::Call) ? (K + q.ask_per_share) : std::max(0.01, K - q.ask_per_share);
    q.pct_to_breakeven = ((q.breakeven - S) / S) * 100.0;
    q.writer_breakeven = (in.kind == OptionKind::Call) ? (K + q.bid_per_share) : std::max(0.01, K - q.bid_per_share);
    q.writer_pct_to_breakeven = ((q.writer_breakeven - S) / S) * 100.0;
    return q;
}

std::vector<double> generate_strike_ladder(double spot, int32_t half_count)
{
    const double s = std::max(spot, 1.0);
    double step = 1.0;
    if (s >= 250.0)
        step = 10.0;
    else if (s >= 100.0)
        step = 5.0;
    else if (s >= 40.0)
        step = 2.0;
    else if (s >= 15.0)
        step = 1.0;
    else
        step = 0.5;

    const double center = std::max(step, std::round(s / step) * step);
    const int32_t hc = std::clamp(half_count, 1, 8);
    std::vector<double> strikes;
    strikes.reserve(static_cast<size_t>(hc * 2 + 1));

    const double min_strike = std::max(0.50, step * 0.5);
    for (int32_t i = -hc; i <= hc; ++i) {
        const double k = std::round((center + static_cast<double>(i) * step) * 100.0) / 100.0;
        if (k >= min_strike)
            strikes.push_back(k);
    }
    return strikes;
}

double compute_liquidity_slippage(double notional_usd,
                                  double ticker_liquidity_usd,
                                  double slippage_factor) noexcept
{
    if (notional_usd <= 0.0 || slippage_factor <= 0.0)
        return 0.0;
    const double liq = std::max(ticker_liquidity_usd, 10000.0);
    const double ratio = notional_usd / liq;
    // Soft square-root market impact model capped cleanly at 6%.
    return std::clamp(slippage_factor * std::sqrt(ratio) * ratio, 0.0, 0.06);
}

double intrinsic_settlement_per_contract(double spot,
                                         double strike,
                                         OptionKind kind,
                                         int32_t multiplier) noexcept
{
    const double mult = static_cast<double>(std::max(multiplier, 1));
    const double intrinsic = (kind == OptionKind::Call) ? std::max(0.0, spot - strike)
                                                        : std::max(0.0, strike - spot);
    return std::round(intrinsic * mult * 100.0) / 100.0;
}

} // namespace hoodwink
