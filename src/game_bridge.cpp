#include "hoodwink/game_bridge.hpp"

#include <vise_game_ui.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace hoodwink {

namespace {

// Sanitizes a UTF-8 string for VISE native UI/phone APIs: strips control characters
// (< 0x20, 0x7F) and truncates cleanly on a UTF-8 codepoint boundary to `max_bytes`.
std::string sanitize_utf8_capped(std::string_view input, size_t max_bytes)
{
    std::string out;
    out.reserve(std::min(input.size(), max_bytes));
    size_t i = 0;
    while (i < input.size()) {
        const auto b0 = static_cast<unsigned char>(input[i]);
        size_t cp_len = 1;
        if (b0 < 0x80u) {
            if (b0 < 0x20u || b0 == 0x7Fu) {
                ++i;
                continue;
            }
            cp_len = 1;
        } else if ((b0 & 0xE0u) == 0xC0u) {
            cp_len = 2;
        } else if ((b0 & 0xF0u) == 0xE0u) {
            cp_len = 3;
        } else if ((b0 & 0xF8u) == 0xF0u) {
            cp_len = 4;
        } else {
            ++i;
            continue;
        }
        if (i + cp_len > input.size())
            break;
        if (out.size() + cp_len > max_bytes)
            break;
        out.append(input.data() + i, cp_len);
        i += cp_len;
    }
    while (!out.empty() && out.back() == ' ')
        out.pop_back();
    return out;
}

std::string format_game_clock(double game_minutes)
{
    const int total_min = std::max(0, static_cast<int>(std::floor(game_minutes)));
    const int day = (total_min / 1440) + 1;
    const int hh = (total_min / 60) % 24;
    const int mm = total_min % 60;
    char buf[32];
    std::snprintf(buf, sizeof(buf), "Day %d %02d:%02d", day, hh, mm);
    return buf;
}

// Extracts the headline stem before trailing commentary (" — ", " -- ", " while ", ". ")
// for cross-ticker shared-body deduplication (e.g., multi-ticker pursuits/storms).
std::string normalize_shared_body_stem(std::string_view input)
{
    size_t cut = input.size();
    for (std::string_view sep : {" \xE2\x80\x94 ", " -- ", " - $", " while ", ". "}) {
        const size_t pos = input.find(sep);
        if (pos != std::string_view::npos && pos >= 8 && pos < cut) {
            cut = pos;
        }
    }
    return sanitize_utf8_capped(input.substr(0, cut), 64u);
}

// Extracts key financial figure from a Hoodwink alert message (e.g., "-6.2%", "+6.0%",
// "P&L +$280", "Collected $145", "Payout $450", "$28637") so compact_phone_body preserves
// actionable market moves & P&L instead of stripping them after " — ".
std::string extract_financial_tag(std::string_view input)
{
    // 1) Explicit P&L tag (e.g., "P&L +280" or "P&L -$140")
    if (const size_t pos = input.find("P&L "); pos != std::string_view::npos) {
        size_t end = pos + 4u;
        while (end < input.size()) {
            const char ch = input[end];
            if ((ch >= '0' && ch <= '9') || ch == '+' || ch == '-' || ch == '$' || ch == ',' || ch == '.') {
                ++end;
            } else {
                break;
            }
        }
        if (end > pos + 4u) {
            return std::string(input.substr(pos, end - pos));
        }
    }

    // 2) Signed percentage move (e.g., "-6.2%", "+12.4%")
    for (size_t i = 0; i < input.size(); ++i) {
        if (input[i] != '%')
            continue;
        size_t start = i;
        while (start > 0) {
            const char ch = input[start - 1];
            if ((ch >= '0' && ch <= '9') || ch == '.' || ch == '+' || ch == '-') {
                --start;
            } else {
                break;
            }
        }
        if (start < i) {
            return std::string(input.substr(start, i - start + 1u));
        }
    }

    // 3) Key settlement phrases ("Collected $...", "Payout $...", "Kept full $...")
    for (std::string_view kw : {"Collected $", "Payout $", "Kept full $", "called away for $"}) {
        if (const size_t pos = input.find(kw); pos != std::string_view::npos) {
            const size_t dollar = input.find('$', pos);
            if (dollar != std::string_view::npos) {
                size_t end = dollar + 1u;
                while (end < input.size() &&
                       ((input[end] >= '0' && input[end] <= '9') || input[end] == ',' || input[end] == '.')) {
                    ++end;
                }
                if (end > dollar + 1u) {
                    const char* prefix = (kw.starts_with("Collected") || kw.starts_with("Kept"))
                                             ? "+"
                                             : "";
                    return std::string(prefix) + std::string(input.substr(dollar, end - dollar));
                }
            }
        }
    }

    // 4) Any standalone dollar amount ("$28637", "$1,250")
    for (size_t i = 0; i + 1u < input.size(); ++i) {
        if (input[i] == '$' && (input[i + 1u] >= '0' && input[i + 1u] <= '9')) {
            size_t end = i + 1u;
            while (end < input.size() &&
                   ((input[end] >= '0' && input[end] <= '9') || input[end] == ',' || input[end] == '.')) {
                ++end;
            }
            return std::string(input.substr(i, end - i));
        }
    }

    return {};
}

std::string compact_phone_body(std::string_view input, size_t max_bytes)
{
    size_t cut = input.size();
    for (std::string_view sep : {" \xE2\x80\x94 ", " -- ", " - $", " while ", ". "}) {
        const size_t pos = input.find(sep);
        if (pos != std::string_view::npos && pos >= 8 && pos < cut) {
            cut = pos;
        }
    }

    const std::string_view stem_view = input.substr(0, cut);
    const std::string fin_tag = extract_financial_tag(input);
    const bool need_tag = !fin_tag.empty() && (stem_view.find(fin_tag) == std::string_view::npos);

    if (need_tag) {
        const std::string suffix = " (" + fin_tag + ")";
        if (max_bytes > suffix.size() + 8u) {
            const size_t stem_budget = max_bytes - suffix.size();
            std::string trimmed = sanitize_utf8_capped(stem_view, stem_budget);
            if (trimmed.size() < stem_view.size() && stem_budget > 3u && trimmed.size() > stem_budget - 3u) {
                trimmed = sanitize_utf8_capped(trimmed, stem_budget - 3u) + "...";
            }
            return trimmed + suffix;
        }
    }

    std::string trimmed = sanitize_utf8_capped(stem_view, max_bytes);
    if (trimmed.size() < stem_view.size() && max_bytes > 3u && trimmed.size() > max_bytes - 3u) {
        trimmed = sanitize_utf8_capped(trimmed, max_bytes - 3u) + "...";
    }
    return trimmed;
}

bool is_minor_ambient_breaking(const HudAlert& alert) noexcept
{
    if (alert.category != FeedCategory::Breaking)
        return false;
    // Small ambient street-fire ticks (< 4% move) already show on the compact top-right
    // Breaking HUD card; reserve native GTA VI phone toasts for notable >= 4% catalysts.
    const auto parse_pct_abs = [](std::string_view s) -> double {
        const size_t pct = s.find('%');
        if (pct == std::string_view::npos || pct == 0)
            return 100.0;
        size_t i = pct;
        while (i > 0 && ((s[i - 1] >= '0' && s[i - 1] <= '9') || s[i - 1] == '.'))
            --i;
        if (i == pct)
            return 100.0;
        double val = 0.0;
        double frac = 0.0;
        double div = 1.0;
        bool in_frac = false;
        for (size_t k = i; k < pct; ++k) {
            if (s[k] == '.') {
                in_frac = true;
                continue;
            }
            const int d = s[k] - '0';
            if (!in_frac) {
                val = val * 10.0 + static_cast<double>(d);
            } else {
                div *= 10.0;
                frac += static_cast<double>(d) / div;
            }
        }
        return val + frac;
    };
    const double mv = parse_pct_abs(alert.message);
    return mv < 4.0;
}

// Queries the optional VISE native GameUI v1 table exported by vise_core.dll
// (`int VISE_CALL vise_core_get_gameui_api(vise_gameui_api_v1* out, uint32_t out_size)`).
// Returns false safely in headless/offline hosts where vise_core.dll is absent.
bool query_gameui_api(vise_gameui_api_v1& out) noexcept
{
    out = vise_gameui_api_v1{};
#ifdef _WIN32
    HMODULE core = GetModuleHandleW(L"vise_core.dll");
    if (!core)
        return false;
    using GetGameUiApiFn = int(VISE_CALL*)(vise_gameui_api_v1*, uint32_t);
    auto fn = reinterpret_cast<GetGameUiApiFn>(
        GetProcAddress(core, "vise_core_get_gameui_api"));
    if (!fn)
        return false;
    if (fn(&out, static_cast<uint32_t>(sizeof(out))) == 0)
        return false;
    return out.version == VISE_GAMEUI_API_VERSION &&
           out.available != 0u &&
           out.ctx != nullptr;
#else
    return false;
#endif
}

// Binary-verified GTA VI 1.0.2.1 destructive ExplosionTag allowlist (excludes
// DirWaterHydrant, DirWaterHydrantLow, Extinguisher*, SmokeGrenade, BirdCrap, Flare, etc.).
constexpr vise::game::ExplosionTag kDestructiveExplosionTags[] = {
    vise::game::ExplosionTag::Grenade,
    vise::game::ExplosionTag::StickyBomb,
    vise::game::ExplosionTag::Molotov,
    vise::game::ExplosionTag::MolotovVolatile,
    vise::game::ExplosionTag::HiOctane,
    vise::game::ExplosionTag::Car,
    vise::game::ExplosionTag::Plane,
    vise::game::ExplosionTag::PetrolPump,
    vise::game::ExplosionTag::Boat,
    vise::game::ExplosionTag::GasCanister,
    vise::game::ExplosionTag::Train,
    vise::game::ExplosionTag::DirFlameExplode,
    vise::game::ExplosionTag::Torpedo,
    vise::game::ExplosionTag::TorpedoUnderwater,
    vise::game::ExplosionTag::Dynamite,
    vise::game::ExplosionTag::DynamiteStack,
    vise::game::ExplosionTag::DynamiteVolatile,
    vise::game::ExplosionTag::PlacedDynamite,
    vise::game::ExplosionTag::Motorbike,
    vise::game::ExplosionTag::Rocket,
    vise::game::ExplosionTag::Tanker,
    vise::game::ExplosionTag::TankShell,
    vise::game::ExplosionTag::GasCanisterSmall,
    vise::game::ExplosionTag::GasCanisterMedium,
    vise::game::ExplosionTag::GasCanisterLarge,
    vise::game::ExplosionTag::PetrolCan,
    vise::game::ExplosionTag::Truck,
    vise::game::ExplosionTag::ProximityMine,
    vise::game::ExplosionTag::GasBarrel,
    vise::game::ExplosionTag::Heli,
    vise::game::ExplosionTag::CarEngine,
    vise::game::ExplosionTag::BreachingCharge,
    vise::game::ExplosionTag::CarElectric,
};

} // namespace

// ============================================================================
// ViseBuckMeAdapter
// ============================================================================

int64_t ViseBuckMeAdapter::read_bank_balance(bool* ok_out, bool sync_hud) const noexcept
{
    if (ok_out)
        *ok_out = false;
    if (!host_ || !host_.has_natives())
        return 0;

    // Primary: VISE::_GET_BANK_BALANCE(sync_hud) — combined BuckMe bank balance.
    if (const auto bal = vise::economy::get_bank_balance(host_, sync_hud);
        bal.has_value() && *bal >= 0) {
        if (ok_out)
            *ok_out = true;
        return *bal;
    }
    // Fallback: direct bank bucket query via VISE::_ADD_CASH(pathset_bank, 0).
    if (const auto bal = vise::economy::add_cash(host_, vise::economy::pathset_bank, 0);
        bal.has_value() && *bal >= 0) {
        if (ok_out)
            *ok_out = true;
        return *bal;
    }
    return 0;
}

int64_t ViseBuckMeAdapter::read_wallet_balance(bool* ok_out) const noexcept
{
    if (ok_out)
        *ok_out = false;
    if (!host_ || !host_.has_natives())
        return 0;

    // Wallet cash balance via VISE::_ADD_CASH(pathset_wallet, 0) (non-mutating read).
    if (const auto bal = vise::economy::add_cash(host_, vise::economy::pathset_wallet, 0);
        bal.has_value() && *bal >= 0) {
        if (ok_out)
            *ok_out = true;
        return *bal;
    }
    return 0;
}

void ViseBuckMeAdapter::refresh_cached_balances(bool sync_hud) noexcept
{
    bool b_ok = false;
    const int64_t bank = read_bank_balance(&b_ok, sync_hud);
    if (b_ok) {
        cached_bank_ = bank;
        bank_valid_ = true;
    } else {
        bank_valid_ = false;
    }

    bool w_ok = false;
    const int64_t wallet = read_wallet_balance(&w_ok);
    if (w_ok) {
        cached_wallet_ = wallet;
        wallet_valid_ = true;
    } else {
        wallet_valid_ = false;
    }
}

bool ViseBuckMeAdapter::available() const noexcept
{
    return static_cast<bool>(host_) && host_.has_natives() && bank_valid_;
}

double ViseBuckMeAdapter::get_balance() const noexcept
{
    return static_cast<double>(std::max<int64_t>(0, cached_bank_));
}

bool ViseBuckMeAdapter::debit(int64_t whole_dollars, std::string* error_out)
{
    if (whole_dollars <= 0)
        return true;
    if (!host_ || !host_.has_natives()) {
        if (error_out)
            *error_out = "VISE natives unavailable";
        return false;
    }

    using Clock = std::chrono::steady_clock;
    const auto t0 = Clock::now();

    refresh_cached_balances(false);
    const auto t1 = Clock::now();
    if (!bank_valid_ || cached_bank_ < whole_dollars) {
        if (error_out)
            *error_out = "Insufficient BuckMe balance";
        return false;
    }

    const int64_t prev_bal = cached_bank_;

    auto log_if_slow = [&](const char* path, Clock::time_point t_native, Clock::time_point t_end) {
        const auto total_ms = std::chrono::duration_cast<std::chrono::milliseconds>(t_end - t0).count();
        if (total_ms >= 150) {
            const auto pre_ms = std::chrono::duration_cast<std::chrono::milliseconds>(t1 - t0).count();
            const auto nat_ms = std::chrono::duration_cast<std::chrono::milliseconds>(t_native - t1).count();
            const auto post_ms = std::chrono::duration_cast<std::chrono::milliseconds>(t_end - t_native).count();
            char buf[192]{};
            std::snprintf(buf, sizeof(buf),
                          "[Hoodwink] Slow BuckMe debit ($%lld via %s): total=%lldms (pre=%lldms, native=%lldms, post=%lldms)",
                          static_cast<long long>(whole_dollars), path,
                          static_cast<long long>(total_ms), static_cast<long long>(pre_ms),
                          static_cast<long long>(nat_ms), static_cast<long long>(post_ms));
            host_.log(VISE_LOG_WARN, buf);
        }
    };

    // Primary path: verified 1.0.2.1 BuckMe native debit transaction.
    // NOTE: Never pass sync_hud=true to VISE::_GET_BANK_BALANCE here — VISE's sync_hud=true
    // runs a 16 MiB VirtualQuery memory scan (0x1801b7180) that stalls the script thread for
    // 20-30s when wallet cash is $0 (or a common value in game heap). VISE's own helpers
    // (vise_helpers.luau / wardrobe_shop.luau) do not invoke sync_hud=true after _BANK_DEBIT.
    const auto taken = vise::economy::bank_debit(host_, whole_dollars);
    const auto t2 = Clock::now();
    if (taken.has_value()) {
        if (*taken == whole_dollars) {
            cached_bank_ = std::max<int64_t>(0, prev_bal - whole_dollars);
            bool bal_ok = false;
            const int64_t synced = read_bank_balance(&bal_ok, false);
            if (bal_ok) {
                cached_bank_ = synced;
            }
            log_if_slow("bank_debit", t2, Clock::now());
            return true;
        }
        if (*taken > 0 && *taken < whole_dollars) {
            // Partial debit: refund cleanly so we NEVER double-debit or leave a half-charged failed order.
            (void)vise::economy::bank_credit(host_, *taken);
            refresh_cached_balances(false);
            log_if_slow("bank_debit_partial", t2, Clock::now());
            if (error_out)
                *error_out = "BuckMe partial debit refunded";
            return false;
        }
        // *taken <= 0 (0 = insufficient funds, -1 = error/busy): never fall through to add_cash.
        refresh_cached_balances(false);
        log_if_slow("bank_debit_rejected", t2, Clock::now());
        if (error_out)
            *error_out = (*taken == 0) ? "Insufficient BuckMe balance" : "BuckMe debit rejected by game";
        return false;
    }

    // Fallback path ONLY when bank_debit native itself is unavailable (nullopt).
    if (const auto next_bal = vise::economy::add_cash(host_, vise::economy::pathset_bank, -whole_dollars);
        next_bal.has_value() && *next_bal >= 0) {
        const auto t_fb = Clock::now();
        if ((prev_bal - *next_bal) == whole_dollars) {
            cached_bank_ = *next_bal;
            (void)read_bank_balance(nullptr, false);
            log_if_slow("add_cash", t_fb, Clock::now());
            return true;
        }
        // Clamped partial debit: roll back partial delta instead of accepting a clamped no-op.
        if (*next_bal < prev_bal) {
            (void)vise::economy::add_cash(host_, vise::economy::pathset_bank, prev_bal - *next_bal);
            refresh_cached_balances(false);
        }
        log_if_slow("add_cash_partial", t_fb, Clock::now());
    }

    if (error_out)
        *error_out = "BuckMe debit rejected by game";
    return false;
}

bool ViseBuckMeAdapter::credit(int64_t whole_dollars, std::string* error_out)
{
    if (whole_dollars <= 0)
        return true;
    if (!host_ || !host_.has_natives()) {
        if (error_out)
            *error_out = "VISE natives unavailable";
        return false;
    }

    using Clock = std::chrono::steady_clock;
    const auto t0 = Clock::now();

    bool b_ok = false;
    const int64_t cur_bal = read_bank_balance(&b_ok, false);
    const auto t1 = Clock::now();
    if (b_ok) {
        cached_bank_ = cur_bal;
        bank_valid_ = true;
    }
    const int64_t prev_bal = cached_bank_;

    auto log_if_slow = [&](const char* path, Clock::time_point t_native, Clock::time_point t_end) {
        const auto total_ms = std::chrono::duration_cast<std::chrono::milliseconds>(t_end - t0).count();
        if (total_ms >= 150) {
            const auto pre_ms = std::chrono::duration_cast<std::chrono::milliseconds>(t1 - t0).count();
            const auto nat_ms = std::chrono::duration_cast<std::chrono::milliseconds>(t_native - t1).count();
            const auto post_ms = std::chrono::duration_cast<std::chrono::milliseconds>(t_end - t_native).count();
            char buf[192]{};
            std::snprintf(buf, sizeof(buf),
                          "[Hoodwink] Slow BuckMe credit ($%lld via %s): total=%lldms (pre=%lldms, native=%lldms, post=%lldms)",
                          static_cast<long long>(whole_dollars), path,
                          static_cast<long long>(total_ms), static_cast<long long>(pre_ms),
                          static_cast<long long>(nat_ms), static_cast<long long>(post_ms));
            host_.log(VISE_LOG_WARN, buf);
        }
    };

    // Primary path: check BuckMe bank room FIRST so overflow payouts defer cleanly to pending_credit_usd_.
    const auto room = vise::economy::bank_room(host_);
    if (room.has_value()) {
        if (*room < whole_dollars) {
            if (error_out)
                *error_out = (*room < 0) ? "BuckMe bank room unavailable" : "BuckMe bank room insufficient";
            return false;
        }
        const auto paid = vise::economy::bank_credit(host_, whole_dollars);
        const auto t2 = Clock::now();
        if (paid.has_value() && *paid == whole_dollars) {
            cached_bank_ = prev_bal + whole_dollars;
            bool bal_ok = false;
            const int64_t synced = read_bank_balance(&bal_ok, false);
            if (bal_ok) {
                cached_bank_ = synced;
            }
            log_if_slow("bank_credit", t2, Clock::now());
            return true;
        }
        if (paid.has_value() && *paid > 0 && *paid < whole_dollars) {
            // Partial credit: roll back cleanly so PortfolioEngine defers the full credit without double-credit.
            (void)vise::economy::bank_debit(host_, *paid);
            refresh_cached_balances(false);
            log_if_slow("bank_credit_partial", t2, Clock::now());
            if (error_out)
                *error_out = "BuckMe partial credit deferred";
            return false;
        }
        if (error_out)
            *error_out = "BuckMe credit deferred";
        return false;
    }

    // Fallback path ONLY when bank_room/bank_credit natives are unavailable (nullopt)
    // AND we have a fresh bank balance reading (never compare against stale cached_bank_!).
    if (b_ok) {
        if (const auto next_bal = vise::economy::add_cash(host_, vise::economy::pathset_bank, whole_dollars);
            next_bal.has_value() && *next_bal >= 0) {
            const auto t_fb = Clock::now();
            if (*next_bal >= prev_bal + whole_dollars) {
                cached_bank_ = *next_bal;
                (void)read_bank_balance(nullptr, false);
                log_if_slow("add_cash", t_fb, Clock::now());
                return true;
            }
            if (*next_bal > prev_bal) {
                (void)vise::economy::add_cash(host_, vise::economy::pathset_bank, prev_bal - *next_bal);
                refresh_cached_balances(false);
            }
            log_if_slow("add_cash_partial", t_fb, Clock::now());
        }
    }

    if (error_out)
        *error_out = "BuckMe credit deferred";
    return false;
}

int64_t ViseBuckMeAdapter::credit_up_to(int64_t whole_dollars, std::string* error_out)
{
    if (whole_dollars <= 0)
        return 0;
    if (!host_ || !host_.has_natives()) {
        if (error_out)
            *error_out = "VISE natives unavailable";
        return 0;
    }

    using Clock = std::chrono::steady_clock;
    const auto t0 = Clock::now();

    bool b_ok = false;
    const int64_t cur_bal = read_bank_balance(&b_ok, false);
    const auto t1 = Clock::now();
    if (b_ok) {
        cached_bank_ = cur_bal;
        bank_valid_ = true;
    }
    const int64_t prev_bal = cached_bank_;

    auto log_if_slow = [&](const char* path, int64_t amt, Clock::time_point t_native, Clock::time_point t_end) {
        const auto total_ms = std::chrono::duration_cast<std::chrono::milliseconds>(t_end - t0).count();
        if (total_ms >= 150) {
            const auto pre_ms = std::chrono::duration_cast<std::chrono::milliseconds>(t1 - t0).count();
            const auto nat_ms = std::chrono::duration_cast<std::chrono::milliseconds>(t_native - t1).count();
            const auto post_ms = std::chrono::duration_cast<std::chrono::milliseconds>(t_end - t_native).count();
            char buf[192]{};
            std::snprintf(buf, sizeof(buf),
                          "[Hoodwink] Slow BuckMe credit_up_to ($%lld via %s): total=%lldms (pre=%lldms, native=%lldms, post=%lldms)",
                          static_cast<long long>(amt), path,
                          static_cast<long long>(total_ms), static_cast<long long>(pre_ms),
                          static_cast<long long>(nat_ms), static_cast<long long>(post_ms));
            host_.log(VISE_LOG_WARN, buf);
        }
    };

    // Primary path: query exact remaining BuckMe room and credit min(whole_dollars, room)
    // in a single transaction instead of rejecting and dripping in $50k chunks.
    const auto room = vise::economy::bank_room(host_);
    if (room.has_value()) {
        if (*room <= 0) {
            if (error_out)
                *error_out = (*room < 0) ? "BuckMe bank room unavailable" : "BuckMe bank full";
            return 0;
        }
        const int64_t req = std::min(whole_dollars, *room);
        const auto paid = vise::economy::bank_credit(host_, req);
        const auto t2 = Clock::now();
        if (paid.has_value() && *paid > 0) {
            const int64_t accepted = std::min(*paid, whole_dollars);
            cached_bank_ = prev_bal + accepted;
            bool bal_ok = false;
            const int64_t synced = read_bank_balance(&bal_ok, false);
            if (bal_ok) {
                cached_bank_ = synced;
            }
            log_if_slow("bank_credit", accepted, t2, Clock::now());
            return accepted;
        }
        if (error_out)
            *error_out = "BuckMe credit deferred";
        return 0;
    }

    // Fallback ONLY when bank_room/bank_credit natives are unavailable (nullopt)
    // AND we have a fresh bank balance reading.
    if (b_ok) {
        if (const auto next_bal = vise::economy::add_cash(host_, vise::economy::pathset_bank, whole_dollars);
            next_bal.has_value() && *next_bal > prev_bal) {
            const auto t_fb = Clock::now();
            const int64_t accepted = std::min(whole_dollars, *next_bal - prev_bal);
            cached_bank_ = *next_bal;
            (void)read_bank_balance(nullptr, false);
            log_if_slow("add_cash", accepted, t_fb, Clock::now());
            return accepted;
        }
    }

    if (error_out)
        *error_out = "BuckMe credit deferred";
    return 0;
}

// ============================================================================
// ViseWorldBridge
// ============================================================================

bool ViseWorldBridge::sample(WorldObservation& out,
                             const ViseBuckMeAdapter& bank,
                             const EngineConfig& cfg,
                             double real_seconds)
{
    out = WorldObservation{};
    out.real_seconds = real_seconds;

    if (!host_ || !host_.has_natives()) {
        world_warmed_up_ = false;
        first_ped_real_sec_ = -1.0;
        has_last_pos_ = false;
        return false;
    }

    vise::game::NativeInvoker inv(host_);
    const auto player = vise::game::Player::local(inv);
    const auto ped = player.ped();
    if (!ped.valid() || !ped.exists()) {
        // Reloading into main menu / loading screen: re-run 5s post-spawn warmup grace.
        world_warmed_up_ = false;
        first_ped_real_sec_ = -1.0;
        has_last_pos_ = false;
        return false;
    }

    const auto pcoords = ped.coords(false);
    if (!std::isfinite(pcoords.x) || !std::isfinite(pcoords.y) || !std::isfinite(pcoords.z) ||
        (std::abs(pcoords.x) < 0.01f && std::abs(pcoords.y) < 0.01f)) {
        world_warmed_up_ = false;
        first_ped_real_sec_ = -1.0;
        has_last_pos_ = false;
        return false;
    }

    // Wait 5 seconds after player ped first spawns so GTA VI finishes loading/fading into
    // the 3D world before Hoodwink polls world/pool/fire/law natives.
    if (first_ped_real_sec_ < 0.0) {
        first_ped_real_sec_ = real_seconds;
        return false;
    }
    if ((real_seconds - first_ped_real_sec_) < 5.0) {
        return false;
    }
    if (!world_warmed_up_) {
        world_warmed_up_ = true;
        host_.log(VISE_LOG_INFO, "[Hoodwink] Live world telemetry active");
    }

    out.game_ready = true;
    out.player_pos = {pcoords.x, pcoords.y, pcoords.z};
    out.player_dead = inv.call<bool>(vise::natives::ENTITY::IS_ENTITY_DEAD, ped.handle());
    out.player_shooting = player.is_shooting();
    out.wanted_level = player.wanted_level();
    out.player_arrested = inv.call<bool>(vise::natives::TASK::IS_PED_BEING_ARRESTED, ped.handle());

    // Protagonist identity & character swap detection
    const vise::game::Protagonist protag(inv);
    const vise::game::Streaming streaming(inv);
    out.protagonist_hash = protag.get_character_hash(0u);
    out.character_swap_active = protag.is_swap_active() || streaming.is_player_switch_in_progress();
    if (out.protagonist_hash != 0u) {
        if (last_protagonist_hash_ != 0u && out.protagonist_hash != last_protagonist_hash_) {
            protagonist_swapped_ = true;
        }
        last_protagonist_hash_ = out.protagonist_hash;
    }

    // Pause, mission, cutscene, and screen-fade awareness
    const vise::game::Clock clk(inv);
    const vise::game::AnimScene anim_scene(inv);
    out.game_paused = host_.is_menu_open() || clk.is_paused();
    const bool mission_on = vise::story::is_mission_active(host_).value_or(false);
    const bool cutscene_on = anim_scene.is_cutscene_playing();
    const bool screen_faded = inv.call<bool>(vise::natives::CAMERA::IS_SCREEN_FADED_OUT) ||
                              inv.call<bool>(vise::natives::CAMERA::IS_SCREEN_FADING_OUT);
    out.in_mission_or_cutscene = mission_on || cutscene_on || screen_faded;
    if (mission_on) {
        uint32_t mnode = 0u;
        if (const auto fs = vise::story::flow_status(host_);
            fs.has_value() && fs->node != 0u &&
            (fs->status == vise::story::FlowStatus::running || fs->status == vise::story::FlowStatus::queued)) {
            mnode = fs->node;
        } else if (const auto nodes = vise::story::active_nodes(host_);
                   nodes.has_value() && !nodes->empty()) {
            for (const uint32_t n : *nodes) {
                if (const auto* m = vise::story::find(n); m && ((m->id && m->id[0]) || (m->title && m->title[0]))) {
                    mnode = n;
                    break;
                }
            }
            if (mnode == 0u)
                mnode = nodes->front();
        }
        if (mnode != 0u) {
            out.active_mission_node = mnode;
            if (const auto* m = vise::story::find(mnode)) {
                if (m->id)
                    out.active_mission_id = m->id;
                if (m->title)
                    out.active_mission_title = m->title;
            }
        }
    }

    // Law, pursuit, and witness telemetry
    const vise::game::Law law(inv);
    out.law_pursuers = static_cast<int32_t>(law.num_law_pursuers(ped.handle()));
    out.law_incident_active = law.is_law_incident_active(ped.handle());
    out.witnesses_active = law.are_witnesses_active(ped.handle());

    // Player vehicle / jacking state
    const auto player_veh = player.current_vehicle(false);
    out.player_in_vehicle =
        inv.call<bool>(vise::natives::PED::IS_PED_IN_ANY_VEHICLE, ped.handle(), false, false, false) ||
        player_veh.valid();
    out.player_jacking = inv.call<bool>(vise::natives::PED::IS_PED_JACKING, ped.handle());

    // Note: MAP::_GET_ALL_ZONES_OF_TYPE_AT_COORD faults reading 0x1C on 1.0.2.1 when called
    // with a C++ stack buffer. Hoodwink attributes all 108 Leonida POIs + 10 regions directly
    // from player_pos coordinates in world_events.cpp with zero native risk.

    // Save reload detection via story save write count or huge teleport + backward clock jump
    bool reload_this_tick = false;
    if (const auto swc = vise::story::save_write_count(host_); swc.has_value()) {
        const uint32_t cur_swc = static_cast<uint32_t>(*swc & 0xFFFFFFFFull);
        if (!save_count_initialized_) {
            save_count_initialized_ = true;
            last_save_write_count_ = cur_swc;
        } else {
            if (cur_swc < last_save_write_count_) {
                reload_this_tick = true;
            }
            last_save_write_count_ = cur_swc;
        }
    }

    // Clock tracking with safe midnight rollover & save-reload re-anchoring
    const int32_t hh = std::clamp(clk.hours(), 0, 23);
    const int32_t mm = std::clamp(clk.minutes(), 0, 59);
    out.is_night_time = clk.is_night_time();

    constexpr float kReloadTeleportDistSq = 1200.0f * 1200.0f;
    const bool big_teleport =
        has_last_pos_ && (out.player_pos.dist_sq(last_player_pos_) > kReloadTeleportDistSq);

    if (!clock_initialized_) {
        clock_initialized_ = true;
        last_clock_hour_ = hh;
        last_clock_minute_ = mm;
        accumulated_game_minutes_ = static_cast<double>(hh * 60 + mm);
    } else {
        const int32_t prev_tod = last_clock_hour_ * 60 + last_clock_minute_;
        const int32_t curr_tod = hh * 60 + mm;
        int32_t delta_min = curr_tod - prev_tod;

        if (big_teleport && delta_min < -120) {
            reload_this_tick = true;
        }

        if (reload_this_tick) {
            save_reload_detected_ = true;
            last_clock_hour_ = hh;
            last_clock_minute_ = mm;
        } else {
            if (delta_min < 0) {
                // Only treat negative delta as genuine midnight rollover (20:xx..23:xx -> 00:xx..04:xx).
                if (last_clock_hour_ >= 20 && hh <= 4) {
                    delta_min += 1440;
                } else {
                    if (delta_min < -120) {
                        save_reload_detected_ = true;
                    }
                    delta_min = 0;
                }
            }
            accumulated_game_minutes_ += static_cast<double>(delta_min);
            last_clock_hour_ = hh;
            last_clock_minute_ = mm;
        }
    }
    out.game_minutes = accumulated_game_minutes_;
    last_player_pos_ = out.player_pos;
    has_last_pos_ = true;

    // Weather state (binary-verified 1.0.2.1 JOAAT32 hashes)
    const vise::game::World world(inv);
    if (const auto ws = world.weather_state(); ws.has_value()) {
        out.weather_hash = (ws->blend >= 0.5f) ? ws->next_hash : ws->prev_hash;
    }

    // Explosions & active fires around player:
    // Fast 1-call gate with DontCare, then verify against destructive ExplosionTag allowlist
    // so water hydrants, fire extinguishers, smoke grenades, and flares never false-trigger!
    const vise::game::Fire fire(inv);
    const float exp_r = cfg.world.explosion_scan_radius_m;
    if (fire.is_explosion_in_sphere(vise::game::ExplosionTag::DontCare, pcoords, exp_r)) {
        for (const auto tag : kDestructiveExplosionTags) {
            if (fire.is_explosion_in_sphere(tag, pcoords, exp_r)) {
                out.explosion_near_player = true;
                break;
            }
        }
    }
    out.fires_near_player = inv.call<int32_t>(
        vise::natives::FIRE::GET_NUMBER_OF_FIRES_IN_RANGE, pcoords, exp_r);

    // Cash wallet snapshot from BuckMe adapter (for robbery cash-gain correlation)
    out.wallet_cash_usd = bank.wallet_balance();
    out.wallet_valid = bank.wallet_valid();

    // Full vehicle pool scan (capped at 1024 handles, distance-filtered to vehicle_scan_radius_m)
    // so nearby tankers/armored vans are never dropped behind distant parked cars!
    const float max_dist_sq = cfg.world.vehicle_scan_radius_m * cfg.world.vehicle_scan_radius_m;

    if (const auto count_opt = vise::pools::snapshot(host_, vise::pools::Kind::vehicle);
        count_opt.has_value() && *count_opt > 0) {
        const int32_t limit = std::min(*count_opt, 1024);
        out.nearby_vehicles.reserve(static_cast<size_t>(std::min(limit, 64)));

        for (int32_t i = 0; i < limit; ++i) {
            const auto vh_opt = vise::pools::snapshot_at(host_, vise::pools::Kind::vehicle, i);
            if (!vh_opt.has_value() || !vh_opt->valid())
                continue;

            const vise::game::Vehicle veh(inv, *vh_opt);
            if (!veh.exists())
                continue;

            const auto vc = veh.coords(false);
            const Vec3 vp{vc.x, vc.y, vc.z};
            if (vp.dist_sq(out.player_pos) > max_dist_sq)
                continue;

            ObservedVehicle ov;
            ov.handle_id = vh_opt->lo ^ (vh_opt->hi * 0x9E3779B97F4A7C15ull);
            ov.model_hash = veh.model_hash(); // Full 64-bit GTA VI 1.0.2.1 MM3-64 hash
            ov.pos = vp;
            ov.health = veh.health();
            ov.is_dead = veh.is_entity_dead();
            ov.is_on_fire = inv.call<bool>(vise::natives::FIRE::IS_ENTITY_ON_FIRE, *vh_opt);
            ov.engine_health = veh.engine_health(); // Normalized GTA VI 1.0.2.1 [0..1]
            ov.is_driveable = inv.call<bool>(vise::natives::VEHICLE::IS_VEHICLE_DRIVEABLE, *vh_opt, false);

            // Check true driver seat (-1) only (never treat passenger seats as player_driving).
            const auto drv = inv.call<vise::NativeHandle>(
                vise::natives::VEHICLE::GET_PED_IN_VEHICLE_SEAT, *vh_opt, static_cast<int32_t>(-1), false);
            ov.player_driving = drv.valid() && vise::game::handles_equal(drv, ped.handle());
            ov.had_npc_driver = drv.valid() && !ov.player_driving;
            ov.player_jacking = out.player_jacking &&
                                (player_veh.valid() && vise::game::handles_equal(player_veh.handle(), *vh_opt));

            out.nearby_vehicles.push_back(ov);
        }
        // If player is mid-jacking without current_vehicle populated yet, attribute ONLY the
        // single closest vehicle within 4.5m so nearby parked corporate vans aren't false-flagged!
        if (out.player_jacking && !player_veh.valid() && !out.nearby_vehicles.empty()) {
            size_t closest_i = out.nearby_vehicles.size();
            float best_d2 = 4.5f * 4.5f;
            for (size_t vi = 0; vi < out.nearby_vehicles.size(); ++vi) {
                const float d2 = out.nearby_vehicles[vi].pos.dist_sq(out.player_pos);
                if (d2 < best_d2) {
                    best_d2 = d2;
                    closest_i = vi;
                }
            }
            if (closest_i < out.nearby_vehicles.size()) {
                out.nearby_vehicles[closest_i].player_jacking = true;
            }
        }
    }

    // Bounded ped pool scan (capped at 512 handles, 75m radius) using strictly binary-verified
    // 1.0.2.1 natives so gang hideout raids, turf gunfights, and commercial shootouts move markets
    // even when no explosions or vehicle wrecks occur!
    constexpr float kPedScanRadiusM = 75.0f;
    constexpr float kPedScanRadiusSq = kPedScanRadiusM * kPedScanRadiusM;
    constexpr uint32_t kWeaponUnarmedHash = 0xA2719263u;
    if (const auto ped_count_opt = vise::pools::snapshot(host_, vise::pools::Kind::ped);
        ped_count_opt.has_value() && *ped_count_opt > 0) {
        const vise::game::Weapon weapon_api(inv);
        const int32_t plimit = std::min(*ped_count_opt, 512);
        out.nearby_peds.reserve(static_cast<size_t>(std::min(plimit, 64)));

        for (int32_t i = 0; i < plimit; ++i) {
            const auto ph_opt = vise::pools::snapshot_at(host_, vise::pools::Kind::ped, i);
            if (!ph_opt.has_value() || !ph_opt->valid())
                continue;
            if (vise::game::handles_equal(*ph_opt, ped.handle()))
                continue;

            const vise::game::Entity p_ent(inv, *ph_opt);
            if (!p_ent.exists())
                continue;

            const auto pc = p_ent.coords(false);
            const Vec3 pp{pc.x, pc.y, pc.z};
            if (pp.dist_sq(out.player_pos) > kPedScanRadiusSq)
                continue;

            ObservedPed op;
            op.handle_id = ph_opt->lo ^ (ph_opt->hi * 0x9E3779B97F4A7C15ull);
            op.pos = pp;
            op.is_dead = p_ent.is_entity_dead();
            op.health = p_ent.health();
            if (!op.is_dead && op.health > 0) {
                op.is_shooting = inv.call<bool>(vise::natives::PED::IS_PED_SHOOTING, *ph_opt);
                if (op.is_shooting) {
                    op.is_armed = true;
                } else if (const auto w = weapon_api.current_weapon(*ph_opt); w.has_value()) {
                    op.is_armed = (*w != 0u && *w != kWeaponUnarmedHash);
                }
            }
            out.nearby_peds.push_back(op);
        }
    }

    return true;
}

bool ViseWorldBridge::apply_fib_wanted_stars(int32_t min_stars) noexcept
{
    if (!host_ || !host_.has_natives())
        return false;
    vise::game::NativeInvoker inv(host_);
    const auto player = vise::game::Player::local(inv);
    if (player.wanted_level() < min_stars) {
        return player.set_wanted_level(min_stars);
    }
    return false;
}

void ViseWorldBridge::clear_target_blip() noexcept
{
    if (!has_target_blip_)
        return;
    if (host_ && host_.has_natives()) {
        vise::game::NativeInvoker inv(host_);
        const vise::game::Map map(inv);
        int32_t blip = static_cast<int32_t>(static_cast<uint32_t>(target_blip_lo_));
        if (blip != 0 && map.does_blip_exist(blip)) {
            (void)map.remove_blip(blip);
        }
    }
    target_blip_lo_ = 0u;
    target_blip_hi_ = 0u;
    has_target_blip_ = false;
    active_target_label_.clear();
    active_target_symbol_.clear();
}

bool ViseWorldBridge::check_target_arrival(const Vec3& player_pos) noexcept
{
    if (!has_target_blip_)
        return false;
    if (player_pos.dist_sq_2d(active_target_pos_) <= 40.0f * 40.0f) {
        clear_target_blip();
        return true;
    }
    return false;
}

bool ViseWorldBridge::set_target_waypoint(const TargetWaypointRequest& req)
{
    if (!host_ || !host_.has_natives())
        return false;
    if (!std::isfinite(req.pos.x) || !std::isfinite(req.pos.y) || !std::isfinite(req.pos.z))
        return false;

    clear_target_blip();

    vise::game::NativeInvoker inv(host_);
    const vise::game::Map map(inv);
    const vise::Vec3 vpos{req.pos.x, req.pos.y, req.pos.z};

    // Use the standard player waypoint so GPS uses the player's normal waypoint
    // color/route and clears naturally on arrival without stealing controls.
    return map.set_new_waypoint_at_coord(vpos, 0);
}

void ViseWorldBridge::dispatch_fib_escalation(const FibEscalationEvent& ev,
                                              const EngineConfig& cfg)
{
    if (!host_ || !host_.has_natives() || ev.kind == FibEscalationKind::None)
        return;

    vise::game::NativeInvoker inv(host_);
    const uint32_t broker_contact = joaat32_lower("hoodwink_desk");
    const uint32_t fib_contact = joaat32_lower("fib_financial_crimes");
    const std::string sym = ev.symbol.empty() ? "LEONIDA" : ev.symbol;
    const int heat_pct = std::clamp(static_cast<int>(std::lround(ev.heat)), 0, 100);

    switch (ev.kind) {
    case FibEscalationKind::WatchlistSms: {
        if (!cfg.insider.fib_sms_and_calls_enabled)
            break;
        char body[240];
        std::snprintf(
            body, sizeof(body),
            "Unusual $%s timing flagged (FIB %d%%). Cool off or rotate tickers before a federal audit.",
            sym.c_str(), heat_pct);
        const std::string clean = sanitize_utf8_capped(body, 220u);
        if (const auto mid = vise::phone::sms_send(
                host_, broker_contact, clean.c_str(), vise::phone::sms_incoming, 0u);
            mid.has_value() && *mid != 0u) {
            (void)vise::phone::sms_set_replies(
                host_, broker_contact, "Laying low|Retain fixer|Lose my number");
            fib_sms_replies_armed_ = true;
            (void)vise::phone::play_sound(host_, vise::phone::sound_notification);
            (void)inv.invoke_void(vise::natives::PAD::SET_CONTROL_SHAKE,
                                  int32_t{0}, int32_t{130}, int32_t{100});
        }
        break;
    }

    case FibEscalationKind::ScrutinyCall: {
        if (!cfg.insider.fib_sms_and_calls_enabled)
            break;
        // Clear any prior ringing/armed call before starting a new one so calls never stack.
        if (fib_call_active_) {
            end_active_fib_call(vise::phone::end_dismiss);
        }

        char status_buf[64];
        std::snprintf(status_buf, sizeof(status_buf), "AUDIT: $%s (%d%% HEAT)", sym.c_str(), heat_pct);
        const auto cid = vise::phone::incoming_call(
            host_, fib_contact, "FIB Financial Crimes", status_buf, 0u);

        fib_call_active_ = cid.has_value() && *cid != 0u;
        fib_call_answered_ = false;
        fib_call_line2_shown_ = false;
        fib_call_sms_sent_ = false;
        fib_call_elapsed_ = 0.0;
        fib_call_talk_elapsed_ = 0.0;
        fib_call_symbol_ = sym;
        fib_call_heat_pct_ = heat_pct;
#ifdef _WIN32
        prev_key_up_ = (GetAsyncKeyState(VK_UP) & 0x8000) != 0;
        prev_key_enter_ = (GetAsyncKeyState(VK_RETURN) & 0x8000) != 0;
        prev_key_down_ = (GetAsyncKeyState(VK_DOWN) & 0x8000) != 0;
        prev_key_back_ = (GetAsyncKeyState(VK_BACK) & 0x8000) != 0;
#endif

        if (fib_call_active_) {
            (void)vise::ui::show_hint(
                host_,
                "FIB Financial Crimes",
                "Incoming call - Up / A to Answer, Down / B to Decline",
                5.0f);
        } else {
            // If native phone call could not start, deliver the warning SMS immediately.
            char sms_buf[240];
            std::snprintf(
                sms_buf, sizeof(sms_buf),
                "FIB MARKET SURVEILLANCE: Your $%s derivatives activity is under active scrutiny (Heat %d%%). Spread penalties active.",
                sym.c_str(), heat_pct);
            const std::string clean = sanitize_utf8_capped(sms_buf, 220u);
            (void)vise::phone::sms_send(host_, fib_contact, clean.c_str(), vise::phone::sms_incoming, 0u);
            (void)vise::phone::play_sound(host_, vise::phone::sound_notification);
            fib_call_sms_sent_ = true;
        }
        (void)inv.invoke_void(vise::natives::PAD::SET_CONTROL_SHAKE,
                              int32_t{0}, int32_t{220}, int32_t{160});
        break;
    }

    case FibEscalationKind::RaidSwat: {
        if (cfg.insider.fib_heat_wanted_enabled) {
            const int32_t stars = std::clamp(ev.wanted_stars, 1, 6);
            (void)apply_fib_wanted_stars(stars);

            const auto player = vise::game::Player::local(inv);
            const auto ped = player.ped();
            if (ped.valid() && ped.exists()) {
                const auto pcoords = ped.coords(false);
                const auto fwd = ped.forward();
                vise::Vec3 spawn_pos{
                    pcoords.x + fwd.x * 65.0f,
                    pcoords.y + fwd.y * 65.0f,
                    pcoords.z,
                };
                const vise::game::Pathfind pathfind(inv);
                if (const auto road = pathfind.closest_vehicle_node(spawn_pos, 1); road.has_value()) {
                    spawn_pos = road->pos;
                }
                const vise::game::Law law(inv);
                (void)law.request_police_spawn_at_coords(
                    spawn_pos, pcoords, vise::game::DispatchType::SwatAutomobile, ped.handle(), 0, false);

                const auto veh = player.current_vehicle(false);
                if (veh.valid()) {
                    const vise::game::AudioScene audio_scene(inv);
                    (void)audio_scene.queue_law_report_vehicle_on_street(
                        veh.handle(), ped.handle(), "CRIME_REPORT_FELONY");
                }
            }
        }
        if (cfg.insider.fib_sms_and_calls_enabled) {
            char sms_buf[240];
            std::snprintf(
                sms_buf, sizeof(sms_buf),
                "FIB WARRANT ACTIVE: Financial Crimes Task Force dispatched regarding $%s insider trades.",
                sym.c_str());
            const std::string clean = sanitize_utf8_capped(sms_buf, 220u);
            (void)vise::phone::sms_send(host_, fib_contact, clean.c_str(), vise::phone::sms_incoming, 0u);
            (void)vise::phone::play_sound(host_, vise::phone::sound_notification);
        }
        (void)inv.invoke_void(vise::natives::PAD::SET_CONTROL_SHAKE,
                              int32_t{0}, int32_t{320}, int32_t{220});
        break;
    }

    case FibEscalationKind::DisgorgementFine: {
        if (cfg.insider.fib_sms_and_calls_enabled) {
            char sms_buf[240];
            std::snprintf(
                sms_buf, sizeof(sms_buf),
                "FIB ASSET SEIZURE: $%.0f disgorgement fine debited from BuckMe account over insider $%s trades.",
                std::max(0.0, ev.fine_usd), sym.c_str());
            const std::string clean = sanitize_utf8_capped(sms_buf, 220u);
            (void)vise::phone::sms_send(host_, fib_contact, clean.c_str(), vise::phone::sms_incoming, 0u);
            (void)vise::phone::play_sound(host_, vise::phone::sound_notification);
        }
        (void)inv.invoke_void(vise::natives::PAD::SET_CONTROL_SHAKE,
                              int32_t{0}, int32_t{190}, int32_t{150});
        break;
    }

    case FibEscalationKind::None:
        break;
    }
}

void ViseWorldBridge::end_active_fib_call(uint32_t reason, bool send_missed_sms) noexcept
{
    if (host_ && host_.has_natives()) {
        (void)vise::phone::end_call(host_, reason);
        if (reason == vise::phone::end_hangup || reason == vise::phone::end_decline) {
            (void)vise::phone::play_sound(host_, vise::phone::sound_hangup);
        }
    }

    // Belt-and-suspenders: also clear any armed UiCallScreen override via native GameUI v1.
    vise_gameui_api_v1 api{};
    if (query_gameui_api(api)) {
        const size_t need = offsetof(vise_gameui_api_v1, phone_call_end) + sizeof(api.phone_call_end);
        if (api.size >= need && api.phone_call_end) {
            (void)api.phone_call_end(api.ctx, 0u);
        }
    }

    if (send_missed_sms && fib_call_active_ && !fib_call_sms_sent_ && host_ && host_.has_natives()) {
        const uint32_t fib_contact = joaat32_lower("fib_financial_crimes");
        const std::string sym = fib_call_symbol_.empty() ? "LEONIDA" : fib_call_symbol_;
        char sms_buf[240];
        if (fib_call_answered_) {
            std::snprintf(
                sms_buf, sizeof(sms_buf),
                "FIB NOTICE: $%s derivatives under formal scrutiny (Heat %d%%). Extra brokerage spread active.",
                sym.c_str(), fib_call_heat_pct_);
        } else {
            std::snprintf(
                sms_buf, sizeof(sms_buf),
                "MISSED CALL - FIB Financial Crimes: Your $%s derivatives activity is under scrutiny (Heat %d%%). Spread penalties active.",
                sym.c_str(), fib_call_heat_pct_);
        }
        const std::string clean = sanitize_utf8_capped(sms_buf, 220u);
        (void)vise::phone::sms_send(host_, fib_contact, clean.c_str(), vise::phone::sms_incoming, 0u);
        fib_call_sms_sent_ = true;
    }

    fib_call_active_ = false;
    fib_call_answered_ = false;
    fib_call_line2_shown_ = false;
    fib_call_elapsed_ = 0.0;
    fib_call_talk_elapsed_ = 0.0;
}

void ViseWorldBridge::tick_fib_call(double dt_seconds, bool overlay_open) noexcept
{
    if (!fib_call_active_)
        return;
    if (!host_ || !host_.has_natives()) {
        fib_call_active_ = false;
        return;
    }

    const double dt = (dt_seconds > 0.0 && dt_seconds < 2.0) ? dt_seconds : 0.016;
    fib_call_elapsed_ += dt;

    // Sync with VISE's internal call state machine in case it was answered or ended externally.
    if (const auto st = vise::phone::call_state(host_, vise::phone::call_action_poll); st.has_value()) {
        if (st->phase == vise::phone::call_idle || st->phase == vise::phone::call_ended) {
            end_active_fib_call(vise::phone::end_dismiss);
            return;
        }
        if (!fib_call_answered_ && st->phase == vise::phone::call_active) {
            fib_call_answered_ = true;
            fib_call_talk_elapsed_ = 0.0;
        }
    }

    vise::game::NativeInvoker inv(host_);
    auto pad_just_pressed = [&](uint32_t hash) -> bool {
        return inv.try_call<bool>(vise::natives::PAD::IS_CONTROL_JUST_PRESSED, int32_t{0}, hash).value_or(false);
    };

    bool key_up_edge = false;
    bool key_enter_edge = false;
    bool key_down_edge = false;
    bool key_back_edge = false;
#ifdef _WIN32
    DWORD fg_pid = 0;
    const HWND fg = GetForegroundWindow();
    if (fg) GetWindowThreadProcessId(fg, &fg_pid);
    const bool focused = (fg != nullptr && fg_pid == GetCurrentProcessId());
    const bool ku = focused && ((GetAsyncKeyState(VK_UP) & 0x8000) != 0);
    const bool ke = focused && ((GetAsyncKeyState(VK_RETURN) & 0x8000) != 0);
    const bool kd = focused && ((GetAsyncKeyState(VK_DOWN) & 0x8000) != 0);
    const bool kb = focused && ((GetAsyncKeyState(VK_BACK) & 0x8000) != 0);
    key_up_edge = ku && !prev_key_up_;
    key_enter_edge = ke && !prev_key_enter_;
    key_down_edge = kd && !prev_key_down_;
    key_back_edge = kb && !prev_key_back_;
    prev_key_up_ = ku;
    prev_key_enter_ = ke;
    prev_key_down_ = kd;
    prev_key_back_ = kb;
#endif

    const std::string sym = fib_call_symbol_.empty() ? "LEONIDA" : fib_call_symbol_;

    if (!fib_call_answered_) {
        // Read Answer/Decline edges BEFORE disabling INPUT_PHONE so disabled control never swallows them!
        if (!overlay_open && fib_call_elapsed_ >= 0.45) {
            const bool want_answer =
                pad_just_pressed(0x4CF871D0u) || // INPUT_PHONE (D-Pad Up / Up)
                pad_just_pressed(0x911CB09Eu) || // Frontend Up
                pad_just_pressed(0x0DC15ADDu) || // Cellphone Up
                pad_just_pressed(0x6319DB71u) || // Menu Up
                pad_just_pressed(0x43DBF61Fu) || // Frontend Accept (A / Cross)
                pad_just_pressed(0x37933367u) || // Cellphone Select
                pad_just_pressed(0xC7B5340Au) || // Accept Alt
                key_up_edge || key_enter_edge;

            const bool want_decline =
                pad_just_pressed(0x4403F97Fu) || // Frontend Down
                pad_just_pressed(0xB1DA5574u) || // Cellphone Down
                pad_just_pressed(0x05CA7C52u) || // Menu Down
                pad_just_pressed(0x308588E6u) || // Frontend Cancel (B / Circle)
                pad_just_pressed(0x22A3B800u) || // Cellphone Cancel
                pad_just_pressed(0x156F7119u) || // Alternate Cancel
                key_down_edge || key_back_edge;

            if (want_answer) {
                (void)vise::phone::call_state(host_, vise::phone::call_action_answer);
                (void)vise::phone::play_sound(host_, vise::phone::sound_notification);
                fib_call_answered_ = true;
                fib_call_talk_elapsed_ = 0.0;
                fib_call_line2_shown_ = false;

                char sub1[220];
                std::snprintf(
                    sub1, sizeof(sub1),
                    "FIB Agent: We flagged your $%s options right before that incident. Spreads are widened - watch your step.",
                    sym.c_str());
                (void)vise::subtitle::show(host_, sub1, 4200);
                return;
            }
            if (want_decline) {
                end_active_fib_call(vise::phone::end_decline);
                return;
            }
        }

        // Prevent D-Pad Up / A / B from opening stock phone or making player jump while answering!
        if (!overlay_open) {
            (void)inv.invoke_void(vise::natives::PAD::DISABLE_CONTROL_ACTION,
                                  int32_t{0}, uint32_t{0x4CF871D0u}, false);
            (void)inv.invoke_void(vise::natives::PAD::DISABLE_CONTROL_ACTION,
                                  int32_t{0}, uint32_t{0xD9D0E1C0u}, false);
            (void)inv.invoke_void(vise::natives::PAD::DISABLE_CONTROL_ACTION,
                                  int32_t{0}, uint32_t{0x8FFC75D6u}, false);
        }

        // Guaranteed auto-timeout after 12 seconds so the call can NEVER ring infinitely!
        if (fib_call_elapsed_ >= 12.0) {
            end_active_fib_call(vise::phone::end_dismiss);
        }
        return;
    }

    // Connected phase: show second warning line at 4.4s, allow early hangup, auto-hangup at 8.6s.
    fib_call_talk_elapsed_ += dt;
    if (!fib_call_line2_shown_ && fib_call_talk_elapsed_ >= 4.4) {
        fib_call_line2_shown_ = true;
        (void)vise::subtitle::show(
            host_,
            "FIB Financial Crimes: Cool it down or we're freezing BuckMe assets and pulling warrants.",
            3800);
    }

    if (!overlay_open && fib_call_talk_elapsed_ >= 0.4) {
        const bool want_hangup =
            pad_just_pressed(0x4403F97Fu) ||
            pad_just_pressed(0xB1DA5574u) ||
            pad_just_pressed(0x308588E6u) ||
            pad_just_pressed(0x22A3B800u) ||
            pad_just_pressed(0x156F7119u) ||
            key_down_edge || key_back_edge;
        if (want_hangup) {
            end_active_fib_call(vise::phone::end_hangup);
            return;
        }
    }

    if (fib_call_talk_elapsed_ >= 8.6) {
        end_active_fib_call(vise::phone::end_hangup);
    }
}

void ViseWorldBridge::play_ui_feedback_cue(const UiFeedbackCue& cue, bool play_sound) noexcept
{
    if (!host_ || !host_.has_natives())
        return;

    const float intensity = std::clamp(cue.intensity, 0.1f, 1.0f);
    vise::game::NativeInvoker inv(host_);

    switch (cue.kind) {
    case UiFeedbackCueKind::Click:
        (void)inv.invoke_void(vise::natives::PAD::SET_CONTROL_SHAKE,
                              int32_t{0}, int32_t{26}, static_cast<int32_t>(48.0f * intensity));
        break;
    case UiFeedbackCueKind::Tab:
        (void)inv.invoke_void(vise::natives::PAD::SET_CONTROL_SHAKE,
                              int32_t{0}, int32_t{36}, static_cast<int32_t>(64.0f * intensity));
        break;
    case UiFeedbackCueKind::FillSuccess:
        if (play_sound)
            (void)vise::phone::play_sound(host_, vise::phone::sound_notification);
        (void)inv.invoke_void(vise::natives::PAD::SET_CONTROL_SHAKE,
                              int32_t{0}, int32_t{110}, static_cast<int32_t>(120.0f * intensity));
        break;
    case UiFeedbackCueKind::FillPayday:
        if (play_sound)
            (void)vise::phone::play_sound(host_, vise::phone::sound_notification);
        (void)inv.invoke_void(vise::natives::PAD::SET_CONTROL_SHAKE,
                              int32_t{0}, int32_t{220}, static_cast<int32_t>(195.0f * intensity));
        break;
    case UiFeedbackCueKind::OrderRejected:
        if (play_sound)
            (void)vise::phone::play_sound(host_, vise::phone::sound_hangup);
        (void)inv.invoke_void(vise::natives::PAD::SET_CONTROL_SHAKE,
                              int32_t{0}, int32_t{160}, static_cast<int32_t>(165.0f * intensity));
        break;
    case UiFeedbackCueKind::BreakingAlert:
        if (play_sound)
            (void)vise::phone::play_sound(host_, vise::phone::sound_notification);
        (void)inv.invoke_void(vise::natives::PAD::SET_CONTROL_SHAKE,
                              int32_t{0}, int32_t{140}, static_cast<int32_t>(140.0f * intensity));
        break;
    case UiFeedbackCueKind::FibSpike:
        if (play_sound)
            (void)vise::phone::play_sound(host_, vise::phone::sound_notification);
        (void)inv.invoke_void(vise::natives::PAD::SET_CONTROL_SHAKE,
                              int32_t{0}, int32_t{240}, static_cast<int32_t>(210.0f * intensity));
        break;
    }
}

void ViseWorldBridge::set_phone_unread_dot(uint32_t app_id, bool has_unread) noexcept
{
    if (app_id == 0u)
        return;
    vise_gameui_api_v1 api{};
    if (!query_gameui_api(api))
        return;
    const size_t need = offsetof(vise_gameui_api_v1, phone_app_dot) + sizeof(api.phone_app_dot);
    if (api.size < need || !api.phone_app_dot)
        return;
    (void)api.phone_app_dot(api.ctx, app_id, has_unread ? 1 : 0);
}

bool ViseWorldBridge::is_native_phone_open() const noexcept
{
    vise_gameui_api_v1 api{};
    if (!query_gameui_api(api))
        return false;

    const size_t need_open = offsetof(vise_gameui_api_v1, phone_is_open) + sizeof(api.phone_is_open);
    if (api.size >= need_open && api.phone_is_open) {
        int32_t open = 0;
        if (api.phone_is_open(api.ctx, &open) == VISE_OK && open != 0)
            return true;
    }

    const size_t need_state = offsetof(vise_gameui_api_v1, phone_screen_state) + sizeof(api.phone_screen_state);
    if (api.size >= need_state && api.phone_screen_state) {
        vise_gameui_phone_state_v1 st{};
        st.size = sizeof(st);
        if (api.phone_screen_state(api.ctx, &st) == VISE_OK && st.home_active != 0u)
            return true;
    }
    return false;
}

namespace {

constexpr int32_t kSmsDigestPresetMinutes[] = {0, 5, 15, 30, 60, 120, 240};
constexpr const char* kSmsDigestPresetLabels[] = {
    "Off",
    "Every 5 min",
    "Every 15 min",
    "Every 30 min",
    "Every 1 hour",
    "Every 2 hours",
    "Every 4 hours",
};
constexpr uint32_t kSmsDigestPresetCount =
    static_cast<uint32_t>(sizeof(kSmsDigestPresetMinutes) / sizeof(kSmsDigestPresetMinutes[0]));

int32_t sms_minutes_to_preset_index(int32_t minutes) noexcept
{
    if (minutes <= 0)
        return 0;
    int32_t best_idx = 1;
    int32_t best_diff = std::abs(minutes - kSmsDigestPresetMinutes[1]);
    for (uint32_t i = 2u; i < kSmsDigestPresetCount; ++i) {
        const int32_t d = std::abs(minutes - kSmsDigestPresetMinutes[i]);
        if (d < best_diff) {
            best_diff = d;
            best_idx = static_cast<int32_t>(i);
        }
    }
    return best_idx;
}

int32_t preset_index_to_sms_minutes(int32_t idx) noexcept
{
    const int32_t clamped = std::clamp(idx, 0, static_cast<int32_t>(kSmsDigestPresetCount) - 1);
    return kSmsDigestPresetMinutes[clamped];
}

std::string format_whole_usd_signed(double amount, bool show_plus)
{
    const bool neg = amount < -0.5;
    const long long whole = static_cast<long long>(std::llround(std::abs(amount)));
    std::string digits = std::to_string(whole);
    std::string grouped;
    grouped.reserve(digits.size() + digits.size() / 3u + 4u);
    if (neg) {
        grouped.push_back('-');
    } else if (show_plus && whole > 0) {
        grouped.push_back('+');
    }
    grouped.push_back('$');
    const size_t n = digits.size();
    for (size_t i = 0; i < n; ++i) {
        if (i > 0 && ((n - i) % 3u) == 0u)
            grouped.push_back(',');
        grouped.push_back(digits[i]);
    }
    return grouped;
}

} // namespace

void ViseWorldBridge::register_native_settings(const EngineConfig& cfg,
                                               bool live_hud_enabled) noexcept
{
    if (settings_registered_)
        return;
    vise_gameui_api_v1 api{};
    if (!query_gameui_api(api))
        return;
    const size_t need =
        offsetof(vise_gameui_api_v1, settings_page_row_poll) + sizeof(api.settings_page_row_poll);
    if (api.size < need ||
        !api.settings_page_create || !api.settings_page_destroy ||
        !api.settings_page_tab_add || !api.settings_page_section_add ||
        !api.settings_page_row_add || !api.settings_page_row_poll) {
        return;
    }

    uint32_t page_id = 0u;
    if (api.settings_page_create(api.ctx, "Hoodwink", &page_id) != VISE_OK || page_id == 0u)
        return;

    uint32_t tab_id = 0u;
    uint32_t section_id = 0u;
    if (api.settings_page_tab_add(api.ctx, page_id, "Market & Alerts", &tab_id) != VISE_OK ||
        tab_id == 0u ||
        api.settings_page_section_add(api.ctx, tab_id, "Hoodwink Options", &section_id) != VISE_OK ||
        section_id == 0u) {
        (void)api.settings_page_destroy(api.ctx, page_id);
        return;
    }

    auto add_bool_row = [&](const char* label, const char* help, bool val, bool def_val) -> uint32_t {
        vise_gameui_settings_row_desc_v1 desc{};
        desc.size = sizeof(desc);
        desc.kind = VISE_SETTINGS_ROW_BOOL;
        desc.label = label;
        desc.help = help;
        desc.int_value = val ? 1 : 0;
        desc.int_min = 0;
        desc.int_max = 1;
        desc.int_step = 1;
        desc.int_default = def_val ? 1 : 0;
        uint32_t rid = 0u;
        if (api.settings_page_row_add(api.ctx, section_id, &desc, &rid) == VISE_OK)
            return rid;
        return 0u;
    };

    const int32_t sms_idx = sms_minutes_to_preset_index(cfg.notifications.sms_digest_interval_minutes);
    {
        vise_gameui_settings_row_desc_v1 desc{};
        desc.size = sizeof(desc);
        desc.kind = VISE_SETTINGS_ROW_LIST;
        desc.label = "Text Update Interval";
        desc.help = "Receive a Hoodwink portfolio and market text message on this schedule, or Off for silence.";
        desc.int_value = sms_idx;
        desc.int_min = 0;
        desc.int_max = static_cast<int32_t>(kSmsDigestPresetCount) - 1;
        desc.int_step = 1;
        desc.int_default = 0;
        desc.options = kSmsDigestPresetLabels;
        desc.option_count = kSmsDigestPresetCount;
        uint32_t rid = 0u;
        if (api.settings_page_row_add(api.ctx, section_id, &desc, &rid) == VISE_OK) {
            row_sms_digest_ = rid;
        }
    }

    settings_page_id_ = page_id;
    row_in_hand_3d_ = add_bool_row(
        "In-Hand 3D Phone Glass",
        "Render Hoodwink directly onto the 3D smartphone screen in your character's hand when opened from the phone.",
        cfg.phone_3d.in_hand_rendering_enabled,
        true);
    row_phone_toasts_ = add_bool_row(
        "Instant Alert Toasts",
        "Show real-time native phone popups for breaking market catalysts and fills.",
        cfg.notifications.native_phone_hud_enabled,
        false);
    row_live_hud_ = add_bool_row(
        "Top-Right HUD Widget",
        "Show the compact breaking-news and open-position card in the top-right corner.",
        live_hud_enabled,
        false);
    row_fib_sms_ = add_bool_row(
        "FIB Texts & Calls",
        "Receive compliance texts and FIB Financial Crimes calls when insider heat climbs.",
        cfg.insider.fib_sms_and_calls_enabled,
        true);
    row_fib_wanted_ = add_bool_row(
        "FIB Wanted Escalation",
        "Escalate GTA wanted stars and SWAT dispatch when FIB insider heat hits raid level.",
        cfg.insider.fib_heat_wanted_enabled,
        false);
    row_social_mirror_ = add_bool_row(
        "Mirror to VISE Social",
        "Mirror breaking Hoodwink headlines into GTA VI's in-game social feed.",
        cfg.notifications.mirror_to_vise_social,
        false);
    row_phone_sound_ = add_bool_row(
        "Phone Sound Cues",
        "Play audio chimes on order fills, rejections, and breaking catalyst alerts.",
        cfg.notifications.play_phone_sound,
        true);

    last_synced_in_hand_3d_ = cfg.phone_3d.in_hand_rendering_enabled ? 1 : 0;
    last_synced_sms_idx_ = sms_idx;
    last_synced_live_hud_ = live_hud_enabled ? 1 : 0;
    last_synced_phone_toasts_ = cfg.notifications.native_phone_hud_enabled ? 1 : 0;
    last_synced_fib_sms_ = cfg.insider.fib_sms_and_calls_enabled ? 1 : 0;
    last_synced_fib_wanted_ = cfg.insider.fib_heat_wanted_enabled ? 1 : 0;
    last_synced_social_mirror_ = cfg.notifications.mirror_to_vise_social ? 1 : 0;
    last_synced_phone_sound_ = cfg.notifications.play_phone_sound ? 1 : 0;
    settings_registered_ = true;
}

void ViseWorldBridge::sync_native_settings(const EngineConfig& cfg,
                                           bool live_hud_enabled) noexcept
{
    if (!settings_registered_)
        return;
    vise_gameui_api_v1 api{};
    if (!query_gameui_api(api))
        return;
    const size_t need =
        offsetof(vise_gameui_api_v1, settings_page_row_set_int) + sizeof(api.settings_page_row_set_int);
    if (api.size < need || !api.settings_page_row_set_int)
        return;

    const int32_t in_hand_v = cfg.phone_3d.in_hand_rendering_enabled ? 1 : 0;
    if (row_in_hand_3d_ != 0u && in_hand_v != last_synced_in_hand_3d_) {
        last_synced_in_hand_3d_ = in_hand_v;
        (void)api.settings_page_row_set_int(api.ctx, row_in_hand_3d_, in_hand_v);
    }
    const int32_t sms_idx = sms_minutes_to_preset_index(cfg.notifications.sms_digest_interval_minutes);
    if (row_sms_digest_ != 0u && sms_idx != last_synced_sms_idx_) {
        last_synced_sms_idx_ = sms_idx;
        (void)api.settings_page_row_set_int(api.ctx, row_sms_digest_, sms_idx);
    }
    const int32_t hud_v = live_hud_enabled ? 1 : 0;
    if (row_live_hud_ != 0u && hud_v != last_synced_live_hud_) {
        last_synced_live_hud_ = hud_v;
        (void)api.settings_page_row_set_int(api.ctx, row_live_hud_, hud_v);
    }
    const int32_t toast_v = cfg.notifications.native_phone_hud_enabled ? 1 : 0;
    if (row_phone_toasts_ != 0u && toast_v != last_synced_phone_toasts_) {
        last_synced_phone_toasts_ = toast_v;
        (void)api.settings_page_row_set_int(api.ctx, row_phone_toasts_, toast_v);
    }
    const int32_t fib_sms_v = cfg.insider.fib_sms_and_calls_enabled ? 1 : 0;
    if (row_fib_sms_ != 0u && fib_sms_v != last_synced_fib_sms_) {
        last_synced_fib_sms_ = fib_sms_v;
        (void)api.settings_page_row_set_int(api.ctx, row_fib_sms_, fib_sms_v);
    }
    const int32_t fib_wanted_v = cfg.insider.fib_heat_wanted_enabled ? 1 : 0;
    if (row_fib_wanted_ != 0u && fib_wanted_v != last_synced_fib_wanted_) {
        last_synced_fib_wanted_ = fib_wanted_v;
        (void)api.settings_page_row_set_int(api.ctx, row_fib_wanted_, fib_wanted_v);
    }
    const int32_t social_v = cfg.notifications.mirror_to_vise_social ? 1 : 0;
    if (row_social_mirror_ != 0u && social_v != last_synced_social_mirror_) {
        last_synced_social_mirror_ = social_v;
        (void)api.settings_page_row_set_int(api.ctx, row_social_mirror_, social_v);
    }
    const int32_t sound_v = cfg.notifications.play_phone_sound ? 1 : 0;
    if (row_phone_sound_ != 0u && sound_v != last_synced_phone_sound_) {
        last_synced_phone_sound_ = sound_v;
        (void)api.settings_page_row_set_int(api.ctx, row_phone_sound_, sound_v);
    }
}

void ViseWorldBridge::unregister_native_settings() noexcept
{
    if (!settings_registered_ || settings_page_id_ == 0u) {
        settings_registered_ = false;
        return;
    }
    vise_gameui_api_v1 api{};
    if (query_gameui_api(api)) {
        const size_t need =
            offsetof(vise_gameui_api_v1, settings_page_destroy) + sizeof(api.settings_page_destroy);
        if (api.size >= need && api.settings_page_destroy) {
            (void)api.settings_page_destroy(api.ctx, settings_page_id_);
        }
    }
    settings_page_id_ = 0u;
    row_in_hand_3d_ = 0u;
    row_sms_digest_ = 0u;
    row_fib_wanted_ = 0u;
    row_fib_sms_ = 0u;
    row_live_hud_ = 0u;
    row_phone_toasts_ = 0u;
    row_social_mirror_ = 0u;
    row_phone_sound_ = 0u;
    last_synced_in_hand_3d_ = -1;
    last_synced_sms_idx_ = -1;
    last_synced_live_hud_ = -1;
    last_synced_phone_toasts_ = -1;
    last_synced_fib_sms_ = -1;
    last_synced_fib_wanted_ = -1;
    last_synced_social_mirror_ = -1;
    last_synced_phone_sound_ = -1;
    settings_registered_ = false;
}

NativeSettingsDelta ViseWorldBridge::poll_native_settings() noexcept
{
    NativeSettingsDelta delta{};
    if (!settings_registered_)
        return delta;

    vise_gameui_api_v1 api{};
    if (!query_gameui_api(api))
        return delta;
    const size_t need =
        offsetof(vise_gameui_api_v1, settings_page_row_poll) + sizeof(api.settings_page_row_poll);
    if (api.size < need || !api.settings_page_row_poll)
        return delta;

    if (row_sms_digest_ != 0u) {
        int32_t iv = 0;
        float fv = 0.0f;
        int32_t changed = 0;
        if (api.settings_page_row_poll(api.ctx, row_sms_digest_, &iv, &fv, &changed) == VISE_OK &&
            changed != 0) {
            last_synced_sms_idx_ = std::clamp(iv, 0, static_cast<int32_t>(kSmsDigestPresetCount) - 1);
            delta.sms_digest_changed = true;
            delta.sms_digest_minutes = preset_index_to_sms_minutes(last_synced_sms_idx_);
        }
    }

    auto poll_bool = [&](uint32_t row_id, bool& out_changed, bool& out_value, int32_t* synced_cache) {
        if (row_id == 0u)
            return;
        int32_t iv = 0;
        float fv = 0.0f;
        int32_t changed = 0;
        if (api.settings_page_row_poll(api.ctx, row_id, &iv, &fv, &changed) == VISE_OK &&
            changed != 0) {
            out_changed = true;
            out_value = (iv != 0);
            if (synced_cache)
                *synced_cache = out_value ? 1 : 0;
        }
    };

    poll_bool(row_in_hand_3d_, delta.in_hand_3d_changed, delta.in_hand_3d_enabled, &last_synced_in_hand_3d_);
    poll_bool(row_fib_wanted_, delta.fib_wanted_changed, delta.fib_wanted_enabled, &last_synced_fib_wanted_);
    poll_bool(row_fib_sms_, delta.fib_sms_changed, delta.fib_sms_enabled, &last_synced_fib_sms_);
    poll_bool(row_live_hud_, delta.live_hud_changed, delta.live_hud_enabled, &last_synced_live_hud_);
    poll_bool(row_phone_toasts_, delta.phone_toasts_changed, delta.phone_toasts_enabled, &last_synced_phone_toasts_);
    poll_bool(row_social_mirror_, delta.social_mirror_changed, delta.social_mirror_enabled, &last_synced_social_mirror_);
    poll_bool(row_phone_sound_, delta.phone_sound_changed, delta.phone_sound_enabled, &last_synced_phone_sound_);
    return delta;
}

int32_t ViseWorldBridge::poll_fib_sms_reply() noexcept
{
    if (!fib_sms_replies_armed_ || !host_ || !host_.has_natives())
        return -1;
    const uint32_t broker_contact = joaat32_lower("hoodwink_desk");
    const auto rep = vise::phone::sms_poll_reply(host_, broker_contact);
    if (rep.has_value() && rep->reply >= 0) {
        fib_sms_replies_armed_ = false;
        return rep->reply;
    }
    return -1;
}

void ViseWorldBridge::send_broker_sms_reply_ack(const std::string& body) noexcept
{
    if (!host_ || !host_.has_natives() || body.empty())
        return;
    const uint32_t broker_contact = joaat32_lower("hoodwink_desk");
    const std::string clean = sanitize_utf8_capped(body, 220u);
    (void)vise::phone::sms_send(host_, broker_contact, clean.c_str(), vise::phone::sms_incoming, 0u);
    (void)vise::phone::play_sound(host_, vise::phone::sound_notification);
}

bool ViseWorldBridge::consume_protagonist_swapped() noexcept
{
    const bool v = protagonist_swapped_;
    protagonist_swapped_ = false;
    return v;
}

bool ViseWorldBridge::consume_save_reload_detected() noexcept
{
    const bool detected = save_reload_detected_;
    save_reload_detected_ = false;
    return detected;
}

void ViseWorldBridge::set_focused_blur(bool want, bool game_menu_open) noexcept
{
    // Verified 1.0.2.1 pause depth/blur effect (HUD_PauseMenu in TC_mods_APFX.xml,
    // also used by VISE's own ui_kit_game.luau).
    constexpr uint32_t kHudPauseMenuFx = 0xF4089660u;

    if (game_menu_open) {
        // Never turn off GTA VI's own pause menu blur if the user opened Pause.
        blur_active_ = false;
        return;
    }

    if (want == blur_active_)
        return;

    if (!host_ || !host_.has_natives()) {
        blur_active_ = false;
        return;
    }

    vise::game::NativeInvoker inv(host_);
    const bool is_playing = inv.try_call<bool>(
        vise::natives::GRAPHICS::_IS_ANIMPOSTFX_STACKHASH_PLAYING,
        kHudPauseMenuFx).value_or(false);

    if (want && !is_playing) {
        (void)inv.invoke_void(vise::natives::GRAPHICS::_PLAY_ANIMPOSTFX_STACKHASH, kHudPauseMenuFx);
    } else if (!want && is_playing) {
        (void)inv.invoke_void(vise::natives::GRAPHICS::_STOP_ANIMPOSTFX_STACKHASH, kHudPauseMenuFx);
    }
    blur_active_ = want;
}

// ============================================================================
// ViseNotificationBridge
// ============================================================================

namespace {

// Safety buffer added on top of VISE::_PHONE_NOTIFY duration_ms so the active banner
// fully expires in VISE's NOTIFY_TICK and finishes sliding out of GTA VI's UI
// PhoneNotifications.List (0x82EA56E5) before another banner can ever be appended.
constexpr double kBannerClearSafetySec = 1.5;

// Maximum time an urgent queued alert can wait behind an active banner before being dropped.
constexpr double kUrgentAlertMaxAgeSec = 20.0;

// Cross-ticker body deduplication window (e.g., multi-ticker pursuit/storm/fire cascades).
constexpr double kSharedBodyDedupSec = 45.0;

// Social mirror deduplication window.
constexpr double kSocialMirrorDedupSec = 180.0;

// Prune dedup maps past this age so memory stays strictly bounded over long sessions.
constexpr double kDedupCacheRetentionSec = 300.0;

std::string make_exact_key(FeedCategory cat,
                           std::string_view symbol,
                           std::string_view title,
                           std::string_view body)
{
    std::string k;
    k.reserve(symbol.size() + title.size() + body.size() + 12u);
    k += std::to_string(static_cast<int>(cat));
    k.push_back('|');
    k.append(symbol);
    k.push_back('|');
    k.append(title);
    k.push_back('|');
    k.append(body);
    return k;
}

std::string make_cat_sym_key(FeedCategory cat, std::string_view symbol)
{
    std::string k;
    k.reserve(symbol.size() + 8u);
    k += std::to_string(static_cast<int>(cat));
    k.push_back('|');
    k.append(symbol);
    return k;
}

bool uses_shared_body_dedup(FeedCategory cat) noexcept
{
    return cat == FeedCategory::Breaking ||
           cat == FeedCategory::RivalMove ||
           cat == FeedCategory::SupplyChain;
}

void prune_timestamp_map(std::unordered_map<std::string, double>& m, double real_seconds)
{
    for (auto it = m.begin(); it != m.end();) {
        if ((real_seconds - it->second) > kDedupCacheRetentionSec) {
            it = m.erase(it);
        } else {
            ++it;
        }
    }
}

} // namespace

uint32_t ViseNotificationBridge::clamped_banner_duration_ms(const NotificationsConfig& cfg) noexcept
{
    return std::clamp<uint32_t>(cfg.duration_ms, 1800u, 3800u);
}

double ViseNotificationBridge::min_non_overlapping_gap_sec(const NotificationsConfig& cfg) noexcept
{
    const double dur_sec = static_cast<double>(clamped_banner_duration_ms(cfg)) / 1000.0;
    return std::max(cfg.min_interval_real_seconds, dur_sec + kBannerClearSafetySec);
}

double ViseNotificationBridge::category_dedup_window_sec(FeedCategory cat) noexcept
{
    switch (cat) {
    case FeedCategory::FibWatch: return 90.0;
    case FeedCategory::Recovery: return 90.0;
    case FeedCategory::Breaking: return 45.0;
    case FeedCategory::RivalMove:
    case FeedCategory::SupplyChain: return 45.0;
    case FeedCategory::UnusualFlow: return 30.0;
    case FeedCategory::TradeFill: return 0.0; // Distinct trade fills allowed; identical fills caught by exact dedup.
    case FeedCategory::Market: return 0.0;
    }
    return 0.0;
}

double ViseNotificationBridge::exact_dedup_window_sec(FeedCategory cat) noexcept
{
    if (cat == FeedCategory::TradeFill)
        return 15.0;
    return 180.0;
}

void ViseNotificationBridge::sync_baseline(const std::vector<HudAlert>& alerts,
                                           const std::vector<FeedPost>& feed) noexcept
{
    for (const auto& a : alerts)
        last_alert_id_ = std::max(last_alert_id_, a.id);
    for (const auto& p : feed)
        last_social_post_id_ = std::max(last_social_post_id_, p.id);
}

void ViseNotificationBridge::sync_baseline(const InsiderEngine& insider) noexcept
{
    for (const auto& a : insider.hud_alerts())
        last_alert_id_ = std::max(last_alert_id_, a.id);
    for (const auto& p : insider.feed())
        last_social_post_id_ = std::max(last_social_post_id_, p.id);
}

bool ViseNotificationBridge::should_notify(FeedCategory cat,
                                           const NotificationsConfig& cfg) const noexcept
{
    switch (cat) {
    case FeedCategory::Breaking: return cfg.notify_breaking;
    case FeedCategory::RivalMove:
    case FeedCategory::SupplyChain: return cfg.notify_rival_and_supply;
    case FeedCategory::UnusualFlow: return cfg.notify_unusual_flow;
    case FeedCategory::Recovery: return cfg.notify_recovery;
    case FeedCategory::FibWatch: return cfg.notify_fib_watch;
    case FeedCategory::TradeFill: return cfg.notify_trade_fills;
    case FeedCategory::Market: return false;
    }
    return false;
}

ViseNotificationBridge::FormattedBanner ViseNotificationBridge::format_banner(const HudAlert& alert)
{
    const char* sender_raw = "Hoodwink";
    uint32_t contact_hash = joaat32_lower("hoodwink_desk");
    const char* tag_raw = "HOODWINK";
    switch (alert.category) {
    case FeedCategory::Breaking:
        sender_raw = "Weazel";
        contact_hash = joaat32_lower("weazel_alerts");
        tag_raw = "ALERT";
        break;
    case FeedCategory::FibWatch:
        sender_raw = "FIB Watch";
        contact_hash = joaat32_lower("fib_market_watch");
        tag_raw = "FIB";
        break;
    case FeedCategory::UnusualFlow:
        sender_raw = "Options Flow";
        contact_hash = joaat32_lower("vice_options_flow");
        tag_raw = "FLOW";
        break;
    case FeedCategory::Recovery:
        sender_raw = "Leonida Wire";
        contact_hash = joaat32_lower("leonida_wire");
        tag_raw = "REBOUND";
        break;
    case FeedCategory::TradeFill:
        sender_raw = "Hoodwink";
        contact_hash = joaat32_lower("hoodwink_desk");
        tag_raw = "FILLED";
        break;
    default:
        break;
    }

    FormattedBanner out;
    out.contact_hash = contact_hash;
    out.sender = sanitize_utf8_capped(sender_raw, 24u);
    std::string raw_title = std::string(tag_raw);
    if (!alert.symbol.empty()) {
        raw_title += " $" + alert.symbol;
    }
    out.title = sanitize_utf8_capped(raw_title, 22u);
    out.body = compact_phone_body(alert.message, 60u);
    return out;
}

bool ViseNotificationBridge::is_duplicate_banner(const HudAlert& alert,
                                                 const FormattedBanner& banner,
                                                 double real_seconds) const noexcept
{
    const std::string stem = normalize_shared_body_stem(alert.message);
    const double exact_win = exact_dedup_window_sec(alert.category);
    if (exact_win > 0.0) {
        const std::string exact_key = make_exact_key(alert.category, alert.symbol, banner.title, banner.body);
        if (const auto it = recent_exact_sent_.find(exact_key); it != recent_exact_sent_.end()) {
            if ((real_seconds - it->second) < exact_win)
                return true;
        }
        // Also deduplicate repeated identical headline stems for the same ticker even when % varies slightly.
        if (uses_shared_body_dedup(alert.category) && !stem.empty()) {
            const std::string stem_key = make_exact_key(alert.category, alert.symbol, banner.title, stem);
            if (const auto it = recent_exact_sent_.find(stem_key); it != recent_exact_sent_.end()) {
                if ((real_seconds - it->second) < exact_win)
                    return true;
            }
        }
    }

    const double cat_sym_win = category_dedup_window_sec(alert.category);
    if (cat_sym_win > 0.0 && !alert.symbol.empty()) {
        const std::string cat_sym_key = make_cat_sym_key(alert.category, alert.symbol);
        if (const auto it = recent_cat_sym_sent_.find(cat_sym_key); it != recent_cat_sym_sent_.end()) {
            if ((real_seconds - it->second) < cat_sym_win)
                return true;
        }
    }

    if (uses_shared_body_dedup(alert.category) && !stem.empty()) {
        if (const auto it = recent_body_sent_.find(stem); it != recent_body_sent_.end()) {
            if ((real_seconds - it->second) < kSharedBodyDedupSec)
                return true;
        }
    }

    return false;
}

void ViseNotificationBridge::record_dispatched_banner(const HudAlert& alert,
                                                      const FormattedBanner& banner,
                                                      double real_seconds)
{
    const std::string stem = normalize_shared_body_stem(alert.message);
    recent_exact_sent_[make_exact_key(alert.category, alert.symbol, banner.title, banner.body)] = real_seconds;
    if (uses_shared_body_dedup(alert.category) && !stem.empty()) {
        recent_exact_sent_[make_exact_key(alert.category, alert.symbol, banner.title, stem)] = real_seconds;
    }
    if (!alert.symbol.empty() && category_dedup_window_sec(alert.category) > 0.0) {
        recent_cat_sym_sent_[make_cat_sym_key(alert.category, alert.symbol)] = real_seconds;
    }
    if (uses_shared_body_dedup(alert.category) && !stem.empty()) {
        recent_body_sent_[stem] = real_seconds;
    }
}

void ViseNotificationBridge::prune_dedup_caches(double real_seconds)
{
    if (recent_exact_sent_.size() > 32u)
        prune_timestamp_map(recent_exact_sent_, real_seconds);
    if (recent_cat_sym_sent_.size() > 32u)
        prune_timestamp_map(recent_cat_sym_sent_, real_seconds);
    if (recent_body_sent_.size() > 32u)
        prune_timestamp_map(recent_body_sent_, real_seconds);
    if (recent_social_sent_.size() > 32u)
        prune_timestamp_map(recent_social_sent_, real_seconds);
}

bool ViseNotificationBridge::dispatch_phone_banner(const FormattedBanner& banner,
                                                   const NotificationsConfig& cfg,
                                                   uint32_t dur_ms) noexcept
{
    if (!host_ || !host_.has_natives() || banner.body.empty())
        return false;

    // Primary: timed VISE::_PHONE_NOTIFY (does NOT retain slot or mutate saves!).
    if (const auto disp_id = vise::phone::notify(
            host_, banner.contact_hash, banner.sender.c_str(), banner.title.c_str(),
            banner.body.c_str(), 0u, 0ull, dur_ms);
        disp_id.has_value() && *disp_id != 0u) {
        if (cfg.play_phone_sound) {
            (void)vise::phone::play_sound(host_, vise::phone::sound_notification);
        }
        return true;
    }

    // Fallback: VISE::_SHOW_HINT native HUD box if phone_comms is absent.
    const float sec = std::clamp(static_cast<float>(dur_ms) / 1000.0f, 1.5f, 4.0f);
    if (const auto hint_id = vise::ui::show_hint(host_, banner.title.c_str(), banner.body.c_str(), sec);
        hint_id.has_value() && *hint_id != 0) {
        return true;
    }
    return false;
}

uint32_t ViseNotificationBridge::ensure_social_profile(const std::string& handle,
                                                       const std::string& display_name) noexcept
{
    const auto it = social_profiles_.find(handle);
    if (it != social_profiles_.end())
        return it->second;

    const std::string clean_handle = sanitize_utf8_capped(handle, 60u);
    const std::string clean_name = sanitize_utf8_capped(display_name, 60u);
    if (clean_handle.empty() || clean_name.empty())
        return 0u;

    // Non-persistent verified profile (no profile_persist flag -> saves stay untouched).
    const auto pid = vise::social::register_profile(
        host_, clean_handle.c_str(), clean_name.c_str(),
        "Hoodwink Leonida Market Wire", 0ull, 42000u, 12u, 0u, 0u,
        vise::social::profile_verified);
    if (pid.has_value() && *pid != 0u) {
        social_profiles_[handle] = *pid;
        return *pid;
    }
    return 0u;
}

void ViseNotificationBridge::mirror_social_post(const FeedPost& post, double real_seconds) noexcept
{
    if (!host_ || !host_.has_natives())
        return;

    const std::string caption = sanitize_utf8_capped(post.headline, 250u);
    if (caption.empty())
        return;

    const std::string dedup_key = post.author_handle + "|" + post.primary_symbol + "|" + caption;
    if (const auto it = recent_social_sent_.find(dedup_key); it != recent_social_sent_.end()) {
        if ((real_seconds - it->second) < kSocialMirrorDedupSec)
            return;
    }

    const uint32_t pid = ensure_social_profile(post.author_handle, post.author_name);
    if (pid == 0u)
        return;

    const std::string loc = post.primary_symbol.empty() ? "Leonida" : ("$" + post.primary_symbol);
    const std::string ts = format_game_clock(post.game_minutes);

    // flags = 0 (non-persistent: never writes to story saves).
    if (const auto post_id = vise::social::add_post(
            host_, pid, 0ull, caption.c_str(), loc.c_str(), ts.c_str(),
            post.is_insider_flagged ? 318u : 84u, 0u, "");
        post_id.has_value() && *post_id != 0u) {
        recent_social_sent_[dedup_key] = real_seconds;
    }
}

int32_t ViseNotificationBridge::flush(const InsiderEngine& insider,
                                      const EngineConfig& cfg,
                                      double real_seconds,
                                      bool overlay_open)
{
    std::vector<HudAlert> alerts(insider.hud_alerts().begin(), insider.hud_alerts().end());
    std::vector<FeedPost> feed(insider.feed().begin(), insider.feed().end());
    return flush_copied(alerts, feed, cfg, real_seconds, overlay_open);
}

int32_t ViseNotificationBridge::flush_copied(const std::vector<HudAlert>& alerts,
                                             const std::vector<FeedPost>& feed,
                                             const EngineConfig& cfg,
                                             double real_seconds,
                                             bool overlay_open)
{
    if (!host_ || !host_.has_natives())
        return 0;

    prune_dedup_caches(real_seconds);
    int32_t sent = 0;

    // 1) Native GTA VI 1.0.2.1 Phone HUD notifications
    if (cfg.notifications.native_phone_hud_enabled) {
        prev_phone_hud_enabled_ = true;
        std::vector<const HudAlert*> pending;
        for (const auto& a : alerts) {
            if (a.id <= last_alert_id_)
                break;
            pending.push_back(&a);
        }
        // Deliver oldest -> newest, strictly serialized and deduplicated.
        std::reverse(pending.begin(), pending.end());

        const uint32_t dur_ms = clamped_banner_duration_ms(cfg.notifications);
        const double safe_gap = min_non_overlapping_gap_sec(cfg.notifications);
        const double effective_next_allowed =
            std::max(next_allowed_notify_real_sec_, last_notify_real_sec_ + safe_gap);

        for (const auto* a : pending) {
            if (!should_notify(a->category, cfg.notifications) || is_minor_ambient_breaking(*a)) {
                last_alert_id_ = std::max(last_alert_id_, a->id);
                continue;
            }

            const FormattedBanner banner = format_banner(*a);
            if (banner.body.empty() || is_duplicate_banner(*a, banner, real_seconds)) {
                last_alert_id_ = std::max(last_alert_id_, a->id);
                continue;
            }

            const bool urgent = (a->category == FeedCategory::FibWatch ||
                                 a->category == FeedCategory::Breaking);
            const bool still_fresh = (real_seconds - a->created_real_seconds) <= kUrgentAlertMaxAgeSec;

            // Suppress native phone banners while Hoodwink overlay is open so banners don't
            // overlap the active trading UI; hold fresh urgent alerts until closed.
            if (overlay_open) {
                if (urgent && still_fresh) {
                    break;
                }
                last_alert_id_ = std::max(last_alert_id_, a->id);
                continue;
            }

            // Never overlap a live native phone notification — even for urgent Breaking/FibWatch.
            if (real_seconds < effective_next_allowed) {
                if (urgent && still_fresh) {
                    // Hold urgent alert until the active banner has fully expired & cleared.
                    break;
                }
                last_alert_id_ = std::max(last_alert_id_, a->id);
                continue;
            }

            last_alert_id_ = std::max(last_alert_id_, a->id);
            if (dispatch_phone_banner(banner, cfg.notifications, dur_ms)) {
                last_notify_real_sec_ = real_seconds;
                next_allowed_notify_real_sec_ = real_seconds + safe_gap;
                record_dispatched_banner(*a, banner, real_seconds);
                ++sent;
                // Strictly at most 1 banner per tick so GTA VI's PhoneNotifications.List never overlaps.
                break;
            }
        }
    } else {
        prev_phone_hud_enabled_ = false;
        for (const auto& a : alerts)
            last_alert_id_ = std::max(last_alert_id_, a.id);
    }

    // 2) Optional non-persistent VISE Social Feed mirroring (for Breaking, FIB, Flow, Recovery)
    if (cfg.notifications.mirror_to_vise_social) {
        if (!prev_social_mirror_enabled_) {
            // Transition false -> true (hot-reload or Native Settings toggle):
            // advance watermark to latest feed post first so historical posts aren't dumped at once.
            prev_social_mirror_enabled_ = true;
            for (const auto& p : feed) {
                last_social_post_id_ = std::max(last_social_post_id_, p.id);
            }
        } else {
            std::vector<const FeedPost*> new_posts;
            for (const auto& p : feed) {
                if (p.id <= last_social_post_id_)
                    break;
                new_posts.push_back(&p);
            }
            std::reverse(new_posts.begin(), new_posts.end());
            for (const auto* p : new_posts) {
                last_social_post_id_ = std::max(last_social_post_id_, p->id);
                if (p->category == FeedCategory::Market)
                    continue;
                mirror_social_post(*p, real_seconds);
            }
        }
    } else {
        prev_social_mirror_enabled_ = false;
    }

    return sent;
}

std::string ViseNotificationBridge::format_sms_digest(const UiSnapshot& snap)
{
    const UiTickerView* top1 = nullptr;
    const UiTickerView* top2 = nullptr;
    for (const auto& t : snap.tickers) {
        if (!top1 || std::abs(t.change_pct) > std::abs(top1->change_pct)) {
            top2 = top1;
            top1 = &t;
        } else if (!top2 || std::abs(t.change_pct) > std::abs(top2->change_pct)) {
            top2 = &t;
        }
    }

    auto fmt_mover = [](const UiTickerView& t) -> std::string {
        char buf[32]{};
        std::snprintf(buf, sizeof(buf), "$%s %+.1f%%", t.symbol.c_str(), t.change_pct);
        return std::string(buf);
    };

    const size_t open_count = snap.option_positions.size() + snap.share_positions.size();
    std::string msg;

    if (open_count > 0u) {
        std::string lead_sym;
        double lead_pnl = 0.0;
        bool has_lead = false;
        for (const auto& op : snap.option_positions) {
            if (!has_lead || std::abs(op.unrealized_pnl) > std::abs(lead_pnl)) {
                has_lead = true;
                lead_sym = op.symbol;
                lead_pnl = op.unrealized_pnl;
            }
        }
        for (const auto& sp : snap.share_positions) {
            if (!has_lead || std::abs(sp.unrealized_pnl) > std::abs(lead_pnl)) {
                has_lead = true;
                lead_sym = sp.symbol;
                lead_pnl = sp.unrealized_pnl;
            }
        }

        msg = "Equity " + format_whole_usd_signed(snap.total_equity, false) + " (" +
              format_whole_usd_signed(snap.unrealized_pnl, true) + ") \xC2\xB7 " +
              std::to_string(open_count) + " open";
        if (has_lead && !lead_sym.empty()) {
            msg += ": $" + lead_sym + " " + format_whole_usd_signed(lead_pnl, true);
        }
        if (top1 && std::abs(top1->change_pct) >= 0.1) {
            msg += " \xC2\xB7 Top " + fmt_mover(*top1);
        }
    } else {
        msg = "Market check: ";
        if (top1) {
            msg += fmt_mover(*top1);
            if (top2)
                msg += ", " + fmt_mover(*top2);
        }
        msg += " \xC2\xB7 BuckMe " + format_whole_usd_signed(snap.cash_available, false);
    }

    if (snap.fib_heat >= 40.0) {
        msg += " \xC2\xB7 FIB " + std::to_string(std::clamp(static_cast<int>(std::lround(snap.fib_heat)), 0, 100)) + "%";
    }

    return sanitize_utf8_capped(msg, 150u);
}

bool ViseNotificationBridge::flush_sms_digest(const UiSnapshot& snap,
                                              const EngineConfig& cfg,
                                              double real_seconds,
                                              bool overlay_open,
                                              bool suppress_native_popup)
{
    const int32_t interval_min = std::clamp(cfg.notifications.sms_digest_interval_minutes, 0, 1440);
    if (interval_min <= 0) {
        last_digest_interval_min_ = 0;
        digest_scheduled_ = false;
        return false;
    }

    const double interval_sec = static_cast<double>(interval_min) * 60.0;
    if (!digest_scheduled_ || interval_min != last_digest_interval_min_) {
        last_digest_interval_min_ = interval_min;
        next_digest_real_sec_ = real_seconds + interval_sec;
        digest_scheduled_ = true;
        return false;
    }

    if (real_seconds < next_digest_real_sec_)
        return false;

    // Defer cleanly while Hoodwink UI is open or while another native banner is still on screen.
    if (overlay_open || !host_ || !host_.has_natives())
        return false;

    const uint32_t dur_ms = clamped_banner_duration_ms(cfg.notifications);
    const double safe_gap = min_non_overlapping_gap_sec(cfg.notifications);
    const double effective_next_allowed =
        std::max(next_allowed_notify_real_sec_, last_notify_real_sec_ + safe_gap);
    if (real_seconds < effective_next_allowed)
        return false;

    const std::string body = format_sms_digest(snap);
    if (body.empty()) {
        next_digest_real_sec_ = real_seconds + interval_sec;
        return false;
    }

    const uint32_t broker_contact = joaat32_lower("hoodwink_desk");
    bool delivered = false;
    if (const auto mid = vise::phone::sms_send(
            host_, broker_contact, body.c_str(), vise::phone::sms_incoming, 0u);
        mid.has_value() && *mid != 0u) {
        delivered = true;
    }

    if (suppress_native_popup) {
        // Rich GTA VI-styled Hoodwink Desk HUD text bubble handles on-screen display;
        // still play the native SMS chime when sound is enabled.
        if (cfg.notifications.play_phone_sound) {
            (void)vise::phone::play_sound(host_, vise::phone::sound_notification);
        }
        delivered = true;
    } else {
        // Native incoming-SMS speech bubble (non-persistent; notify_sms already plays core SMS chime).
        const uint32_t sms_flags = cfg.notifications.play_phone_sound
                                       ? vise::phone::notify_sms
                                       : (vise::phone::notify_sms | vise::phone::notify_silent);
        if (const auto nid = vise::phone::notify(
                host_, broker_contact, "Hoodwink", "Hoodwink Desk", body.c_str(),
                sms_flags, 0ull, dur_ms);
            nid.has_value() && *nid != 0u) {
            delivered = true;
        }
    }

    if (delivered) {
        last_notify_real_sec_ = real_seconds;
        next_allowed_notify_real_sec_ = real_seconds + safe_gap;
        next_digest_real_sec_ = real_seconds + interval_sec;
    }
    return delivered;
}

} // namespace hoodwink
