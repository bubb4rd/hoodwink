#include "hoodwink/insider_engine.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace hoodwink {

namespace {

std::string fmt_usd(double v)
{
    char buf[48];
    std::snprintf(buf, sizeof(buf), "$%.0f", std::round(v));
    return buf;
}

std::string fmt_signed_pct(double pct)
{
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%+.1f%%", pct);
    return buf;
}

} // namespace

void InsiderEngine::initialize(const EngineConfig& config, const MarketCatalog& catalog)
{
    config_ = config;
    catalog_ = catalog;
    fib_heat_ = 0.0;
    last_flagged_ticker_ = kInvalidTicker;
    ticker_scrutiny_.clear();
    last_announced_tier_ = FibHeatTier::Clean;
    pending_raid_wanted_ = false;
    last_raid_real_sec_ = -9999.0;
    last_sms_real_sec_ = -9999.0;
    last_call_real_sec_ = -9999.0;
    last_clean_relief_game_min_ = -9999.0;
    next_post_id_ = 1;
    next_alert_id_ = 1;
    recent_trades_.clear();
    feed_.clear();
    alerts_.clear();
    pending_escalations_.clear();
    seed_initial_feed();
}

void InsiderEngine::update_config(const EngineConfig& config)
{
    config_ = config;
}

void InsiderEngine::seed_initial_feed()
{
    push_feed_post(
        9.0 * 60.0, FeedCategory::Market,
        "Leonida Wire", "@LeonidaWire", "RON", "LTD",
        "Fuel terminals across Vice Dale steady at open. $RON implied volatility sits near calm lows.",
        0.0, false);
    push_feed_post(
        8.0 * 60.0 + 45.0, FeedCategory::Market,
        "Weazel Finance", "@WeazelBiz", "FLC", "GRP",
        "$FLC regional vault deposits hit fresh highs. Analysts calling branch security 'rock solid.'",
        0.0, false);
    push_feed_post(
        8.0 * 60.0 + 30.0, FeedCategory::UnusualFlow,
        "Vice Tape", "@ViceOptionsFlow", "DAC", "GRP",
        "Night desks watching $DAC and $GRP ahead of weekend enforcement sweeps.",
        0.0, false);
}

void InsiderEngine::record_player_open(double game_minutes,
                                       double real_seconds,
                                       TickerId ticker,
                                       bool is_option,
                                       OptionKind kind,
                                       double strike,
                                       double expiry_hours,
                                       int32_t quantity,
                                       double notional_usd,
                                       OptionSide side,
                                       uint64_t position_id)
{
    const auto* def = catalog_.by_id(ticker);
    if (!def || notional_usd <= 0.0)
        return;

    TradeActivityRecord rec;
    rec.game_minutes = game_minutes;
    rec.ticker = ticker;
    rec.symbol = def->symbol;
    rec.position_id = position_id;
    rec.is_option = is_option;
    // Directional exposure: Long Put & Short Covered Call profit on drops;
    // Long Call, Short Cash-Secured Put & Shares profit on rallies/rebounds.
    if (is_option) {
        rec.is_bearish = (side == OptionSide::Long) ? (kind == OptionKind::Put)
                                                    : (side == OptionSide::ShortCovered);
    } else {
        rec.is_bearish = false;
    }
    rec.is_closed = false;
    rec.notional_usd = notional_usd;
    recent_trades_.push_back(rec);
    while (recent_trades_.size() > 128)
        recent_trades_.pop_front();

    // Emit X-Finance "Unusual Options Activity" post on notable option sweeps
    // (either significant premium spent/collected OR a large contract-count sweep).
    if (is_option && (notional_usd >= config_.options.unusual_flow_notional_usd || quantity >= 10)) {
        char line[256];
        if (side == OptionSide::ShortCovered) {
            std::snprintf(
                line, sizeof(line),
                "Covered Call write: %dx $%s $%.0f CALL (%.0fH) sold at the bid for %s premium.",
                quantity, def->symbol.c_str(), strike, expiry_hours, fmt_usd(notional_usd).c_str());
        } else if (side == OptionSide::ShortCashSecured) {
            std::snprintf(
                line, sizeof(line),
                "Cash-Secured Put write: %dx $%s $%.0f PUT (%.0fH) sold at the bid for %s premium. Harvesting elevated IV!",
                quantity, def->symbol.c_str(), strike, expiry_hours, fmt_usd(notional_usd).c_str());
        } else {
            std::snprintf(
                line, sizeof(line),
                "Unusual options sweep: %dx $%s $%.0f %s (%.0fH) hit the ask for %s. Somebody know something?",
                quantity, def->symbol.c_str(), strike, option_kind_str(kind),
                expiry_hours, fmt_usd(notional_usd).c_str());
        }
        push_feed_post(game_minutes, FeedCategory::UnusualFlow,
                       "Vice Tape", "@ViceOptionsFlow", def->symbol, "",
                       line, 0.0, false);
        // Short option writes emit a dedicated TradeFill HUD alert in HoodwinkEngine::execute_command;
        // only emit the UnusualFlow HUD alert for long option sweeps to avoid duplicate alerts.
        if (side == OptionSide::Long) {
            push_hud_alert(FeedCategory::UnusualFlow, def->symbol, line, real_seconds);
        }
    }
}

void InsiderEngine::record_player_share_dump(double game_minutes,
                                             TickerId ticker,
                                             double notional_usd)
{
    const auto* def = catalog_.by_id(ticker);
    if (!def || notional_usd <= 0.0)
        return;

    TradeActivityRecord rec;
    rec.game_minutes = game_minutes;
    rec.ticker = ticker;
    rec.symbol = def->symbol;
    rec.position_id = 0;
    rec.is_option = false;
    rec.is_bearish = true;
    rec.is_closed = false;
    rec.notional_usd = notional_usd;
    rec.flagged_by_fib = false;
    recent_trades_.push_back(std::move(rec));
    while (recent_trades_.size() > 128)
        recent_trades_.pop_front();
}

void InsiderEngine::mark_position_closed(uint64_t position_id) noexcept
{
    if (position_id == 0)
        return;
    for (auto& tr : recent_trades_) {
        if (tr.position_id == position_id && !tr.flagged_by_fib) {
            tr.is_closed = true;
        }
    }
}

void InsiderEngine::mark_ticker_shares_closed(TickerId ticker) noexcept
{
    if (ticker == kInvalidTicker)
        return;
    for (auto& tr : recent_trades_) {
        if (!tr.is_option && !tr.is_bearish && tr.ticker == ticker && !tr.flagged_by_fib) {
            tr.is_closed = true;
        }
    }
}

double InsiderEngine::reduce_heat_from_settlement(double amount,
                                                  double real_seconds,
                                                  const std::string& reason)
{
    if (amount <= 0.0 || fib_heat_ <= 0.0)
        return 0.0;
    const FibHeatTier old_tier = heat_tier();
    const double actual = std::min(fib_heat_, amount);
    fib_heat_ = std::max(0.0, fib_heat_ - actual);
    for (auto it = ticker_scrutiny_.begin(); it != ticker_scrutiny_.end();) {
        it->second = std::max(0.0, it->second - actual * 0.75);
        if (it->second <= 0.5)
            it = ticker_scrutiny_.erase(it);
        else
            ++it;
    }
    if (fib_heat_ < 5.0)
        last_flagged_ticker_ = kInvalidTicker;
    if (!reason.empty()) {
        push_hud_alert(FeedCategory::FibWatch, "FIB", reason, real_seconds);
    }
    if (heat_tier() != old_tier) {
        check_tier_transition(old_tier, "FIB", 0.0, real_seconds);
    }
    return actual;
}

double InsiderEngine::record_clean_trade_relief(TickerId ticker,
                                                double realized_pnl,
                                                double game_minutes,
                                                double real_seconds)
{
    if (!config_.insider.enabled || realized_pnl < 150.0 || fib_heat_ <= 1.0)
        return 0.0;
    if ((game_minutes - last_clean_relief_game_min_) < 30.0)
        return 0.0;

    const auto sc_it = ticker_scrutiny_.find(ticker);
    const bool high_scrutiny =
        (sc_it != ticker_scrutiny_.end() && sc_it->second >= 25.0) ||
        (ticker != kInvalidTicker && ticker == last_flagged_ticker_ &&
         fib_heat_ >= config_.insider.heat_scrutiny_threshold);
    if (high_scrutiny)
        return 0.0;

    const double relief = std::min(fib_heat_, std::max(0.0, config_.insider.fib_clean_trade_heat_relief));
    if (relief <= 0.0)
        return 0.0;

    const FibHeatTier old_tier = heat_tier();
    fib_heat_ = std::max(0.0, fib_heat_ - relief);
    last_clean_relief_game_min_ = game_minutes;

    for (auto it = ticker_scrutiny_.begin(); it != ticker_scrutiny_.end();) {
        it->second = std::max(0.0, it->second - relief * 0.5);
        if (it->second <= 0.5)
            it = ticker_scrutiny_.erase(it);
        else
            ++it;
    }
    if (fib_heat_ < 5.0) {
        last_flagged_ticker_ = kInvalidTicker;
    }

    const auto* def = catalog_.by_id(ticker);
    const std::string sym = def ? def->symbol : "FIB";
    char buf[160];
    std::snprintf(buf, sizeof(buf),
                  "Clean $%s profit cooled FIB Heat by -%.0f%% (now %.0f%%).",
                  sym.c_str(), relief, fib_heat_);
    push_hud_alert(FeedCategory::FibWatch, sym, buf, real_seconds);

    if (heat_tier() != old_tier) {
        check_tier_transition(old_tier, sym, game_minutes, real_seconds);
    }
    return relief;
}

void InsiderEngine::check_tier_transition(FibHeatTier old_tier,
                                          const std::string& sym,
                                          double game_minutes,
                                          double real_seconds)
{
    (void)game_minutes;
    const FibHeatTier new_tier = heat_tier();
    if (new_tier == old_tier)
        return;

    const std::string alert_sym = sym.empty() ? "FIB" : sym;
    const uint8_t old_rank = static_cast<uint8_t>(old_tier);
    const uint8_t new_rank = static_cast<uint8_t>(new_tier);

    if (new_rank > old_rank) {
        if (new_tier == FibHeatTier::HighAlert) {
            const double cooldown = std::max(0.0, config_.insider.fib_raid_cooldown_real_seconds);
            if ((real_seconds - last_raid_real_sec_) >= cooldown) {
                last_raid_real_sec_ = real_seconds;
                FibEscalationEvent ev{};
                ev.kind = FibEscalationKind::RaidSwat;
                ev.symbol = alert_sym;
                ev.heat = fib_heat_;
                ev.fine_usd = 0.0;
                ev.wanted_stars = config_.insider.fib_raid_wanted_stars;
                pending_escalations_.push_back(std::move(ev));

                if (config_.insider.fib_heat_wanted_enabled) {
                    pending_raid_wanted_ = true;
                }
                char msg[192];
                std::snprintf(msg, sizeof(msg),
                              "FIB High Alert (%.0f%%) — Financial Crimes warrant active on $%s!",
                              fib_heat_, alert_sym.c_str());
                push_hud_alert(FeedCategory::FibWatch, alert_sym, msg, real_seconds);
            }
        } else if (new_tier == FibHeatTier::Scrutiny) {
            char msg[192];
            std::snprintf(msg, sizeof(msg),
                          "FIB Scrutiny (%.0f%%) — +%.1f%% spread scrutiny active on orders.",
                          fib_heat_, config_.insider.heat_scrutiny_extra_spread_pct * 100.0);
            push_hud_alert(FeedCategory::FibWatch, alert_sym, msg, real_seconds);

            if ((real_seconds - last_call_real_sec_) >= 180.0) {
                last_call_real_sec_ = real_seconds;
                FibEscalationEvent ev{};
                ev.kind = FibEscalationKind::ScrutinyCall;
                ev.symbol = alert_sym;
                ev.heat = fib_heat_;
                ev.fine_usd = 0.0;
                ev.wanted_stars = 0;
                pending_escalations_.push_back(std::move(ev));
            }
        } else if (new_tier == FibHeatTier::Watchlist) {
            char msg[192];
            std::snprintf(msg, sizeof(msg),
                          "FIB Watchlist (%.0f%%) — Suspicious order flow flagged on $%s.",
                          fib_heat_, alert_sym.c_str());
            push_hud_alert(FeedCategory::FibWatch, alert_sym, msg, real_seconds);

            if ((real_seconds - last_sms_real_sec_) >= 180.0) {
                last_sms_real_sec_ = real_seconds;
                FibEscalationEvent ev{};
                ev.kind = FibEscalationKind::WatchlistSms;
                ev.symbol = alert_sym;
                ev.heat = fib_heat_;
                ev.fine_usd = 0.0;
                ev.wanted_stars = 0;
                pending_escalations_.push_back(std::move(ev));
            }
        }
    } else if (new_tier == FibHeatTier::Clean && old_tier != FibHeatTier::Clean) {
        push_hud_alert(FeedCategory::FibWatch, "FIB",
                       "FIB heat cleared — spreads and scrutiny back to normal.",
                       real_seconds);
    }

    last_announced_tier_ = new_tier;
}

InsiderAssessment InsiderEngine::process_headline(const MarketHeadlineEvent& evt,
                                                  const MarketEngine& market,
                                                  double real_seconds)
{
    InsiderAssessment out{};
    const auto* primary = catalog_.by_id(evt.primary_ticker);
    if (!primary)
        return out;

    const auto* secondary = catalog_.by_id(evt.secondary_ticker);
    const std::string sec_sym = secondary ? secondary->symbol : "";

    bool matched_any_option = false;
    double min_elapsed_min = 999999.0;

    // Check if the player positioned ahead of their own catalyst:
    //  1) Primary victim bearish play (Put / Covered Call / Share Dump) or bullish play on boost
    //  2) Hop-1 direct rival bullish play (Calls / Shares / Short Put)
    //  3) Hop-2 downstream supply-chain bearish play (Put / Covered Call / Share Dump)
    if (config_.insider.enabled && evt.player_caused && evt.category == FeedCategory::Breaking) {
        const double lookback_min = config_.insider.pre_event_lookback_game_hours * 60.0;
        const double now_min = market.game_minutes();
        const bool is_drop = evt.expected_move_pct < 0.0;

        double matched = 0.0;
        std::vector<TradeActivityRecord*> matched_trades;
        for (auto& tr : recent_trades_) {
            if (tr.flagged_by_fib || tr.is_closed)
                continue;
            const double elapsed = now_min - tr.game_minutes;
            if (elapsed > lookback_min || tr.game_minutes > now_min + 1.0)
                continue;

            bool hit = false;
            double weighted_notional = 0.0;

            if (tr.ticker == evt.primary_ticker) {
                if ((is_drop && tr.is_bearish) || (!is_drop && !tr.is_bearish)) {
                    hit = true;
                    weighted_notional = tr.notional_usd * (tr.is_option ? 1.25 : 0.70);
                }
            } else if (is_drop) {
                // Hop-1 Rival bullish pair-trade match
                for (const auto& rlink : primary->rivals) {
                    if (rlink.target_id == tr.ticker && !tr.is_bearish) {
                        hit = true;
                        weighted_notional = tr.notional_usd * 0.90;
                        break;
                    }
                }
                // Hop-2 Downstream supply-chain bearish match
                if (!hit) {
                    for (const auto& dlink : primary->downstream) {
                        if (dlink.target_id == tr.ticker && tr.is_bearish) {
                            hit = true;
                            weighted_notional = tr.notional_usd * (tr.is_option ? 0.85 : 0.60);
                            break;
                        }
                    }
                }
                // ETF Camouflage: trading an ETF holding the sabotaged constituent is stealthier
                // (lower FIB attribution weight than direct single-stock sabotage).
                if (!hit) {
                    if (const auto* tdef = market.catalog().by_id(tr.ticker); tdef && tdef->is_etf && tr.is_bearish) {
                        for (const auto& c : tdef->etf_constituents) {
                            if (c.target_id == evt.primary_ticker) {
                                hit = true;
                                weighted_notional = tr.notional_usd * (tr.is_option ? 0.35 : 0.22);
                                break;
                            }
                        }
                    }
                }
            }

            if (hit) {
                matched += weighted_notional;
                if (tr.is_option)
                    matched_any_option = true;
                min_elapsed_min = std::min(min_elapsed_min, std::max(0.0, elapsed));
                matched_trades.push_back(&tr);
            }
        }

        if (matched >= 250.0) {
            for (auto* tr : matched_trades) {
                tr->flagged_by_fib = true;
            }
            out.is_insider_play = true;
            out.matched_notional_usd = matched;

            // Smooth log-scaled FIB heat addition (rewards smart sizing, flags blatant whales).
            const double size_factor = std::clamp(14.0 + std::log10(matched / 250.0 + 1.0) * 18.0, 15.0, 38.0);
            const auto sc_it = ticker_scrutiny_.find(evt.primary_ticker);
            const bool repeat_ticker =
                (last_flagged_ticker_ == evt.primary_ticker) ||
                (sc_it != ticker_scrutiny_.end() && sc_it->second >= 25.0);
            const double repeat_mult = repeat_ticker ? 1.35 : 1.0;
            // FIB Heat Asymmetry: ETFs enjoy institutional camouflage (0.45x heat);
            // Gang Coins are already under active FIB cartel surveillance (1.35x heat).
            const bool is_gang_coin =
                (primary->symbol == "BIKR" || primary->symbol == "YAYO" ||
                 primary->symbol == "GATR" || primary->symbol == "GELL");
            const double asset_heat_mult = primary->is_etf ? 0.45 : (is_gang_coin ? 1.35 : 1.0);
            out.heat_added = std::min(48.0, size_factor * repeat_mult * asset_heat_mult);

            const FibHeatTier old_tier = heat_tier();
            const size_t esc_before = pending_escalations_.size();
            const bool raid_before = pending_raid_wanted_;

            fib_heat_ = std::clamp(fib_heat_ + out.heat_added, 0.0, 100.0);
            last_flagged_ticker_ = evt.primary_ticker;
            const double prev_scrutiny = (sc_it != ticker_scrutiny_.end()) ? sc_it->second : 0.0;
            ticker_scrutiny_[evt.primary_ticker] = std::clamp(prev_scrutiny + out.heat_added * 1.10, 0.0, 100.0);

            check_tier_transition(old_tier, primary->symbol, now_min, real_seconds);

            // Repeat insider offense while already in HighAlert: re-issue warrant after cooldown.
            if (old_tier == FibHeatTier::HighAlert && heat_tier() == FibHeatTier::HighAlert) {
                const double cooldown = std::max(0.0, config_.insider.fib_raid_cooldown_real_seconds);
                if ((real_seconds - last_raid_real_sec_) >= cooldown) {
                    last_raid_real_sec_ = real_seconds;
                    FibEscalationEvent ev{};
                    ev.kind = FibEscalationKind::RaidSwat;
                    ev.symbol = primary->symbol;
                    ev.heat = fib_heat_;
                    ev.fine_usd = 0.0;
                    ev.wanted_stars = config_.insider.fib_raid_wanted_stars;
                    pending_escalations_.push_back(std::move(ev));
                    if (config_.insider.fib_heat_wanted_enabled) {
                        pending_raid_wanted_ = true;
                    }
                }
            }

            if (!raid_before && pending_raid_wanted_) {
                out.raid_alert_triggered = true;
            } else {
                for (size_t i = esc_before; i < pending_escalations_.size(); ++i) {
                    if (pending_escalations_[i].kind == FibEscalationKind::RaidSwat) {
                        out.raid_alert_triggered = true;
                        break;
                    }
                }
            }
        }
    }

    // Build X-Finance feed headline for the market event.
    std::string author_name = "Weazel Breaking";
    std::string author_handle = "@WeazelAlerts";
    std::string text;

    if (evt.category == FeedCategory::Breaking) {
        text = evt.label + " — $" + primary->symbol + " " + fmt_signed_pct(evt.expected_move_pct);
        if (!sec_sym.empty() && evt.expected_move_pct < 0.0) {
            text += " while rival $" + sec_sym + " attracts bids.";
        } else {
            text += ".";
        }
    } else if (evt.category == FeedCategory::RivalMove) {
        author_name = "Leonida Desk";
        author_handle = "@LeonidaDesk";
        text = evt.label + " (" + fmt_signed_pct(evt.expected_move_pct) + ").";
    } else if (evt.category == FeedCategory::SupplyChain) {
        author_name = "Port & Freight Wire";
        author_handle = "@LeonidaSupply";
        text = evt.label + " (" + fmt_signed_pct(evt.expected_move_pct) + ").";
    } else if (evt.category == FeedCategory::Recovery) {
        author_name = "Leonida Wire";
        author_handle = "@LeonidaWire";
        text = evt.label + " — dip buyers & $" + primary->symbol + " Call holders eyeing the rebound.";
    } else {
        author_name = "Leonida Wire";
        author_handle = "@LeonidaWire";
        text = evt.label;
    }

    push_feed_post(market.game_minutes(), evt.category, author_name, author_handle,
                   primary->symbol, sec_sym, text, evt.expected_move_pct, out.is_insider_play);
    if (!feed_.empty()) {
        feed_.front().player_caused = evt.player_caused;
    }
    push_hud_alert(evt.category, primary->symbol, text, real_seconds);

    // Emit follow-up FIB Watch post when insider positioning is detected!
    if (out.is_insider_play) {
        std::string timing_str;
        if (min_elapsed_min < 60.0) {
            timing_str = "minutes before the incident";
        } else {
            const int hrs = std::max(1, static_cast<int>(std::round(min_elapsed_min / 60.0)));
            timing_str = (hrs == 1) ? "1 hour before the incident"
                                    : (std::to_string(hrs) + " hours before the incident");
        }
        std::string fib_text =
            std::string(matched_any_option ? "Pre-event options sweep on $" : "Pre-event share positioning on $") +
            primary->symbol + " (" + fmt_usd(out.matched_notional_usd) + ") flagged " +
            timing_str + ". FIB Financial Crimes Unit monitoring.";
        if (out.raid_alert_triggered) {
            fib_text += " Warrant issued!";
        }
        push_feed_post(market.game_minutes(), FeedCategory::FibWatch,
                       "FIB Market Watch", "@FIBMarketWatch",
                       primary->symbol, sec_sym, fib_text, evt.expected_move_pct, true);
        if (!feed_.empty()) {
            feed_.front().player_caused = true;
        }
        push_hud_alert(FeedCategory::FibWatch, primary->symbol, fib_text, real_seconds);
    }

    return out;
}

void InsiderEngine::step(double elapsed_game_minutes, double real_seconds)
{
    if (elapsed_game_minutes <= 0.0)
        return;

    const FibHeatTier old_tier = heat_tier();
    const double dt_hours = elapsed_game_minutes / 60.0;
    const double decay = config_.insider.heat_decay_per_game_hour * dt_hours;

    fib_heat_ = std::max(0.0, fib_heat_ - decay);
    for (auto it = ticker_scrutiny_.begin(); it != ticker_scrutiny_.end();) {
        it->second = std::max(0.0, it->second - decay);
        if (it->second <= 0.5)
            it = ticker_scrutiny_.erase(it);
        else
            ++it;
    }

    if (fib_heat_ < 5.0) {
        last_flagged_ticker_ = kInvalidTicker;
    }

    if (heat_tier() != old_tier) {
        check_tier_transition(old_tier, "", 0.0, real_seconds);
    }
}

void InsiderEngine::push_feed_post(double game_minutes,
                                   FeedCategory category,
                                   std::string author_name,
                                   std::string author_handle,
                                   std::string primary_symbol,
                                   std::string secondary_symbol,
                                   std::string headline,
                                   double observed_pct_move,
                                   bool insider_flagged)
{
    FeedPost p;
    p.id = next_post_id_++;
    p.game_minutes = game_minutes;
    p.category = category;
    p.author_name = std::move(author_name);
    p.author_handle = std::move(author_handle);
    p.primary_symbol = std::move(primary_symbol);
    p.secondary_symbol = std::move(secondary_symbol);
    p.headline = std::move(headline);
    p.observed_pct_move = observed_pct_move;
    p.is_insider_flagged = insider_flagged;

    feed_.push_front(std::move(p));
    while (feed_.size() > 64)
        feed_.pop_back();
}

void InsiderEngine::push_hud_alert(FeedCategory category,
                                   std::string symbol,
                                   std::string message,
                                   double real_seconds)
{
    // Suppress duplicate HUD alerts with the same category, symbol, and message pushed recently.
    for (const auto& existing : alerts_) {
        if (existing.category == category && existing.symbol == symbol &&
            existing.message == message &&
            std::abs(real_seconds - existing.created_real_seconds) < 30.0) {
            return;
        }
    }

    HudAlert a;
    a.id = next_alert_id_++;
    a.category = category;
    a.badge = feed_category_badge(category);
    a.symbol = std::move(symbol);
    a.message = std::move(message);
    a.created_real_seconds = real_seconds;

    alerts_.push_front(std::move(a));
    while (alerts_.size() > 16)
        alerts_.pop_back();
}

double InsiderEngine::current_extra_spread_pct() const noexcept
{
    if (!config_.insider.enabled)
        return 0.0;
    if (fib_heat_ >= config_.insider.heat_scrutiny_threshold)
        return config_.insider.heat_scrutiny_extra_spread_pct;
    if (fib_heat_ >= config_.insider.heat_watchlist_threshold)
        return config_.insider.heat_scrutiny_extra_spread_pct * 0.35;
    return 0.0;
}

double InsiderEngine::same_ticker_shock_dampen(TickerId ticker) const noexcept
{
    if (!config_.insider.enabled || ticker == kInvalidTicker)
        return 1.0;

    const auto it = ticker_scrutiny_.find(ticker);
    const bool ticker_hot = (it != ticker_scrutiny_.end() && it->second >= 25.0);
    if (ticker_hot ||
        (fib_heat_ >= config_.insider.heat_scrutiny_threshold && ticker == last_flagged_ticker_)) {
        return config_.insider.heat_scrutiny_same_ticker_dampen;
    }
    return 1.0;
}

FibHeatTier InsiderEngine::heat_tier() const noexcept
{
    if (fib_heat_ >= config_.insider.heat_raid_threshold)
        return FibHeatTier::HighAlert;
    if (fib_heat_ >= config_.insider.heat_scrutiny_threshold)
        return FibHeatTier::Scrutiny;
    if (fib_heat_ >= config_.insider.heat_watchlist_threshold)
        return FibHeatTier::Watchlist;
    return FibHeatTier::Clean;
}

bool InsiderEngine::consume_pending_raid_wanted() noexcept
{
    const bool v = pending_raid_wanted_;
    pending_raid_wanted_ = false;
    return v;
}

std::vector<FibEscalationEvent> InsiderEngine::drain_escalation_events()
{
    std::vector<FibEscalationEvent> out;
    out.swap(pending_escalations_);
    return out;
}

void InsiderEngine::debug_set_fib_heat(double value, bool absolute, bool trigger_call,
                                       const std::string& symbol, double game_minutes,
                                       double real_seconds)
{
    const FibHeatTier old_tier = heat_tier();
    fib_heat_ = std::clamp(absolute ? value : (fib_heat_ + value), 0.0, 100.0);
    if (fib_heat_ < 5.0) {
        ticker_scrutiny_.clear();
        last_flagged_ticker_ = kInvalidTicker;
    } else if (!symbol.empty()) {
        const TickerId tid = catalog_.find_id(symbol);
        if (tid != kInvalidTicker) {
            last_flagged_ticker_ = tid;
            ticker_scrutiny_[tid] = std::max(ticker_scrutiny_[tid], fib_heat_);
        }
    }
    const std::string sym = symbol.empty() ? "FLC" : symbol;
    if (heat_tier() != old_tier) {
        check_tier_transition(old_tier, sym, game_minutes, real_seconds);
    }
    if (trigger_call) {
        FibEscalationEvent ev{};
        ev.kind = FibEscalationKind::ScrutinyCall;
        ev.symbol = sym;
        ev.heat = std::max(fib_heat_, 72.0);
        pending_escalations_.push_back(std::move(ev));
    }
}

std::vector<std::string> InsiderEngine::scrutinized_symbols() const
{
    std::vector<std::string> out;
    if (!config_.insider.enabled)
        return out;

    for (const auto& [tid, val] : ticker_scrutiny_) {
        if (val >= 25.0) {
            if (const auto* def = catalog_.by_id(tid)) {
                out.push_back(def->symbol);
            }
        }
    }
    if (fib_heat_ >= config_.insider.heat_scrutiny_threshold &&
        last_flagged_ticker_ != kInvalidTicker) {
        if (const auto* def = catalog_.by_id(last_flagged_ticker_)) {
            if (std::find(out.begin(), out.end(), def->symbol) == out.end()) {
                out.push_back(def->symbol);
            }
        }
    }
    std::sort(out.begin(), out.end());
    return out;
}

void InsiderEngine::restore_state(double fib_heat,
                                  TickerId last_flagged_ticker,
                                  std::deque<FeedPost> feed,
                                  uint64_t next_post_id)
{
    fib_heat_ = std::clamp(fib_heat, 0.0, 100.0);
    last_flagged_ticker_ = last_flagged_ticker;
    last_announced_tier_ = heat_tier();
    if (!feed.empty())
        feed_ = std::move(feed);
    next_post_id_ = std::max<uint64_t>(next_post_id_, next_post_id);
}

void InsiderEngine::restore_extended_state(std::deque<TradeActivityRecord> recent_trades,
                                           std::unordered_map<TickerId, double> ticker_scrutiny)
{
    recent_trades_ = std::move(recent_trades);
    while (recent_trades_.size() > 128)
        recent_trades_.pop_front();

    ticker_scrutiny_.clear();
    for (const auto& [tid, val] : ticker_scrutiny) {
        if (tid != kInvalidTicker && val > 0.5) {
            ticker_scrutiny_[tid] = std::clamp(val, 0.0, 100.0);
        }
    }
}

} // namespace hoodwink
