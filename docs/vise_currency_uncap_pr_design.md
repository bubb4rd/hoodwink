# VISE PR Design: Trainer "Remove Money Cap" Toggle (`vise::economy`)

> Historical proposal for an upstream VISE trainer change. The APIs and behavior described here are hypothetical. Hoodwink does not require this proposal or implement the trainer toggle.

## 1. Summary & Motivation

GTA VI (`1.0.2.1`) enforces story-progression caps inside its inventory transaction pipeline across `CURRENCY_CASH` pathsets (`PATHSET_PLAYER_CURRENCY_BANK`, `PATHSET_PLAYER_CURRENCY`, `PATHSET_PLAYER_CURRENCY_STASH`).

Today, both VISE's own trainer money actions and economy plugins (like Hoodwink) hit the story cap (`VISE::_BANK_CREDIT` returns `0`, `VISE::_BANK_ROOM` returns `0`).

This PR adds a **single, opt-in toggle directly inside the VISE Mod Menu / Trainer** right next to the existing **Player / Protagonist → Money** controls:

- **`Remove Money Cap`** (`Off` by default, persisted in `vise-menu-settings.json` alongside the rest of the trainer toggles).

No separate Pause Settings submenu, no per-bucket micro-toggles, and no restart required.

---

## 2. User Flow (Trainer-Native UX)

1. **Default (`Off`)**: Vanilla story caps stay 100% intact.
2. **Player wants uncapped money**: Opens the **VISE Mod Menu / Trainer → Player → Money** (the exact place they already go for cash / BuckMe tools).
3. **One toggle right next to Money tools**: Flips **`Remove Money Cap`** → **`On`**.
   - Saved automatically into `vise-menu-settings.json` (same path as other trainer toggles).
   - Flips a lock-free atomic flag immediately — takes effect live in-world with zero restart.
   - Applies to **all protagonist currency buckets** (BuckMe Bank, Wallet, Stash) up to a safe ceiling (`$2,000,000,000`, below `INT32_MAX` to prevent signed-32-bit HUD/save overflow).
4. **Immediate effect everywhere**:
   - VISE Trainer's own `+Cash` / `+Bank` actions can now exceed the story cap.
   - `VISE::_BANK_ROOM()` immediately reports `$2,000,000,000 - balance`.
   - `VISE::_BANK_CREDIT(amount)` settles large payouts from Hoodwink (or any other plugin) in **one single native transaction** through GTA VI's real inventory pipeline.
   - Any pending payout already buffered in Hoodwink (`pending_credit_usd_`) flushes automatically in one lump sum on the next tick (or immediately via the host event).
5. **Toggling back `Off` (Non-Destructive)**:
   - Existing money is never deleted or clamped down.
   - Future deposits resume obeying GTA VI's vanilla story cap (`VISE::_BANK_ROOM()` returns `0` while `balance >= vanilla_cap`).

---

## 3. Persistence (`vise-menu-settings.json`)

Stored alongside existing VISE trainer toggles in `vise-menu-settings.json`:

```json
{
  "remove_money_cap": false
}
```

Optional advanced override in `vise.ini` (defaults safe out of the box):
```ini
[economy]
uncap_ceiling = 2000000000
```

> **Startup ordering note**: Load `remove_money_cap` from `vise-menu-settings.json` during early VISE init (before a save loads), so if GTA VI's save loader evaluates pathset limits during deserialization, a `>$1M` BuckMe save is not truncated on reload.

---

## 4. Proposed Built-In API (`vise_builtins.hpp`)

Minimal, clean surface matching VISE's ASCII-8 hash convention (`VISEBKCR`, `VISEBKRM`, `VISEBKDB`):

```cpp
namespace vise::economy {

inline constexpr uint64_t get_money_cap_disabled_hash = 0x564953454D435047ull; // "VISEMCPG"
inline constexpr uint64_t set_money_cap_disabled_hash = 0x564953454D435053ull; // "VISEMCPS"

// VISE::_GET_MONEY_CAP_DISABLED() -> 1 if uncapped, 0 if vanilla story cap, -1 if unsupported on this build.
[[nodiscard]] inline std::optional<int32_t> get_money_cap_disabled(vise::Host host) noexcept;

// VISE::_SET_MONEY_CAP_DISABLED(disabled) -> resulting state (0/1), or -1 if unsupported.
// Used by VISE's own trainer menu (Luau/C++) and optional helper scripts.
[[nodiscard]] inline std::optional<int32_t> set_money_cap_disabled(vise::Host host, bool disabled) noexcept;

} // namespace vise::economy
```

### Host Event Notification

Whenever **Remove Money Cap** is toggled in the trainer (or via `_SET_MONEY_CAP_DISABLED`), VISE emits:

- **Event**: `vise.economy.money_cap_changed`
- **Payload**:
  ```json
  { "uncapped": true, "ceiling": 2000000000 }
  ```

---

## 5. Core Implementation Sketch (Inside `vise_core`)

1. **Build-verified hook (`1.0.2.1`)**:
   - Hook the game's currency pathset max-capacity query used by the inventory transaction pipeline (same prologue-verified table as `_BANK_CREDIT` / `_BANK_ROOM`).
   - Detour checks `g_remove_money_cap.load(std::memory_order_acquire)`:
     - When `false`: returns `orig_cap` untouched.
     - When `true` and `item_hash == CURRENCY_CASH` (`0x7C407083`) and pathset is Bank / Wallet / Stash: returns `std::max(orig_cap, g_uncap_ceiling)`.
2. **Automatic `_BANK_ROOM()` / `_BANK_CREDIT()` consistency**:
   - `_BANK_ROOM()` returns `max(0, effective_bank_cap - bank_balance)`.
   - `_BANK_CREDIT(amount)` runs through the game's normal inventory pipeline, updating BuckMe, HUD `+$...` toasts, and saves natively.
3. **Graceful fallback on future game patches**:
   - If the target build/prologue does not match, VISE installs no hook, `_GET_MONEY_CAP_DISABLED()` returns `-1`, and the trainer hides or grays out the **Remove Money Cap** row with zero crash risk.

---

## 6. Interaction with Hoodwink

Hoodwink's `ViseBuckMeAdapter::credit_up_to()` already queries `VISE::_BANK_ROOM()` and credits `min(payout, room)` in one call — so Hoodwink works out of the box with zero required changes:

```mermaid
sequenceDiagram
    participant Player
    participant Trainer as VISE Trainer (Player -> Money)
    participant VISE as vise_core (Economy)
    participant HW as Hoodwink Plugin

    Note over VISE,HW: Default: Remove Money Cap = Off ($950k / $1M cap)
    HW->>VISE: bank_room()
    VISE-->>HW: $50,000
    HW->>VISE: bank_credit($50,000)
    VISE-->>HW: paid $50,000 (bank=$1M; $250k buffered in Hoodwink)

    Player->>Trainer: Toggle "Remove Money Cap" -> On
    Trainer->>VISE: set_money_cap_disabled(true) + save vise-menu-settings.json
    VISE-->>HW: emit "vise.economy.money_cap_changed"

    HW->>VISE: bank_room()
    VISE-->>HW: $1,999,000,000
    HW->>VISE: bank_credit($250,000)
    VISE-->>HW: paid $250,000 in 1 shot (bank=$1,250,000)
```

---

## 7. Verification Plan for the PR

- **Vanilla default**: With `Remove Money Cap = Off`, verify trainer `+Cash`/`+Bank`, `_BANK_ROOM()`, and `_BANK_CREDIT()` match current `1.0.2.1` story caps identically.
- **Live toggle On/Off**: Flip **Remove Money Cap → On** in **Player → Money** → verify trainer `+Bank` and a single `$500k` `_BANK_CREDIT` succeed past `$1M`; flip **Off** → verify existing balance stays intact and `_BANK_ROOM()` returns `0`.
- **Save/reload persistence**: Save with `> $1M` BuckMe balance, restart with `remove_money_cap = true` in `vise-menu-settings.json`, reload save, confirm balance persists intact.
- **Ceiling guard**: Confirm credits stop cleanly at `$2,000,000,000` without integer wrap.
- **Mismatched build**: Confirm zero hook installed and `_GET_MONEY_CAP_DISABLED()` returns `-1`.
