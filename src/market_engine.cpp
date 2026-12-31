#include "hoodwink/market_engine.hpp"
#include "hoodwink/options_math.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <sstream>
#include <unordered_set>

namespace hoodwink {

namespace {

constexpr double kLn2 = 0.69314718055994530942;
constexpr double kSqrtHalfPi = 1.2533141373155002512;

double regime_drift_per_hour(MarketRegime r) noexcept
{
    switch (r) {
    case MarketRegime::Calm: return 0.00025;
    case MarketRegime::BullExpansion: return 0.00140;
    case MarketRegime::RiskOffPullback: return -0.00110;
    case MarketRegime::HighVolatility: return -0.00020;
    }
    return 0.0;
}

double regime_vol_mult(MarketRegime r) noexcept
{
    switch (r) {
    case MarketRegime::Calm: return 1.00;
    case MarketRegime::BullExpansion: return 1.05;
    case MarketRegime::RiskOffPullback: return 1.30;
    case MarketRegime::HighVolatility: return 1.60;
    }
    return 1.0;
}

std::string pick_ambient_headline(const TickerDefinition& def, bool positive, double u)
{
    const bool alt = (u >= 0.5);
    if (positive) {
        if (def.symbol == "BIKR" || def.symbol == "YAYO" || def.symbol == "GATR" || def.symbol == "GELL")
            return alt ? ("Viral Leonida meme pump sweeps $" + def.symbol)
                       : ("Street whale sweep lifts " + def.name);
        if (def.symbol == "DAC" || def.symbol == "VIC" || def.sector == "Crypto")
            return alt ? "DaCityCoin whale accumulation" : "Institutional Leonida crypto inflows";
        if (def.symbol == "CTZN")
            return alt ? "Citizen Holdings quietly acquires distressed Leonida parcels"
                       : "Offshore shell inflows lift Citizen Holdings";
        if (def.sector == "Beverages")
            return alt ? "Vice Beach nightlife demand lifts beverage shipments"
                       : "Quarterly bottling margins beat Street outlook";
        if (def.sector == "Entertainment")
            return alt ? "Sold-out Vice Beach weekend boosts venue revenue"
                       : "Record Leonida tourism & jackpot handle lifts shares";
        if (def.sector == "Utilities")
            return alt ? "Peak summer grid demand boosts Leonida utility margins"
                       : "Infrastructure rate hike approved across Leonida";
        if (def.symbol == "WZL")
            return alt ? "Weazel sweeps ratings" : "Prime-time ad rates surge for Weazel";
        if (def.sector == "Fuel")
            return alt ? "Refinery throughput tops guidance" : "Leonida highway fuel demand surges";
        if (def.sector == "Banking")
            return alt ? "Quarterly earnings beat" : "Net interest margins top Street outlook";
        if (def.sector == "Logistics")
            return alt ? "Freight volume hits quarterly high" : "Port throughput speeds up ahead of plan";
        if (def.sector == "Food")
            return alt ? "Same-store sales top estimates" : "Leonida foot traffic lifts quarterly revenue";
        if (def.sector == "Retail")
            return alt ? "Quarterly earnings beat" : "Vice Metro retail sales beat forecast";
        if (def.sector == "Security")
            return alt ? "Major municipal security contract won" : "Commercial protection backlog expands";
        if (def.sector == "Insurance")
            return alt ? "Underwriting margin beats guidance" : "Claims frequency drops across Leonida";
        if (def.sector == "Transport")
            return alt ? "Peak tourism bookings lift load factor" : "Quarterly earnings beat";
        if (def.sector == "Auto")
            return alt ? "Dealer deliveries beat quarterly forecast" : "Fleet preorders top analyst estimates";
        if (def.sector == "Tech")
            return alt ? "Active user growth tops Wall Street" : "Quarterly earnings beat";
        if (def.sector == "Media")
            return alt ? "Prime-time ad rates surge across Leonida" : "Broadcast ratings hit quarterly high";
        if (def.sector == "Defense")
            return alt ? "Leonida tactical inventory sellout lifts margins" : "Regional arms demand tops forecast";
        return "Quarterly earnings beat";
    }

    if (def.symbol == "BIKR" || def.symbol == "YAYO" || def.symbol == "GATR" || def.symbol == "GELL")
        return alt ? ("Turf crackdown sparks $" + def.symbol + " selloff")
                   : ("Rival crew dump drains $" + def.symbol + " liquidity");
    if (def.symbol == "DAC" || def.symbol == "VIC" || def.sector == "Crypto")
        return alt ? "Exchange liquidity squeeze hits DaCityCoin" : "Whale wallet sells into thin order book";
    if (def.symbol == "CTZN")
        return alt ? "Redacted Leonida land-trust audit rattles Citizen Holdings"
                   : "Shell-company lease probe weighs on Citizen Holdings";
    if (def.sector == "Beverages")
        return alt ? "Bottling plant slowdown tightens Leonida drink supply"
                   : "Distributor strike trims quarterly beverage volume";
    if (def.sector == "Entertainment")
        return alt ? "Vice Beach curfew trims weekend venue attendance"
                   : "Hospitality bookings soften after coastal unrest";
    if (def.sector == "Utilities")
        return alt ? "Substation outage triggers emergency grid repairs"
                   : "Regulatory rate review pressures utility margins";
    if (def.sector == "Fuel")
        return alt ? "Refinery maintenance halt" : "Pipeline inspection slows regional supply";
    if (def.sector == "Banking")
        return alt ? "Commercial loan loss reserves raised" : "Regulatory audit weighs on outlook";
    if (def.sector == "Logistics")
        return alt ? "Port logistics snag" : "Regional dispatch bottleneck slows routes";
    if (def.sector == "Food")
        return alt ? "Supply cost squeeze clips margins" : "Inspection audit delays store reopenings";
    if (def.sector == "Retail")
        return alt ? "Inventory shrink trims quarterly margin" : "Consumer traffic softens in Vice Metro";
    if (def.sector == "Security")
        return alt ? "Contract renewal delayed by client audit" : "Overtime labor costs pressure margins";
    if (def.sector == "Insurance")
        return alt ? "Reserve review flags higher claims cost" : "Coastal underwriting loss estimate raised";
    if (def.sector == "Transport")
        return alt ? "Fleet recall advisory" : "Scheduling snag forces route cancellations";
    if (def.sector == "Auto")
        return alt ? "Fleet recall advisory" : "Parts supplier bottleneck slows assembly";
    if (def.sector == "Tech")
        return alt ? "Ad pricing softens in quarterly update" : "Service outage triggers user churn";
    if (def.sector == "Media")
        return alt ? "Advertisers pull slots amid broadcast dispute" : "Ratings dip weighs on quarterly ad outlook";
    if (def.sector == "Defense")
        return alt ? "Federal licensing review delays retail shipments" : "Ammo supply bottleneck clips quarterly margin";
    return "Guidance trimmed on margin pressure";
}

// Front-loaded shock weight curve: early ticks deliver ~60% of the panic move,
// tapering organically across the remaining bars.
double front_loaded_step_fraction(int32_t tick_idx, int32_t total_ticks) noexcept
{
    if (total_ticks <= 1)
        return 1.0;
    double sum = 0.0;
    for (int32_t i = 0; i < total_ticks; ++i) {
        sum += std::exp(-0.32 * static_cast<double>(i));
    }
    const double w = std::exp(-0.32 * static_cast<double>(tick_idx));
    return sum > 0.0 ? (w / sum) : (1.0 / static_cast<double>(total_ticks));
}

} // namespace

MarketEngine::MarketEngine() = default;

void MarketEngine::initialize(const EngineConfig& config, const MarketCatalog& catalog)
{
    config_ = config;
    catalog_ = catalog;
    shocks_.clear();
    states_.clear();
    sector_momentum_.assign(std::max<size_t>(1, catalog_.sectors.size()), 0.0);

    if (config_.sim.rng_seed != 0) {
        rng_.seed(config_.sim.rng_seed);
    } else {
        std::random_device rd;
        const uint64_t t_mix = static_cast<uint64_t>(
            std::chrono::high_resolution_clock::now().time_since_epoch().count());
        const uint64_t seed =
            (static_cast<uint64_t>(rd()) << 32u) ^ static_cast<uint64_t>(rd()) ^ t_mix ^ 0x484F4F4457494E4Bull;
        rng_.seed(seed != 0u ? seed : 0x484F4F4457494E4Bull);
    }

    regime_ = MarketRegime::Calm;
    game_minutes_ = 9.0 * 60.0;
    current_day_index_ = static_cast<int32_t>(std::floor(game_minutes_ / 1440.0));
    ambient_accum_game_hours_ = 0.0;
    real_seconds_ = 0.0;
    next_shock_id_ = 1;

    states_.reserve(catalog_.tickers.size());
    for (const auto& def : catalog_.tickers) {
        TickerRuntimeState st;
        st.id = def.id;
        st.price = def.base_price;
        st.session_open = def.base_price;
        st.day_high = def.base_price;
        st.day_low = def.base_price;
        st.fair_value = def.base_price;
        st.operational_health = 1.0;
        st.current_iv = def.base_iv;
        st.realized_vol = def.base_iv;
        st.worst_health_since_hit = 1.0;
        st.recovery_announced = true;
        states_.push_back(std::move(st));
    }

    seed_indicative_history();
    seed_upcoming_catalysts();
}

void MarketEngine::update_config(const EngineConfig& config)
{
    config_ = config;
}

double MarketEngine::sample_normal()
{
    std::normal_distribution<double> dist(0.0, 1.0);
    return dist(rng_);
}

double MarketEngine::sample_uniform()
{
    std::uniform_real_distribution<double> dist(0.0, 1.0);
    return dist(rng_);
}

void MarketEngine::append_candle(std::deque<Candle>& buf,
                                 double bucket_minutes,
                                 size_t max_len,
                                 double price,
                                 double vol)
{
    const double bucket_start = std::floor(game_minutes_ / bucket_minutes) * bucket_minutes;
    if (!buf.empty() && std::abs(buf.back().game_minutes - bucket_start) < 1e-6) {
        auto& c = buf.back();
        c.high = std::max(c.high, price);
        c.low = std::min(c.low, price);
        c.close = price;
        c.volume += vol;
    } else {
        Candle c;
        c.game_minutes = bucket_start;
        c.open = buf.empty() ? price : buf.back().close;
        c.high = std::max(c.open, price);
        c.low = std::min(c.open, price);
        c.close = price;
        c.volume = vol;
        buf.push_back(c);
        while (buf.size() > max_len)
            buf.pop_front();
    }
}

void MarketEngine::seed_indicative_history()
{
    // Populate realistic multi-timeframe history (1M, 1W, 1D, 1H) so every chart
    // tab looks alive on minute 0 while keeping current price/session_open/day_high/day_low
    // cleanly anchored to def.base_price.
    const double saved_min = game_minutes_;
    const double ann_hours = std::max(1.0, config_.sim.annualized_game_days * 24.0);

    for (size_t idx = 0; idx < states_.size(); ++idx) {
        auto& st = states_[idx];
        const auto& def = catalog_.tickers[idx];
        if (def.is_etf)
            continue;
        const double hourly_sigma = (def.base_iv / std::sqrt(ann_hours)) * 0.75;

        auto seed_tf = [&](std::deque<Candle>& buf, double bucket_min, int count, size_t max_len,
                           double start_jitter, double base_vol) {
            buf.clear();
            const double end_bucket = std::floor(saved_min / bucket_min) * bucket_min;
            const double dt_h = bucket_min / 60.0;
            const double step_sigma = hourly_sigma * std::sqrt(std::max(dt_h, 1e-4));

            std::vector<double> closes;
            closes.reserve(static_cast<size_t>(count + 1));
            double px = std::max(1.0, def.base_price * (1.0 + start_jitter * (sample_uniform() - 0.5)));
            closes.push_back(px);

            for (int step_i = 0; step_i < count; ++step_i) {
                const double pull = (def.base_price - px) * 0.08;
                const double noise = px * step_sigma * sample_normal();
                px = std::max(1.0, px + pull + noise);
                closes.push_back(px);
            }

            // Smooth Brownian-bridge correction so the last seeded bar terminates at def.base_price.
            const double terminal_err = def.base_price - closes.back();
            for (int step_i = 0; step_i <= count; ++step_i) {
                const double frac = static_cast<double>(step_i) / static_cast<double>(count);
                const double bridged = closes[static_cast<size_t>(step_i)] + terminal_err * frac;
                closes[static_cast<size_t>(step_i)] = std::max(1.0, std::round(bridged * 100.0) / 100.0);
            }
            closes.back() = def.base_price;

            for (int step_i = 0; step_i < count; ++step_i) {
                const double open_px = closes[static_cast<size_t>(step_i)];
                const double close_px = closes[static_cast<size_t>(step_i + 1)];
                const double body_hi = std::max(open_px, close_px);
                const double body_lo = std::min(open_px, close_px);
                const double wick = std::max(0.01, body_hi * step_sigma * 0.45);
                const double hi = std::max(body_hi, std::round((body_hi + wick * sample_uniform()) * 100.0) / 100.0);
                const double lo = std::min(body_lo, std::max(1.0, std::round((body_lo - wick * sample_uniform()) * 100.0) / 100.0));

                Candle c;
                c.game_minutes = end_bucket - static_cast<double>(count - 1 - step_i) * bucket_min;
                c.open = open_px;
                c.high = hi;
                c.low = lo;
                c.close = close_px;
                c.volume = base_vol * (0.55 + 1.15 * sample_uniform());
                buf.push_back(c);
                while (buf.size() > max_len)
                    buf.pop_front();
            }
        };

        seed_tf(st.candles_1m, 720.0, 48, 64, 0.22, 4200.0);
        seed_tf(st.candles_1w, 240.0, 42, 48, 0.14, 1800.0);
        seed_tf(st.candles_1d, 30.0, 48, 48, 0.08, 750.0);
        seed_tf(st.candles_1h, 2.0, 32, 48, 0.03, 320.0);

        st.price = def.base_price;
        st.session_open = def.base_price;
        st.day_high = def.base_price;
        st.day_low = def.base_price;
    }

    // Synthesize exact constituent-weighted historical candles for every ETF so its charts
    // match its underlying basket from minute 0.
    for (size_t idx = 0; idx < states_.size(); ++idx) {
        auto& st = states_[idx];
        const auto& def = catalog_.tickers[idx];
        if (!def.is_etf)
            continue;

        auto synth_tf = [&](auto member_ptr, size_t max_len) {
            auto& dst = st.*member_ptr;
            dst.clear();
            if (def.etf_constituents.empty())
                return;
            const auto& first_buf = states_[static_cast<size_t>(def.etf_constituents.front().target_id)].*member_ptr;
            const size_t n = first_buf.size();
            for (size_t bi = 0; bi < n; ++bi) {
                double nav_o = 0.0;
                double nav_h = 0.0;
                double nav_l = 0.0;
                double nav_c = 0.0;
                double vol = 0.0;
                for (const auto& c : def.etf_constituents) {
                    const auto cid = static_cast<size_t>(c.target_id);
                    const auto& cdef = catalog_.tickers[cid];
                    const auto& cbuf = states_[cid].*member_ptr;
                    if (bi >= cbuf.size() || cdef.base_price <= 0.0)
                        continue;
                    const double inv_base = c.weight / cdef.base_price;
                    nav_o += inv_base * cbuf[bi].open;
                    nav_h += inv_base * cbuf[bi].high;
                    nav_l += inv_base * cbuf[bi].low;
                    nav_c += inv_base * cbuf[bi].close;
                    vol += c.weight * cbuf[bi].volume;
                }
                Candle bar;
                bar.game_minutes = first_buf[bi].game_minutes;
                bar.open = std::max(1.0, std::round(def.base_price * nav_o * 100.0) / 100.0);
                bar.close = std::max(1.0, std::round(def.base_price * nav_c * 100.0) / 100.0);
                bar.high = std::max({bar.open, bar.close, std::round(def.base_price * nav_h * 100.0) / 100.0});
                bar.low = std::max(1.0, std::min({bar.open, bar.close, std::round(def.base_price * nav_l * 100.0) / 100.0}));
                bar.volume = vol * 1.4;
                dst.push_back(bar);
                while (dst.size() > max_len)
                    dst.pop_front();
            }
        };

        synth_tf(&TickerRuntimeState::candles_1m, 64);
        synth_tf(&TickerRuntimeState::candles_1w, 48);
        synth_tf(&TickerRuntimeState::candles_1d, 48);
        synth_tf(&TickerRuntimeState::candles_1h, 48);

        st.price = def.base_price;
        st.session_open = def.base_price;
        st.day_high = def.base_price;
        st.day_low = def.base_price;
    }

    // Initialize ETFs to exact constituent-derived NAV & diversified portfolio IV at t=0.
    std::vector<double> zero_shocks(states_.size(), 0.0);
    std::vector<double> zero_vols(states_.size(), 0.0);
    sync_etfs(0.0, zero_shocks, zero_vols, false);

    game_minutes_ = saved_min;
}

uint64_t MarketEngine::schedule_catalyst_shock(TickerId ticker,
                                               CatalystKind kind,
                                               double raw_signed_return,
                                               double delay_real_seconds,
                                               bool player_caused,
                                               const std::string& label,
                                               double fib_dampen_mult)
{
    auto* st = mutable_state(ticker);
    const auto* def = catalog_.by_id(ticker);
    if (!st || !def)
        return 0;
    if (std::abs(raw_signed_return) < 1e-4)
        return 0;

    // Enforce per-ticker shock cooldown for non-debug gameplay hits.
    if (kind != CatalystKind::DebugInjected &&
        (real_seconds_ - st->last_shock_real_time) < config_.world.per_ticker_shock_cooldown_real_seconds) {
        return 0;
    }
    if (static_cast<int32_t>(shocks_.size()) >= config_.world.max_active_shocks) {
        return 0;
    }

    st->last_shock_real_time = real_seconds_;

    // Diminishing returns if ticker is already heavily damaged (prevents infinite $0.01 exploit).
    double effective_return = raw_signed_return * std::clamp(fib_dampen_mult, 0.25, 1.5);
    if (effective_return < 0.0) {
        const double health_room = std::max(0.0, st->operational_health - config_.sim.min_operational_health) /
                                   std::max(0.05, 1.0 - config_.sim.min_operational_health);
        const double dim = std::pow(std::clamp(health_room, 0.05, 1.0), config_.sim.shock_diminishing_exponent);
        effective_return *= std::max(0.22, dim);
    }

    // Clamp single-incident direct swing so markets stay exciting without breaking math.
    effective_return = std::clamp(effective_return, -0.28, 0.22);

    const double delay = std::max(0.0, delay_real_seconds);
    const uint64_t primary_id = next_shock_id_++;

    ActiveShock primary;
    primary.id = primary_id;
    primary.ticker = ticker;
    primary.kind = kind;
    primary.label = label;
    primary.player_caused = player_caused;
    primary.delay_remaining_sec = delay;
    primary.initial_delay_sec = delay;
    primary.total_return_impulse = effective_return;
    primary.total_ticks = (effective_return < 0.0) ? 7 : 6;

    if (effective_return < 0.0) {
        // Panic overshoot: price overshoots fundamental damage slightly, creating an authentic
        // rebound runway when operations recover!
        const double abs_drop = std::abs(effective_return);
        primary.health_damage = -(abs_drop / std::max(1.0, config_.sim.panic_overshoot_multiplier));
        primary.iv_spike = std::clamp(abs_drop * config_.sim.iv_drop_leverage, 0.08, 0.68);
    } else {
        primary.health_damage = 0.0;
        primary.iv_spike = std::clamp(effective_return * 1.1, 0.04, 0.25);
    }
    shocks_.push_back(primary);

    // -------------------------------------------------------------------------
    // Hop 1: Rival spillover (destroying a victim sends customers to its rivals!)
    // -------------------------------------------------------------------------
    if (effective_return < -0.025 && config_.sim.max_propagation_hops >= 1) {
        const double victim_loss = std::abs(effective_return);
        for (const auto& rlink : def->rivals) {
            if (rlink.target_id == kInvalidTicker ||
                static_cast<int32_t>(shocks_.size()) >= config_.world.max_active_shocks)
                continue;
            const double rival_lift = std::clamp(victim_loss * rlink.weight, 0.01, 0.14);
            ActiveShock rival_shock;
            rival_shock.id = next_shock_id_++;
            rival_shock.ticker = rlink.target_id;
            rival_shock.kind = kind;
            rival_shock.label = "$" + def->symbol + " disruption shifts demand to $" + rlink.symbol;
            rival_shock.player_caused = player_caused;
            rival_shock.is_rival_spillover = true;
            rival_shock.hop_depth = 1;
            rival_shock.delay_remaining_sec = delay + 3.5;
            rival_shock.initial_delay_sec = delay + 3.5;
            rival_shock.total_return_impulse = rival_lift;
            rival_shock.iv_spike = std::clamp(rival_lift * 1.4, 0.04, 0.24);
            rival_shock.total_ticks = 8;
            shocks_.push_back(std::move(rival_shock));
        }
    }

    // -------------------------------------------------------------------------
    // Hop 2 & Hop 3: Downstream supply-chain ripple (with cycle protection)
    // -------------------------------------------------------------------------
    if (effective_return < -0.04 && config_.sim.max_propagation_hops >= 2) {
        const double victim_loss = std::abs(effective_return);
        std::unordered_set<TickerId> visited;
        visited.insert(ticker);
        for (const auto& rlink : def->rivals) {
            if (rlink.target_id != kInvalidTicker)
                visited.insert(rlink.target_id);
        }

        std::vector<std::pair<TickerId, double>> hop2_nodes;
        for (const auto& dlink : def->downstream) {
            if (dlink.target_id == kInvalidTicker || visited.count(dlink.target_id) > 0 ||
                static_cast<int32_t>(shocks_.size()) >= config_.world.max_active_shocks)
                continue;
            visited.insert(dlink.target_id);
            const double ripple_drop = -std::clamp(victim_loss * dlink.weight, 0.01, 0.075);
            ActiveShock ds_shock;
            ds_shock.id = next_shock_id_++;
            ds_shock.ticker = dlink.target_id;
            ds_shock.kind = kind;
            ds_shock.label = "$" + def->symbol + " supply squeeze pressures $" + dlink.symbol;
            ds_shock.player_caused = player_caused;
            ds_shock.is_downstream_ripple = true;
            ds_shock.hop_depth = 2;
            ds_shock.delay_remaining_sec = delay + 7.5;
            ds_shock.initial_delay_sec = delay + 7.5;
            ds_shock.total_return_impulse = ripple_drop;
            ds_shock.health_damage = ripple_drop * 0.65;
            ds_shock.iv_spike = std::clamp(std::abs(ripple_drop) * 1.6, 0.04, 0.20);
            ds_shock.total_ticks = 8;
            shocks_.push_back(std::move(ds_shock));
            hop2_nodes.emplace_back(dlink.target_id, std::abs(ripple_drop));
        }

        if (config_.sim.max_propagation_hops >= 3) {
            for (const auto& [h2_id, h2_loss] : hop2_nodes) {
                const auto* h2_def = catalog_.by_id(h2_id);
                if (!h2_def || h2_loss < 0.015)
                    continue;
                for (const auto& d3 : h2_def->downstream) {
                    if (d3.target_id == kInvalidTicker || visited.count(d3.target_id) > 0 ||
                        static_cast<int32_t>(shocks_.size()) >= config_.world.max_active_shocks)
                        continue;
                    visited.insert(d3.target_id);
                    const double h3_drop = -std::clamp(h2_loss * d3.weight, 0.005, 0.04);
                    ActiveShock h3_shock;
                    h3_shock.id = next_shock_id_++;
                    h3_shock.ticker = d3.target_id;
                    h3_shock.kind = kind;
                    h3_shock.label = "$" + h2_def->symbol + " ripple slows $" + d3.symbol + " supply";
                    h3_shock.player_caused = player_caused;
                    h3_shock.is_downstream_ripple = true;
                    h3_shock.hop_depth = 3;
                    h3_shock.delay_remaining_sec = delay + 11.5;
                    h3_shock.initial_delay_sec = delay + 11.5;
                    h3_shock.total_return_impulse = h3_drop;
                    h3_shock.health_damage = h3_drop * 0.50;
                    h3_shock.iv_spike = std::clamp(std::abs(h3_drop) * 1.4, 0.02, 0.12);
                    h3_shock.total_ticks = 8;
                    shocks_.push_back(std::move(h3_shock));
                }
            }
        }
    }

    return primary_id;
}

void MarketEngine::record_order_flow(TickerId ticker,
                                     double notional_usd,
                                     bool is_bullish,
                                     bool is_option,
                                     bool is_write_or_close)
{
    auto* st = mutable_state(ticker);
    const auto* def = catalog_.by_id(ticker);
    if (!st || !def || notional_usd <= 0.0)
        return;

    const double ratio = notional_usd / std::max(def->liquidity_usd, 10000.0);
    st->pending_trade_volume += notional_usd / std::max(st->price, 1.0);

    // Whale long-option sweeps gently lift IV; option writes/closes never self-inflate IV
    // (closing/writing supplies liquidity rather than demanding volatility).
    if (is_option) {
        if (!is_write_or_close) {
            if (def->is_etf) {
                st->etf_direct_iv_bump = std::min(0.12, st->etf_direct_iv_bump + std::min(0.04, ratio * 0.08));
            } else {
                st->current_iv = std::clamp(st->current_iv + std::min(0.08, ratio * 0.14), 0.12, 2.20);
            }
        }
    } else if (!def->is_etf) {
        // Price impact strictly bounded to <= 35% of the trade's own liquidity slippage so
        // splitting orders into tranches can NEVER create a positive-EV pump-and-dump exploit.
        const double slip = compute_liquidity_slippage(
            notional_usd, def->liquidity_usd, config_.options.large_order_slippage_factor);
        const double nudge = std::min(0.008, slip * 0.35) * (is_bullish ? 1.0 : -1.0);
        if (std::abs(nudge) >= 1e-5) {
            st->price = std::max(1.0, std::round(st->price * (1.0 + nudge) * 100.0) / 100.0);
            st->day_high = std::max(st->day_high, st->price);
            st->day_low = std::min(st->day_low, st->price);
        }
    }
}

void MarketEngine::advance_shock_delays(double elapsed_real_seconds,
                                        double elapsed_game_minutes,
                                        bool is_time_skip)
{
    const double dt_real = std::max(0.0, elapsed_real_seconds);
    const double dt_gm = std::max(0.0, elapsed_game_minutes);
    if (dt_real > 0.0)
        real_seconds_ += dt_real;

    const double effective_delay_dt = is_time_skip
        ? std::max(dt_real, dt_gm * 5.0)
        : dt_real;
    if (effective_delay_dt <= 0.0)
        return;

    const double rumor_lead = std::max(0.5, config_.world.rumor_lead_real_seconds);
    for (auto& sh : shocks_) {
        if (sh.delay_remaining_sec > 0.0) {
            sh.delay_remaining_sec = std::max(0.0, sh.delay_remaining_sec - effective_delay_dt);
        }

        // Two-stage "Rumor -> Confirmed" arc for primary shocks with sufficient lead time.
        if (!sh.is_rival_spillover && !sh.is_downstream_ripple &&
            !sh.rumor_announced && !sh.announced &&
            sh.initial_delay_sec > rumor_lead &&
            (sh.initial_delay_sec - sh.delay_remaining_sec) >= rumor_lead &&
            sh.delay_remaining_sec > 0.0) {
            sh.rumor_announced = true;
            if (auto* st = mutable_state(sh.ticker)) {
                st->current_iv = std::min(2.2, st->current_iv + 0.06);
            }
        }
    }
}

std::vector<MarketHeadlineEvent> MarketEngine::step_substep(double step_game_minutes,
                                                            bool is_night_time,
                                                            int32_t wanted_level)
{
    std::vector<MarketHeadlineEvent> events;
    if (step_game_minutes <= 1e-6)
        return events;
    step_one_minute(step_game_minutes, is_night_time, wanted_level, events);
    return events;
}

std::vector<MarketHeadlineEvent> MarketEngine::step(double elapsed_game_minutes,
                                                    double elapsed_real_seconds,
                                                    bool is_night_time,
                                                    int32_t wanted_level)
{
    std::vector<MarketHeadlineEvent> events;
    const double clamped_gm = std::clamp(elapsed_game_minutes, 0.0,
                                         static_cast<double>(config_.sim.max_catchup_game_minutes));
    advance_shock_delays(elapsed_real_seconds, clamped_gm, clamped_gm >= 8.0);

    if (clamped_gm <= 1e-6)
        return events;

    // Break large sleep/time-skips into clean 1..2 minute sub-steps so candles, shocks,
    // and operational rebound curves stay chronological and accurate.
    const int steps = std::max(1, static_cast<int>(std::ceil(clamped_gm / 2.0)));
    const double dt_min = clamped_gm / static_cast<double>(steps);
    for (int i = 0; i < steps; ++i) {
        step_one_minute(dt_min, is_night_time, wanted_level, events);
    }
    return events;
}

void MarketEngine::maybe_spawn_ambient_catalyst(double step_game_minutes)
{
    if (!config_.sim.ambient_catalysts_enabled ||
        config_.sim.ambient_catalyst_interval_game_hours <= 0.0 ||
        config_.sim.market_factor_vol <= 0.001 ||
        states_.empty()) {
        return;
    }

    const double interval = config_.sim.ambient_catalyst_interval_game_hours;
    ambient_accum_game_hours_ += step_game_minutes / 60.0;
    if (ambient_accum_game_hours_ < interval)
        return;

    // Reset with mild +/-20% jitter for natural news cadence.
    ambient_accum_game_hours_ = -interval * (0.20 * (sample_uniform() * 2.0 - 1.0));

    const double quiet_window = std::max(60.0, config_.world.per_ticker_shock_cooldown_real_seconds * 2.0);
    std::vector<TickerId> candidates;
    candidates.reserve(states_.size());
    for (const auto& st : states_) {
        const auto& def = catalog_.tickers[static_cast<size_t>(st.id)];
        if (def.is_etf)
            continue;
        if ((real_seconds_ - st.last_shock_real_time) < quiet_window)
            continue;
        if (st.operational_health < 0.90)
            continue;
        bool has_active = false;
        for (const auto& sh : shocks_) {
            if (sh.ticker == st.id && sh.ticks_delivered < sh.total_ticks) {
                has_active = true;
                break;
            }
        }
        if (!has_active)
            candidates.push_back(st.id);
    }

    if (candidates.empty())
        return;

    const size_t pick_idx = std::min(
        candidates.size() - 1,
        static_cast<size_t>(std::floor(sample_uniform() * static_cast<double>(candidates.size()))));
    const TickerId chosen = candidates[pick_idx];
    const auto* def = catalog_.by_id(chosen);
    if (!def)
        return;

    const bool positive = (sample_uniform() >= 0.5);
    const double mag = 0.045 + 0.030 * sample_uniform();
    const double signed_ret = positive ? mag : -mag;
    const std::string headline = pick_ambient_headline(*def, positive, sample_uniform());

    (void)schedule_catalyst_shock(
        chosen, CatalystKind::AmbientNews, signed_ret, 0.0, false, headline, 1.0);
}

void MarketEngine::step_one_minute(double step_game_minutes,
                                   bool is_night_time,
                                   int32_t wanted_level,
                                   std::vector<MarketHeadlineEvent>& out_events)
{
    game_minutes_ += step_game_minutes;

    // Daily session rollover: reset session_open, day_high, and day_low at each new in-game day.
    const int32_t new_day = static_cast<int32_t>(std::floor(game_minutes_ / 1440.0));
    if (new_day != current_day_index_) {
        current_day_index_ = new_day;
        for (auto& st : states_) {
            st.session_open = st.price;
            st.day_high = st.price;
            st.day_low = st.price;
        }
    }

    maybe_spawn_ambient_catalyst(step_game_minutes);
    process_scheduled_catalysts(step_game_minutes);

    const double dt_hours = step_game_minutes / 60.0;
    const double sqrt_dt_hours = std::sqrt(std::max(dt_hours, 1e-6));
    const double ann_hours = std::max(1.0, config_.sim.annualized_game_days * 24.0);
    const double sqrt_ann_hours = std::sqrt(ann_hours);

    // Markov regime transition
    if (sample_uniform() < config_.sim.regime_switch_prob_per_hour * dt_hours) {
        const double u = sample_uniform();
        if (u < 0.42)
            regime_ = MarketRegime::Calm;
        else if (u < 0.70)
            regime_ = MarketRegime::BullExpansion;
        else if (u < 0.88)
            regime_ = MarketRegime::RiskOffPullback;
        else
            regime_ = MarketRegime::HighVolatility;
    }

    const double reg_drift = regime_drift_per_hour(regime_) * dt_hours;
    const double reg_vmult = regime_vol_mult(regime_);
    const double mkt_z = sample_normal() * config_.sim.market_factor_vol * reg_vmult * sqrt_dt_hours * 1.4;

    std::vector<double> sector_z(sector_momentum_.size(), 0.0);
    for (size_t s = 0; s < sector_z.size(); ++s) {
        const double z = sample_normal() * config_.sim.sector_factor_vol * reg_vmult * sqrt_dt_hours * 1.3;
        sector_momentum_[s] = 0.75 * sector_momentum_[s] + 0.25 * z;
        sector_z[s] = z + 0.20 * sector_momentum_[s];
    }

    // Collect active shock impulses ready for this tick.
    std::vector<double> shock_returns(states_.size(), 0.0);
    for (auto& sh : shocks_) {
        if (sh.delay_remaining_sec > 0.0 || sh.ticks_delivered >= sh.total_ticks)
            continue;
        const auto tid = static_cast<size_t>(sh.ticker);
        if (tid >= states_.size()) {
            sh.ticks_delivered = sh.total_ticks;
            continue;
        }
        auto& st = states_[tid];
        const auto& def = catalog_.tickers[tid];

        if (!sh.announced) {
            sh.announced = true;
            // Apply immediate operational health damage & IV surge when news breaks!
            if (sh.health_damage < 0.0) {
                st.operational_health = std::max(
                    config_.sim.min_operational_health,
                    st.operational_health + sh.health_damage);
                st.worst_health_since_hit = std::min(st.worst_health_since_hit, st.operational_health);
                st.recovery_announced = false;
            }
            if (def.is_etf) {
                st.etf_direct_iv_bump = std::clamp(st.etf_direct_iv_bump + sh.iv_spike, 0.0, 0.85);
            } else {
                st.current_iv = std::clamp(st.current_iv + sh.iv_spike, def.base_iv * 0.75, 2.25);
            }

            MarketHeadlineEvent he;
            he.primary_ticker = sh.ticker;
            he.catalyst_kind = sh.kind;
            he.label = sh.label;
            he.expected_move_pct = sh.total_return_impulse * 100.0;
            he.player_caused = sh.player_caused;
            if (sh.is_rival_spillover)
                he.category = FeedCategory::RivalMove;
            else if (sh.is_downstream_ripple)
                he.category = FeedCategory::SupplyChain;
            else
                he.category = FeedCategory::Breaking;
            if (!def.rivals.empty() && !sh.is_rival_spillover)
                he.secondary_ticker = def.rivals.front().target_id;
            out_events.push_back(std::move(he));
        }

        const double frac = front_loaded_step_fraction(sh.ticks_delivered, sh.total_ticks);
        const double step_ret = sh.total_return_impulse * frac;
        shock_returns[tid] += step_ret;
        sh.delivered_return += step_ret;
        ++sh.ticks_delivered;
    }

    // Prune completed shocks.
    shocks_.erase(
        std::remove_if(shocks_.begin(), shocks_.end(),
                       [](const ActiveShock& sh) { return sh.ticks_delivered >= sh.total_ticks; }),
        shocks_.end());

    // Pass 1: Advance every non-ETF equity (factor noise + operational rebound + IV decay + candles).
    std::vector<double> equity_bar_vols(states_.size(), 0.0);
    for (size_t i = 0; i < states_.size(); ++i) {
        auto& st = states_[i];
        const auto& def = catalog_.tickers[i];
        if (def.is_etf)
            continue;

        // 1) Gradual operational health recovery -> drives the "Ride It Back Up" rebound!
        if (st.operational_health < 0.999) {
            const double hl = std::max(1.0, def.recovery_half_life_hours);
            const double decay = std::exp(-kLn2 * dt_hours / hl);
            st.operational_health = 1.0 - (1.0 - st.operational_health) * decay;
            if (st.operational_health > 0.995) {
                st.operational_health = 1.0;
                st.worst_health_since_hit = 1.0;
                st.recovery_announced = true;
            }

            // Emit a "Recovery / Rebound" headline once operations heal past midpoint!
            if (!st.recovery_announced && st.worst_health_since_hit < 0.92) {
                const double midpoint = st.worst_health_since_hit + (1.0 - st.worst_health_since_hit) * 0.50;
                if (st.operational_health >= midpoint) {
                    st.recovery_announced = true;
                    MarketHeadlineEvent rec;
                    rec.primary_ticker = st.id;
                    rec.category = FeedCategory::Recovery;
                    rec.catalyst_kind = CatalystKind::Patronage;
                    rec.label = def.name + " operations normalizing; supply recovery underway";
                    rec.expected_move_pct = ((st.fair_value * st.operational_health - st.price) /
                                             std::max(st.price, 0.5)) * 100.0;
                    rec.player_caused = false;
                    out_events.push_back(std::move(rec));
                }
            }
        }

        // 2) Fundamental target tracks slowly growing fair value * operational health.
        st.fair_value *= (1.0 + 0.00018 * dt_hours); // Gentle long-term story growth
        const double target_price = st.fair_value * st.operational_health;
        const double log_gap = std::log(std::max(target_price, 0.5) / std::max(st.price, 0.5));

        // Rebound pull strengthens when price overshot below damaged fair value or as health heals!
        const double rev_strength = def.mean_reversion_rate * (log_gap > 0.0 ? 1.35 : 0.90);
        const double rebound_pull = log_gap * rev_strength * dt_hours;

        // 3) Idiosyncratic + market + sector returns (crypto more volatile at night/high wanted).
        double vol_boost = 1.0;
        if (def.sector == "Crypto") {
            if (is_night_time)
                vol_boost *= 1.25;
            if (wanted_level >= 3)
                vol_boost *= 1.20;
        }

        const double idio_sigma = (def.base_iv / sqrt_ann_hours) * 0.75 *
                                  reg_vmult * vol_boost * sqrt_dt_hours;
        const double sec_term = (def.sector_index >= 0 && static_cast<size_t>(def.sector_index) < sector_z.size())
                                    ? def.sector_beta * sector_z[static_cast<size_t>(def.sector_index)]
                                    : 0.0;

        const double log_ret = std::clamp(
            reg_drift + def.market_beta * mkt_z + sec_term + idio_sigma * sample_normal() +
                rebound_pull + shock_returns[i],
            -0.25, 0.25);

        const double prev_price = st.price;
        st.price = std::max(1.0, std::round(prev_price * std::exp(log_ret) * 100.0) / 100.0);
        st.day_high = std::max(st.day_high, st.price);
        st.day_low = std::min(st.day_low, st.price);
        st.last_return = (st.price - prev_price) / std::max(prev_price, 0.01);

        // 4) GARCH-like IV update: sharp drops lift IV; calm periods decay toward base_iv.
        const double iv_hl = std::max(1.0, config_.sim.iv_decay_half_life_game_hours);
        const double iv_decay = std::exp(-kLn2 * dt_hours / iv_hl);
        const double target_iv = def.base_iv * reg_vmult * vol_boost;
        st.current_iv = target_iv + (st.current_iv - target_iv) * iv_decay;
        if (st.last_return < -0.015) {
            st.current_iv = std::clamp(
                st.current_iv + std::abs(st.last_return) * config_.sim.iv_drop_leverage * 0.45,
                def.base_iv * 0.70, 2.25);
        }
        const double inst_realized_vol =
            (std::abs(st.last_return) / std::sqrt(std::max(dt_hours, 1e-4))) *
            sqrt_ann_hours * kSqrtHalfPi;
        st.realized_vol = 0.85 * st.realized_vol +
                          0.15 * std::clamp(inst_realized_vol, 0.10, 2.20);

        // 5) Volume + multi-timeframe candles (intraday regular vs after-hours session texture)
        const bool reg_hrs = is_regular_hours();
        const bool after_hrs = is_after_hours();
        double sess_vol_mult = 1.0;
        if (def.sector == "Crypto") {
            sess_vol_mult = after_hrs ? 1.45 : (reg_hrs ? 0.90 : 1.05);
        } else {
            sess_vol_mult = reg_hrs ? 1.25 : (after_hrs ? 0.60 : 0.90);
        }
        const double bar_vol = (120.0 + std::abs(st.last_return) * 18000.0) * sess_vol_mult + st.pending_trade_volume;
        st.pending_trade_volume = 0.0;
        st.cumulative_volume += bar_vol;
        equity_bar_vols[i] = bar_vol;

        append_candle(st.candles_1h, 2.0, 48, st.price, bar_vol);
        append_candle(st.candles_1d, 30.0, 48, st.price, bar_vol);
        append_candle(st.candles_1w, 240.0, 48, st.price, bar_vol);
        append_candle(st.candles_1m, 720.0, 64, st.price, bar_vol);
    }

    // Pass 2: Synchronize all ETFs to exact constituent-weighted NAV & diversified portfolio IV.
    sync_etfs(dt_hours, shock_returns, equity_bar_vols, true);
}

void MarketEngine::sync_etfs(double dt_hours,
                             const std::vector<double>& shock_returns,
                             const std::vector<double>& equity_bar_vols,
                             bool append_candles)
{
    const double iv_hl = std::max(1.0, config_.sim.iv_decay_half_life_game_hours);
    const double iv_decay = (dt_hours > 0.0) ? std::exp(-kLn2 * dt_hours / iv_hl) : 1.0;

    for (size_t i = 0; i < states_.size(); ++i) {
        auto& st = states_[i];
        const auto& def = catalog_.tickers[i];
        if (!def.is_etf)
            continue;

        // 1) Exact drift-free share-basket NAV: NAV(t) = base_price * sum(w_k * P_k(t) / P_k(0))
        double nav_ratio = 0.0;
        double fair_ratio = 0.0;
        double health_avg = 0.0;
        double sum_w_iv = 0.0;
        double sum_w2_iv2 = 0.0;
        double sum_w_rv = 0.0;
        double sum_w2_rv2 = 0.0;
        double basket_vol = 0.0;

        if (!def.etf_constituents.empty()) {
            for (const auto& c : def.etf_constituents) {
                if (c.target_id < 0 || static_cast<size_t>(c.target_id) >= states_.size())
                    continue;
                const auto cid = static_cast<size_t>(c.target_id);
                const auto& cst = states_[cid];
                const auto& cdef = catalog_.tickers[cid];
                const double base = std::max(0.01, cdef.base_price);

                nav_ratio += c.weight * (cst.price / base);
                fair_ratio += c.weight * (cst.fair_value / base);
                health_avg += c.weight * cst.operational_health;

                const double w_iv = c.weight * cst.current_iv;
                sum_w_iv += w_iv;
                sum_w2_iv2 += w_iv * w_iv;

                const double w_rv = c.weight * cst.realized_vol;
                sum_w_rv += w_rv;
                sum_w2_rv2 += w_rv * w_rv;

                if (cid < equity_bar_vols.size())
                    basket_vol += c.weight * equity_bar_vols[cid];
            }
        } else {
            nav_ratio = 1.0;
            fair_ratio = 1.0;
            health_avg = 1.0;
            sum_w_iv = def.base_iv;
            sum_w2_iv2 = def.base_iv * def.base_iv;
            sum_w_rv = def.base_iv;
            sum_w2_rv2 = def.base_iv * def.base_iv;
        }

        // 2) Hybrid catch-all sleeve: applies direct unbranded shocks (e.g. pawn/jewelry or
        //    local diner incidents) and mean-reverts back to 1.0 (AP arbitrage / local recovery).
        if (i < shock_returns.size() && std::abs(shock_returns[i]) > 1e-8) {
            st.etf_direct_factor = std::clamp(
                st.etf_direct_factor * std::exp(shock_returns[i]), 0.55, 1.45);
        }
        if (dt_hours > 0.0) {
            const double hl = std::max(1.0, def.recovery_half_life_hours);
            const double direct_decay = std::exp(-kLn2 * dt_hours / hl);
            st.etf_direct_factor = 1.0 + (st.etf_direct_factor - 1.0) * direct_decay;
            if (std::abs(st.etf_direct_factor - 1.0) < 0.0005)
                st.etf_direct_factor = 1.0;
            st.etf_direct_iv_bump *= iv_decay;
            if (st.etf_direct_iv_bump < 0.0005)
                st.etf_direct_iv_bump = 0.0;
        }

        const double nav_price = def.base_price * std::max(0.05, nav_ratio);
        const double prev_price = st.price;
        st.fair_value = std::max(1.0, def.base_price * std::max(0.05, fair_ratio));
        st.operational_health = std::clamp(
            health_avg * std::min(1.0, st.etf_direct_factor),
            config_.sim.min_operational_health, 1.0);
        st.price = std::max(1.0, std::round(nav_price * st.etf_direct_factor * 100.0) / 100.0);
        st.day_high = std::max(st.day_high, st.price);
        st.day_low = std::min(st.day_low, st.price);
        st.last_return = (st.price - prev_price) / std::max(prev_price, 0.01);

        // 3) Exact diversified portfolio IV:
        //    sigma_NAV^2 = (1 - rho) * sum(w_k^2 * sigma_k^2) + rho * (sum(w_k * sigma_k))^2
        const double rho = std::clamp(def.etf_intra_correlation, 0.0, 1.0);
        const double nav_iv_var = (1.0 - rho) * sum_w2_iv2 + rho * (sum_w_iv * sum_w_iv);
        const double nav_rv_var = (1.0 - rho) * sum_w2_rv2 + rho * (sum_w_rv * sum_w_rv);
        const double nav_iv = std::sqrt(std::max(1e-6, nav_iv_var));
        const double nav_rv = std::sqrt(std::max(1e-6, nav_rv_var));

        st.current_iv = std::clamp(nav_iv + st.etf_direct_iv_bump, 0.10, 2.25);
        st.realized_vol = std::clamp(nav_rv, 0.08, 2.20);

        // 4) Volume & multi-timeframe candles
        if (append_candles) {
            const double bar_vol = std::max(80.0, basket_vol * 1.45) + st.pending_trade_volume;
            st.pending_trade_volume = 0.0;
            st.cumulative_volume += bar_vol;

            append_candle(st.candles_1h, 2.0, 48, st.price, bar_vol);
            append_candle(st.candles_1d, 30.0, 48, st.price, bar_vol);
            append_candle(st.candles_1w, 240.0, 48, st.price, bar_vol);
            append_candle(st.candles_1m, 720.0, 64, st.price, bar_vol);
        }
    }
}

std::vector<MarketHeadlineEvent> MarketEngine::trigger_recovery_pulse(double heal_fraction)
{
    const double hf = std::clamp(heal_fraction, 0.1, 1.0);
    std::vector<MarketHeadlineEvent> out;
    for (size_t i = 0; i < states_.size(); ++i) {
        auto& st = states_[i];
        const auto& def = catalog_.tickers[i];
        if (def.is_etf) {
            st.etf_direct_factor = 1.0 + (st.etf_direct_factor - 1.0) * (1.0 - hf);
            st.etf_direct_iv_bump *= (1.0 - hf * 0.65);
            continue;
        }
        const double target = st.fair_value;
        if (st.operational_health < 0.98 || st.price < target * 0.96) {
            st.operational_health = st.operational_health + (1.0 - st.operational_health) * hf;
            const double prev = st.price;
            const double healed_target = target * st.operational_health;
            st.price = std::max(1.0, std::round((st.price + (healed_target - st.price) * hf) * 100.0) / 100.0);
            st.day_high = std::max(st.day_high, st.price);
            st.day_low = std::min(st.day_low, st.price);
            st.last_return = (st.price - prev) / std::max(prev, 0.01);
            st.current_iv = std::max(def.base_iv, st.current_iv - (st.current_iv - def.base_iv) * (hf * 0.65));
            st.recovery_announced = true;
            st.worst_health_since_hit = st.operational_health;

            append_candle(st.candles_1h, 2.0, 48, st.price, 650.0);
            append_candle(st.candles_1d, 30.0, 48, st.price, 650.0);
            append_candle(st.candles_1w, 240.0, 48, st.price, 650.0);
            append_candle(st.candles_1m, 720.0, 64, st.price, 650.0);

            MarketHeadlineEvent he;
            he.primary_ticker = st.id;
            he.category = FeedCategory::Recovery;
            he.catalyst_kind = CatalystKind::Patronage;
            he.label = def.name + " restored operations — buyers riding the rebound";
            he.expected_move_pct = st.last_return * 100.0;
            out.push_back(std::move(he));
        }
    }
    std::vector<double> zero_shocks(states_.size(), 0.0);
    std::vector<double> rec_vols(states_.size(), 650.0);
    sync_etfs(0.0, zero_shocks, rec_vols, true);
    return out;
}

const TickerRuntimeState* MarketEngine::state(TickerId id) const noexcept
{
    if (id < 0 || static_cast<size_t>(id) >= states_.size())
        return nullptr;
    return &states_[static_cast<size_t>(id)];
}

TickerRuntimeState* MarketEngine::mutable_state(TickerId id) noexcept
{
    if (id < 0 || static_cast<size_t>(id) >= states_.size())
        return nullptr;
    return &states_[static_cast<size_t>(id)];
}

ActiveCatalystSummary MarketEngine::active_catalyst_for(TickerId id) const
{
    ActiveCatalystSummary out{};
    const auto* st = state(id);
    if (!st)
        return out;

    const ActiveShock* best_delivering = nullptr;
    const ActiveShock* best_rumor = nullptr;
    for (const auto& sh : shocks_) {
        if (sh.ticker != id || sh.ticks_delivered >= sh.total_ticks)
            continue;
        if (sh.announced) {
            if (!best_delivering ||
                std::abs(sh.total_return_impulse) > std::abs(best_delivering->total_return_impulse)) {
                best_delivering = &sh;
            }
        } else if (sh.rumor_announced) {
            if (!best_rumor || sh.delay_remaining_sec < best_rumor->delay_remaining_sec) {
                best_rumor = &sh;
            }
        }
    }

    if (best_delivering) {
        out.phase = (best_delivering->ticks_delivered <= 1) ? ShockPhase::Breaking : ShockPhase::Delivering;
        out.kind = best_delivering->kind;
        out.label = best_delivering->label;
        out.delay_remaining_sec = 0.0;
        out.expected_move_pct = best_delivering->total_return_impulse * 100.0;
        out.delivery_progress = (best_delivering->total_ticks > 0)
            ? std::clamp(static_cast<float>(best_delivering->ticks_delivered) /
                             static_cast<float>(best_delivering->total_ticks),
                         0.0f, 1.0f)
            : 1.0f;
        out.player_caused = best_delivering->player_caused;
        return out;
    }

    if (best_rumor) {
        out.phase = ShockPhase::Rumor;
        out.kind = best_rumor->kind;
        out.label = best_rumor->label;
        out.delay_remaining_sec = std::max(0.0, best_rumor->delay_remaining_sec);
        out.expected_move_pct = best_rumor->total_return_impulse * 100.0;
        out.delivery_progress = 0.0f;
        out.player_caused = best_rumor->player_caused;
        return out;
    }

    if (st->operational_health < 0.94 && !st->recovery_announced) {
        out.phase = ShockPhase::Rebounding;
        out.kind = CatalystKind::Patronage;
        out.label = "Rebounding";
        out.delay_remaining_sec = 0.0;
        out.expected_move_pct = ((st->fair_value - st->price) / std::max(st->price, 1.0)) * 100.0;
        out.delivery_progress = std::clamp(
            static_cast<float>((st->operational_health - st->worst_health_since_hit) /
                               std::max(0.01, 1.0 - st->worst_health_since_hit)),
            0.0f, 1.0f);
        out.player_caused = false;
        return out;
    }

    return out;
}

void MarketEngine::restore_clock_and_regime(double game_minutes, MarketRegime regime) noexcept
{
    game_minutes_ = game_minutes;
    current_day_index_ = static_cast<int32_t>(std::floor(game_minutes_ / 1440.0));
    regime_ = regime;
}

void MarketEngine::restore_active_shocks(std::vector<ActiveShock> shocks)
{
    shocks_ = std::move(shocks);
    for (auto& sh : shocks_) {
        if (sh.initial_delay_sec < sh.delay_remaining_sec)
            sh.initial_delay_sec = sh.delay_remaining_sec;
        next_shock_id_ = std::max(next_shock_id_, sh.id + 1);
    }
}

void MarketEngine::seed_upcoming_catalysts()
{
    upcoming_catalysts_.clear();
    if (!config_.sim.ambient_catalysts_enabled ||
        config_.sim.market_factor_vol <= 0.001 ||
        states_.empty()) {
        return;
    }

    std::vector<TickerId> equities;
    for (const auto& def : catalog_.tickers) {
        if (!def.is_etf)
            equities.push_back(def.id);
    }
    if (equities.empty())
        return;

    double next_t = game_minutes_ + 6.0 * 60.0; // First scheduled event ~6 game hours out
    std::unordered_set<TickerId> used_tickers;
    for (int i = 0; i < 5; ++i) {
        TickerId tid = kInvalidTicker;
        for (int attempt = 0; attempt < 16; ++attempt) {
            const size_t idx = std::min(
                equities.size() - 1,
                static_cast<size_t>(std::floor(sample_uniform() * static_cast<double>(equities.size()))));
            const TickerId cand = equities[idx];
            if (used_tickers.count(cand) == 0) {
                tid = cand;
                break;
            }
        }
        if (tid == kInvalidTicker)
            tid = equities[static_cast<size_t>(i) % equities.size()];
        used_tickers.insert(tid);
        const auto* def = catalog_.by_id(tid);
        if (!def)
            continue;
        ScheduledCatalyst sc;
        sc.id = next_shock_id_++;
        sc.ticker = tid;
        sc.symbol = def->symbol;
        const bool is_crypto = (def->sector == "Crypto");
        const bool is_gang = (def->symbol == "BIKR" || def->symbol == "YAYO" ||
                              def->symbol == "GATR" || def->symbol == "GELL");
        sc.is_earnings = !is_crypto && (i != 2 && i != 4);
        if (is_gang) {
            sc.title = (i % 2 == 0) ? (def->name + " Turf Clash")
                                    : (def->name + " Midnight Stash Drop");
        } else if (is_crypto) {
            sc.title = def->name + " Protocol Upgrade";
        } else {
            sc.title = sc.is_earnings ? (def->name + " Quarterly Earnings")
                                      : (def->name + " Leonida Guidance Update");
        }
        sc.trigger_game_minutes = next_t;
        sc.pre_iv_ramp_applied = 0.0;
        upcoming_catalysts_.push_back(std::move(sc));
        next_t += (10.0 + 8.0 * sample_uniform()) * 60.0;
    }
}

void MarketEngine::process_scheduled_catalysts(double step_game_minutes)
{
    if (!config_.sim.ambient_catalysts_enabled ||
        config_.sim.market_factor_vol <= 0.001 ||
        upcoming_catalysts_.empty()) {
        return;
    }
    const double dt_hours = step_game_minutes / 60.0;
    bool fired_any = false;

    for (auto it = upcoming_catalysts_.begin(); it != upcoming_catalysts_.end();) {
        auto* st = mutable_state(it->ticker);
        const auto* def = catalog_.by_id(it->ticker);
        if (!st || !def) {
            it = upcoming_catalysts_.erase(it);
            fired_any = true;
            continue;
        }
        const double hours_until = (it->trigger_game_minutes - game_minutes_) / 60.0;
        if (hours_until > 0.0 && hours_until <= 6.0) {
            // Anticipatory pre-event IV buildup (+0.14 total ramp over the final 6 game hours).
            const double target_ramp = 0.14 * (1.0 - hours_until / 6.0);
            const double delta = std::max(0.0, target_ramp - it->pre_iv_ramp_applied);
            if (delta > 1e-4) {
                st->current_iv = std::clamp(st->current_iv + delta, def->base_iv * 0.75, 2.20);
                it->pre_iv_ramp_applied += delta;
            }
            ++it;
        } else if (hours_until <= 0.0) {
            // Interactive sabotage hook: damaging a company/turf before its scheduled event
            // turns the release into a high-probability miss with amplified downside!
            const bool sabotaged = (st->operational_health < 0.90);
            const double beat_threshold = sabotaged ? 0.85 : 0.46;
            const bool beat = (sample_uniform() >= beat_threshold);
            double mag = 0.055 + 0.050 * sample_uniform();
            if (sabotaged && !beat)
                mag *= 1.35;
            const double signed_ret = beat ? mag : -mag;
            const bool is_crypto = (def->sector == "Crypto");
            const bool is_gang = (def->symbol == "BIKR" || def->symbol == "YAYO" ||
                                  def->symbol == "GATR" || def->symbol == "GELL");
            std::string label;
            if (is_gang) {
                label = beat
                    ? (def->name + " turf win — whale bids sweep order book")
                    : (sabotaged
                           ? (def->name + " stash drop wrecked by pre-event sabotage")
                           : (def->name + " turf crackdown — panic dump hits coin"));
            } else if (is_crypto) {
                label = beat
                    ? (def->name + " upgrade rallies Leonida crypto desks")
                    : (def->name + " network snag sparks heavy selloff");
            } else {
                label = beat
                    ? (def->name + " earnings beat — strong Leonida margins")
                    : (sabotaged
                           ? (def->name + " disaster earnings miss after Leonida disruptions")
                           : (def->name + " earnings miss — guidance cut weighs on shares"));
            }

            // Post-event IV crush: release pre-event ramp immediately as uncertainty resolves.
            if (it->pre_iv_ramp_applied > 0.0) {
                st->current_iv = std::max(def->base_iv * 0.85,
                                          st->current_iv - it->pre_iv_ramp_applied * 0.85);
            }
            (void)schedule_catalyst_shock(
                it->ticker, CatalystKind::AmbientNews, signed_ret, 0.0, false, label, 1.0);
            it = upcoming_catalysts_.erase(it);
            fired_any = true;
        } else {
            ++it;
        }
    }

    if (fired_any && upcoming_catalysts_.size() < 5) {
        std::vector<TickerId> equities;
        for (const auto& def : catalog_.tickers) {
            if (!def.is_etf)
                equities.push_back(def.id);
        }
        if (!equities.empty()) {
            std::unordered_set<TickerId> used_tickers;
            double latest = game_minutes_ + 10.0 * 60.0;
            for (const auto& existing : upcoming_catalysts_) {
                used_tickers.insert(existing.ticker);
                latest = std::max(latest, existing.trigger_game_minutes + 10.0 * 60.0);
            }
            while (upcoming_catalysts_.size() < 5) {
                TickerId tid = kInvalidTicker;
                for (int attempt = 0; attempt < 16; ++attempt) {
                    const size_t idx = std::min(
                        equities.size() - 1,
                        static_cast<size_t>(std::floor(sample_uniform() * static_cast<double>(equities.size()))));
                    if (used_tickers.count(equities[idx]) == 0) {
                        tid = equities[idx];
                        break;
                    }
                }
                if (tid == kInvalidTicker)
                    tid = equities[upcoming_catalysts_.size() % equities.size()];
                used_tickers.insert(tid);
                const auto* def = catalog_.by_id(tid);
                if (!def)
                    break;
                ScheduledCatalyst sc;
                sc.id = next_shock_id_++;
                sc.ticker = tid;
                sc.symbol = def->symbol;
                const bool is_crypto = (def->sector == "Crypto");
                const bool is_gang = (def->symbol == "BIKR" || def->symbol == "YAYO" ||
                                      def->symbol == "GATR" || def->symbol == "GELL");
                sc.is_earnings = !is_crypto && (sample_uniform() >= 0.30);
                if (is_gang) {
                    sc.title = (sample_uniform() >= 0.5) ? (def->name + " Turf Clash")
                                                         : (def->name + " Midnight Stash Drop");
                } else if (is_crypto) {
                    sc.title = def->name + " Protocol Upgrade";
                } else {
                    sc.title = sc.is_earnings ? (def->name + " Quarterly Earnings")
                                              : (def->name + " Leonida Guidance Update");
                }
                sc.trigger_game_minutes = latest;
                upcoming_catalysts_.push_back(std::move(sc));
                latest += (10.0 + 8.0 * sample_uniform()) * 60.0;
            }
        }
    }
    (void)dt_hours;
}

bool MarketEngine::is_regular_hours() const noexcept
{
    const double tod = std::fmod(std::max(0.0, game_minutes_), 1440.0);
    return tod >= 570.0 && tod < 960.0; // 09:30 .. 16:00
}

bool MarketEngine::is_after_hours() const noexcept
{
    const double tod = std::fmod(std::max(0.0, game_minutes_), 1440.0);
    return tod >= 1200.0 || tod < 300.0; // 20:00 .. 05:00
}

double MarketEngine::session_spread_adjustment(TickerId id) const noexcept
{
    const auto* def = catalog_.by_id(id);
    if (!def)
        return 0.0;
    if (def->sector == "Crypto" || def->symbol == "GANG")
        return 0.0; // 24/7 crypto & gang desks never widen for Wall Street close
    if (is_after_hours())
        return 0.006; // +60 bps after-hours equity spread
    return 0.0;
}

void MarketEngine::restore_upcoming_catalysts(std::vector<ScheduledCatalyst> catalysts)
{
    upcoming_catalysts_ = std::move(catalysts);
    for (const auto& sc : upcoming_catalysts_) {
        next_shock_id_ = std::max(next_shock_id_, sc.id + 1);
    }
    if (upcoming_catalysts_.empty()) {
        seed_upcoming_catalysts();
    }
}

std::string MarketEngine::serialize_rng_state() const
{
    std::ostringstream ss;
    ss << rng_;
    return ss.str();
}

void MarketEngine::restore_rng_state(std::string_view state_str)
{
    if (state_str.empty())
        return;
    std::istringstream ss{std::string(state_str)};
    std::mt19937_64 tmp;
    if (ss >> tmp) {
        rng_ = tmp;
    }
}

void MarketEngine::restore_sector_momentum(std::vector<double> momentum)
{
    if (momentum.size() == sector_momentum_.size()) {
        sector_momentum_ = std::move(momentum);
    }
}

} // namespace hoodwink
