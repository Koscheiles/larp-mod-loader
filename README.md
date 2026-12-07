# LARP Mod Loader & XStore Offline Compatibility Layer

A lightweight, version-agnostic **mod loader** and **opt-in `XStore` offline compatibility plugin** for the [LARP](https://github.com/larpcity/larp) Xbox Series compatibility layer on Windows x64.

Instead of rebuilding or binary-patching `larp.exe` on every LARP release, this project keeps `larp.exe` completely untouched and extends LARP's offline HLE runtime cleanly through a modular `mods\` folder.

---

## Why this exists

LARP is an offline Xbox Series compatibility layer: its HLE `XStore` module (`crates/larp-hle/src/modules/xstore.rs`) reports the base title's license as active locally, while `license_for_durables_async` unconditionally returns an invalid license handle because there is no online Microsoft Store connection.

Traditionally, enabling offline durable compatibility required recompiling `larp.exe` or distributing a per-version binary `.delta` patch that breaks on every LARP update or custom build.

This repository documents and implements **all three** clean ways to handle this as a compatibility layer:

### 1. Generic `xinput1_4.dll` Mod Loader (`loader/`)
- Drop `xinput1_4.dll` into LARP's `bin\` folder (next to `larp.exe`).
- Transparently forwards all 14 `xinput1_4.dll` exports (named + ordinals 100–109) to `C:\Windows\System32\xinput1_4.dll`.
- Never modifies Windows system files or `larp.exe`.
- Loads every `*.dll` and `*.asi` placed in `bin\mods\` or `<larp_root>\mods\` from a helper thread outside the Windows loader lock.
- Set `LARP_MODS_DISABLE=1` to temporarily bypass mod loading without removing any files.

### 2. Strictly Opt-In `xstore-durables.dll` Compatibility Mod (`mods/xstore-durables/`)
- A standalone plugin dropped into `mods\` that works across **any** LARP version (stock releases or custom builds).
- **Strictly opt-in — zero hardcoded Store IDs.** If no `durables.txt` (or `LARP_DURABLES`) is configured, the plugin leaves LARP's vtable completely untouched.
- When configured, it locates LARP's `xstore::INTERFACES` table in `.rdata` using the fixed public GDK GUID pair (`xstore::PROVIDER` + `xstore::IID_2026`), hooks `xstore::VTABLE[71]` (`license_for_durables_async`), and for configured Store IDs delegates to `xstore::VTABLE[20]` (`license_for_package_async`) using the title's own package identifier resolved via `VTABLE[28/29/65]`.
- Because it uses only LARP's public COM vtable ABI, it has no fragile instruction signatures or Rust ABI dependencies and survives LARP updates automatically.

### 3. Source-Level Compatibility Option (for custom LARP builds)
If you compile LARP from source yourself, you can achieve the same behavior directly in `crates/larp-hle/src/modules/xstore.rs` inside `license_for_durables_async` by reading your configured Store IDs (e.g. from a config file or environment variable) and passing `owned` to `license_for(owned, block)` instead of hardcoding `false`.

---

## Installation

1. Build (see below) or grab `xinput1_4.dll` and `mods\xstore-durables.dll` from `dist\`.
2. Copy `xinput1_4.dll` into your LARP `bin\` folder (next to `larp.exe`).
3. Create a `mods\` folder in your LARP root (or inside `bin\`) and copy `xstore-durables.dll` into it.
4. Copy `config\durables.example.txt` to `mods\durables.txt` (or `<larp_root>\durables.txt`) and list any offline durable Store IDs you want LARP's offline `XStore` stub to report as present (one 12-character Store ID per line, or `*` for all).

To remove the plugin, simply delete `mods\xstore-durables.dll` or clear `durables.txt`.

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

`tests\test_loader.c` mocks LARP's `xstore::INTERFACES` + `VTABLE` layout in `.rdata`, loads `xinput1_4.dll`, verifies XInput forwarding to `System32\xinput1_4.dll`, verifies that the loader loads `mods\xstore-durables.dll`, and confirms both opt-in (configured IDs routed to `license_for_package_async`) and inert (unconfigured IDs untouched) behavior.

---

## License

MIT — see [LICENSE](LICENSE).
