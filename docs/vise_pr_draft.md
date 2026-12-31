# Draft PR Title

> Historical proposal for an upstream VISE trainer change. The APIs and behavior described here are hypothetical. Hoodwink does not require this proposal or implement the trainer toggle.

```
economy: add opt-in Remove Money Cap toggle in trainer
```

# Draft PR Description

```markdown
**What:** Opt-in **Remove Money Cap** toggle (`Off` by default) in **Player → Money**, persisted in `vise-menu-settings.json`, backed by `VISE::_GET_MONEY_CAP_DISABLED` (`VISEMCPG`), `VISE::_SET_MONEY_CAP_DISABLED` (`VISEMCPS`), and `vise.economy.money_cap_changed`.

**Why:** GTA VI's story-tier cap blocks trainer money actions and large plugin payouts (`_BANK_ROOM` / `_BANK_CREDIT` stop at the cap). Overriding the inventory pathset cap query up to a `$2,000,000,000` ceiling lets trainer tools and plugins settle full sums through the native transaction pipeline with no plugin-side hooks.

**Risk:** Build-gated hook (`1.0.2.1` prologue check); degrades to vanilla (`-1`) on mismatch. Must restore saved toggle before save load so `>$1M` saves are not clamped. Toggling back `Off` keeps existing funds intact.

**Test:**
- Default `Off`: trainer money, `_BANK_ROOM`, and `_BANK_CREDIT` match vanilla caps.
- Toggle `On` in **Player → Money**: single `$500k+` `_BANK_CREDIT` and trainer `+Bank` exceed `$1M`; toggle `Off` preserves balance and returns `_BANK_ROOM() == 0`.
- Save/reload with `>$1M` BuckMe balance; verify `$2B` ceiling clamps without integer wrap.
```
