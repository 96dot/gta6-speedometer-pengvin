# GTA 6 Speedometer (PengVIn Native Linux Port)

A native Linux PengVIn `.so` port of [**UriFuentes/gta6-speedometer**](https://github.com/UriFuentes/gta6-speedometer) (`v0.5.0`).

Displays a clean speed ring in **mph** or **km/h** in the bottom-right corner of the minimap while driving. The ring fills up to 120 mph (193 km/h) and turns pink whenever you exceed the current road's speed limit, while a road speed-limit sign slides out when you are within 5 mph (8 km/h) of the limit or above it.

## Features

- **Native Minimap Speed Ring & Sliding Limit Sign:** Adds native UI widgets directly to the minimap frame (with automatic plain-text fallback if needed). Planes and helicopters keep the game's built-in altimeter.
- **In-Game Phone Settings App (PengVIn ABI 1.7+):** Adds a **Speedometer** app tile to the in-game phone using PengVIn's native phone API (no extra game hooks, compatible with phone folders and other phone mods). Includes a live minimap preview, units toggle, speed-limit sign toggle, simplified mode, and update-rate controls.
- **Live Pause Menu Settings:** Configure every option live at **Pause → Settings → PengVIn → Mods → GTA 6 Speedometer** — changes sync automatically with the in-game Phone App and persist to `.pengvin/config/gta6-speedometer.toml`:
  - **Enable Speedometer** (`on` / `off`)
  - **Units** (`mph` / `km/h`)
  - **Speed Limit Popup** (`on` / `off`)
  - **Simplified Speedometer** (`off` / `on` — plain text like `57 mph` without the ring)
  - **Speed Update Rate** (`Instant`, `1 s`, `2 s`)
  - **Right Margin** / **Bottom Margin** (`-1` = default, or `0`–`4000` UI units)
  - **In-Game Phone App** (`on` / `off`, ABI 1.7+ only)
- **Hardened & Safe:** Verifies GTA VI build **1.0.2.1** (COFF timestamp `0x6AF783D4`) and all 24 function prologues before installing chained detours (`kMinimapTick` and `kUpdateAltimeter`), uses guarded memory reads/writes and guarded Win64 calls, and unhooks cleanly while restoring adopted widget vtables on shutdown.

## Requirements

- **PengVIn** on Linux x86-64 (ABI v1.0+; ABI v1.7+ recommended for the in-game Phone App)
- **GTA VI Xbox Series X build `1.0.2.1`** (on any other build, the mod stays safely idle)

## Installation

1. Download the latest release archive (or standalone `gta6_speedometer.so`) from the **Releases** page of this repository.
2. Extract the `gta6-speedometer/` folder into your PengVIn mods directory (default: `~/.local/share/PengVIn/mods/gta6-speedometer/`).
3. Open **PengVIn Launcher → Mods** and enable **GTA 6 Speedometer**.
4. Start the game and hop into a ground or water vehicle.

To remove the mod, disable it in the Launcher or delete the `gta6-speedometer/` folder. Your saves are never modified.

## Building from Source

Requirements: `g++` (C++20), `make`, and `binutils` (`strip`, `nm`) on Linux x86-64. The MIT-licensed `include/pengvin_mod.h` ABI header is bundled so the project builds standalone:

```sh
make
make test
```

The compiled shared library is written to `build/gta6_speedometer.so` and exports only `pengvin_mod_entry`.

## Credits & Licensing

- **Original mod:** [UriFuentes/gta6-speedometer](https://github.com/UriFuentes/gta6-speedometer) (`v0.5.0`, MIT License) — original Windows mod design, vector geometry, minimap widget integration, phone app layout, and GTA VI 1.0.2.1 addresses/offsets.
- **Additional upstream credits:** [nvianin/GTA-VI-Minimap-Speedometer](https://github.com/nvianin/GTA-VI-Minimap-Speedometer) (MIT), [ViceHook](https://github.com/0x000NULL/vicehook) (MIT), and [VISE](https://github.com/letilav0/VISE) (MIT).
- **Phone app typography:** [Liberation Sans](https://github.com/liberationfonts/liberation-fonts) 2.1.5 outlines (`src/phone/font_data.inc`), licensed under the **SIL Open Font License 1.1**.
- **Mod code & ABI header:** Licensed under the **MIT License**. See [LICENSE](LICENSE) and [THIRD_PARTY_NOTICES.txt](THIRD_PARTY_NOTICES.txt) for full license texts.

This is an unofficial fan project and is not affiliated with Rockstar Games or Take-Two Interactive. It contains no game files.
