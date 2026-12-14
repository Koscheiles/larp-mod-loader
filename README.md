# LARP Mod Loader & XStore Offline Compatibility Layer

A lightweight, version-agnostic **mod loader** and **opt-in `XStore` offline compatibility plugin** for the [LARP](https://github.com/larpcity/larp) Xbox Series compatibility layer on Windows x64.

---

## TL;DR — "I'm dumb, what does this do?"

- **What is LARP?** LARP is an offline Xbox Series compatibility layer for Windows. Because it runs offline (no Xbox Live / Microsoft Store), its built-in `XStore` stub reports the base game as owned, but always says **"no add-ons / durables owned"**.
- **Why not just patch `larp.exe`?** Binary patchers break every single time LARP updates (or if you use a custom/PR build), so you have to wait for a new patcher every release.
- **What does this do instead?**
  1. **`xinput1_4.dll`** sits next to `larp.exe` and adds a **`mods\` folder** to LARP (just like ASI Loader / `dinput8.dll` in other PC games).
  2. **`mods\xstore-durables.dll`** is an **opt-in compatibility plugin** that tells LARP's offline `XStore` stub to treat whatever Store IDs you configure in `mods.conf` (or legacy `durables.txt`) as present.
  3. **`mods\title-patch.dll`** is an **opt-in title-image byte patcher** for `[patches]` in `mods.conf` (or legacy `title-patches.txt`), applying verified `rva:expected:new` / `pat:expected:new` patches to the mapped title image without editing LARP or game files on disk.
  4. **`mods\freecam-benchmark.dll`** is an **optional extra** (100% inert unless launched via `Run-Benchmark.cmd` / `run-benchmark.ps1`) for hands-free loading-freecam performance benchmarking.
  5. **Your `larp.exe` stays 100% untouched** and it keeps working across LARP updates automatically.
- **Is it safe / does it touch Windows?** It **never** modifies `C:\Windows\System32\xinput1_4.dll` or any other game. Delete the files and everything is back to 100% stock. By default (with no `mods.conf` / legacy config), all plugins do **nothing at all**.

---

## Step-by-Step Setup Guide

### Option A — Quick Installer (Recommended)

1. **Download** `larp-mod-loader-v1.1.0-win64.zip` and extract it anywhere.
2. **Double-click `Install.cmd`** (or run `.\install.ps1` in PowerShell):
   - Auto-detects your LARP folder (or lets you browse/paste it).
   - Pick a preset:
     1. **Full Quick Install (Recommended)** — Mod Loader + XStore Durables + Title Patcher + Freecam Benchmark
     2. **Benchmark Only** — Mod Loader + Freecam Benchmark
     3. **Mod Loader + Core Plugins** — Mod Loader + XStore Durables + Title Patcher (no benchmark files)
     4. **Uninstall** — Cleanly removes installed files (preserves `larp.exe`, saves, cache, `mods.conf`, `durables.txt`, `title-patches.txt`, other mods, and `benchmark-results\`)
   - Optionally saves your title's `Game` folder into `<LARP>\game-dir.txt` so double-clicking `Run-Benchmark.cmd` inside your LARP folder becomes 1-click.
   - CLI / unattended install example:
     ```powershell
     .\install.ps1 -LarpPath "C:\path\to\larp" -GamePath "C:\path\to\Game" -Preset Full -Yes
     ```
   - Clean uninstall example:
     ```powershell
     .\install.ps1 -LarpPath "C:\path\to\larp" -Uninstall -Yes
     ```

### Option B — Portable Benchmark (Zero Install)

Extract the zip and double-click **`Run-Benchmark.cmd`** (or run `.\run-benchmark.ps1 -GamePath "..." -LarpPath "..."`). It temporarily stages `xinput1_4.dll` if needed and cleans up on exit, leaving zero leftover files in your LARP folder.

### Option C — Manual File Placement

1. **Download** `larp-mod-loader-v1.1.0-win64.zip` from the [Releases](https://github.com/Koscheiles/larp-mod-loader/releases) page and extract it.
2. **Place the files** in your LARP folder like this:
   ```text
   Your-LARP-Folder\
   ├── bin\
   │   ├── larp.exe                   <-- untouched stock (or custom) LARP
   │   └── xinput1_4.dll              <-- copy from zip
   └── mods\
       ├── xstore-durables.dll        <-- copy from zip (opt-in)
       ├── title-patch.dll            <-- optional: byte patches for the mapped title image
       ├── freecam-benchmark.dll      <-- optional extra: inert unless launched via run-benchmark.ps1
       └── mods.conf                  <-- optional shared config: [durables] + [patches]
   ```
   *(You can also put `mods\` inside `bin\mods\` or put `mods.conf` / legacy `durables.txt` / `title-patches.txt` in the LARP root folder — both are checked automatically.)*
3. **Configure `mods.conf`** (optional — no Store IDs or patches are bundled; add your own):
   - **Important:** copy or rename `mods\mods.example.conf` to **`mods\mods.conf`** (editing `.example.` files directly will leave the plugins inert).
   - Once `mods.conf` exists, both `xstore-durables.dll` and `title-patch.dll` read `mods.conf` exclusively (ignoring legacy `durables.txt` / `title-patches.txt`). Put both `[durables]` and `[patches]` in the same file, or omit `mods.conf` if you prefer separate `durables.txt` and `title-patches.txt` files.
   - Hex bytes in `[patches]` accept either spaced (`41 42 43 44`) or compact (`41424344`) formatting; lines starting with `#` or `;` are comments; `*` in `[durables]` enables all:
   ```ini
   [durables]
   # One 12-character Xbox Store ID per line (or comma-separated), or * for all
   9XXXXXXXXXXX

   [patches]
   # rva:expected:new (compact or space-separated hex)
   0x123456:41424344:c3
   # pat:expected:new (unique match in .text)
   pat:48 83 ec 28 b0 01 c3:b0 01 c3
   ```
4. **Launch LARP normally** (`series-x.cmd` / `series-s.cmd`), or run `Run-Benchmark.cmd` for the loading freecam benchmark. That's it!

### TL;DR — How to check it's working
- **Check the plugin logs** in `mods\` after launching LARP:
  - `mods\xstore-durables.log` — should list your configured IDs (`loaded N durable ID(s)`), `hooked xstore::VTABLE[71]`, and live `query store_id=... -> MATCH -> ... -> VALID (hr=0x00000000)` lines.
  - `mods\title-patch.log` — should show `loaded N patch(es)`, `title image at ...`, `#0 applied at ...`, and `N of N patch(es) applied`. (If it says `staying inert`, make sure your file is named `mods.conf` or `title-patches.txt` — not `.example.`!)
- **Or check loaded modules** while LARP is running in PowerShell:
  ```powershell
  (Get-Process larp).Modules | Where-Object { $_.ModuleName -match 'xinput1_4|xstore-durables|title-patch' } | Select-Object ModuleName, FileName
  ```
- You can also verify via LARP's debug log (`RUST_LOG=larp_hle::modules::xstore=debug`): Store IDs **not** configured log `store: durable not owned`, while configured Store IDs are intercepted and redirected to `license_for_package_async`.

### Updating LARP later
Just drop the same `xinput1_4.dll` into the new LARP version's `bin\` folder and copy/link your `mods\` folder — no new patcher needed.

### Disabling or uninstalling
- **Temporarily disable all mods**: set environment variable `LARP_MODS_DISABLE=1`.
- **Disable individual plugins**: remove/empty `mods.conf` (or legacy `durables.txt` / `title-patches.txt`), or remove the DLL from `mods\`.
- **Uninstall completely**: run `Install.cmd` (option 4) or delete `bin\xinput1_4.dll` and the `mods\` folder.

---

## How it works

### 1. Generic `xinput1_4.dll` Mod Loader (`loader/`)
- `larp.exe` imports `xinput1_4.dll` directly (not a Windows KnownDLL).
- `loader/loader.c` transparently forwards all 14 `xinput1_4.dll` exports (named + ordinals 100–109) to `C:\Windows\System32\xinput1_4.dll`.
- Spawns a helper thread outside the Windows loader lock to `LoadLibraryW` every `*.dll` and `*.asi` in `bin\mods\` and `<larp_root>\mods\`.

### 2. Strictly Opt-In `xstore-durables.dll` Compatibility Plugin (`mods/xstore-durables/`)
- **Zero hardcoded Store IDs.** Reads `[durables]` from `mods.conf` (beside the DLL or in the LARP root), falling back to legacy `durables.txt` when `mods.conf` is absent, plus `LARP_DURABLES`. If nothing is configured, it exits without touching LARP.
- Scans `larp.exe`'s `.rdata` for the fixed public GDK GUID pair `xstore::PROVIDER` (`0dd112ac-7c24-448c-b92b-3960fb5bd30c`) + `xstore::IID_2026` (`b09d803c-2414-4a05-82c6-66dfdc9e9a44`), follows `&xstore::OBJECT` → `xstore::VTABLE`, and hooks **slot 71** (`0x238`, `license_for_durables_async`).
- For configured Store IDs, it lazily resolves the title's own package identifier via **slot 28/29** (`game_license_async` / `game_license_result`) + **slot 65** (`package_identifier`), then delegates to **slot 20** (`license_for_package_async`), which uses LARP's own `&VALID` handle and `xasync` completion machinery.
- Because it relies solely on LARP's public COM vtable ABI, there are no fragile instruction signatures or Rust ABI assumptions.

### 3. Shared Config (`mods.conf`) & Generic Title-Image Patcher (`mods/title-patch/`)
Both `xstore-durables.dll` and `title-patch.dll` can share one optional `mods.conf` (beside the DLLs or in the LARP root):

```ini
[durables]
9XXXXXXXXXXX                # Store IDs reported as present ("*" = all)

[patches]
0x123456:41 42 43 44:c3     # rva:expected:new
pat:48 83 ec 28 b0 01 c3:b0 01 c3   # pat:expected:new (unique match in .text)
```

- **Strictly opt-in / zero hardcoded constants**: `title-patch.dll` reads `[patches]` from `mods.conf` (or legacy `title-patches.txt` when `mods.conf` is absent), plus `LARP_TITLE_PATCHES` (`;` or `,` separated). With no patches configured, it stays completely inert.
- Waits for the title module (`larp-image-<hash>.dll`) to be mapped, validates `SizeOfImage` and page readability (`VirtualQuery`), verifies `expected` bytes before writing `new` (`1..=len(expected)` bytes), flushes the instruction cache, and logs every action to `mods\title-patch.log`.
- **Timing note**: `title-patch.dll` polls every 50 ms after launch for `larp-image-<hash>.dll` to appear, so it targets code paths reached after startup (menus, checks, gameplay) rather than early TLS/entry-point initialization.

### 4. Optional Extra: Loading Freecam Benchmark (`mods/freecam-benchmark/` + `run-benchmark.ps1`)
- **Strictly off by default**: `mods\freecam-benchmark.dll` stays 100% inert (zero hooks, zero static `dxgi.dll`/`d3d12.dll` imports, zero files written) during normal play unless launched via `Run-Benchmark.cmd` / `run-benchmark.ps1`.
- Cycles through **621** post-slideshow 8-second save-load establishing freecam flyovers (16-shot full-map tour by default, or all 621, a specific region, custom indices, or interactive `PageUp`/`PageDown`/`Home`/`End` preview; `F8`/`F9`/`F10` are never touched so LARP and FPS overlays stay conflict-free) while recording exact DX12 `Present`/`Present1` frametimes (`avg FPS`, `1% low`, `0.1% low`, `p99 ms`) to `shots.csv`, `frametimes.csv`, and `summary.json`.
- **Hands-free auto-load into 3D world** (enabled by default; pass `-NoAutoLoad` to disable): `xinput1_4.dll` automatically pulses `A` (`0x1000`) past the title/IIS menu once LARP's pipelines are ready and stops immediately when 3D gameplay starts (via `draws >= 200` and in-world player detection). Pass `-UpdateLoader` once if your target LARP folder still has an older `xinput1_4.dll`.
- **Quick Start** (just pass your title folder and LARP folder — zero leftover files in your LARP folder):
  ```powershell
  # Default 16-shot full-map benchmark tour (~2.5 min), hands-free auto-load into 3D world
  .\run-benchmark.ps1 -GamePath "C:\path\to\Game" -LarpPath "C:\path\to\larp"

  # Region sweep at locked noon lighting with a custom label
  .\run-benchmark.ps1 -GamePath "C:\path\to\Game" -LarpPath "C:\path\to\larp" -Region "<region>" -Hour 12 -Label "noon-sweep"

  # Interactive live swap across all 621 shots (PageDown=prev, PageUp=next, Home=+10, End=restore; F8/F9/F10 untouched)
  .\run-benchmark.ps1 -GamePath "C:\path\to\Game" -LarpPath "C:\path\to\larp" -Mode interactive

  # List all 11 regions & curated 16-shot tour, or compare two saved runs side-by-side
  .\run-benchmark.ps1 -ListShots
  .\run-benchmark.ps1 -Compare ".\benchmark-results\runA,.\benchmark-results\runB"
  ```
- **Loader isolation switches** (supported by `xinput1_4.dll`):
  - `LARP_MODS_DISABLE=1` — skips loading all mods (false/`0` leaves mods enabled).
  - `LARP_MODS_ONLY=a.dll,b.dll` — allowlist of mod filenames to load from `mods\`.
  - `LARP_MODS_EXTRA=C:\path\to\mod.dll` — explicitly load DLL path(s) before scanning `mods\` (deduplicated by filename).

### 5. Source-Level Compatibility Option (for custom LARP builds)
If you compile LARP from source yourself, you can apply the same logic directly in `crates/larp-hle/src/modules/xstore.rs` inside `license_for_durables_async` by checking your configured Store IDs and passing `owned` to `license_for(owned, block)` instead of hardcoding `false`.

---

## Building from source

Requires Windows x64 with `clang-cl.exe` (required for x64 naked inline-asm thunks in `loader\loader.c`) + `lld-link.exe` (or MSVC `link.exe`), with either:
- System Visual Studio C++ Build Tools / Windows 10 SDK (`INCLUDE`/`LIB` set), **or**
- Portable LLVM + `xwin-sdk`.

```powershell
.\build.ps1       # Compile DLLs into dist\
.\package.ps1     # Build and create dist\larp-mod-loader-v1.1.0-win64.zip + SHA256SUMS.txt
```

Outputs are written to `dist\`:
- `dist\xinput1_4.dll`
- `dist\mods\xstore-durables.dll`
- `dist\mods\title-patch.dll`
- `dist\mods\freecam-benchmark.dll`
- `dist\mods\mods.example.conf`
- `dist\mods\durables.example.txt`
- `dist\mods\title-patches.example.txt`
- `dist\larp-mod-loader-v1.1.0-win64.zip`
- `dist\SHA256SUMS.txt`

---

## Testing

- `tests\test_loader.c` mocks LARP's `xstore::INTERFACES` + `VTABLE` layout in `.rdata`, loads `xinput1_4.dll`, verifies XInput forwarding to `System32\xinput1_4.dll`, verifies that the loader loads `mods\xstore-durables.dll`, and confirms inert mode, legacy `durables.txt`, and shared `mods.conf` (`[durables]`) behavior.
- `tests\test_title_patch.c` loads a mock `larp-image-*.dll` and verifies `mods\title-patch.dll` across 7 modes: inert mode, shared `mods.conf` (`[patches]`), `rva:`/`pat:` patching, `LARP_TITLE_PATCHES` (`;` and `,` lists), legacy `title-patches.txt` deduplication, >8 KB config files, 200-byte patches, expected-byte mismatch rejection, non-unique pattern refusal, >32-bit RVA rejection, out-of-image RVA skipping, and cross-page `VirtualProtect` preservation.

---

## Credits

- Title-image byte patcher (`mods/title-patch/`) and shared `mods.conf` design contributed by [@florishafkenscheid](https://github.com/florishafkenscheid) in [#1](https://github.com/Koscheiles/larp-mod-loader/pull/1).

---

## License

MIT — see [LICENSE](LICENSE).
