# Changelog

All notable changes to Hoodwink are documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/),
and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [Unreleased]

## [0.1.1] - 2026-12-31

### Fixed
- Phone confirmation respects the selected order type. Share limit buys now check the fill price after slippage and spread. Resting fills count toward insider activity, and failed executions report cancellations.
- Rejected straddles preserve existing calls and cash. Both legs now settle with one debit.
- FIB counsel requires the full fee through both the desk and SMS. A stale reply cannot charge a clean ledger.
- Large VISE snapshots now reduce detail to fit the event limit. Consumers should check `snapshot_detail` before reading optional arrays.
- Fixed phone navigation back to Places, trigger paging, duplicate keyboard input and controller detection with virtual pads.
- Include the Hoodwink MIT license alongside the VISE notice in public installs.

### Changed
- Updated gang turf locations for BIKR, YAYO, GATR and GELL, bringing the map to 137 locations.

## [0.1.0] - 2026-12-31

### Added
- Pure C++20 market simulation engine (`hoodwink_core`) with 61 tickers across 17 sectors, Markov macro regimes, supply-chain spillover, and operational health recovery.
- Black-Scholes-Merton options pricing with Greeks, asymmetric OTM volatility skew, liquidity slippage, Long Calls/Puts, and Phase-2 Covered Calls and Cash-Secured Puts.
- GTA VI `1.0.2.1` VISE integration (`hoodwink_game`) covering 126 Leonida POIs, 27 vehicle fleets, BuckMe bank settlement, insider attribution, FIB Heat escalation, and X Finance Feed alerts.
- DX12 overlay UI (`hoodwink_ui`) with In-Hand 3D Phone Glass rendering, centered phone fallback (`F6`), full-screen trading desk (`F7`), and Luau smartphone companion (`scripts/hoodwink_phone.luau`).
- Atomic save persistence (`schema_version: 3`), hot-reloadable configuration with `hoodwink.user.json` override support, and offline CTest unit/integration/ABI test suite.
- Windows x64 MSVC CI build/test workflow and tag-triggered flat VISE release packaging workflow.

### Notes
- Flat CI/source builds stage `plugins/hoodwink.asi`, default configs, `scripts/hoodwink_phone.luau`, and `third_party/vise/LICENSE`. Private brand logos, event thumbnails, and the phone app icon are omitted from source/CI releases.
- `allow_debug_hotkeys` defaults to `false` in `config/hoodwink.json`; override it in `plugins/hoodwink/config/hoodwink.user.json` to enable the `F8` Test Lab.
