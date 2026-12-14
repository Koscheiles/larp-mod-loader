# LARP Mod Loader & XStore Offline Compatibility Layer

A lightweight, version-agnostic **mod loader** and **opt-in `XStore` offline compatibility plugin** for the [LARP](https://github.com/larpcity/larp) Xbox Series compatibility layer on Windows x64.

---

## TL;DR — "I'm dumb, what does this do?"

- **What is LARP?** LARP is an offline Xbox Series compatibility layer for Windows. Because it runs offline (no Xbox Live / Microsoft Store), its built-in `XStore` stub reports the base game as owned, but always says **"no add-ons / durables owned"**.
- **Why not just patch `larp.exe`?** Binary patchers break every single time LARP updates (or if you use a custom/PR build), so you have to wait for a new patcher every release.
- **What does this do instead?**
  1. **`xinput1_4.dll`** sits next to `larp.exe` and adds a **`mods\` folder** to LARP (just like ASI Loader / `dinput8.dll` in other PC games).
  2. **`mods\xstore-durables.dll`** is an **opt-in compatibility plugin** that tells LARP's offline `XStore` stub to treat whatever Store IDs you put in `durables.txt` as present.
  3. **Your `larp.exe` stays 100% untouched** and it keeps working across LARP updates automatically.
- **Is it safe / does it touch Windows?** It **never** modifies `C:\Windows\System32\xinput1_4.dll` or any other game. Delete the files and everything is back to 100% stock. By default (with no `durables.txt`), the plugin does **nothing at all**.

---

## Step-by-Step Setup Guide

1. **Download** `larp-mod-loader-v1.0.0-win64.zip` from the [Releases](https://github.com/Koscheiles/larp-mod-loader/releases) page and extract it.
2. **Place the files** in your LARP folder like this:
   ```text
   Your-LARP-Folder\
   ├── bin\
   │   ├── larp.exe                   <-- untouched stock (or custom) LARP
   │   └── xinput1_4.dll              <-- copy from zip
   └── mods\
       ├── xstore-durables.dll        <-- copy from zip
       ├── title-patch.dll            <-- optional: byte patches for the title image
       └── mods.conf                  <-- one shared config: [durables] + [patches]
   ```
   *(You can also put `mods\` inside `bin\mods\` or put `durables.txt` in the LARP root folder — both are checked automatically.)*
3. **Configure `durables.txt`**: open `mods\durables.txt` in Notepad and add any 12-character Xbox Store IDs you want LARP's offline `XStore` stub to report as present, one per line (lines starting with `#` or `;` are comments; `*` enables all):
   ```text
   # One Store ID per line
   9XXXXXXXXXXX
   ```
4. **Launch LARP normally** (`series-x.cmd` / `series-s.cmd`). That's it!

### TL;DR — How to check it's working
While the game is running, open PowerShell and run:
```powershell
(Get-Process larp).Modules | Where-Object { $_.ModuleName -match 'xinput1_4|xstore-durables' } | Select-Object ModuleName, FileName
```
- Seeing `xinput1_4.dll` (from your LARP `bin\` folder) + `xstore-durables.dll` (from `mods\`) confirms the loader and plugin are active.
- You can also verify via LARP's debug log (`RUST_LOG=larp_hle::modules::xstore=debug`): Store IDs **not** in `durables.txt` log `store: durable not owned`, while Store IDs **in** `durables.txt` are intercepted and redirected to `license_for_package_async`.
- Finally, any configured offline durable entitlements will appear as present in-game.

### Updating LARP later
Just drop the same `xinput1_4.dll` into the new LARP version's `bin\` folder and copy/link your `mods\` folder — no new patcher needed.

### Disabling or uninstalling
- **Temporarily disable all mods**: set environment variable `LARP_MODS_DISABLE=1`.
- **Disable only `xstore-durables`**: delete or empty `durables.txt`, or remove `mods\xstore-durables.dll`.
- **Uninstall completely**: delete `bin\xinput1_4.dll` and the `mods\` folder.

---

## How it works (all 3 compatibility approaches)

This repository documents and implements three clean ways to handle offline `XStore` durable compatibility in LARP without per-version `.exe` deltas:

### 1. Generic `xinput1_4.dll` Mod Loader (`loader/`)
- `larp.exe` imports `xinput1_4.dll` directly (not a Windows KnownDLL).
- `loader/loader.c` transparently forwards all 14 `xinput1_4.dll` exports (named + ordinals 100–109) to `C:\Windows\System32\xinput1_4.dll`.
- Spawns a helper thread outside the Windows loader lock to `LoadLibraryW` every `*.dll` and `*.asi` in `bin\mods\` and `<larp_root>\mods\`.

### 2. Strictly Opt-In `xstore-durables.dll` Compatibility Plugin (`mods/xstore-durables/`)
- **Zero hardcoded Store IDs.** Reads configured IDs from `mods\durables.txt`, `<larp_root>\durables.txt`, or `LARP_DURABLES`. If nothing is configured, it exits without touching LARP.
- Scans `larp.exe`'s `.rdata` for the fixed public GDK GUID pair `xstore::PROVIDER` (`0dd112ac-7c24-448c-b92b-3960fb5bd30c`) + `xstore::IID_2026` (`b09d803c-2414-4a05-82c6-66dfdc9e9a44`), follows `&xstore::OBJECT` → `xstore::VTABLE`, and hooks **slot 71** (`0x238`, `license_for_durables_async`).
- For configured Store IDs, it lazily resolves the title's own package identifier via **slot 28/29** (`game_license_async` / `game_license_result`) + **slot 65** (`package_identifier`), then delegates to **slot 20** (`license_for_package_async`), which uses LARP's own `&VALID` handle and `xasync` completion machinery.
- Because it relies solely on LARP's public COM vtable ABI, there are no fragile instruction signatures or Rust ABI assumptions.

### Shared config: `mods.conf`
Both plugins read one optional file, `mods.conf` (beside the DLLs or in the
LARP root), so there is one file to edit instead of two:

```ini
[durables]
9XXXXXXXXXXX          # Store IDs the offline XStore reports as present ("*" = all)

[patches]
0x123456:41 42 43 44:c3   # rva:expected:new  (or pat:expected:new)
```

`[durables]` is read by `xstore-durables.dll`; `[patches]` by `title-patch.dll`.
The legacy `durables.txt` and `title-patches.txt` are still honored when
`mods.conf` is absent, so existing setups keep working.

### 3. Generic Title-Image Patcher (`mods/title-patch/`)
- A small plugin that applies `rva:expected:new` / `pat:expected:new` byte patches
  to the **title image** (the game, mapped as `larp-image-<hash>.dll`), the same
  format as LARP's own `LARP_TITLE_PATCH`.
- It waits for the title to be mapped, verifies each patch's `expected` bytes,
  and writes `new` over them. No RVAs or product IDs are compiled in — everything
  comes from `title-patches.txt` next to the DLL (or in the LARP root, or
  `LARP_TITLE_PATCHES`). With no config it does nothing.
- Use it when a fix belongs in the game image and you don't want to edit LARP's
  config or rebuild it.

### 4. Source-Level Compatibility Option (for custom LARP builds)
If you compile LARP from source yourself, you can apply the same logic directly in `crates/larp-hle/src/modules/xstore.rs` inside `license_for_durables_async` by checking your configured Store IDs and passing `owned` to `license_for(owned, block)` instead of hardcoding `false`.

---

## Building from source

Requires Windows x64 with either:
- Visual Studio C++ Build Tools (`cl.exe` + `link.exe` on `PATH`), **or**
- Portable LLVM (`clang-cl.exe` + `lld-link.exe`) + Windows 10 SDK / `xwin-sdk`.

```powershell
.\build.ps1
```

Outputs are written to `dist\`:
- `dist\xinput1_4.dll`
- `dist\mods\xstore-durables.dll`
- `dist\mods\durables.example.txt`

---

## Testing

`tests\test_loader.c` mocks LARP's `xstore::INTERFACES` + `VTABLE` layout in `.rdata`, loads `xinput1_4.dll`, verifies XInput forwarding to `System32\xinput1_4.dll`, verifies that the loader loads `mods\xstore-durables.dll`, and confirms both inert (no config) and active (configured IDs) behavior.

---

## License

MIT — see [LICENSE](LICENSE).
