#include "hoodwink/ui_bridge.hpp"
#include "hoodwink/world_events.hpp"

#include <algorithm>
#include <cmath>
#include <unordered_set>

namespace hoodwink {

namespace {

double round2(double v) noexcept
{
    return std::round(v * 100.0) / 100.0;
}

} // namespace

std::shared_ptr<const UiSnapshot> build_ui_snapshot(
    uint64_t revision,
    const MarketEngine& market,
    const PortfolioEngine& portfolio,
    const InsiderEngine& insider,
    const NearbyPoiInfo* nearby_poi,
    const PlayerContextFlags* player_context,
    const std::vector<UiTradeReceipt>* recent_receipts,
    bool onboarding_completed,
    std::string_view onboarding_hustle,
    std::string_view onboarding_tip_symbol,
    const WorldEventDetector* world_detector,
    double fib_cooling_remaining_min,
    const Vec3* player_pos)
{
    auto snap = std::make_shared<UiSnapshot>();
    snap->revision = revision;
    snap->game_minutes = market.game_minutes();
    snap->real_seconds = market.real_seconds();
    snap->regime = market.regime();

    const double extra_spread = insider.current_extra_spread_pct();
    snap->fib_heat = insider.fib_heat();
    snap->fib_tier = insider.heat_tier();
    snap->active_extra_spread_pct = extra_spread;
    snap->fib_wanted_enabled = market.config().insider.fib_heat_wanted_enabled;
    snap->fib_cooling_remaining_min = std::max(0.0, fib_cooling_remaining_min);
    snap->scrutinized_symbols = insider.scrutinized_symbols();

    const Vec3 ref_pos = player_pos ? *player_pos : Vec3{};
    snap->player_pos = ref_pos;
    if (nearby_poi)
        snap->nearby_poi = *nearby_poi;
    if (player_context)
        snap->player_context = *player_context;
    if (recent_receipts)
        snap->recent_receipts = *recent_receipts;

    // Build routable POI directory with live distance from player (sorted nearest first)
    std::unordered_map<std::string, int32_t> direct_poi_counts;
    std::unordered_map<std::string, std::unordered_set<std::string>> brand_prefixes;
    if (world_detector != nullptr) {
        const auto& anchors = world_detector->poi_anchors();
        snap->pois.reserve(anchors.size());
        for (const auto& p : anchors) {
            UiPoiView pv;
            pv.id = p.id;
            pv.label = p.label;
            pv.ticker = p.ticker;
            pv.kind = p.kind;
            pv.pos = p.pos;
            pv.distance_m = std::sqrt(ref_pos.dist_sq_2d(p.pos));
            pv.severity_mult = p.severity_mult;
            ++direct_poi_counts[p.ticker];

            std::string_view bprefix = p.label;
            if (const size_t dash = bprefix.find(" - "); dash != std::string_view::npos)
                bprefix = bprefix.substr(0, dash);
            if (const size_t paren = bprefix.find(" ("); paren != std::string_view::npos)
                bprefix = bprefix.substr(0, paren);
            if (!bprefix.empty())
                brand_prefixes[p.ticker].insert(std::string(bprefix));

            snap->pois.push_back(std::move(pv));
        }
        std::sort(snap->pois.begin(), snap->pois.end(), [](const UiPoiView& a, const UiPoiView& b) {
            if (std::abs(a.distance_m - b.distance_m) > 0.5f)
                return a.distance_m < b.distance_m;
            return a.label < b.label;
        });
    }

    snap->onboarding_completed = onboarding_completed;
    snap->onboarding_hustle = std::string(onboarding_hustle);
    snap->onboarding_tip_symbol = std::string(onboarding_tip_symbol);
    snap->sms_digest_interval_minutes = market.config().notifications.sms_digest_interval_minutes;
    snap->live_hud_widget_enabled = market.config().notifications.live_hud_widget_enabled;
    snap->native_phone_hud_enabled = market.config().notifications.native_phone_hud_enabled;
    snap->fib_sms_and_calls_enabled = market.config().insider.fib_sms_and_calls_enabled;
    snap->mirror_to_vise_social = market.config().notifications.mirror_to_vise_social;
    snap->in_hand_3d_phone_enabled = market.config().phone_3d.in_hand_rendering_enabled;
    snap->play_phone_sound = market.config().notifications.play_phone_sound;
    snap->sectors = market.catalog().sectors;
    snap->pending_orders = portfolio.pending_orders();
    snap->upcoming_catalysts = market.upcoming_catalysts();

    snap->cash_available = portfolio.cash_available();
    snap->locked_collateral_usd = portfolio.locked_collateral_usd();
    snap->realized_pnl = portfolio.realized_pnl_total();
    snap->pending_credit_usd = portfolio.pending_credit_usd();
    snap->phase2_writing_enabled = market.config().options.enable_phase2_writing;
    snap->expiry_hours = market.config().options.expiry_hours;

    snap->equity_curve.assign(portfolio.equity_history().begin(), portfolio.equity_history().end());

    std::unordered_set<std::string> wl(portfolio.watchlist().begin(), portfolio.watchlist().end());

    // Precompute ETF parent membership so individual companies show which ETFs track them.
    const auto& cat = market.catalog();
    std::unordered_map<std::string, std::vector<std::string>> parent_etf_map;
    for (const auto& def : cat.tickers) {
        if (!def.is_etf)
            continue;
        for (const auto& lk : def.etf_constituents) {
            if (const auto* cdef = cat.by_id(lk.target_id)) {
                parent_etf_map[cdef->symbol].push_back(def.symbol);
            }
        }
    }

    // Build ticker views
    snap->tickers.reserve(cat.tickers.size());
    for (const auto& def : cat.tickers) {
        const auto* st = market.state(def.id);
        if (!st)
            continue;

        UiTickerView tv;
        tv.id = def.id;
        tv.symbol = def.symbol;
        tv.name = def.name;
        tv.sector = def.sector;
        tv.accent_hex = def.accent_hex;
        tv.price = st->price;
        tv.session_open = st->session_open;
        tv.day_high = (st->day_high > 0.0) ? std::max(st->day_high, st->price) : st->price;
        tv.day_low = (st->day_low > 0.0) ? std::min(st->day_low, st->price) : st->price;
        tv.fair_value = st->fair_value;
        tv.liquidity_usd = def.liquidity_usd;
        tv.change_amt = round2(st->price - st->session_open);
        tv.change_pct = st->session_open > 1e-6
                            ? round2(((st->price - st->session_open) / st->session_open) * 100.0)
                            : 0.0;
        tv.current_iv = st->current_iv;
        tv.base_iv = def.base_iv;
        tv.iv_elevated = st->current_iv > (def.base_iv * 1.30);
        tv.operational_health = st->operational_health;
        if (st->operational_health >= 0.995 || st->worst_health_since_hit >= 0.995) {
            tv.recovery_progress_pct = 100.0;
        } else {
            const double span = std::max(0.01, 1.0 - st->worst_health_since_hit);
            const double healed = std::clamp((st->operational_health - st->worst_health_since_hit) / span, 0.0, 1.0);
            tv.recovery_progress_pct = round2(healed * 100.0);
        }
        tv.is_disrupted = st->operational_health < 0.93;
        tv.rebound_opportunity =
            (st->operational_health < 0.94) && (st->price < st->fair_value * 0.95);
        tv.watchlisted = wl.contains(def.symbol);
        tv.is_etf = def.is_etf;
        if (def.is_etf) {
            for (const auto& lk : def.etf_constituents) {
                if (const auto* cdef = cat.by_id(lk.target_id)) {
                    tv.etf_constituents.push_back(cdef->symbol);
                }
            }
        }
        if (auto pit = parent_etf_map.find(def.symbol); pit != parent_etf_map.end()) {
            tv.parent_etfs = pit->second;
        }
        if (world_detector != nullptr) {
            int32_t pcnt = 0;
            if (auto dit = direct_poi_counts.find(def.symbol); dit != direct_poi_counts.end()) {
                pcnt = dit->second;
            }
            if (pcnt == 0 && def.is_etf) {
                for (const auto& csym : tv.etf_constituents) {
                    if (auto cit = direct_poi_counts.find(csym); cit != direct_poi_counts.end()) {
                        pcnt += cit->second;
                    }
                }
            }
            tv.poi_count = pcnt;
            tv.has_poi = (pcnt > 0) || world_detector->find_nearest_poi_for_symbol(def.symbol, ref_pos).has_value();
            const size_t n_brands = brand_prefixes.contains(def.symbol) ? brand_prefixes[def.symbol].size() : 0u;
            tv.is_multi_brand = def.is_etf || (n_brands >= 2u);
        }
        {
            bool is_turf = false;
            const double wy = PortfolioEngine::weekly_dividend_yield(market, def.id, &is_turf);
            tv.weekly_dividend_yield_pct = round2(wy * 100.0);
            tv.is_turf_yield = is_turf;
        }
        tv.catalyst_hint = def.catalyst_hint;
        tv.active_catalyst = market.active_catalyst_for(def.id);

        for (const auto& rlink : def.rivals) {
            const auto* rdef = cat.by_id(rlink.target_id);
            const auto* rst = market.state(rlink.target_id);
            if (!rdef || !rst)
                continue;
            UiRivalSummary rs;
            rs.ticker = rdef->id;
            rs.symbol = rdef->symbol;
            rs.price = rst->price;
            rs.change_pct = rst->session_open > 1e-6
                                ? round2(((rst->price - rst->session_open) / rst->session_open) * 100.0)
                                : 0.0;
            rs.weight = rlink.weight;
            tv.rivals.push_back(std::move(rs));
        }

        for (const auto& dlink : def.downstream) {
            const auto* ddef = cat.by_id(dlink.target_id);
            const auto* dst = market.state(dlink.target_id);
            if (!ddef || !dst)
                continue;
            UiRivalSummary ds;
            ds.ticker = ddef->id;
            ds.symbol = ddef->symbol;
            ds.price = dst->price;
            ds.change_pct = dst->session_open > 1e-6
                                ? round2(((dst->price - dst->session_open) / dst->session_open) * 100.0)
                                : 0.0;
            ds.weight = dlink.weight;
            tv.downstream.push_back(std::move(ds));
        }

        // Sparkline from recent 1H closes (up to 24 points)
        const size_t n1h = st->candles_1h.size();
        const size_t start = n1h > 24 ? (n1h - 24) : 0;
        tv.sparkline.reserve(n1h - start);
        for (size_t i = start; i < n1h; ++i) {
            tv.sparkline.push_back(st->candles_1h[i].close);
        }
        tv.candles_1h.assign(st->candles_1h.begin(), st->candles_1h.end());
        tv.candles_1d.assign(st->candles_1d.begin(), st->candles_1d.end());
        tv.candles_1w.assign(st->candles_1w.begin(), st->candles_1w.end());
        tv.candles_1m.assign(st->candles_1m.begin(), st->candles_1m.end());

        snap->tickers.push_back(std::move(tv));
    }

    // Share positions
    double total_unrealized = 0.0;
    snap->share_positions.reserve(portfolio.share_positions().size());
    for (const auto& sp : portfolio.share_positions()) {
        const auto* st = market.state(sp.ticker);
        const double px = st ? st->price : sp.avg_cost;
        const double mval = round2(px * static_cast<double>(sp.quantity));
        const double cbasis = round2(sp.avg_cost * static_cast<double>(sp.quantity));
        const double upnl = round2(mval - cbasis);
        snap->shares_value += px * static_cast<double>(sp.quantity);
        total_unrealized += upnl;

        UiSharePositionView v;
        v.ticker = sp.ticker;
        v.symbol = sp.symbol;
        v.quantity = sp.quantity;
        v.locked_for_calls = sp.locked_for_calls;
        v.unlocked_quantity = std::max(0, sp.quantity - sp.locked_for_calls);
        v.max_covered_calls = v.unlocked_quantity / std::max(1, market.config().options.contract_multiplier);
        v.avg_cost = sp.avg_cost;
        v.current_price = px;
        v.market_value = mval;
        v.unrealized_pnl = upnl;
        v.unrealized_pnl_pct = cbasis > 1e-6 ? round2((upnl / cbasis) * 100.0) : 0.0;
        snap->share_positions.push_back(std::move(v));
    }

    // Option positions
    snap->option_positions.reserve(portfolio.option_positions().size());
    for (const auto& op : portfolio.option_positions()) {
        const PositionValuation val = portfolio.value_option(op, market, extra_spread);
        snap->options_value += val.market_value;
        total_unrealized += val.unrealized_pnl;

        const auto* st = market.state(op.ticker);
        const double spot = st ? st->price : op.entry_spot;
        const double mult = static_cast<double>(std::max(1, op.multiplier));
        const double contracts_d = static_cast<double>(std::max(0, op.contracts));
        const double intrinsic_ps = (op.kind == OptionKind::Call)
                                        ? std::max(0.0, spot - op.strike)
                                        : std::max(0.0, op.strike - spot);
        const double total_intrinsic = round2(intrinsic_ps * mult * contracts_d);
        const double total_mid = round2(val.live_quote.mid_per_share * mult * contracts_d);
        const double total_extrinsic = std::max(0.0, round2(total_mid - total_intrinsic));

        UiOptionPositionView v;
        v.id = op.id;
        v.ticker = op.ticker;
        v.symbol = op.symbol;
        v.kind = op.kind;
        v.side = op.side;
        v.strike = op.strike;
        v.hours_remaining = val.live_quote.hours_to_expiry;
        v.contracts = op.contracts;
        v.multiplier = op.multiplier;
        v.avg_entry_contract_cost = op.avg_entry_contract_cost;
        v.current_contract_bid = val.live_quote.contract_bid;
        v.current_contract_ask = val.live_quote.contract_ask;
        v.locked_cash_collateral = op.locked_cash_collateral;
        v.market_value = val.market_value;
        v.cost_basis = val.cost_basis;
        v.unrealized_pnl = val.unrealized_pnl;
        v.unrealized_pnl_pct = round2(val.unrealized_pnl_pct);
        v.live_iv = val.live_quote.effective_iv;
        const double entry_ps = op.avg_entry_contract_cost / mult;
        const double entry_be = (op.kind == OptionKind::Call)
                                    ? round2(op.strike + entry_ps)
                                    : round2(std::max(0.01, op.strike - entry_ps));
        v.breakeven = (op.avg_entry_contract_cost > 1e-6) ? entry_be : val.live_quote.breakeven;
        v.in_the_money = val.live_quote.in_the_money;
        v.intrinsic_value = total_intrinsic;
        v.extrinsic_value = total_extrinsic;
        v.expiring_soon = (v.hours_remaining < 2.0);
        v.assignment_risk =
            is_short_option(op.side) &&
            (v.in_the_money || (std::abs(spot - op.strike) / std::max(spot, 1.0) <= 0.03));
        // PortfolioEngine::value_option() already flips Greeks sign for short options (CC / CSP).
        v.greeks = val.live_quote.greeks;
        snap->option_positions.push_back(std::move(v));
    }
    // Reuse the exact valuations shown in the rows, including short liabilities.
    snap->shares_value = round2(snap->shares_value);
    snap->options_value = round2(snap->options_value);
    snap->total_equity = round2(snap->cash_available + snap->locked_collateral_usd +
                                snap->pending_credit_usd + snap->shares_value + snap->options_value);
    snap->unrealized_pnl = round2(total_unrealized);

    // Compute portfolio-level Greeks, buying-power utilization, and trade performance attribution.
    {
        auto& an = snap->analytics;
        for (const auto& sp : snap->share_positions) {
            an.net_delta_shares += static_cast<double>(sp.quantity);
        }
        for (const auto& op : snap->option_positions) {
            const double scale = static_cast<double>(op.contracts) * static_cast<double>(std::max(1, op.multiplier));
            an.net_delta_shares += op.greeks.delta * scale;
            an.net_gamma += op.greeks.gamma * scale;
            an.net_theta_per_day += op.greeks.theta * scale;
            an.net_vega_per_pct += op.greeks.vega * scale;
        }
        an.net_delta_shares = round2(an.net_delta_shares);
        an.net_gamma = std::round(an.net_gamma * 1000.0) / 1000.0;
        an.net_theta_per_day = round2(an.net_theta_per_day);
        an.net_vega_per_pct = round2(an.net_vega_per_pct);
        if (snap->total_equity > 1.0) {
            const double deployed = std::max(0.0, snap->total_equity - snap->cash_available);
            an.buying_power_used_pct = round2(std::clamp((deployed / snap->total_equity) * 100.0, 0.0, 100.0));
        }

        double gross_win = 0.0;
        double gross_loss = 0.0;
        for (const auto& h : portfolio.trade_history()) {
            if (an.total_closed_trades == 0)
                an.best_trade_pnl = an.worst_trade_pnl = h.realized_pnl;
            ++an.total_closed_trades;
            if (h.realized_pnl > 0.0) {
                ++an.winning_trades;
                gross_win += h.realized_pnl;
            } else if (h.realized_pnl < 0.0) {
                gross_loss += std::abs(h.realized_pnl);
            }
            an.best_trade_pnl = std::max(an.best_trade_pnl, h.realized_pnl);
            an.worst_trade_pnl = std::min(an.worst_trade_pnl, h.realized_pnl);
        }
        if (an.total_closed_trades > 0) {
            an.win_rate_pct = round2((static_cast<double>(an.winning_trades) /
                                      static_cast<double>(an.total_closed_trades)) * 100.0);
        }
        an.profit_factor = (gross_loss > 1e-6) ? round2(gross_win / gross_loss)
                                               : (gross_win > 0.0 ? 99.0 : 0.0);
        an.best_trade_pnl = round2(an.best_trade_pnl);
        an.worst_trade_pnl = round2(an.worst_trade_pnl);
    }

    snap->feed.assign(insider.feed().begin(), insider.feed().end());
    snap->recent_alerts.assign(insider.hud_alerts().begin(), insider.hud_alerts().end());
    snap->trade_history.assign(portfolio.trade_history().begin(), portfolio.trade_history().end());

    return snap;
}

UiOptionChainView build_option_chain_view(const MarketEngine& market,
                                          const InsiderEngine& insider,
                                          TickerId ticker,
                                          OptionKind kind,
                                          double expiry_hours,
                                          int32_t half_strike_count)
{
    UiOptionChainView chain;
    const auto* def = market.catalog().by_id(ticker);
    const auto* st = market.state(ticker);
    if (!def || !st)
        return chain;

    chain.ticker = def->id;
    chain.symbol = def->symbol;
    chain.spot_price = st->price;
    chain.base_iv = st->current_iv;
    chain.iv_elevated = st->current_iv > (def->base_iv * 1.30);
    chain.kind = kind;
    chain.expiry_hours = std::max(1.0, expiry_hours);
    chain.available_expiries = market.config().options.expiry_hours;

    const double expiry_min = market.game_minutes() + chain.expiry_hours * 60.0;
    const double extra_spread = insider.current_extra_spread_pct();
    const auto strikes = generate_strike_ladder(st->price, half_strike_count);

    chain.strikes.reserve(strikes.size());
    for (const double k : strikes) {
        OptionPricingInputs pin;
        pin.spot = st->price;
        pin.strike = k;
        pin.hours_to_expiry = chain.expiry_hours;
        pin.base_iv = st->current_iv;
        pin.risk_free_rate = market.config().sim.risk_free_rate;
        pin.annualized_game_days = market.config().sim.annualized_game_days;
        pin.extra_spread_pct = extra_spread;
        pin.kind = kind;
        pin.multiplier = market.config().options.contract_multiplier;
        chain.strikes.push_back(price_option(pin, market.config().options, def->id, expiry_min));
    }
    return chain;
}

JsonValue snapshot_to_json(const UiSnapshot& snap)
{
    JsonValue::Object root;
    root["revision"] = snap.revision;
    root["game_minutes"] = snap.game_minutes;
    root["real_seconds"] = snap.real_seconds;
    root["regime"] = regime_str(snap.regime);
    root["total_equity"] = snap.total_equity;
    root["cash_available"] = snap.cash_available;
    root["locked_collateral_usd"] = snap.locked_collateral_usd;
    root["shares_value"] = snap.shares_value;
    root["options_value"] = snap.options_value;
    root["unrealized_pnl"] = snap.unrealized_pnl;
    root["realized_pnl"] = snap.realized_pnl;
    root["pending_credit_usd"] = snap.pending_credit_usd;
    root["phase2_writing_enabled"] = snap.phase2_writing_enabled;
    root["fib_heat"] = snap.fib_heat;
    root["fib_tier"] = fib_heat_tier_str(snap.fib_tier);
    root["extra_spread_pct"] = snap.active_extra_spread_pct;
    root["fib_wanted_enabled"] = snap.fib_wanted_enabled;
    root["onboarding_completed"] = snap.onboarding_completed;
    root["onboarding_hustle"] = snap.onboarding_hustle;
    root["onboarding_tip_symbol"] = snap.onboarding_tip_symbol;
    root["sms_digest_interval_minutes"] = snap.sms_digest_interval_minutes;
    root["live_hud_widget_enabled"] = snap.live_hud_widget_enabled;
    root["native_phone_hud_enabled"] = snap.native_phone_hud_enabled;
    root["fib_sms_and_calls_enabled"] = snap.fib_sms_and_calls_enabled;
    root["mirror_to_vise_social"] = snap.mirror_to_vise_social;
    root["in_hand_3d_phone_enabled"] = snap.in_hand_3d_phone_enabled;
    {
        JsonValue::Object an;
        an["net_delta_shares"] = snap.analytics.net_delta_shares;
        an["net_gamma"] = snap.analytics.net_gamma;
        an["net_theta_per_day"] = snap.analytics.net_theta_per_day;
        an["net_vega_per_pct"] = snap.analytics.net_vega_per_pct;
        an["buying_power_used_pct"] = snap.analytics.buying_power_used_pct;
        an["total_closed_trades"] = snap.analytics.total_closed_trades;
        an["winning_trades"] = snap.analytics.winning_trades;
        an["win_rate_pct"] = snap.analytics.win_rate_pct;
        an["profit_factor"] = snap.analytics.profit_factor;
        an["best_trade_pnl"] = snap.analytics.best_trade_pnl;
        an["worst_trade_pnl"] = snap.analytics.worst_trade_pnl;
        root["analytics"] = JsonValue(std::move(an));
    }
    {
        JsonValue::Array po_arr;
        for (const auto& o : snap.pending_orders) {
            JsonValue::Object oo;
            oo["id"] = o.id;
            oo["kind"] = pending_order_kind_str(o.kind);
            oo["symbol"] = o.symbol;
            oo["option_position_id"] = o.option_position_id;
            oo["quantity"] = o.quantity;
            oo["trigger_price"] = o.trigger_price;
            po_arr.emplace_back(std::move(oo));
        }
        root["pending_orders"] = JsonValue(std::move(po_arr));
    }
    {
        JsonValue::Array cal_arr;
        for (const auto& c : snap.upcoming_catalysts) {
            JsonValue::Object co;
            co["id"] = c.id;
            co["symbol"] = c.symbol;
            co["title"] = c.title;
            co["trigger_game_minutes"] = c.trigger_game_minutes;
            co["hours_until"] = std::max(0.0, (c.trigger_game_minutes - snap.game_minutes) / 60.0);
            co["is_earnings"] = c.is_earnings;
            cal_arr.emplace_back(std::move(co));
        }
        root["upcoming_catalysts"] = JsonValue(std::move(cal_arr));
    }
    {
        JsonValue::Object pc;
        pc["game_ready"] = snap.player_context.game_ready;
        pc["in_mission_or_cutscene"] = snap.player_context.in_mission_or_cutscene;
        pc["game_paused"] = snap.player_context.game_paused;
        pc["player_dead"] = snap.player_context.player_dead;
        pc["player_arrested"] = snap.player_context.player_arrested;
        pc["player_in_combat"] = snap.player_context.player_in_combat;
        pc["player_driving"] = snap.player_context.player_driving;
        root["player_context"] = JsonValue(std::move(pc));
    }

    {
        JsonValue::Array sc;
        sc.reserve(snap.scrutinized_symbols.size());
        for (const auto& s : snap.scrutinized_symbols)
            sc.emplace_back(s);
        root["scrutinized_symbols"] = JsonValue(std::move(sc));
    }

    {
        JsonValue::Array exps;
        exps.reserve(snap.expiry_hours.size());
        for (const double h : snap.expiry_hours)
            exps.emplace_back(h);
        root["expiry_hours"] = JsonValue(std::move(exps));
    }

    {
        JsonValue::Array eq_arr;
        const size_t eq_n = snap.equity_curve.size();
        const size_t eq_start = eq_n > 32 ? (eq_n - 32) : 0;
        eq_arr.reserve(eq_n - eq_start);
        for (size_t i = eq_start; i < eq_n; ++i) {
            JsonValue::Object eo;
            eo["m"] = snap.equity_curve[i].game_minutes;
            eo["v"] = snap.equity_curve[i].total_equity;
            eq_arr.emplace_back(std::move(eo));
        }
        root["equity_curve"] = JsonValue(std::move(eq_arr));
    }

    if (snap.nearby_poi.valid) {
        JsonValue::Object np;
        np["is_district_fallback"] = snap.nearby_poi.is_district_fallback;
        np["poi_id"] = snap.nearby_poi.poi_id;
        np["label"] = snap.nearby_poi.label;
        np["symbol"] = snap.nearby_poi.symbol;
        np["kind"] = snap.nearby_poi.kind;
        np["region_label"] = snap.nearby_poi.region_label;
        np["gang_symbol"] = snap.nearby_poi.gang_symbol;
        np["distance_m"] = static_cast<double>(snap.nearby_poi.distance_m);
        root["nearby_poi"] = JsonValue(std::move(np));
    }

    JsonValue::Array tickers;
    tickers.reserve(snap.tickers.size());
    for (const auto& t : snap.tickers) {
        JsonValue::Object o;
        o["symbol"] = t.symbol;
        o["name"] = t.name;
        o["sector"] = t.sector;
        o["accent"] = t.accent_hex;
        o["price"] = t.price;
        o["session_open"] = t.session_open;
        o["day_high"] = t.day_high;
        o["day_low"] = t.day_low;
        o["fair_value"] = t.fair_value;
        o["change_amt"] = t.change_amt;
        o["change_pct"] = t.change_pct;
        o["iv"] = t.current_iv;
        o["base_iv"] = t.base_iv;
        o["iv_elevated"] = t.iv_elevated;
        o["health"] = t.operational_health;
        o["recovery_progress_pct"] = t.recovery_progress_pct;
        o["disrupted"] = t.is_disrupted;
        o["rebound_opportunity"] = t.rebound_opportunity;
        o["watchlisted"] = t.watchlisted;
        o["catalyst_hint"] = t.catalyst_hint;

        if (t.active_catalyst.phase != ShockPhase::None) {
            JsonValue::Object ac;
            ac["phase"] = static_cast<int>(t.active_catalyst.phase);
            ac["kind"] = catalyst_kind_str(t.active_catalyst.kind);
            ac["label"] = t.active_catalyst.label;
            ac["delay_remaining_sec"] = t.active_catalyst.delay_remaining_sec;
            ac["expected_move_pct"] = t.active_catalyst.expected_move_pct;
            ac["delivery_progress"] = static_cast<double>(t.active_catalyst.delivery_progress);
            ac["player_caused"] = t.active_catalyst.player_caused;
            o["active_catalyst"] = JsonValue(std::move(ac));
        } else {
            o["active_catalyst"] = JsonValue(nullptr);
        }

        JsonValue::Array riv_arr;
        riv_arr.reserve(t.rivals.size());
        for (const auto& r : t.rivals) {
            JsonValue::Object ro;
            ro["symbol"] = r.symbol;
            ro["price"] = r.price;
            ro["change_pct"] = r.change_pct;
            ro["weight"] = r.weight;
            riv_arr.emplace_back(std::move(ro));
        }
        o["rivals"] = JsonValue(std::move(riv_arr));

        JsonValue::Array ds_arr;
        ds_arr.reserve(t.downstream.size());
        for (const auto& d : t.downstream) {
            JsonValue::Object dro;
            dro["symbol"] = d.symbol;
            dro["price"] = d.price;
            dro["change_pct"] = d.change_pct;
            dro["weight"] = d.weight;
            ds_arr.emplace_back(std::move(dro));
        }
        o["downstream"] = JsonValue(std::move(ds_arr));

        JsonValue::Array sp;
        for (const double px : t.sparkline)
            sp.emplace_back(px);
        o["sparkline"] = JsonValue(std::move(sp));
        tickers.emplace_back(std::move(o));
    }
    root["tickers"] = JsonValue(std::move(tickers));

    JsonValue::Array sh_arr;
    for (const auto& s : snap.share_positions) {
        JsonValue::Object o;
        o["symbol"] = s.symbol;
        o["quantity"] = s.quantity;
        o["locked_for_calls"] = s.locked_for_calls;
        o["unlocked_quantity"] = s.unlocked_quantity;
        o["max_covered_calls"] = s.max_covered_calls;
        o["avg_cost"] = s.avg_cost;
        o["price"] = s.current_price;
        o["market_value"] = s.market_value;
        o["unrealized_pnl"] = s.unrealized_pnl;
        o["unrealized_pnl_pct"] = s.unrealized_pnl_pct;
        sh_arr.emplace_back(std::move(o));
    }
    root["share_positions"] = JsonValue(std::move(sh_arr));

    JsonValue::Array opt_arr;
    for (const auto& op : snap.option_positions) {
        JsonValue::Object o;
        o["id"] = op.id;
        o["symbol"] = op.symbol;
        o["kind"] = option_kind_str(op.kind);
        o["side"] = option_side_str(op.side);
        o["strike"] = op.strike;
        o["hours_remaining"] = op.hours_remaining;
        o["contracts"] = op.contracts;
        o["avg_entry"] = op.avg_entry_contract_cost;
        o["bid"] = op.current_contract_bid;
        o["ask"] = op.current_contract_ask;
        o["locked_collateral"] = op.locked_cash_collateral;
        o["market_value"] = op.market_value;
        o["unrealized_pnl"] = op.unrealized_pnl;
        o["unrealized_pnl_pct"] = op.unrealized_pnl_pct;
        o["iv"] = op.live_iv;
        o["breakeven"] = op.breakeven;
        o["itm"] = op.in_the_money;
        o["intrinsic_value"] = op.intrinsic_value;
        o["extrinsic_value"] = op.extrinsic_value;
        o["expiring_soon"] = op.expiring_soon;
        o["assignment_risk"] = op.assignment_risk;
        o["delta"] = op.greeks.delta;
        o["gamma"] = op.greeks.gamma;
        o["theta"] = op.greeks.theta;
        o["vega"] = op.greeks.vega;
        opt_arr.emplace_back(std::move(o));
    }
    root["option_positions"] = JsonValue(std::move(opt_arr));

    JsonValue::Array feed_arr;
    const size_t max_feed = std::min<size_t>(snap.feed.size(), 24);
    for (size_t i = 0; i < max_feed; ++i) {
        const auto& f = snap.feed[i];
        JsonValue::Object o;
        o["id"] = f.id;
        o["game_minutes"] = f.game_minutes;
        o["badge"] = feed_category_badge(f.category);
        o["author"] = f.author_name;
        o["handle"] = f.author_handle;
        o["symbol"] = f.primary_symbol;
        o["secondary_symbol"] = f.secondary_symbol;
        o["headline"] = f.headline;
        o["move_pct"] = f.observed_pct_move;
        o["insider"] = f.is_insider_flagged;
        o["player_caused"] = f.player_caused;
        feed_arr.emplace_back(std::move(o));
    }
    root["feed"] = JsonValue(std::move(feed_arr));

    JsonValue::Array alerts_arr;
    const size_t max_alerts = std::min<size_t>(snap.recent_alerts.size(), 16);
    for (size_t i = 0; i < max_alerts; ++i) {
        const auto& a = snap.recent_alerts[i];
        JsonValue::Object o;
        o["id"] = a.id;
        o["badge"] = a.badge;
        o["symbol"] = a.symbol;
        o["message"] = a.message;
        o["real_seconds"] = a.created_real_seconds;
        alerts_arr.emplace_back(std::move(o));
    }
    root["recent_alerts"] = JsonValue(std::move(alerts_arr));

    JsonValue::Array hist_arr;
    const size_t max_hist = std::min<size_t>(snap.trade_history.size(), 24);
    for (size_t i = 0; i < max_hist; ++i) {
        const auto& h = snap.trade_history[i];
        JsonValue::Object o;
        o["id"] = h.id;
        o["game_minutes"] = h.game_minutes;
        o["symbol"] = h.symbol;
        o["is_option"] = h.is_option;
        o["kind"] = option_kind_str(h.option_kind);
        o["side"] = option_side_str(h.option_side);
        o["strike"] = h.strike;
        o["quantity"] = h.quantity;
        o["entry_value"] = h.entry_value;
        o["exit_value"] = h.exit_value;
        o["realized_pnl"] = h.realized_pnl;
        o["reason"] = h.reason;
        hist_arr.emplace_back(std::move(o));
    }
    root["trade_history"] = JsonValue(std::move(hist_arr));

    JsonValue::Array rcpt_arr;
    const size_t max_rcpt = std::min<size_t>(snap.recent_receipts.size(), 16);
    for (size_t i = 0; i < max_rcpt; ++i) {
        const auto& r = snap.recent_receipts[i];
        JsonValue::Object o;
        o["seq"] = r.receipt_seq;
        o["client_order_id"] = r.client_order_id;
        o["ok"] = r.ok;
        o["error"] = r.error;
        o["symbol"] = r.symbol;
        o["instrument"] = r.instrument;
        o["position_id"] = r.position_id;
        o["filled_quantity"] = r.filled_quantity;
        o["fill_price"] = r.fill_price;
        o["cash_delta"] = r.cash_delta;
        o["realized_pnl"] = r.realized_pnl;
        o["slippage_pct"] = r.slippage_pct;
        o["real_seconds"] = r.real_seconds;
        rcpt_arr.emplace_back(std::move(o));
    }
    root["recent_receipts"] = JsonValue(std::move(rcpt_arr));

    return JsonValue(std::move(root));
}

std::string snapshot_event_payload(const UiSnapshot& snap, size_t byte_limit)
{
    auto json = snapshot_to_json(snap);
    auto payload = json.dump(false, 0);
    if (payload.size() < byte_limit)
        return payload;

    // Reduce the JSON tree only. A UiSnapshot copy would also clone every candle.
    auto& root = *json.mutable_object();
    root["snapshot_detail"] = "compact";
    for (const char* key : {"feed", "recent_alerts", "recent_receipts", "trade_history", "upcoming_catalysts"}) {
        auto& rows = *root.at(key).mutable_array();
        if (rows.size() > 6)
            rows.resize(6);
    }
    auto& quotes = *root.at("tickers").mutable_array();
    quotes.clear();
    for (const auto& ticker : snap.tickers) {
        quotes.emplace_back(JsonValue::Object{
            {"symbol", ticker.symbol}, {"name", ticker.name}, {"sector", ticker.sector},
            {"price", ticker.price}, {"change_pct", ticker.change_pct}, {"iv", ticker.current_iv},
            {"watchlisted", ticker.watchlisted}, {"disrupted", ticker.is_disrupted}});
    }
    payload = json.dump(false, 0);
    if (payload.size() < byte_limit)
        return payload;

    // Prioritize complete holdings and orders over market data. Never send partial positions.
    for (const char* key : {"tickers", "feed", "recent_alerts", "trade_history", "recent_receipts",
                            "equity_curve", "upcoming_catalysts"})
        root.erase(key);
    root["snapshot_detail"] = "portfolio";
    payload = json.dump(false, 0);
    if (payload.size() < byte_limit)
        return payload;

    JsonValue summary(JsonValue::Object{
        {"snapshot_detail", "summary"}, {"revision", snap.revision}, {"game_minutes", snap.game_minutes},
        {"total_equity", snap.total_equity}, {"cash_available", snap.cash_available},
        {"unrealized_pnl", snap.unrealized_pnl}, {"realized_pnl", snap.realized_pnl},
        {"pending_credit_usd", snap.pending_credit_usd}, {"fib_heat", snap.fib_heat},
        {"share_position_count", static_cast<uint64_t>(snap.share_positions.size())},
        {"option_position_count", static_cast<uint64_t>(snap.option_positions.size())},
        {"pending_order_count", static_cast<uint64_t>(snap.pending_orders.size())}});
    payload = summary.dump(false, 0);
    if (payload.size() >= byte_limit)
        return {};
    return payload;
}

JsonValue option_chain_to_json(const UiOptionChainView& chain)
{
    JsonValue::Object root;
    root["symbol"] = chain.symbol;
    root["spot"] = chain.spot_price;
    root["iv"] = chain.base_iv;
    root["iv_elevated"] = chain.iv_elevated;
    root["kind"] = option_kind_str(chain.kind);
    root["expiry_hours"] = chain.expiry_hours;

    JsonValue::Array strikes;
    for (const auto& q : chain.strikes) {
        JsonValue::Object o;
        o["strike"] = q.strike;
        o["iv"] = q.effective_iv;
        o["contract_ask"] = q.contract_ask;
        o["contract_bid"] = q.contract_bid;
        o["breakeven"] = q.breakeven;
        o["pct_to_breakeven"] = q.pct_to_breakeven;
        o["writer_breakeven"] = q.writer_breakeven;
        o["writer_pct_to_breakeven"] = q.writer_pct_to_breakeven;
        o["itm"] = q.in_the_money;
        o["delta"] = q.greeks.delta;
        o["gamma"] = q.greeks.gamma;
        o["theta"] = q.greeks.theta;
        o["vega"] = q.greeks.vega;
        strikes.emplace_back(std::move(o));
    }
    root["strikes"] = JsonValue(std::move(strikes));
    return JsonValue(std::move(root));
}

std::optional<UiCommand> parse_ui_command_json(std::string_view json_text,
                                               std::string* error_out)
{
    auto parsed = JsonValue::parse(json_text, error_out);
    if (!parsed.has_value() || !parsed->is_object()) {
        if (error_out && error_out->empty())
            *error_out = "command payload must be a JSON object";
        return std::nullopt;
    }

    const uint64_t client_order_id =
        static_cast<uint64_t>(std::max<int64_t>(0, parsed->get_int64("client_order_id", 0)));
    const double max_slippage_pct = std::clamp(parsed->get_number("max_slippage_pct", 0.0), 0.0, 50.0);

    const std::string op = parsed->get_string("op", "");
    if (op == "buy_shares") {
        const int64_t raw_qty = parsed->get_int64("quantity", 0);
        if (raw_qty < 1 || raw_qty > 1000000) {
            if (error_out)
                *error_out = "quantity must be between 1 and 1,000,000";
            return std::nullopt;
        }
        return CmdBuyShares{
            parsed->get_string("symbol", ""),
            static_cast<int32_t>(raw_qty),
            client_order_id,
            max_slippage_pct
        };
    }
    if (op == "sell_shares") {
        const int64_t raw_qty = parsed->get_int64("quantity", 0);
        if (raw_qty < 0 || raw_qty > 1000000) {
            if (error_out)
                *error_out = "quantity must be between 0 (all) and 1,000,000";
            return std::nullopt;
        }
        return CmdSellShares{
            parsed->get_string("symbol", ""),
            static_cast<int32_t>(raw_qty),
            client_order_id,
            max_slippage_pct
        };
    }
    if (op == "buy_option") {
        const std::string sym = parsed->get_string("symbol", "");
        const double strike = parsed->get_number("strike", 0.0);
        const double exp_h = parsed->get_number("expiry_hours", 24.0);
        const int64_t raw_c = parsed->get_int64("contracts", 1);
        if (sym.empty() || !std::isfinite(strike) || strike < 0.50 || !std::isfinite(exp_h) || exp_h <= 0.0) {
            if (error_out)
                *error_out = "invalid symbol, strike, or expiry_hours";
            return std::nullopt;
        }
        if (raw_c < 1 || raw_c > 50000) {
            if (error_out)
                *error_out = "contracts must be between 1 and 50,000";
            return std::nullopt;
        }
        const std::string kstr = parsed->get_string("kind", "PUT");
        const OptionKind kind = (kstr == "CALL" || kstr == "call") ? OptionKind::Call : OptionKind::Put;
        return CmdBuyOption{
            sym,
            kind,
            strike,
            exp_h,
            static_cast<int32_t>(raw_c),
            client_order_id,
            max_slippage_pct
        };
    }
    if (op == "sell_covered_call") {
        const std::string sym = parsed->get_string("symbol", "");
        const double strike = parsed->get_number("strike", 0.0);
        const double exp_h = parsed->get_number("expiry_hours", 24.0);
        const int64_t raw_c = parsed->get_int64("contracts", 1);
        if (sym.empty() || !std::isfinite(strike) || strike < 0.50 || !std::isfinite(exp_h) || exp_h <= 0.0) {
            if (error_out)
                *error_out = "invalid symbol, strike, or expiry_hours";
            return std::nullopt;
        }
        if (raw_c < 1 || raw_c > 50000) {
            if (error_out)
                *error_out = "contracts must be between 1 and 50,000";
            return std::nullopt;
        }
        return CmdSellCoveredCall{
            sym,
            strike,
            exp_h,
            static_cast<int32_t>(raw_c),
            client_order_id,
            max_slippage_pct
        };
    }
    if (op == "sell_cash_secured_put") {
        const std::string sym = parsed->get_string("symbol", "");
        const double strike = parsed->get_number("strike", 0.0);
        const double exp_h = parsed->get_number("expiry_hours", 24.0);
        const int64_t raw_c = parsed->get_int64("contracts", 1);
        if (sym.empty() || !std::isfinite(strike) || strike < 0.50 || !std::isfinite(exp_h) || exp_h <= 0.0) {
            if (error_out)
                *error_out = "invalid symbol, strike, or expiry_hours";
            return std::nullopt;
        }
        if (raw_c < 1 || raw_c > 50000) {
            if (error_out)
                *error_out = "contracts must be between 1 and 50,000";
            return std::nullopt;
        }
        return CmdSellCashSecuredPut{
            sym,
            strike,
            exp_h,
            static_cast<int32_t>(raw_c),
            client_order_id,
            max_slippage_pct
        };
    }
    if (op == "write_option") {
        const std::string sym = parsed->get_string("symbol", "");
        const double strike = parsed->get_number("strike", 0.0);
        const double exp_h = parsed->get_number("expiry_hours", 24.0);
        const int64_t raw_c = parsed->get_int64("contracts", 1);
        if (sym.empty() || !std::isfinite(strike) || strike < 0.50 || !std::isfinite(exp_h) || exp_h <= 0.0) {
            if (error_out)
                *error_out = "invalid symbol, strike, or expiry_hours";
            return std::nullopt;
        }
        if (raw_c < 1 || raw_c > 50000) {
            if (error_out)
                *error_out = "contracts must be between 1 and 50,000";
            return std::nullopt;
        }
        const std::string side = parsed->get_string("side", "");
        const std::string kind = parsed->get_string("kind", "");
        if (side == "COVERED_CALL" || side == "covered_call" ||
            kind == "CALL" || kind == "call") {
            return CmdSellCoveredCall{
                sym,
                strike,
                exp_h,
                static_cast<int32_t>(raw_c),
                client_order_id,
                max_slippage_pct
            };
        }
        return CmdSellCashSecuredPut{
            sym,
            strike,
            exp_h,
            static_cast<int32_t>(raw_c),
            client_order_id,
            max_slippage_pct
        };
    }
    if (op == "close_option") {
        const int64_t raw_c = parsed->get_int64("contracts", 0);
        if (raw_c < 0 || raw_c > 50000) {
            if (error_out)
                *error_out = "contracts must be between 0 (all) and 50,000";
            return std::nullopt;
        }
        return CmdCloseOption{
            static_cast<uint64_t>(std::max<int64_t>(0, parsed->get_int64("position_id", 0))),
            static_cast<int32_t>(raw_c),
            client_order_id,
            max_slippage_pct
        };
    }
    if (op == "toggle_watchlist") {
        return CmdToggleWatchlist{parsed->get_string("symbol", "")};
    }
    if (op == "debug_sabotage") {
        return CmdTriggerDebugSabotage{
            parsed->get_string("symbol", "RON"),
            parsed->get_number("drop_fraction", 0.14),
            parsed->get_string("label", "Debug sabotage event")
        };
    }
    if (op == "debug_rebound") {
        return CmdTriggerDebugRebound{parsed->get_number("heal_fraction", 0.72)};
    }
    if (op == "reload_config") {
        return CmdReloadConfig{};
    }
    if (op == "set_fib_wanted") {
        return CmdSetFibWantedEnabled{parsed->get_bool("enabled", false)};
    }
    if (op == "set_waypoint") {
        return CmdSetTargetWaypoint{
            parsed->get_string("symbol", ""),
            parsed->get_string("poi_id", "")
        };
    }
    if (op == "complete_onboarding") {
        return CmdCompleteOnboarding{
            parsed->get_string("hustle", ""),
            parsed->get_string("tip_symbol", "")
        };
    }
    if (op == "reset_onboarding") {
        return CmdResetOnboarding{};
    }
    if (op == "set_notification_flag") {
        return CmdSetNotificationFlag{
            parsed->get_string("key", ""),
            parsed->get_bool("enabled", true)
        };
    }
    if (op == "set_sms_digest_interval") {
        return CmdSetSmsDigestInterval{
            std::clamp(parsed->get_int32("minutes", 0), 0, 1440)
        };
    }
    if (op == "place_order") {
        const std::string kstr = parsed->get_string("kind", "");
        PendingOrderKind kind = PendingOrderKind::ShareTakeProfit;
        if (kstr == "LIMIT_BUY" || kstr == "limit_buy")
            kind = PendingOrderKind::ShareLimitBuy;
        else if (kstr == "SHARE_TP" || kstr == "share_tp")
            kind = PendingOrderKind::ShareTakeProfit;
        else if (kstr == "SHARE_SL" || kstr == "share_sl")
            kind = PendingOrderKind::ShareStopLoss;
        else if (kstr == "OPT_TP" || kstr == "opt_tp")
            kind = PendingOrderKind::OptionTakeProfit;
        else if (kstr == "OPT_SL" || kstr == "opt_sl")
            kind = PendingOrderKind::OptionStopLoss;
        else if (kstr == "ALERT_ABOVE" || kstr == "price_alert_above")
            kind = PendingOrderKind::PriceAlertAbove;
        else if (kstr == "ALERT_BELOW" || kstr == "price_alert_below")
            kind = PendingOrderKind::PriceAlertBelow;
        else {
            if (error_out)
                *error_out = "invalid pending order kind: " + kstr;
            return std::nullopt;
        }
        const double trig = parsed->get_number("trigger_price", 0.0);
        if (!std::isfinite(trig) || trig <= 0.0) {
            if (error_out)
                *error_out = "trigger_price must be positive";
            return std::nullopt;
        }
        return CmdPlacePendingOrder{
            kind,
            parsed->get_string("symbol", ""),
            static_cast<uint64_t>(std::max<int64_t>(0, parsed->get_int64("option_position_id", 0))),
            parsed->get_int32("quantity", 0),
            trig,
            client_order_id
        };
    }
    if (op == "cancel_order") {
        return CmdCancelPendingOrder{
            static_cast<uint64_t>(std::max<int64_t>(0, parsed->get_int64("order_id", 0)))
        };
    }
    if (op == "roll_option") {
        const double strike = parsed->get_number("new_strike", 0.0);
        const double exp_h = parsed->get_number("new_expiry_hours", 24.0);
        if (!std::isfinite(strike) || strike < 0.50 || !std::isfinite(exp_h) || exp_h <= 0.0) {
            if (error_out)
                *error_out = "invalid new_strike or new_expiry_hours";
            return std::nullopt;
        }
        return CmdRollOption{
            static_cast<uint64_t>(std::max<int64_t>(0, parsed->get_int64("position_id", 0))),
            strike,
            exp_h,
            client_order_id
        };
    }
    if (op == "buy_straddle") {
        const double strike = parsed->get_number("strike", 0.0);
        const double exp_h = parsed->get_number("expiry_hours", 24.0);
        const int32_t cts = std::clamp(parsed->get_int32("contracts", 1), 1, 10000);
        if (!std::isfinite(strike) || strike < 0.0 || !std::isfinite(exp_h) || exp_h <= 0.0) {
            if (error_out)
                *error_out = "invalid straddle strike or expiry_hours";
            return std::nullopt;
        }
        return CmdBuyStraddle{
            parsed->get_string("symbol", ""),
            strike,
            exp_h,
            cts,
            client_order_id
        };
    }
    if (op == "retain_fib_counsel") {
        return CmdRetainFibCounsel{};
    }
    if (op == "start_fib_cooling_off") {
        return CmdStartFibCoolingOff{};
    }

    if (error_out)
        *error_out = "unknown command op: " + op;
    return std::nullopt;
}

} // namespace hoodwink
