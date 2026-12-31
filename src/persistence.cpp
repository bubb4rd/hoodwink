#include "hoodwink/persistence.hpp"
#include "hoodwink/json_lite.hpp"

#include <algorithm>

namespace hoodwink {

namespace {

JsonValue candles_to_json(const std::deque<Candle>& buf)
{
    JsonValue::Array arr;
    arr.reserve(buf.size());
    for (const auto& c : buf) {
        JsonValue::Object o;
        o["m"] = c.game_minutes;
        o["o"] = c.open;
        o["h"] = c.high;
        o["l"] = c.low;
        o["c"] = c.close;
        o["v"] = c.volume;
        arr.emplace_back(std::move(o));
    }
    return JsonValue(std::move(arr));
}

void json_to_candles(const JsonValue* v, std::deque<Candle>& out)
{
    if (!v || !v->is_array() || v->as_array().empty())
        return;
    out.clear();
    for (const auto& item : v->as_array()) {
        Candle c;
        c.game_minutes = item.get_number("m", 0.0);
        c.open = item.get_number("o", 0.0);
        c.high = item.get_number("h", 0.0);
        c.low = item.get_number("l", 0.0);
        c.close = item.get_number("c", 0.0);
        c.volume = item.get_number("v", 0.0);
        if (c.close > 0.0)
            out.push_back(c);
    }
}

void backup_unreadable_save(const std::filesystem::path& path) noexcept
{
    std::error_code ec;
    if (!std::filesystem::exists(path, ec) || ec)
        return;
    auto bak_path = path;
    bak_path += ".bak";
    std::filesystem::copy_file(path, bak_path, std::filesystem::copy_options::overwrite_existing, ec);
}

} // namespace

bool PersistenceManager::save_state(const std::filesystem::path& path,
                                    const MarketEngine& market,
                                    const PortfolioEngine& portfolio,
                                    const InsiderEngine& insider,
                                    std::string* error_out,
                                    const OnboardingPersistedState* onboarding)
{
    JsonValue::Object root;
    root["schema_version"] = kSaveSchemaVersion;

    // Market state
    {
        JsonValue::Object m;
        m["game_minutes"] = market.game_minutes();
        m["regime"] = static_cast<int>(market.regime());
        m["rng_state"] = market.serialize_rng_state();
        JsonValue::Array sm_arr;
        for (double sm : market.sector_momentum())
            sm_arr.emplace_back(sm);
        m["sector_momentum"] = JsonValue(std::move(sm_arr));

        JsonValue::Array tickers_arr;
        for (const auto& st : market.all_states()) {
            const auto* def = market.catalog().by_id(st.id);
            if (!def)
                continue;
            JsonValue::Object to;
            to["symbol"] = def->symbol;
            to["price"] = st.price;
            to["session_open"] = st.session_open;
            to["day_high"] = st.day_high;
            to["day_low"] = st.day_low;
            to["fair_value"] = st.fair_value;
            to["operational_health"] = st.operational_health;
            to["current_iv"] = st.current_iv;
            to["realized_vol"] = st.realized_vol;
            to["worst_health"] = st.worst_health_since_hit;
            to["recovery_announced"] = st.recovery_announced;
            if (def->is_etf) {
                to["etf_direct_factor"] = st.etf_direct_factor;
                to["etf_direct_iv_bump"] = st.etf_direct_iv_bump;
            }
            to["candles_1h"] = candles_to_json(st.candles_1h);
            to["candles_1d"] = candles_to_json(st.candles_1d);
            to["candles_1w"] = candles_to_json(st.candles_1w);
            to["candles_1m"] = candles_to_json(st.candles_1m);
            tickers_arr.emplace_back(std::move(to));
        }
        m["tickers"] = JsonValue(std::move(tickers_arr));

        JsonValue::Array shocks_arr;
        for (const auto& sh : market.active_shocks()) {
            const auto* def = market.catalog().by_id(sh.ticker);
            if (!def)
                continue;
            JsonValue::Object so;
            so["id"] = sh.id;
            so["symbol"] = def->symbol;
            so["kind"] = static_cast<int>(sh.kind);
            so["label"] = sh.label;
            so["player_caused"] = sh.player_caused;
            so["is_rival"] = sh.is_rival_spillover;
            so["is_downstream"] = sh.is_downstream_ripple;
            so["hop_depth"] = sh.hop_depth;
            so["delay_remaining"] = sh.delay_remaining_sec;
            so["initial_delay"] = sh.initial_delay_sec;
            so["rumor_announced"] = sh.rumor_announced;
            so["announced"] = sh.announced;
            so["total_return"] = sh.total_return_impulse;
            so["health_damage"] = sh.health_damage;
            so["iv_spike"] = sh.iv_spike;
            so["total_ticks"] = sh.total_ticks;
            so["ticks_delivered"] = sh.ticks_delivered;
            so["delivered_return"] = sh.delivered_return;
            shocks_arr.emplace_back(std::move(so));
        }
        m["active_shocks"] = JsonValue(std::move(shocks_arr));

        JsonValue::Array cal_arr;
        for (const auto& sc : market.upcoming_catalysts()) {
            JsonValue::Object co;
            co["id"] = sc.id;
            co["symbol"] = sc.symbol;
            co["title"] = sc.title;
            co["trigger_game_minutes"] = sc.trigger_game_minutes;
            co["is_earnings"] = sc.is_earnings;
            co["pre_iv_ramp_applied"] = sc.pre_iv_ramp_applied;
            cal_arr.emplace_back(std::move(co));
        }
        m["upcoming_catalysts"] = JsonValue(std::move(cal_arr));
        root["market"] = JsonValue(std::move(m));
    }

    // Portfolio state
    {
        JsonValue::Object p;
        p["realized_pnl_total"] = portfolio.realized_pnl_total();
        p["carry_cents"] = portfolio.carry_cents();
        p["pending_credit_usd"] = portfolio.pending_credit_usd();
        p["next_id"] = portfolio.next_id();
        p["watchlist_explicit"] = true;

        JsonValue::Array wl;
        for (const auto& sym : portfolio.watchlist())
            wl.emplace_back(sym);
        p["watchlist"] = JsonValue(std::move(wl));

        JsonValue::Array sh_arr;
        for (const auto& s : portfolio.share_positions()) {
            JsonValue::Object so;
            so["symbol"] = s.symbol;
            so["quantity"] = s.quantity;
            so["locked_for_calls"] = s.locked_for_calls;
            so["avg_cost"] = s.avg_cost;
            so["opened_game_minutes"] = s.opened_game_minutes;
            sh_arr.emplace_back(std::move(so));
        }
        p["shares"] = JsonValue(std::move(sh_arr));

        JsonValue::Array opt_arr;
        for (const auto& o : portfolio.option_positions()) {
            JsonValue::Object oo;
            oo["id"] = o.id;
            oo["symbol"] = o.symbol;
            oo["kind"] = static_cast<int>(o.kind);
            oo["side"] = static_cast<int>(o.side);
            oo["strike"] = o.strike;
            oo["opened_game_minutes"] = o.opened_game_minutes;
            oo["expiry_game_minutes"] = o.expiry_game_minutes;
            oo["contracts"] = o.contracts;
            oo["multiplier"] = o.multiplier;
            oo["avg_entry_contract_cost"] = o.avg_entry_contract_cost;
            oo["entry_iv"] = o.entry_iv;
            oo["entry_spot"] = o.entry_spot;
            oo["locked_cash_collateral"] = o.locked_cash_collateral;
            opt_arr.emplace_back(std::move(oo));
        }
        p["options"] = JsonValue(std::move(opt_arr));

        JsonValue::Array hist_arr;
        for (const auto& h : portfolio.trade_history()) {
            JsonValue::Object ho;
            ho["id"] = h.id;
            ho["game_minutes"] = h.game_minutes;
            ho["symbol"] = h.symbol;
            ho["is_option"] = h.is_option;
            ho["option_kind"] = static_cast<int>(h.option_kind);
            ho["option_side"] = static_cast<int>(h.option_side);
            ho["strike"] = h.strike;
            ho["quantity"] = h.quantity;
            ho["entry_value"] = h.entry_value;
            ho["exit_value"] = h.exit_value;
            ho["realized_pnl"] = h.realized_pnl;
            ho["reason"] = h.reason;
            hist_arr.emplace_back(std::move(ho));
        }
        p["history"] = JsonValue(std::move(hist_arr));

        JsonValue::Array eq_arr;
        for (const auto& eq : portfolio.equity_history()) {
            JsonValue::Object eo;
            eo["m"] = eq.game_minutes;
            eo["v"] = eq.total_equity;
            eq_arr.emplace_back(std::move(eo));
        }
        p["equity_history"] = JsonValue(std::move(eq_arr));

        JsonValue::Array po_arr;
        for (const auto& po : portfolio.pending_orders()) {
            JsonValue::Object poo;
            poo["id"] = po.id;
            poo["kind"] = static_cast<int>(po.kind);
            poo["symbol"] = po.symbol;
            poo["option_position_id"] = po.option_position_id;
            poo["quantity"] = po.quantity;
            poo["trigger_price"] = po.trigger_price;
            poo["created_game_minutes"] = po.created_game_minutes;
            po_arr.emplace_back(std::move(poo));
        }
        p["pending_orders"] = JsonValue(std::move(po_arr));
        root["portfolio"] = JsonValue(std::move(p));
    }

    // Insider & X Feed state
    {
        JsonValue::Object ins;
        ins["fib_heat"] = insider.fib_heat();
        const auto* flagged_def = market.catalog().by_id(insider.last_flagged_ticker());
        ins["last_flagged_symbol"] = flagged_def ? flagged_def->symbol : "";
        ins["next_post_id"] = insider.next_post_id();

        JsonValue::Object scrutiny_obj;
        for (const auto& [tid, val] : insider.ticker_scrutiny()) {
            if (val <= 0.5)
                continue;
            if (const auto* def = market.catalog().by_id(tid)) {
                scrutiny_obj[def->symbol] = val;
            }
        }
        ins["ticker_scrutiny"] = JsonValue(std::move(scrutiny_obj));

        JsonValue::Array trades_arr;
        for (const auto& tr : insider.recent_trades()) {
            JsonValue::Object to;
            to["game_minutes"] = tr.game_minutes;
            to["symbol"] = tr.symbol;
            to["position_id"] = tr.position_id;
            to["is_option"] = tr.is_option;
            to["is_bearish"] = tr.is_bearish;
            to["is_closed"] = tr.is_closed;
            to["notional_usd"] = tr.notional_usd;
            to["flagged_by_fib"] = tr.flagged_by_fib;
            trades_arr.emplace_back(std::move(to));
        }
        ins["recent_trades"] = JsonValue(std::move(trades_arr));

        JsonValue::Array feed_arr;
        for (const auto& fp : insider.feed()) {
            JsonValue::Object fo;
            fo["id"] = fp.id;
            fo["game_minutes"] = fp.game_minutes;
            fo["category"] = static_cast<int>(fp.category);
            fo["author_name"] = fp.author_name;
            fo["author_handle"] = fp.author_handle;
            fo["primary_symbol"] = fp.primary_symbol;
            fo["secondary_symbol"] = fp.secondary_symbol;
            fo["headline"] = fp.headline;
            fo["observed_pct_move"] = fp.observed_pct_move;
            fo["is_insider_flagged"] = fp.is_insider_flagged;
            fo["player_caused"] = fp.player_caused;
            feed_arr.emplace_back(std::move(fo));
        }
        ins["feed"] = JsonValue(std::move(feed_arr));
        root["insider"] = JsonValue(std::move(ins));
    }

    // Onboarding & in-game preferences state
    if (onboarding != nullptr) {
        JsonValue::Object ob;
        ob["completed"] = onboarding->completed;
        ob["hustle"] = onboarding->hustle;
        ob["tip_symbol"] = onboarding->tip_symbol;
        ob["bank_fingerprint_usd"] = onboarding->bank_fingerprint_usd;
        if (onboarding->sms_digest_interval_minutes >= 0)
            ob["sms_digest_interval_minutes"] = onboarding->sms_digest_interval_minutes;
        if (onboarding->live_hud_widget_override >= 0)
            ob["live_hud_widget_override"] = onboarding->live_hud_widget_override;
        if (onboarding->native_phone_hud_override >= 0)
            ob["native_phone_hud_override"] = onboarding->native_phone_hud_override;
        if (onboarding->fib_sms_and_calls_override >= 0)
            ob["fib_sms_and_calls_override"] = onboarding->fib_sms_and_calls_override;
        if (onboarding->in_hand_3d_phone_override >= 0)
            ob["in_hand_3d_phone_override"] = onboarding->in_hand_3d_phone_override;
        if (onboarding->fib_wanted_override >= 0)
            ob["fib_wanted_override"] = onboarding->fib_wanted_override;
        if (onboarding->mirror_to_vise_social_override >= 0)
            ob["mirror_to_vise_social_override"] = onboarding->mirror_to_vise_social_override;
        if (onboarding->play_phone_sound_override >= 0)
            ob["play_phone_sound_override"] = onboarding->play_phone_sound_override;
        if (onboarding->last_dividend_week >= 0)
            ob["last_dividend_week"] = onboarding->last_dividend_week;
        root["onboarding"] = JsonValue(std::move(ob));
    }

    return JsonValue::save_file_atomic(path, JsonValue(std::move(root)), true, error_out);
}

bool PersistenceManager::load_state(const std::filesystem::path& path,
                                    MarketEngine& market,
                                    PortfolioEngine& portfolio,
                                    InsiderEngine& insider,
                                    std::string* error_out,
                                    OnboardingPersistedState* onboarding_out)
{
    auto parsed = JsonValue::load_file(path, error_out);
    if (!parsed.has_value() || !parsed->is_object()) {
        backup_unreadable_save(path);
        return false;
    }

    const int32_t ver = parsed->get_int32("schema_version", 0);
    if (ver < 1 || ver > kSaveSchemaVersion) {
        backup_unreadable_save(path);
        if (error_out)
            *error_out = "unsupported Hoodwink save schema version";
        return false;
    }

    // Restore market state
    if (const auto* m = parsed->find("market"); m && m->is_object()) {
        const double gm = m->get_number("game_minutes", market.game_minutes());
        const int32_t reg_i = std::clamp(m->get_int32("regime", 0), 0, 3);
        market.restore_clock_and_regime(gm, static_cast<MarketRegime>(reg_i));
        const std::string rng_s = m->get_string("rng_state", "");
        if (!rng_s.empty())
            market.restore_rng_state(rng_s);
        if (const auto* sm = m->find("sector_momentum"); sm && sm->is_array()) {
            std::vector<double> mom;
            mom.reserve(sm->as_array().size());
            for (const auto& v : sm->as_array())
                mom.push_back(v.as_number(0.0));
            market.restore_sector_momentum(std::move(mom));
        }

        if (const auto* tarr = m->find("tickers"); tarr && tarr->is_array()) {
            for (const auto& item : tarr->as_array()) {
                const std::string sym = item.get_string("symbol", "");
                const TickerId tid = market.catalog().find_id(sym);
                auto* st = market.mutable_state(tid);
                if (!st)
                    continue;
                st->price = std::max(0.50, item.get_number("price", st->price));
                st->session_open = std::max(0.50, item.get_number("session_open", st->session_open));
                st->day_high = std::max(st->price, item.get_number("day_high", std::max(st->price, st->session_open)));
                st->day_low = std::clamp(item.get_number("day_low", std::min(st->price, st->session_open)), 0.50, st->price);
                st->fair_value = std::max(0.50, item.get_number("fair_value", st->fair_value));
                st->operational_health = std::clamp(item.get_number("operational_health", 1.0), 0.10, 1.0);
                st->current_iv = std::clamp(item.get_number("current_iv", st->current_iv), 0.12, 2.50);
                st->realized_vol = std::clamp(item.get_number("realized_vol", st->realized_vol), 0.10, 2.50);
                st->worst_health_since_hit = std::clamp(item.get_number("worst_health", st->operational_health), 0.10, 1.0);
                st->recovery_announced = item.get_bool("recovery_announced", true);
                st->etf_direct_factor = std::clamp(item.get_number("etf_direct_factor", 1.0), 0.55, 1.45);
                st->etf_direct_iv_bump = std::clamp(item.get_number("etf_direct_iv_bump", 0.0), 0.0, 0.85);
                json_to_candles(item.find("candles_1h"), st->candles_1h);
                json_to_candles(item.find("candles_1d"), st->candles_1d);
                json_to_candles(item.find("candles_1w"), st->candles_1w);
                json_to_candles(item.find("candles_1m"), st->candles_1m);
            }
        }

        if (const auto* sarr = m->find("active_shocks"); sarr && sarr->is_array()) {
            std::vector<ActiveShock> shocks;
            for (const auto& item : sarr->as_array()) {
                const TickerId tid = market.catalog().find_id(item.get_string("symbol", ""));
                if (tid == kInvalidTicker)
                    continue;
                ActiveShock sh;
                sh.id = static_cast<uint64_t>(std::max<int64_t>(1, item.get_int64("id", 1)));
                sh.ticker = tid;
                sh.kind = static_cast<CatalystKind>(std::clamp(item.get_int32("kind", 0), 0, 10));
                sh.label = item.get_string("label", "");
                sh.player_caused = item.get_bool("player_caused", false);
                sh.is_rival_spillover = item.get_bool("is_rival", false);
                sh.is_downstream_ripple = item.get_bool("is_downstream", false);
                sh.hop_depth = item.get_int32("hop_depth", 0);
                sh.delay_remaining_sec = std::max(0.0, item.get_number("delay_remaining", 0.0));
                sh.initial_delay_sec = std::max(sh.delay_remaining_sec,
                                                item.get_number("initial_delay", sh.delay_remaining_sec));
                sh.announced = item.get_bool("announced", false);
                sh.rumor_announced = item.get_bool("rumor_announced", sh.announced);
                sh.total_return_impulse = item.get_number("total_return", 0.0);
                sh.health_damage = item.get_number("health_damage", 0.0);
                sh.iv_spike = item.get_number("iv_spike", 0.0);
                sh.total_ticks = std::max(1, item.get_int32("total_ticks", 6));
                sh.ticks_delivered = std::max(0, item.get_int32("ticks_delivered", 0));
                sh.delivered_return = item.get_number("delivered_return", 0.0);
                shocks.push_back(std::move(sh));
            }
            market.restore_active_shocks(std::move(shocks));
        }

        if (const auto* carr = m->find("upcoming_catalysts"); carr && carr->is_array()) {
            std::vector<ScheduledCatalyst> cals;
            for (const auto& item : carr->as_array()) {
                const std::string sym = item.get_string("symbol", "");
                const TickerId tid = market.catalog().find_id(sym);
                if (tid == kInvalidTicker)
                    continue;
                ScheduledCatalyst sc;
                sc.id = static_cast<uint64_t>(std::max<int64_t>(1, item.get_int64("id", 1)));
                sc.ticker = tid;
                sc.symbol = sym;
                sc.title = item.get_string("title", sym + " Earnings");
                sc.trigger_game_minutes = item.get_number("trigger_game_minutes", market.game_minutes() + 1080.0);
                sc.is_earnings = item.get_bool("is_earnings", true);
                sc.pre_iv_ramp_applied = std::clamp(item.get_number("pre_iv_ramp_applied", 0.0), 0.0, 0.30);
                cals.push_back(std::move(sc));
            }
            market.restore_upcoming_catalysts(std::move(cals));
        }
    }

    // Restore portfolio state
    if (const auto* p = parsed->find("portfolio"); p && p->is_object()) {
        std::vector<SharePosition> shares;
        if (const auto* arr = p->find("shares"); arr && arr->is_array()) {
            for (const auto& item : arr->as_array()) {
                const std::string sym = item.get_string("symbol", "");
                const TickerId tid = market.catalog().find_id(sym);
                const int32_t qty = std::clamp(item.get_int32("quantity", 0), 0, 10000000);
                if (tid == kInvalidTicker || qty <= 0)
                    continue;
                SharePosition sp;
                sp.ticker = tid;
                sp.symbol = sym;
                sp.quantity = qty;
                sp.locked_for_calls = std::clamp(item.get_int32("locked_for_calls", 0), 0, qty);
                sp.avg_cost = std::max(0.01, item.get_number("avg_cost", 1.0));
                sp.opened_game_minutes = item.get_number("opened_game_minutes", 0.0);
                shares.push_back(std::move(sp));
            }
        }

        std::vector<OptionPosition> opts;
        if (const auto* arr = p->find("options"); arr && arr->is_array()) {
            for (const auto& item : arr->as_array()) {
                const std::string sym = item.get_string("symbol", "");
                const TickerId tid = market.catalog().find_id(sym);
                const int32_t contracts = std::clamp(item.get_int32("contracts", 0), 0, 50000);
                if (tid == kInvalidTicker || contracts <= 0)
                    continue;
                OptionPosition op;
                op.id = static_cast<uint64_t>(std::max<int64_t>(1, item.get_int64("id", 1)));
                op.ticker = tid;
                op.symbol = sym;
                op.kind = static_cast<OptionKind>(std::clamp(item.get_int32("kind", 0), 0, 1));
                op.side = static_cast<OptionSide>(std::clamp(item.get_int32("side", 0), 0, 2));
                op.strike = std::max(0.50, item.get_number("strike", 10.0));
                op.opened_game_minutes = item.get_number("opened_game_minutes", 0.0);
                op.expiry_game_minutes = item.get_number("expiry_game_minutes", 0.0);
                op.contracts = contracts;
                op.multiplier = std::max(1, item.get_int32("multiplier", 100));
                op.avg_entry_contract_cost = std::max(0.01, item.get_number("avg_entry_contract_cost", 1.0));
                op.entry_iv = std::clamp(item.get_number("entry_iv", 0.35), 0.12, 2.50);
                op.entry_spot = std::max(0.50, item.get_number("entry_spot", 10.0));
                op.locked_cash_collateral = std::max(0.0, item.get_number("locked_cash_collateral", 0.0));
                opts.push_back(std::move(op));
            }
        }

        std::deque<ClosedTradeRecord> hist;
        if (const auto* arr = p->find("history"); arr && arr->is_array()) {
            for (const auto& item : arr->as_array()) {
                ClosedTradeRecord r;
                r.id = static_cast<uint64_t>(std::max<int64_t>(1, item.get_int64("id", 1)));
                r.game_minutes = item.get_number("game_minutes", 0.0);
                r.symbol = item.get_string("symbol", "");
                r.is_option = item.get_bool("is_option", false);
                r.option_kind = static_cast<OptionKind>(std::clamp(item.get_int32("option_kind", 0), 0, 1));
                r.option_side = static_cast<OptionSide>(std::clamp(item.get_int32("option_side", 0), 0, 2));
                r.strike = item.get_number("strike", 0.0);
                r.quantity = item.get_int32("quantity", 0);
                r.entry_value = item.get_number("entry_value", 0.0);
                r.exit_value = item.get_number("exit_value", 0.0);
                r.realized_pnl = item.get_number("realized_pnl", 0.0);
                r.reason = item.get_string("reason", "");
                hist.push_back(std::move(r));
            }
        }

        std::deque<EquitySample> eq_hist;
        if (const auto* arr = p->find("equity_history"); arr && arr->is_array()) {
            for (const auto& item : arr->as_array()) {
                eq_hist.push_back(EquitySample{item.get_number("m", 0.0), item.get_number("v", 0.0)});
            }
        }

        std::vector<std::string> wl;
        if (const auto* arr = p->find("watchlist"); arr && arr->is_array()) {
            for (const auto& item : arr->as_array()) {
                if (item.is_string() && !item.as_string().empty())
                    wl.push_back(item.as_string());
            }
        }
        const bool watchlist_explicit = p->get_bool("watchlist_explicit", false);

        portfolio.restore_state(
            std::move(shares), std::move(opts), std::move(hist), std::move(eq_hist), std::move(wl),
            p->get_number("realized_pnl_total", 0.0),
            p->get_number("carry_cents", 0.0),
            p->get_number("pending_credit_usd", 0.0),
            static_cast<uint64_t>(std::max<int64_t>(1, p->get_int64("next_id", 1))),
            watchlist_explicit);

        if (const auto* poarr = p->find("pending_orders"); poarr && poarr->is_array()) {
            std::vector<PendingOrder> porders;
            for (const auto& item : poarr->as_array()) {
                const std::string sym = item.get_string("symbol", "");
                const TickerId tid = market.catalog().find_id(sym);
                if (tid == kInvalidTicker)
                    continue;
                PendingOrder po;
                po.id = static_cast<uint64_t>(std::max<int64_t>(1, item.get_int64("id", 1)));
                po.kind = static_cast<PendingOrderKind>(std::clamp(item.get_int32("kind", 1), 0, 6));
                po.ticker = tid;
                po.symbol = sym;
                po.option_position_id = static_cast<uint64_t>(std::max<int64_t>(0, item.get_int64("option_position_id", 0)));
                po.quantity = std::max(0, item.get_int32("quantity", 0));
                po.trigger_price = std::max(0.01, item.get_number("trigger_price", 1.0));
                po.created_game_minutes = item.get_number("created_game_minutes", 0.0);
                porders.push_back(std::move(po));
            }
            portfolio.restore_pending_orders(std::move(porders));
        }
    }

    // Restore insider & feed state
    if (const auto* ins = parsed->find("insider"); ins && ins->is_object()) {
        std::deque<FeedPost> feed;
        if (const auto* arr = ins->find("feed"); arr && arr->is_array()) {
            for (const auto& item : arr->as_array()) {
                FeedPost fp;
                fp.id = static_cast<uint64_t>(std::max<int64_t>(1, item.get_int64("id", 1)));
                fp.game_minutes = item.get_number("game_minutes", 0.0);
                fp.category = static_cast<FeedCategory>(std::clamp(item.get_int32("category", 0), 0, 7));
                fp.author_name = item.get_string("author_name", "");
                fp.author_handle = item.get_string("author_handle", "");
                fp.primary_symbol = item.get_string("primary_symbol", "");
                fp.secondary_symbol = item.get_string("secondary_symbol", "");
                fp.headline = item.get_string("headline", "");
                fp.observed_pct_move = item.get_number("observed_pct_move", 0.0);
                fp.is_insider_flagged = item.get_bool("is_insider_flagged", false);
                fp.player_caused = item.get_bool("player_caused", false);
                feed.push_back(std::move(fp));
            }
        }
        const TickerId flagged_id = market.catalog().find_id(ins->get_string("last_flagged_symbol", ""));
        insider.restore_state(
            ins->get_number("fib_heat", 0.0),
            flagged_id,
            std::move(feed),
            static_cast<uint64_t>(std::max<int64_t>(1, ins->get_int64("next_post_id", 1))));

        std::deque<TradeActivityRecord> recent_trades;
        if (const auto* arr = ins->find("recent_trades"); arr && arr->is_array()) {
            for (const auto& item : arr->as_array()) {
                const std::string sym = item.get_string("symbol", "");
                const TickerId tid = market.catalog().find_id(sym);
                if (tid == kInvalidTicker)
                    continue;
                TradeActivityRecord tr;
                tr.game_minutes = item.get_number("game_minutes", 0.0);
                tr.ticker = tid;
                tr.symbol = sym;
                tr.position_id = static_cast<uint64_t>(std::max<int64_t>(0, item.get_int64("position_id", 0)));
                tr.is_option = item.get_bool("is_option", false);
                tr.is_bearish = item.get_bool("is_bearish", false);
                tr.is_closed = item.get_bool("is_closed", false);
                tr.notional_usd = std::max(0.0, item.get_number("notional_usd", 0.0));
                tr.flagged_by_fib = item.get_bool("flagged_by_fib", false);
                if (tr.notional_usd > 0.0)
                    recent_trades.push_back(std::move(tr));
            }
        }

        std::unordered_map<TickerId, double> scrutiny;
        if (const auto* obj = ins->find("ticker_scrutiny"); obj && obj->is_object()) {
            for (const auto& [sym, val] : obj->as_object()) {
                const TickerId tid = market.catalog().find_id(sym);
                if (tid != kInvalidTicker && val.is_number()) {
                    const double sc = std::clamp(val.as_number(0.0), 0.0, 100.0);
                    if (sc > 0.5)
                        scrutiny[tid] = sc;
                }
            }
        }
        insider.restore_extended_state(std::move(recent_trades), std::move(scrutiny));
    }

    // Restore onboarding & in-game preference state (Schema v2; graceful defaults on Schema v1)
    if (onboarding_out != nullptr) {
        *onboarding_out = OnboardingPersistedState{};
        if (const auto* ob = parsed->find("onboarding"); ob && ob->is_object()) {
            onboarding_out->completed = ob->get_bool("completed", false);
            onboarding_out->hustle = ob->get_string("hustle", "");
            onboarding_out->tip_symbol = ob->get_string("tip_symbol", "");
            onboarding_out->bank_fingerprint_usd = ob->get_number("bank_fingerprint_usd", -1.0);
            if (ob->find("sms_digest_interval_minutes") != nullptr) {
                onboarding_out->sms_digest_interval_minutes =
                    std::clamp(ob->get_int32("sms_digest_interval_minutes", 0), 0, 1440);
            }
            if (ob->find("live_hud_widget_override") != nullptr) {
                onboarding_out->live_hud_widget_override =
                    std::clamp(ob->get_int32("live_hud_widget_override", 0), 0, 1);
            }
            if (ob->find("native_phone_hud_override") != nullptr) {
                onboarding_out->native_phone_hud_override =
                    std::clamp(ob->get_int32("native_phone_hud_override", 0), 0, 1);
            }
            if (ob->find("fib_sms_and_calls_override") != nullptr) {
                onboarding_out->fib_sms_and_calls_override =
                    std::clamp(ob->get_int32("fib_sms_and_calls_override", 1), 0, 1);
            }
            if (ob->find("in_hand_3d_phone_override") != nullptr) {
                onboarding_out->in_hand_3d_phone_override =
                    std::clamp(ob->get_int32("in_hand_3d_phone_override", 1), 0, 1);
            }
            if (ob->find("fib_wanted_override") != nullptr) {
                onboarding_out->fib_wanted_override =
                    std::clamp(ob->get_int32("fib_wanted_override", 0), 0, 1);
            }
            if (ob->find("mirror_to_vise_social_override") != nullptr) {
                onboarding_out->mirror_to_vise_social_override =
                    std::clamp(ob->get_int32("mirror_to_vise_social_override", 0), 0, 1);
            }
            if (ob->find("play_phone_sound_override") != nullptr) {
                onboarding_out->play_phone_sound_override =
                    std::clamp(ob->get_int32("play_phone_sound_override", 1), 0, 1);
            }
            if (ob->find("last_dividend_week") != nullptr) {
                onboarding_out->last_dividend_week =
                    std::max(0, ob->get_int32("last_dividend_week", 0));
            }
        }
    }

    return true;
}

} // namespace hoodwink
