// GTA VI (Xbox Series 1.0.2.1 via LARP) Automated Loading Freecam Benchmark DLL
//
// Strictly opt-in: stays 100% inert unless GTA6_BENCH_ENABLE=1 is set in the environment.
// Zero static dxgi.dll / d3d12.dll imports (resolved dynamically only when enabled).
// Loaded automatically by larp-mod-loader (xinput1_4.dll -> mods\freecam-benchmark.dll).
//
// Hooks:
//   1. game_scarlett_master.exe script_tick (RVA 0x03DE2550) to drive the benchmark camera
//      and world streaming on the game's script thread under the GC mutator lock.
//   2. DX12 IDXGISwapChain3::Present (slot 8) and Present1 (slot 22) to capture exact
//      wall-clock presented frametimes (QueryPerformanceCounter) with zero GPU overhead.

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <psapi.h>
#include <d3d12.h>
#include <dxgi1_4.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <numeric>
#include <string>
#include <vector>

#include "loading_freecam_shots.hpp"

namespace {

using namespace gta6::benchmark::freecam;

// Additional verified 1.0.2.1 RVAs (from game_scarlett_master.exe)
namespace rva_ext {
    constexpr uint32_t kGetScriptHandler          = 0x00A54D90u;
    constexpr uint32_t kGetCurScriptId            = 0x04F61E80u; // void(u32* out_id)
    constexpr uint32_t kGcEnterMutator            = 0x00671590u;
    constexpr uint32_t kGcLeaveMutator            = 0x00671B00u;
    constexpr uint32_t PLAYER_PED_ID              = 0x04504480u;
    constexpr uint32_t GET_ENTITY_COORDS          = 0x03C09D00u;
    constexpr uint32_t SET_PLAYER_INVINCIBLE      = 0x04508020u;
    constexpr uint32_t SET_POLICE_IGNORE_PLAYER   = 0x03E90FF0u;
    constexpr uint32_t CLEAR_PLAYER_WANTED_LEVEL  = 0x03E83400u;

    // UI / pause & camInterface director globals (verified on GTA VI 1.0.2.1)
    constexpr uint32_t kUiFrontendActive          = 0x09848C01u; // u8
    constexpr uint32_t kUserPause                 = 0x0ABBE2E0u; // u8
    constexpr uint32_t kMenuPause                 = 0x0ABBE2E1u; // u8
    constexpr uint32_t kSysPause                  = 0x07446278u; // u8
    constexpr uint32_t kCamDirectorsPtr           = 0x08012930u; // camBaseDirector**
    constexpr uint32_t kCamDirectorsCnt           = 0x08012938u; // u16
    constexpr uint32_t kCamGameplayDir            = 0x099FECE8u; // camGameplayDirector* (prio 0)
    constexpr uint32_t kCamCinematicA             = 0x098C1470u; // camCinematicDirector* (prio 1)
    constexpr uint32_t kCamCinematicB             = 0x098C1478u; // camCinematicAltDirector* (prio 2)
    constexpr uint32_t kCamAnimScene1             = 0x098C14B0u; // camAnimSceneDirector_1* (prio 3)
    constexpr uint32_t kCamScriptDir              = 0x099FECF0u; // camScriptDirector* (prio 4)
    constexpr uint32_t kCamSwitchDir              = 0x098C1498u; // camSwitchDirector* (prio 5)
    constexpr uint32_t kCamAnimScene2             = 0x098C14B8u; // camAnimSceneDirector_2* (prio 6)
    constexpr uint32_t kCamAnimScene3             = 0x098C14C0u; // camAnimSceneDirector_3* (prio 7)
    constexpr uint32_t kCamDir1488                = 0x098C1488u; // higher-prio director (prio 11)
    constexpr uint32_t kCamDir14A0                = 0x098C14A0u; // higher-prio director (prio 12)
    constexpr uint32_t kCamDir1490                = 0x098C1490u; // highest-prio director (prio 13)
    constexpr uint32_t kCamDominantDir            = 0x098C14E8u; // camInterface::ms_DominantRenderedDirector*
}

// Exact 19-byte prologue verified on game_scarlett_master.exe (1.0.2.1) at RVA 0x03DE2550:
// push r15..rbx; sub rsp, 0x4d8
constexpr uint8_t kScriptTickPrologue[19] = {
    0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54,
    0x56, 0x57, 0x55, 0x53, 0x48, 0x81, 0xEC, 0xD8, 0x04, 0x00, 0x00
};

// ---------------------------------------------------------------------------
// Minimal x64 14-byte absolute jump inline hook (with safe detour chaining)
// ---------------------------------------------------------------------------
struct InlineHook {
    uint8_t*              target = nullptr;
    void*                 detour = nullptr;
    std::atomic<uint8_t*> trampoline{nullptr};
    size_t                patch_len = 0;
    uint8_t               orig_bytes[32] = {};
    bool                  chained = false;
    uint64_t              prev_chain_target = 0;
    std::atomic<bool>     installed{false};

    static bool is_abs_jmp14(const uint8_t* p) {
        return p[0] == 0xFF && p[1] == 0x25 &&
               p[2] == 0x00 && p[3] == 0x00 && p[4] == 0x00 && p[5] == 0x00;
    }

    static void write_abs_jmp(uint8_t* dst, const void* to) {
        dst[0] = 0xFF; dst[1] = 0x25;
        dst[2] = 0x00; dst[3] = 0x00; dst[4] = 0x00; dst[5] = 0x00;
        uint64_t addr = reinterpret_cast<uint64_t>(to);
        std::memcpy(dst + 6, &addr, 8);
    }

    bool install(void* target_fn, void* detour_fn, size_t len,
                 const uint8_t* expected_prefix, size_t expected_len) {
        if (installed.load(std::memory_order_acquire) || !target_fn || !detour_fn ||
            len < 14 || len > sizeof(orig_bytes)) {
            return false;
        }
        auto* t = reinterpret_cast<uint8_t*>(target_fn);

        // If another mod already installed a 14-byte FF 25 00 00 00 00 <imm64> detour here,
        // chain cleanly through its target rather than failing or corrupting its prologue.
        if (is_abs_jmp14(t)) {
            uint64_t existing = 0;
            std::memcpy(&existing, t + 6, 8);
            if (!existing || existing == reinterpret_cast<uint64_t>(detour_fn)) return false;

            target = t;
            detour = detour_fn;
            patch_len = 14;
            chained = true;
            prev_chain_target = existing;
            trampoline.store(reinterpret_cast<uint8_t*>(existing), std::memory_order_release);

            DWORD old_prot = 0;
            if (!VirtualProtect(t, 14, PAGE_EXECUTE_READWRITE, &old_prot)) {
                trampoline.store(nullptr, std::memory_order_release);
                return false;
            }
            InterlockedExchange64(reinterpret_cast<volatile LONG64*>(t + 6),
                                  static_cast<LONG64>(reinterpret_cast<uint64_t>(detour_fn)));
            VirtualProtect(t, 14, old_prot, &old_prot);
            FlushInstructionCache(GetCurrentProcess(), t, 14);
            installed.store(true, std::memory_order_release);
            return true;
        }

        if (expected_prefix && expected_len > 0 && std::memcmp(t, expected_prefix, expected_len) != 0) {
            return false;
        }
        auto* tramp = reinterpret_cast<uint8_t*>(
            VirtualAlloc(nullptr, len + 16, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
        if (!tramp) return false;

        std::memcpy(orig_bytes, t, len);
        std::memcpy(tramp, t, len);
        write_abs_jmp(tramp + len, t + len);
        FlushInstructionCache(GetCurrentProcess(), tramp, len + 14);

        target = t;
        detour = detour_fn;
        patch_len = len;
        chained = false;
        trampoline.store(tramp, std::memory_order_release);

        DWORD old_prot = 0;
        if (!VirtualProtect(t, len, PAGE_EXECUTE_READWRITE, &old_prot)) {
            trampoline.store(nullptr, std::memory_order_release);
            VirtualFree(tramp, 0, MEM_RELEASE);
            return false;
        }
        write_abs_jmp(t, detour_fn);
        for (size_t i = 14; i < len; ++i) t[i] = 0x90;
        VirtualProtect(t, len, old_prot, &old_prot);
        FlushInstructionCache(GetCurrentProcess(), t, len);
        installed.store(true, std::memory_order_release);
        return true;
    }

    void remove() {
        if (!installed.exchange(false, std::memory_order_acq_rel) || !target) return;
        // Only unhook if target still points directly to our detour (don't break a downstream chain)
        if (!is_abs_jmp14(target)) return;
        uint64_t cur = 0;
        std::memcpy(&cur, target + 6, 8);
        if (cur != reinterpret_cast<uint64_t>(detour)) return;

        DWORD old_prot = 0;
        if (chained) {
            if (VirtualProtect(target, 14, PAGE_EXECUTE_READWRITE, &old_prot)) {
                InterlockedExchange64(reinterpret_cast<volatile LONG64*>(target + 6),
                                      static_cast<LONG64>(prev_chain_target));
                VirtualProtect(target, 14, old_prot, &old_prot);
                FlushInstructionCache(GetCurrentProcess(), target, 14);
            }
            return;
        }
        if (VirtualProtect(target, patch_len, PAGE_EXECUTE_READWRITE, &old_prot)) {
            std::memcpy(target, orig_bytes, patch_len);
            VirtualProtect(target, patch_len, old_prot, &old_prot);
            FlushInstructionCache(GetCurrentProcess(), target, patch_len);
        }
    }

    template <typename Fn>
    Fn original() const {
        return reinterpret_cast<Fn>(trampoline.load(std::memory_order_acquire));
    }
};

// ---------------------------------------------------------------------------
// QPC timer, directory helper & logging
// ---------------------------------------------------------------------------
double g_qpc_inv_freq = 0.0;

void init_qpc() {
    LARGE_INTEGER f{};
    QueryPerformanceFrequency(&f);
    g_qpc_inv_freq = (f.QuadPart > 0) ? (1.0 / static_cast<double>(f.QuadPart)) : 1e-7;
}

double qpc_now_sec() {
    LARGE_INTEGER c{};
    QueryPerformanceCounter(&c);
    return static_cast<double>(c.QuadPart) * g_qpc_inv_freq;
}

void ensure_dir_tree(const std::string& dir) {
    if (dir.empty()) return;
    std::string cur;
    cur.reserve(dir.size());
    for (size_t i = 0; i < dir.size(); ++i) {
        char c = dir[i];
        cur.push_back(c);
        if ((c == '\\' || c == '/') && i > 0) {
            if (cur.size() == 3 && cur[1] == ':') continue; // skip "C:\"
            CreateDirectoryA(cur.c_str(), nullptr);
        }
    }
    CreateDirectoryA(cur.c_str(), nullptr);
}

std::mutex  g_log_mutex;
std::string g_log_path;

void log_write(const char* fmt, ...) {
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);

    SYSTEMTIME st{};
    GetLocalTime(&st);
    char line[1152];
    std::snprintf(line, sizeof(line), "[%02u:%02u:%02u.%03u] %s\n",
                  st.wHour, st.wMinute, st.wSecond, st.wMilliseconds, buf);

    OutputDebugStringA(line);
    std::lock_guard<std::mutex> lk(g_log_mutex);
    if (!g_log_path.empty()) {
        FILE* f = std::fopen(g_log_path.c_str(), "ab");
        if (f) {
            std::fputs(line, f);
            std::fclose(f);
        }
    }
}

// ---------------------------------------------------------------------------
// Configuration (from environment variables)
// ---------------------------------------------------------------------------
struct BenchConfig {
    bool                  enabled         = false;
    bool                  interactive     = false;
    bool                  auto_exit       = true;
    bool                  use_timecycle   = false;
    int                   lock_hour       = -1;     // -1 = keep save clock, 0..23 = lock clock
    float                 duration_override = 0.0f; // 0 = use native 8.0s duration
    float                 settle_sec      = 1.5f;
    float                 preload_min_sec = 1.0f;
    float                 preload_max_sec = 8.0f;
    float                 start_delay_sec = 2.5f;
    std::string           mode            = "tour";
    std::string           region_filter;
    std::string           out_dir;
    std::vector<uint32_t> playlist;
};

BenchConfig g_cfg;

std::string get_env_str(const char* name) {
    char buf[4096] = {};
    DWORD n = GetEnvironmentVariableA(name, buf, static_cast<DWORD>(sizeof(buf)));
    if (n == 0 || n >= sizeof(buf)) return {};
    return std::string(buf, n);
}

std::string to_lower_ascii(std::string s) {
    for (char& c : s) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + ('a' - 'A'));
    }
    return s;
}

std::string trim_ascii(const std::string& s) {
    size_t a = 0;
    while (a < s.size() && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    size_t b = s.size();
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

bool parse_bool_env(const char* name, bool def_val) {
    std::string v = to_lower_ascii(trim_ascii(get_env_str(name)));
    if (v.empty()) return def_val;
    return v == "1" || v == "true" || v == "yes" || v == "on";
}

float parse_float_env(const char* name, float def_val, float lo, float hi) {
    std::string v = trim_ascii(get_env_str(name));
    if (v.empty()) return def_val;
    char* end = nullptr;
    float f = std::strtof(v.c_str(), &end);
    if (end == v.c_str() || !std::isfinite(f)) return def_val;
    return std::clamp(f, lo, hi);
}

int parse_int_env(const char* name, int def_val, int lo, int hi) {
    std::string v = trim_ascii(get_env_str(name));
    if (v.empty()) return def_val;
    char* end = nullptr;
    long x = std::strtol(v.c_str(), &end, 10);
    if (end == v.c_str()) return def_val;
    return static_cast<int>(std::clamp<long>(x, lo, hi));
}

bool parse_strict_u32(const std::string& tok, long& out) {
    std::string t = trim_ascii(tok);
    if (t.empty()) return false;
    for (char c : t) {
        if (!std::isdigit(static_cast<unsigned char>(c))) return false;
    }
    char* end = nullptr;
    long v = std::strtol(t.c_str(), &end, 10);
    if (end != t.c_str() + t.size()) return false;
    out = v;
    return true;
}

void parse_indices_list(const std::string& spec, std::vector<uint32_t>& out) {
    size_t pos = 0;
    while (pos < spec.size()) {
        size_t comma = spec.find(',', pos);
        std::string tok = trim_ascii((comma == std::string::npos) ? spec.substr(pos) : spec.substr(pos, comma - pos));
        pos = (comma == std::string::npos) ? spec.size() : comma + 1;
        if (tok.empty()) continue;

        size_t dash = tok.find('-');
        if (dash != std::string::npos) {
            long a = 0, b = 0;
            if (!parse_strict_u32(tok.substr(0, dash), a) || !parse_strict_u32(tok.substr(dash + 1), b)) {
                continue;
            }
            if (a > b) std::swap(a, b);
            a = std::max<long>(0, a);
            b = std::min<long>(static_cast<long>(kLoadingFreecamShotCount) - 1, b);
            for (long i = a; i <= b; ++i) out.push_back(static_cast<uint32_t>(i));
        } else {
            long a = 0;
            if (parse_strict_u32(tok, a) && a >= 0 && a < static_cast<long>(kLoadingFreecamShotCount)) {
                out.push_back(static_cast<uint32_t>(a));
            }
        }
    }
}

void load_config() {
    g_cfg.enabled = parse_bool_env("GTA6_BENCH_ENABLE", false);
    if (!g_cfg.enabled) return;

    g_cfg.mode = to_lower_ascii(trim_ascii(get_env_str("GTA6_BENCH_MODE")));
    if (g_cfg.mode.empty()) g_cfg.mode = "tour";
    g_cfg.interactive       = (g_cfg.mode == "interactive");
    g_cfg.auto_exit         = parse_bool_env("GTA6_BENCH_AUTO_EXIT", !g_cfg.interactive);
    g_cfg.use_timecycle     = parse_bool_env("GTA6_BENCH_TIMECYCLE", false);
    g_cfg.lock_hour         = parse_int_env("GTA6_BENCH_HOUR", -1, -1, 23);
    g_cfg.duration_override = parse_float_env("GTA6_BENCH_DURATION", 0.0f, 0.0f, 60.0f);
    g_cfg.settle_sec        = parse_float_env("GTA6_BENCH_SETTLE", 1.5f, 0.1f, 15.0f);
    g_cfg.preload_min_sec   = parse_float_env("GTA6_BENCH_PRELOAD_MIN", 1.0f, 0.1f, 10.0f);
    g_cfg.preload_max_sec   = parse_float_env("GTA6_BENCH_PRELOAD_TIMEOUT", 8.0f, 1.0f, 30.0f);
    g_cfg.start_delay_sec   = parse_float_env("GTA6_BENCH_START_DELAY", 2.5f, 0.2f, 30.0f);
    g_cfg.region_filter     = to_lower_ascii(trim_ascii(get_env_str("GTA6_BENCH_REGION")));
    g_cfg.out_dir           = trim_ascii(get_env_str("GTA6_BENCH_OUT"));

    if (g_cfg.out_dir.empty()) {
        char tmp[MAX_PATH] = {};
        GetCurrentDirectoryA(MAX_PATH, tmp);
        g_cfg.out_dir = std::string(tmp) + "\\benchmark-results";
    }
    ensure_dir_tree(g_cfg.out_dir);
    g_log_path = g_cfg.out_dir + "\\bench.log";

    std::string shots_spec = trim_ascii(get_env_str("GTA6_BENCH_SHOTS"));
    if (!shots_spec.empty()) {
        parse_indices_list(shots_spec, g_cfg.playlist);
        if (g_cfg.playlist.empty()) {
            log_write("[bench] WARNING: GTA6_BENCH_SHOTS='%s' parsed to 0 valid indices; falling back to 16-shot tour.", shots_spec.c_str());
        }
    } else if (g_cfg.mode == "all" || g_cfg.mode == "interactive") {
        g_cfg.playlist.reserve(kLoadingFreecamShotCount);
        for (uint32_t i = 0; i < static_cast<uint32_t>(kLoadingFreecamShotCount); ++i) {
            g_cfg.playlist.push_back(i);
        }
    } else if (g_cfg.mode == "region" && !g_cfg.region_filter.empty()) {
        for (const auto& s : kLoadingFreecamShots) {
            std::string reg = to_lower_ascii(s.region ? s.region : "");
            std::string lm  = to_lower_ascii(s.nearest_landmark ? s.nearest_landmark : "");
            if (reg.find(g_cfg.region_filter) != std::string::npos ||
                lm.find(g_cfg.region_filter) != std::string::npos) {
                g_cfg.playlist.push_back(s.index);
            }
        }
        if (g_cfg.playlist.empty()) {
            log_write("[bench] WARNING: GTA6_BENCH_REGION='%s' matched 0 shots; falling back to 16-shot tour.", g_cfg.region_filter.c_str());
        }
    } else {
        for (uint32_t idx : kBenchmarkTourIndices) g_cfg.playlist.push_back(idx);
    }

    int max_shots = parse_int_env("GTA6_BENCH_MAX_SHOTS", 0, 0, static_cast<int>(kLoadingFreecamShotCount));
    if (max_shots > 0 && static_cast<size_t>(max_shots) < g_cfg.playlist.size()) {
        g_cfg.playlist.resize(static_cast<size_t>(max_shots));
    }
    if (g_cfg.playlist.empty()) {
        for (uint32_t idx : kBenchmarkTourIndices) g_cfg.playlist.push_back(idx);
    }
}

// ---------------------------------------------------------------------------
// RAGE 9 NativeCall ABI (16-byte Vec3, 16-byte Handle, GC mutator lock)
// ---------------------------------------------------------------------------
struct Handle {
    uint64_t lo = 0;
    uint64_t hi = 0;
    bool valid() const { return lo != 0 || hi != 0; }
};

struct NativeCallCtx {
    uint64_t* args;
    uint64_t* result;
    int32_t   arg_count;
    int32_t   reserved;
};

using NativeHandler = void(*)(NativeCallCtx* ctx);

std::atomic<uintptr_t> g_game_base{0};

bool seh_invoke_native(NativeHandler fn, NativeCallCtx* ctx) {
    __try {
        fn(ctx);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

void* seh_get_script_handler(uintptr_t base) {
    if (!base) return nullptr;
    __try {
        return reinterpret_cast<void*(*)()>(base + rva_ext::kGetScriptHandler)();
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return nullptr;
    }
}

bool seh_is_vm_running(void* script_thread) {
    if (!script_thread) return false;
    __try {
        return *(reinterpret_cast<const uint8_t*>(script_thread) + 0x10) == 1u;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool seh_is_ui_or_paused(uintptr_t base) {
    if (!base) return false;
    __try {
        uint8_t ui = *reinterpret_cast<const uint8_t*>(base + rva_ext::kUiFrontendActive);
        uint8_t up = *reinterpret_cast<const uint8_t*>(base + rva_ext::kUserPause);
        uint8_t mp = *reinterpret_cast<const uint8_t*>(base + rva_ext::kMenuPause);
        uint8_t sp = *reinterpret_cast<const uint8_t*>(base + rva_ext::kSysPause);
        return (ui != 0 || up != 0 || mp != 0 || sp != 0);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

uint32_t seh_get_current_script_id(uintptr_t base) {
    if (!base) return 0;
    uint32_t id = 0;
    __try {
        reinterpret_cast<void(*)(uint32_t*)>(base + rva_ext::kGetCurScriptId)(&id);
        return id;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

struct CamDirectorInfo {
    bool        ok           = false;
    bool        gameplay_dom = false;
    bool        script_dom   = false;
    int         dom_idx      = -1;
    int         script_idx   = -1;
    const char* dom_name     = "unknown";
};

bool seh_read_cam_directors(uintptr_t base, CamDirectorInfo* out) {
    out->ok = false;
    out->gameplay_dom = false;
    out->script_dom = false;
    out->dom_idx = -1;
    out->script_idx = -1;
    out->dom_name = "unknown";
    if (!base) return false;
    __try {
        uintptr_t dom  = *reinterpret_cast<const uintptr_t*>(base + rva_ext::kCamDominantDir);
        uintptr_t gp   = *reinterpret_cast<const uintptr_t*>(base + rva_ext::kCamGameplayDir);
        uintptr_t cina = *reinterpret_cast<const uintptr_t*>(base + rva_ext::kCamCinematicA);
        uintptr_t cinb = *reinterpret_cast<const uintptr_t*>(base + rva_ext::kCamCinematicB);
        uintptr_t an1  = *reinterpret_cast<const uintptr_t*>(base + rva_ext::kCamAnimScene1);
        uintptr_t sc   = *reinterpret_cast<const uintptr_t*>(base + rva_ext::kCamScriptDir);
        uintptr_t sw   = *reinterpret_cast<const uintptr_t*>(base + rva_ext::kCamSwitchDir);
        uintptr_t an2  = *reinterpret_cast<const uintptr_t*>(base + rva_ext::kCamAnimScene2);
        uintptr_t an3  = *reinterpret_cast<const uintptr_t*>(base + rva_ext::kCamAnimScene3);
        uintptr_t d88  = *reinterpret_cast<const uintptr_t*>(base + rva_ext::kCamDir1488);
        uintptr_t da0  = *reinterpret_cast<const uintptr_t*>(base + rva_ext::kCamDir14A0);
        uintptr_t d90  = *reinterpret_cast<const uintptr_t*>(base + rva_ext::kCamDir1490);

        out->gameplay_dom = (dom != 0 && gp != 0 && dom == gp);
        out->script_dom   = (dom != 0 && sc != 0 && dom == sc);

        if (dom == 0)             out->dom_name = "null";
        else if (dom == gp)       out->dom_name = "camGameplayDirector";
        else if (dom == cina)     out->dom_name = "camCinematicDirector";
        else if (dom == cinb)     out->dom_name = "camCinematicAltDirector";
        else if (dom == an1)      out->dom_name = "camAnimSceneDirector_1";
        else if (dom == sc)       out->dom_name = "camScriptDirector";
        else if (dom == sw)       out->dom_name = "camSwitchDirector";
        else if (dom == an2)      out->dom_name = "camAnimSceneDirector_2";
        else if (dom == an3)      out->dom_name = "camAnimSceneDirector_3";
        else if (dom == d88)      out->dom_name = "camDir_1488";
        else if (dom == da0)      out->dom_name = "camDir_14A0";
        else if (dom == d90)      out->dom_name = "camDir_1490";
        else                      out->dom_name = "other_director";

        const uintptr_t* arr = *reinterpret_cast<const uintptr_t* const*>(base + rva_ext::kCamDirectorsPtr);
        uint16_t cnt = *reinterpret_cast<const uint16_t*>(base + rva_ext::kCamDirectorsCnt);
        if (arr && cnt > 0 && cnt <= 32) {
            for (uint16_t i = 0; i < cnt; ++i) {
                if (dom && arr[i] == dom) out->dom_idx = static_cast<int>(i);
                if (sc  && arr[i] == sc)  out->script_idx = static_cast<int>(i);
            }
        }
        out->ok = true;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool seh_gc_enter_mutator(uintptr_t base) {
    if (!base) return false;
    __try {
        reinterpret_cast<void(*)()>(base + rva_ext::kGcEnterMutator)();
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

void seh_gc_leave_mutator(uintptr_t base) {
    if (!base) return;
    __try {
        reinterpret_cast<void(*)()>(base + rva_ext::kGcLeaveMutator)();
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

struct ScopedGcMutatorLock {
    uintptr_t base_ = 0;
    bool      locked_ = false;
    explicit ScopedGcMutatorLock(uintptr_t b) : base_(b) { locked_ = seh_gc_enter_mutator(base_); }
    ~ScopedGcMutatorLock() { if (locked_) seh_gc_leave_mutator(base_); }
    bool acquired() const { return locked_; }
};

class NativeCall {
public:
    void push_u64(uint64_t v) { if (argc_ < 32) args_[argc_++] = v; }
    void push_u32(uint32_t v) { push_u64(static_cast<uint64_t>(v)); }
    void push_i32(int32_t v)  { push_u64(static_cast<uint64_t>(static_cast<uint32_t>(v))); }
    void push_bool(bool v)    { push_u64(v ? 1ull : 0ull); }
    void push_f32(float v) {
        uint32_t bits = 0;
        std::memcpy(&bits, &v, 4);
        push_u64(static_cast<uint64_t>(bits));
    }
    void push_handle(Handle h) { push_u64(h.lo); push_u64(h.hi); }
    void push_vec3(Vec3 v) {
        uint32_t bx = 0, by = 0, bz = 0;
        std::memcpy(&bx, &v.x, 4);
        std::memcpy(&by, &v.y, 4);
        std::memcpy(&bz, &v.z, 4);
        push_u64(static_cast<uint64_t>(bx) | (static_cast<uint64_t>(by) << 32));
        push_u64(static_cast<uint64_t>(bz));
    }

    bool invoke(uint32_t native_rva) {
        uintptr_t base = g_game_base.load(std::memory_order_acquire);
        if (!base || native_rva == 0) return false;
        auto fn = reinterpret_cast<NativeHandler>(base + native_rva);
        NativeCallCtx ctx{args_, rets_, argc_, 0};
        return seh_invoke_native(fn, &ctx);
    }

    int32_t ret_i32() const { return static_cast<int32_t>(static_cast<uint32_t>(rets_[0] & 0xFFFFFFFFull)); }
    bool    ret_bool() const { return (rets_[0] & 0xFFFFFFFFull) != 0; }
    Handle  ret_handle() const { return Handle{rets_[0], rets_[1]}; }
    Vec3    ret_vec3() const {
        uint32_t bx = static_cast<uint32_t>(rets_[0] & 0xFFFFFFFFull);
        uint32_t by = static_cast<uint32_t>(rets_[0] >> 32);
        uint32_t bz = static_cast<uint32_t>(rets_[1] & 0xFFFFFFFFull);
        Vec3 v{};
        std::memcpy(&v.x, &bx, 4);
        std::memcpy(&v.y, &by, 4);
        std::memcpy(&v.z, &bz, 4);
        return v;
    }

private:
    uint64_t args_[32] = {};
    uint64_t rets_[4]  = {};
    int32_t  argc_     = 0;
};

// Typed native wrappers (all ABIs verified on GTA VI 1.0.2.1)
Handle n_player_ped_id() { NativeCall c; return c.invoke(rva_ext::PLAYER_PED_ID) ? c.ret_handle() : Handle{}; }
Vec3 n_get_entity_coords(Handle h) {
    if (!h.valid()) return {};
    NativeCall c; c.push_handle(h); c.push_bool(true);
    return c.invoke(rva_ext::GET_ENTITY_COORDS) ? c.ret_vec3() : Vec3{};
}
void n_set_player_invincible(bool on) {
    NativeCall c; c.push_i32(0); c.push_bool(on); c.invoke(rva_ext::SET_PLAYER_INVINCIBLE);
}
void n_set_police_ignore(Handle ped, bool on) {
    if (!ped.valid()) return;
    NativeCall c; c.push_handle(ped); c.push_bool(on); c.invoke(rva_ext::SET_POLICE_IGNORE_PLAYER);
}
void n_clear_wanted(Handle ped) {
    if (!ped.valid()) return;
    NativeCall c; c.push_handle(ped); c.invoke(rva_ext::CLEAR_PLAYER_WANTED_LEVEL);
}
bool n_is_loading_screen_active() {
    NativeCall c; return c.invoke(rva::GET_IS_LOADING_SCREEN_ACTIVE) ? c.ret_bool() : false;
}
bool n_is_screen_faded_in() {
    NativeCall c; return c.invoke(rva::IS_SCREEN_FADED_IN) ? c.ret_bool() : true;
}
int32_t n_create_cam_with_params(Vec3 pos, Vec3 rot_rad, float fov_deg) {
    NativeCall c;
    c.push_u32(rva::kDefaultScriptedCameraHash);
    c.push_vec3(pos);
    c.push_vec3(rot_rad);
    c.push_f32(fov_deg);
    c.push_bool(true);
    c.push_i32(2); // ZXY
    return c.invoke(rva::CREATE_CAMERA_WITH_PARAMS) ? c.ret_i32() : -1;
}
bool n_does_cam_exist(int32_t cam) {
    if (cam < 0) return false;
    NativeCall c; c.push_i32(cam);
    return c.invoke(rva::DOES_CAM_EXIST) ? c.ret_bool() : false;
}
bool n_is_cam_active(int32_t cam) {
    if (cam < 0) return false;
    NativeCall c; c.push_i32(cam);
    return c.invoke(rva::IS_CAM_ACTIVE) ? c.ret_bool() : false;
}
bool n_is_cam_rendering(int32_t cam) {
    if (cam < 0) return false;
    NativeCall c; c.push_i32(cam);
    return c.invoke(rva::IS_CAM_RENDERING) ? c.ret_bool() : false;
}
void n_set_cam_active(int32_t cam, bool active) {
    if (cam < 0) return;
    NativeCall c; c.push_i32(cam); c.push_bool(active);
    c.invoke(rva::SET_CAM_ACTIVE);
}
void n_set_cam_coord(int32_t cam, Vec3 pos) {
    NativeCall c; c.push_i32(cam); c.push_vec3(pos); c.push_bool(false);
    c.invoke(rva::SET_CAM_COORD);
}
void n_set_cam_rot(int32_t cam, Vec3 rot_rad) {
    NativeCall c; c.push_i32(cam); c.push_vec3(rot_rad); c.push_i32(2); c.push_bool(false);
    c.invoke(rva::SET_CAM_ROT);
}
void n_set_cam_fov(int32_t cam, float fov_deg) {
    NativeCall c; c.push_i32(cam); c.push_f32(fov_deg);
    c.invoke(rva::SET_CAM_FOV);
}
void n_render_script_cams(bool on) {
    NativeCall c;
    // When turning OFF (on == false), arg5 = true forces camScriptDirector::ForceStopRendering
    // (0x14322acb0), clearing m_RenderingScriptIds unconditionally so teardown never soft-locks.
    c.push_bool(on); c.push_bool(false); c.push_i32(0);
    c.push_bool(true); c.push_bool(!on); c.push_i32(0);
    c.invoke(rva::RENDER_SCRIPT_CAMS);
}
void n_destroy_cam(int32_t cam) {
    if (cam < 0) return;
    // arg2 = true destroys across all script handlers (0x140bd3130) so camera never leaks.
    NativeCall c; c.push_i32(cam); c.push_bool(true);
    c.invoke(rva::DESTROY_CAM);
}
void n_set_focus_pos_and_vel(Vec3 pos, Vec3 vel) {
    NativeCall c; c.push_vec3(pos); c.push_vec3(vel);
    c.invoke(rva::SET_FOCUS_POS_AND_VEL);
}
void n_clear_focus() { NativeCall c; c.invoke(rva::CLEAR_FOCUS); }
bool n_load_scene_start_sphere(Vec3 pos, float radius) {
    NativeCall c; c.push_vec3(pos); c.push_f32(radius); c.push_i32(0);
    return c.invoke(rva::LOAD_SCENE_START_SPHERE) ? c.ret_bool() : false;
}
bool n_is_load_scene_loaded() {
    NativeCall c; return c.invoke(rva::IS_LOAD_SCENE_LOADED) ? c.ret_bool() : false;
}
void n_load_scene_stop() { NativeCall c; c.invoke(rva::LOAD_SCENE_STOP); }
void n_set_clock_time(int hour, int minute, int sec) {
    NativeCall c; c.push_i32(hour); c.push_i32(minute); c.push_i32(sec); c.push_bool(false);
    c.invoke(rva::SET_CLOCK_TIME);
}
void n_set_timecycle(uint32_t hash) {
    NativeCall c; c.push_u32(hash); c.invoke(rva::SET_TIMECYCLE_MODIFIER);
}
void n_clear_timecycle() { NativeCall c; c.invoke(rva::CLEAR_TIMECYCLE_MODIFIER); }

// ---------------------------------------------------------------------------
// DX12 Present / Present1 frametime recorder (zero GPU overhead, dynamic load)
// ---------------------------------------------------------------------------
struct FrameSample {
    double elapsed_ms;
    double dt_ms;
};

using PresentFn  = HRESULT(WINAPI*)(IDXGISwapChain3* sc, UINT sync_interval, UINT flags);
using Present1Fn = HRESULT(WINAPI*)(IDXGISwapChain3* sc, UINT sync_interval, UINT flags, const DXGI_PRESENT_PARAMETERS* params);
using CreateDXGIFactory1Fn = HRESULT(WINAPI*)(REFIID riid, void** ppFactory);
using D3D12CreateDeviceFn  = HRESULT(WINAPI*)(IUnknown* pAdapter, D3D_FEATURE_LEVEL minLevel, REFIID riid, void** ppDevice);

void**                        g_sc_vtable = nullptr;
std::atomic<PresentFn>        g_orig_present{nullptr};
std::atomic<Present1Fn>       g_orig_present1{nullptr};
std::atomic<uint64_t>         g_present_seq{0};
std::atomic<HWND>             g_game_hwnd{nullptr};
std::atomic<HWND>             g_probe_hwnd{nullptr};
std::atomic<bool>             g_recording{false};
std::atomic<bool>             g_frame_valid{false};
std::atomic<bool>             g_saw_pause_during_sweep{false};
std::atomic<bool>             g_discard_first_frame{false};
std::atomic<double>           g_sweep_start_qpc{0.0};
std::atomic<bool>             g_stop_threads{false};
std::atomic<bool>             g_finished{false};

std::mutex                    g_ft_mutex;
IDXGISwapChain3*              g_primary_sc = nullptr;
double                        g_last_present_qpc = 0.0;
std::vector<FrameSample>      g_present_samples;

// Guard against Present1 internally calling Present on the same swapchain
thread_local bool tls_in_present = false;

void on_dxgi_present_completed(IDXGISwapChain3* sc, HRESULT hr, UINT flags) {
    if (!sc || hr != S_OK || (flags & DXGI_PRESENT_TEST)) return;

    double now = qpc_now_sec();
    std::lock_guard<std::mutex> lk(g_ft_mutex);

    // Handle initial bind AND LARP swapchain recreation (Issue #1325: initial window destroyed
    // around frame 3 and replaced with a new swapchain). Rebind if current primary window died
    // or hasn't presented for >0.75s while another valid >=320x200 swapchain is actively presenting.
    HWND cur_hwnd = g_game_hwnd.load(std::memory_order_relaxed);
    bool primary_stale = (g_primary_sc == nullptr) ||
                         (cur_hwnd != nullptr && !IsWindow(cur_hwnd)) ||
                         (g_last_present_qpc > 0.0 && (now - g_last_present_qpc) > 0.75);

    if (sc != g_primary_sc) {
        if (!primary_stale) return;
        DXGI_SWAP_CHAIN_DESC desc{};
        if (FAILED(sc->GetDesc(&desc)) || !desc.OutputWindow ||
            desc.OutputWindow == g_probe_hwnd.load(std::memory_order_relaxed) ||
            desc.BufferDesc.Width < 320 || desc.BufferDesc.Height < 200) {
            return;
        }
        g_primary_sc = sc;
        g_game_hwnd.store(desc.OutputWindow, std::memory_order_release);
        g_last_present_qpc = now;
        g_present_seq.fetch_add(1, std::memory_order_release);
        return;
    }

    double prev = g_last_present_qpc;
    g_last_present_qpc = now;
    g_present_seq.fetch_add(1, std::memory_order_release);

    if (g_recording.load(std::memory_order_acquire) && prev > 0.0) {
        uintptr_t base = g_game_base.load(std::memory_order_acquire);
        if (base && seh_is_ui_or_paused(base)) {
            g_saw_pause_during_sweep.store(true, std::memory_order_release);
            g_discard_first_frame.store(true, std::memory_order_release);
            return;
        }
        if (!g_frame_valid.load(std::memory_order_acquire)) {
            g_discard_first_frame.store(true, std::memory_order_release);
            return;
        }
        if (g_discard_first_frame.exchange(false, std::memory_order_acq_rel)) {
            return;
        }
        double dt_ms = (now - prev) * 1000.0;
        if (dt_ms > 0.05 && dt_ms < 30000.0) {
            double elapsed_ms = (now - g_sweep_start_qpc.load(std::memory_order_relaxed)) * 1000.0;
            if (g_present_samples.size() < 65536) {
                g_present_samples.push_back(FrameSample{elapsed_ms, dt_ms});
            }
        }
    }
}

HRESULT WINAPI hook_present(IDXGISwapChain3* sc, UINT sync_interval, UINT flags) {
    PresentFn orig = g_orig_present.load(std::memory_order_acquire);
    bool outer = !tls_in_present;
    tls_in_present = true;
    HRESULT hr = orig ? orig(sc, sync_interval, flags) : S_OK;
    if (outer) {
        tls_in_present = false;
        on_dxgi_present_completed(sc, hr, flags);
    }
    return hr;
}

HRESULT WINAPI hook_present1(IDXGISwapChain3* sc, UINT sync_interval, UINT flags, const DXGI_PRESENT_PARAMETERS* params) {
    Present1Fn orig = g_orig_present1.load(std::memory_order_acquire);
    bool outer = !tls_in_present;
    tls_in_present = true;
    HRESULT hr = orig ? orig(sc, sync_interval, flags, params) : S_OK;
    if (outer) {
        tls_in_present = false;
        on_dxgi_present_completed(sc, hr, flags);
    }
    return hr;
}

bool patch_vtable_slot_atomic(void** vt, size_t idx, void* rep, void** out_orig) {
    if (!vt) return false;
    DWORD old_prot = 0;
    if (!VirtualProtect(&vt[idx], sizeof(void*), PAGE_READWRITE, &old_prot)) return false;
    void* prev = InterlockedExchangePointer(&vt[idx], rep);
    if (out_orig) *out_orig = prev;
    VirtualProtect(&vt[idx], sizeof(void*), old_prot, &old_prot);
    return true;
}

void unpatch_vtable_slot_if_ours(void** vt, size_t idx, void* expected_ours, void* restore_orig) {
    if (!vt || !restore_orig) return;
    DWORD old_prot = 0;
    if (!VirtualProtect(&vt[idx], sizeof(void*), PAGE_READWRITE, &old_prot)) return;
    InterlockedCompareExchangePointer(&vt[idx], restore_orig, expected_ours);
    VirtualProtect(&vt[idx], sizeof(void*), old_prot, &old_prot);
}

DWORD WINAPI dx12_probe_thread_proc(LPVOID) {
    // Wait until LARP itself loads BOTH d3d12.dll and dxgi.dll (zero static imports!)
    HMODULE h_d3d12 = nullptr;
    HMODULE h_dxgi  = nullptr;
    while (!g_stop_threads.load(std::memory_order_acquire)) {
        h_d3d12 = GetModuleHandleW(L"d3d12.dll");
        h_dxgi  = GetModuleHandleW(L"dxgi.dll");
        if (h_d3d12 && h_dxgi) break;
        Sleep(200);
    }
    if (g_stop_threads.load(std::memory_order_acquire) || !h_d3d12 || !h_dxgi) return 0;
    Sleep(400);

    auto pCreateDXGIFactory1 = reinterpret_cast<CreateDXGIFactory1Fn>(GetProcAddress(h_dxgi, "CreateDXGIFactory1"));
    auto pD3D12CreateDevice  = reinterpret_cast<D3D12CreateDeviceFn>(GetProcAddress(h_d3d12, "D3D12CreateDevice"));
    if (!pCreateDXGIFactory1 || !pD3D12CreateDevice) {
        log_write("[dx12] WARNING: missing CreateDXGIFactory1/D3D12CreateDevice exports; using script_tick timing fallback.");
        return 0;
    }

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"Gta6BenchDX12ProbeWnd";
    RegisterClassExW(&wc);

    HWND phwnd = CreateWindowExW(0, wc.lpszClassName, L"", WS_OVERLAPPEDWINDOW,
                                 0, 0, 64, 64, nullptr, nullptr, wc.hInstance, nullptr);
    if (!phwnd) {
        UnregisterClassW(wc.lpszClassName, wc.hInstance);
        return 0;
    }
    g_probe_hwnd.store(phwnd, std::memory_order_release);

    IDXGIFactory4* factory = nullptr;
    ID3D12Device* dev = nullptr;
    ID3D12CommandQueue* queue = nullptr;
    IDXGISwapChain1* sc1 = nullptr;
    IDXGISwapChain3* sc3 = nullptr;

    do {
        if (FAILED(pCreateDXGIFactory1(__uuidof(IDXGIFactory4), reinterpret_cast<void**>(&factory)))) break;
        if (FAILED(pD3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_11_0, __uuidof(ID3D12Device), reinterpret_cast<void**>(&dev)))) break;
        D3D12_COMMAND_QUEUE_DESC qd{};
        qd.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
        if (FAILED(dev->CreateCommandQueue(&qd, __uuidof(ID3D12CommandQueue), reinterpret_cast<void**>(&queue)))) break;
        DXGI_SWAP_CHAIN_DESC1 scd{};
        scd.Width = 64; scd.Height = 64;
        scd.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        scd.BufferCount = 2;
        scd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        scd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        scd.SampleDesc.Count = 1;
        if (FAILED(factory->CreateSwapChainForHwnd(queue, phwnd, &scd, nullptr, nullptr, &sc1))) break;
        if (FAILED(sc1->QueryInterface(__uuidof(IDXGISwapChain3), reinterpret_cast<void**>(&sc3)))) break;

        g_sc_vtable = *reinterpret_cast<void***>(sc3);
        void* orig8  = nullptr;
        void* orig22 = nullptr;
        bool ok8  = patch_vtable_slot_atomic(g_sc_vtable, 8,  reinterpret_cast<void*>(&hook_present),  &orig8);
        bool ok22 = patch_vtable_slot_atomic(g_sc_vtable, 22, reinterpret_cast<void*>(&hook_present1), &orig22);
        if (ok8)  g_orig_present.store(reinterpret_cast<PresentFn>(orig8), std::memory_order_release);
        if (ok22) g_orig_present1.store(reinterpret_cast<Present1Fn>(orig22), std::memory_order_release);
        log_write("[dx12] IDXGISwapChain3 hooks: Present(8)=%s Present1(22)=%s",
                  ok8 ? "OK" : "FAILED", ok22 ? "OK" : "FAILED");
    } while (false);

    if (sc3) sc3->Release();
    if (sc1) sc1->Release();
    if (queue) queue->Release();
    if (dev) dev->Release();
    if (factory) factory->Release();
    DestroyWindow(phwnd);
    g_probe_hwnd.store(nullptr, std::memory_order_release);
    UnregisterClassW(wc.lpszClassName, wc.hInstance);
    return 0;
}

// ---------------------------------------------------------------------------
// Statistics & CSV/JSON reporting
// ---------------------------------------------------------------------------
struct ShotMetrics {
    uint32_t    shot_index = 0;
    std::string region;
    std::string landmark;
    double      preload_ms = 0.0;
    double      sweep_sec  = 0.0;
    size_t      frames     = 0;
    double      avg_fps    = 0.0;
    double      low1_fps   = 0.0;
    double      low01_fps  = 0.0;
    double      avg_ms     = 0.0;
    double      min_ms     = 0.0;
    double      p50_ms     = 0.0;
    double      p95_ms     = 0.0;
    double      p99_ms     = 0.0;
    double      max_ms     = 0.0;
    std::string timing_src = "dx12_present";
};

double percentile_sorted(const std::vector<double>& sorted, double p) {
    if (sorted.empty()) return 0.0;
    double idx = p * static_cast<double>(sorted.size() - 1);
    size_t lo = static_cast<size_t>(std::floor(idx));
    size_t hi = std::min(sorted.size() - 1, lo + 1);
    double frac = idx - static_cast<double>(lo);
    return sorted[lo] * (1.0 - frac) + sorted[hi] * frac;
}

double low_pct_fps_sorted(const std::vector<double>& sorted, double worst_fraction) {
    if (sorted.empty()) return 0.0;
    size_t n = sorted.size();
    size_t count = std::max<size_t>(1, static_cast<size_t>(std::ceil(static_cast<double>(n) * worst_fraction)));
    double sum = 0.0;
    for (size_t i = n - count; i < n; ++i) sum += sorted[i];
    double mean_worst_ms = sum / static_cast<double>(count);
    return (mean_worst_ms > 1e-6) ? (1000.0 / mean_worst_ms) : 0.0;
}

ShotMetrics compute_metrics(const LoadingFreecamShot& shot, double preload_ms, double sweep_sec,
                            const std::vector<FrameSample>& samples, const std::string& src) {
    ShotMetrics m{};
    m.shot_index = shot.index;
    m.region     = shot.region ? shot.region : "";
    m.landmark   = shot.nearest_landmark ? shot.nearest_landmark : "";
    m.preload_ms = preload_ms;
    m.sweep_sec  = sweep_sec;
    m.frames     = samples.size();
    m.timing_src = src;
    if (samples.empty()) return m;

    std::vector<double> dts;
    dts.reserve(samples.size());
    double sum = 0.0;
    for (const auto& s : samples) {
        dts.push_back(s.dt_ms);
        sum += s.dt_ms;
    }
    std::sort(dts.begin(), dts.end());
    m.avg_ms    = sum / static_cast<double>(dts.size());
    m.avg_fps   = (m.avg_ms > 1e-6) ? (1000.0 / m.avg_ms) : 0.0;
    m.min_ms    = dts.front();
    m.p50_ms    = percentile_sorted(dts, 0.50);
    m.p95_ms    = percentile_sorted(dts, 0.95);
    m.p99_ms    = percentile_sorted(dts, 0.99);
    m.max_ms    = dts.back();
    m.low1_fps  = low_pct_fps_sorted(dts, 0.01);
    m.low01_fps = low_pct_fps_sorted(dts, 0.001);
    return m;
}

std::string json_escape(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (char c : s) {
        if (c == '\\') out += "\\\\";
        else if (c == '"') out += "\\\"";
        else if (c == '\n') out += "\\n";
        else if (c == '\r') out += "\\r";
        else out += c;
    }
    return out;
}

std::string csv_escape(const std::string& s) {
    if (s.find_first_of(",\"\n\r") == std::string::npos) return s;
    std::string out = "\"";
    for (char c : s) {
        if (c == '"') out += "\"\"";
        else out += c;
    }
    out += "\"";
    return out;
}

std::vector<ShotMetrics> g_completed_shots;
std::vector<double>      g_all_frametimes_ms;
bool                     g_csv_headers_written = false;

void ensure_csv_headers() {
    if (g_csv_headers_written) return;
    g_csv_headers_written = true;
    {
        std::string p = g_cfg.out_dir + "\\shots.csv";
        FILE* f = std::fopen(p.c_str(), "wb");
        if (f) {
            std::fputs("playlist_pos,shot_index,region,nearest_landmark,frames,sweep_sec,preload_ms,"
                       "avg_fps,low1_fps,low01_fps,avg_ms,min_ms,p50_ms,p95_ms,p99_ms,max_ms,timing_source\n", f);
            std::fclose(f);
        }
    }
    {
        std::string p = g_cfg.out_dir + "\\frametimes.csv";
        FILE* f = std::fopen(p.c_str(), "wb");
        if (f) {
            std::fputs("playlist_pos,shot_index,elapsed_ms,frametime_ms\n", f);
            std::fclose(f);
        }
    }
}

void append_shot_results(size_t pos, const ShotMetrics& m, const std::vector<FrameSample>& samples) {
    ensure_csv_headers();
    {
        std::string p = g_cfg.out_dir + "\\shots.csv";
        FILE* f = std::fopen(p.c_str(), "ab");
        if (f) {
            std::fprintf(f, "%zu,%u,%s,%s,%zu,%.3f,%.1f,%.2f,%.2f,%.2f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%s\n",
                         pos, m.shot_index, csv_escape(m.region).c_str(), csv_escape(m.landmark).c_str(),
                         m.frames, m.sweep_sec, m.preload_ms,
                         m.avg_fps, m.low1_fps, m.low01_fps,
                         m.avg_ms, m.min_ms, m.p50_ms, m.p95_ms, m.p99_ms, m.max_ms,
                         m.timing_src.c_str());
            std::fclose(f);
        }
    }
    {
        std::string p = g_cfg.out_dir + "\\frametimes.csv";
        FILE* f = std::fopen(p.c_str(), "ab");
        if (f) {
            for (const auto& s : samples) {
                std::fprintf(f, "%zu,%u,%.3f,%.4f\n", pos, m.shot_index, s.elapsed_ms, s.dt_ms);
            }
            std::fclose(f);
        }
    }
}

void write_summary_json(bool aborted) {
    double ov_avg_fps = 0.0, ov_low1 = 0.0, ov_low01 = 0.0;
    double ov_avg_ms = 0.0, ov_min = 0.0, ov_p50 = 0.0, ov_p95 = 0.0, ov_p99 = 0.0, ov_max = 0.0;
    if (!g_all_frametimes_ms.empty()) {
        std::vector<double> sorted = g_all_frametimes_ms;
        std::sort(sorted.begin(), sorted.end());
        double sum = std::accumulate(sorted.begin(), sorted.end(), 0.0);
        ov_avg_ms  = sum / static_cast<double>(sorted.size());
        ov_avg_fps = (ov_avg_ms > 1e-6) ? (1000.0 / ov_avg_ms) : 0.0;
        ov_min     = sorted.front();
        ov_p50     = percentile_sorted(sorted, 0.50);
        ov_p95     = percentile_sorted(sorted, 0.95);
        ov_p99     = percentile_sorted(sorted, 0.99);
        ov_max     = sorted.back();
        ov_low1    = low_pct_fps_sorted(sorted, 0.01);
        ov_low01   = low_pct_fps_sorted(sorted, 0.001);
    }

    std::string p = g_cfg.out_dir + "\\summary.json";
    FILE* f = std::fopen(p.c_str(), "wb");
    if (f) {
        std::fprintf(f, "{\n");
        std::fprintf(f, "  \"mode\": \"%s\",\n", json_escape(g_cfg.mode).c_str());
        std::fprintf(f, "  \"aborted\": %s,\n", aborted ? "true" : "false");
        std::fprintf(f, "  \"planned_shots\": %zu,\n", g_cfg.playlist.size());
        std::fprintf(f, "  \"completed_shots\": %zu,\n", g_completed_shots.size());
        std::fprintf(f, "  \"total_frames\": %zu,\n", g_all_frametimes_ms.size());
        std::fprintf(f, "  \"lock_hour\": %d,\n", g_cfg.lock_hour);
        std::fprintf(f, "  \"timecycle_establisher\": %s,\n", g_cfg.use_timecycle ? "true" : "false");
        std::fprintf(f, "  \"overall\": {\n");
        std::fprintf(f, "    \"avg_fps\": %.2f,\n", ov_avg_fps);
        std::fprintf(f, "    \"low_1pct_fps\": %.2f,\n", ov_low1);
        std::fprintf(f, "    \"low_0_1pct_fps\": %.2f,\n", ov_low01);
        std::fprintf(f, "    \"avg_ms\": %.3f,\n", ov_avg_ms);
        std::fprintf(f, "    \"min_ms\": %.3f,\n", ov_min);
        std::fprintf(f, "    \"p50_ms\": %.3f,\n", ov_p50);
        std::fprintf(f, "    \"p95_ms\": %.3f,\n", ov_p95);
        std::fprintf(f, "    \"p99_ms\": %.3f,\n", ov_p99);
        std::fprintf(f, "    \"max_ms\": %.3f\n", ov_max);
        std::fprintf(f, "  },\n");
        std::fprintf(f, "  \"shots\": [\n");
        for (size_t i = 0; i < g_completed_shots.size(); ++i) {
            const auto& m = g_completed_shots[i];
            std::fprintf(f,
                "    {\"pos\": %zu, \"shot_index\": %u, \"region\": \"%s\", \"landmark\": \"%s\", "
                "\"frames\": %zu, \"sweep_sec\": %.3f, \"preload_ms\": %.1f, "
                "\"avg_fps\": %.2f, \"low_1pct_fps\": %.2f, \"low_0_1pct_fps\": %.2f, "
                "\"avg_ms\": %.3f, \"p50_ms\": %.3f, \"p95_ms\": %.3f, \"p99_ms\": %.3f, "
                "\"min_ms\": %.3f, \"max_ms\": %.3f, \"timing_source\": \"%s\"}%s\n",
                i, m.shot_index, json_escape(m.region).c_str(), json_escape(m.landmark).c_str(),
                m.frames, m.sweep_sec, m.preload_ms,
                m.avg_fps, m.low1_fps, m.low01_fps,
                m.avg_ms, m.p50_ms, m.p95_ms, m.p99_ms, m.min_ms, m.max_ms,
                m.timing_src.c_str(), (i + 1 < g_completed_shots.size()) ? "," : "");
        }
        std::fprintf(f, "  ]\n");
        std::fprintf(f, "}\n");
        std::fclose(f);
    }

    std::string done_p = g_cfg.out_dir + "\\bench.done";
    FILE* df = std::fopen(done_p.c_str(), "wb");
    if (df) {
        std::fprintf(df, "completed=%zu/%zu aborted=%d avg_fps=%.2f low1=%.2f\n",
                     g_completed_shots.size(), g_cfg.playlist.size(), aborted ? 1 : 0, ov_avg_fps, ov_low1);
        std::fclose(df);
    }
    log_write("[bench] SUMMARY: completed=%zu/%zu frames=%zu avg=%.2f FPS (1%%=%.2f, 0.1%%=%.2f, avg=%.2fms, p99=%.2fms)",
              g_completed_shots.size(), g_cfg.playlist.size(), g_all_frametimes_ms.size(),
              ov_avg_fps, ov_low1, ov_low01, ov_avg_ms, ov_p99);
}

DWORD WINAPI auto_exit_thread_proc(LPVOID) {
    Sleep(400);
    HWND hwnd = g_game_hwnd.load(std::memory_order_acquire);
    if (hwnd && IsWindow(hwnd)) {
        PostMessageW(hwnd, WM_CLOSE, 0, 0);
        Sleep(4000);
    }
    ExitProcess(0);
    return 0;
}

// ---------------------------------------------------------------------------
// Benchmark State Machine (executed on script thread under GC mutator lock)
// ---------------------------------------------------------------------------
enum class BenchState {
    WAIT_IN_WORLD,
    PRELOAD,
    SETTLE,
    SWEEP,
    FINISHED
};

bool signal_pid_event(const char* prefix) {
    char ev_name[96];
    std::snprintf(ev_name, sizeof(ev_name), "%s%lu", prefix, GetCurrentProcessId());
    HANDLE ev = OpenEventA(EVENT_MODIFY_STATE, FALSE, ev_name);
    if (!ev) return false;
    SetEvent(ev);
    CloseHandle(ev);
    return true;
}

void signal_autoload_stop() {
    signal_pid_event("Local\\GTA6_BenchAutoLoadStop_");
    std::string stop_path = trim_ascii(get_env_str("GTA6_BENCH_AUTOLOAD_STOP"));
    if (!stop_path.empty()) {
        FILE* f = std::fopen(stop_path.c_str(), "wb");
        if (f) {
            std::fputs("in_world\n", f);
            std::fclose(f);
        }
    }
}

bool signal_wake_nudge() {
    return signal_pid_event("Local\\GTA6_BenchWakeNudge_");
}

void signal_wake_done() {
    signal_pid_event("Local\\GTA6_BenchWakeDone_");
}

struct BenchRunner {
    BenchState  state            = BenchState::WAIT_IN_WORLD;
    size_t      playlist_pos     = 0;
    int32_t     cam_handle       = -1;
    Handle      saved_ped{};
    double      first_in_world   = 0.0;
    double      gameplay_since   = 0.0;
    double      stage3_since     = 0.0;
    double      state_enter_qpc  = 0.0;
    double      sweep_elapsed    = 0.0;
    double      preload_ms       = 0.0;
    double      last_tick_qpc    = 0.0;
    double      last_reassert_qpc = 0.0;
    double      last_reassert_log = 0.0;
    double      last_fade_warn   = 0.0;
    uint64_t    last_present_seq = 0;
    uint32_t    ticks_since_cam_assert = 0;
    bool        cam_active       = false;
    bool        player_protected = false;
    bool        autoload_stopped = false;
    bool        saw_stage2_faded_in = false;
    bool        saw_stage2_fade_out = false;
    bool        wake_nudge_sent  = false;
    bool        wake_done_sent   = false;
    bool        logged_stage2_wait = false;
    bool        logged_stage3_wait = false;
    // Hotkeys: PageUp (start/next/skip), PageDown (prev/restart), Home (+10 interactive), End (stop early).
    // F8 (LARP auto-center), F9 & F10 (FPS overlays / LARP menu) are intentionally NEVER read!
    bool        prev_home = false, prev_pgdn = false, prev_pgup = false, prev_end = false;
    std::vector<FrameSample> script_fallback_samples;

    bool is_game_focused() const {
        HWND hwnd = g_game_hwnd.load(std::memory_order_relaxed);
        return (hwnd == nullptr) || (GetForegroundWindow() == hwnd);
    }

    bool key_edge(int vk, bool& prev) {
        bool down = is_game_focused() && ((GetAsyncKeyState(vk) & 0x8000) != 0);
        bool edge = down && !prev;
        prev = down;
        return edge;
    }

    const LoadingFreecamShot& current_shot() const {
        return kLoadingFreecamShots[g_cfg.playlist[playlist_pos]];
    }

    float effective_duration(const LoadingFreecamShot& s) const {
        return (g_cfg.duration_override > 0.0f) ? g_cfg.duration_override : s.duration_sec;
    }

    void ensure_camera(const CameraSample& cs, double now, bool force_render = false) {
        if (cam_handle < 0 || !n_does_cam_exist(cam_handle)) {
            int32_t prev_handle = cam_handle;
            cam_handle = n_create_cam_with_params(cs.pos, cs.rot_rad_zxy, cs.fov_deg);
            if (cam_handle >= 0) {
                n_set_cam_active(cam_handle, true);
                n_render_script_cams(true);
                cam_active = true;
                ticks_since_cam_assert = 0;
                last_reassert_qpc = now;
                if (prev_handle >= 0) {
                    log_write("[bench] Script camera handle %d was destroyed externally; recreated handle=%d",
                              prev_handle, cam_handle);
                }
            } else {
                if (now - last_reassert_log >= 1.0) {
                    last_reassert_log = now;
                    log_write("[bench] WARNING: CREATE_CAMERA_WITH_PARAMS returned %d", cam_handle);
                }
            }
        } else {
            n_set_cam_coord(cam_handle, cs.pos);
            n_set_cam_rot(cam_handle, cs.rot_rad_zxy);
            n_set_cam_fov(cam_handle, cs.fov_deg);
            ++ticks_since_cam_assert;

            // Verify actual engine camera state (not just local bool!) so if a game script
            // calls RENDER_SCRIPT_CAMS(false) or deactivates our camera, we take it right back.
            bool is_active    = n_is_cam_active(cam_handle);
            bool is_rendering = n_is_cam_rendering(cam_handle);
            bool need_assert  = force_render || !cam_active || !is_active ||
                                (ticks_since_cam_assert >= 2 && !is_rendering);
            if (need_assert) {
                CamDirectorInfo dir{};
                uintptr_t base = g_game_base.load(std::memory_order_acquire);
                seh_read_cam_directors(base, &dir);
                bool higher_prio_block = (!force_render && !is_rendering && dir.ok &&
                                          dir.dom_idx >= 0 && dir.script_idx >= 0 &&
                                          dir.dom_idx > dir.script_idx);
                // If a higher-priority director (e.g. Switch/AnimScene2/3) is blocking us,
                // avoid thrashing m_ActiveCameras every 2 ticks; retry every 0.5s & warn clearly.
                if (higher_prio_block && (now - last_reassert_qpc) < 0.5) {
                    return;
                }
                if (!force_render && cam_active && (!is_active || !is_rendering) &&
                    (now - last_reassert_log >= 1.0)) {
                    last_reassert_log = now;
                    if (higher_prio_block) {
                        log_write("[bench] WARNING: camera overridden by higher-priority director %s (idx=%d > script idx=%d); retrying...",
                                  dir.dom_name, dir.dom_idx, dir.script_idx);
                    } else {
                        log_write("[bench] Camera control lost (active=%d rendering=%d dom=%s[%d]); re-asserting script cam handle=%d",
                                  is_active ? 1 : 0, is_rendering ? 1 : 0, dir.dom_name, dir.dom_idx, cam_handle);
                    }
                }
                n_set_cam_active(cam_handle, true);
                n_render_script_cams(true);
                cam_active = true;
                ticks_since_cam_assert = 0;
                last_reassert_qpc = now;
            }
        }
    }

    void begin_shot(double now) {
        g_frame_valid.store(false, std::memory_order_release);
        const auto& s = current_shot();
        log_write("[bench] [%zu/%zu] PRELOAD shot #%u (%s / %s) pos=(%.1f, %.1f, %.1f) travel=%.1fm fov=%.1f->%.1f",
                  playlist_pos + 1, g_cfg.playlist.size(), s.index,
                  s.region, s.nearest_landmark,
                  s.start_pos.x, s.start_pos.y, s.start_pos.z,
                  s.travel_dist_m, s.fov_start_deg, s.fov_end_deg);

        n_load_scene_stop();
        n_set_focus_pos_and_vel(s.start_pos, Vec3{0.0f, 0.0f, 0.0f});
        if (!n_load_scene_start_sphere(s.start_pos, 300.0f)) {
            log_write("[bench] NOTE: LOAD_SCENE_START_SPHERE returned false for shot #%u; relying on focus+settle.", s.index);
        }
        if (g_cfg.lock_hour >= 0) {
            n_set_clock_time(g_cfg.lock_hour, 0, 0);
        }
        if (g_cfg.use_timecycle) {
            n_set_timecycle(rva::kTcRespawnEstablisher);
        }
        CameraSample cs = sample_shot(s, 0.0f);
        ensure_camera(cs, now, /*force_render=*/true);

        state = BenchState::PRELOAD;
        state_enter_qpc = now;
        sweep_elapsed = 0.0;
        preload_ms = 0.0;
    }

    void restore_player_and_finish(bool aborted) {
        g_recording.store(false, std::memory_order_release);
        g_frame_valid.store(false, std::memory_order_release);
        if (!wake_done_sent) {
            wake_done_sent = true;
            signal_wake_done();
        }
        n_load_scene_stop();
        n_clear_focus();
        if (g_cfg.use_timecycle) n_clear_timecycle();
        if (cam_active) {
            n_render_script_cams(false);
            cam_active = false;
        }
        if (cam_handle >= 0) {
            n_destroy_cam(cam_handle);
            cam_handle = -1;
        }
        if (player_protected) {
            n_set_player_invincible(false);
            Handle ped = n_player_ped_id();
            n_set_police_ignore(ped.valid() ? ped : saved_ped, false);
            player_protected = false;
        }
        state = BenchState::FINISHED;
        g_finished.store(true, std::memory_order_release);
        write_summary_json(aborted);

        if (g_cfg.auto_exit) {
            log_write("[bench] Auto-exit enabled; closing game cleanly...");
            HANDLE t = CreateThread(nullptr, 0, auto_exit_thread_proc, nullptr, 0, nullptr);
            if (t) CloseHandle(t);
        }
    }

    void finish_current_shot(double now, bool advance) {
        g_recording.store(false, std::memory_order_release);
        g_frame_valid.store(false, std::memory_order_release);
        const auto& s = current_shot();
        double sweep_sec = (sweep_elapsed > 0.0) ? sweep_elapsed : (now - state_enter_qpc);

        std::vector<FrameSample> captured;
        {
            std::lock_guard<std::mutex> lk(g_ft_mutex);
            captured.swap(g_present_samples);
        }
        std::string src = "dx12_present";
        if (captured.empty() && !script_fallback_samples.empty()) {
            captured.swap(script_fallback_samples);
            src = "script_tick";
        } else {
            script_fallback_samples.clear();
        }

        ShotMetrics m = compute_metrics(s, preload_ms, sweep_sec, captured, src);
        log_write("[bench] [%zu/%zu] DONE shot #%u (%s / %s): %zu frames | avg=%.2f FPS | 1%%=%.2f | 0.1%%=%.2f | p99=%.2fms (%s)",
                  playlist_pos + 1, g_cfg.playlist.size(), s.index, m.region.c_str(), m.landmark.c_str(),
                  m.frames, m.avg_fps, m.low1_fps, m.low01_fps, m.p99_ms, src.c_str());

        if (!g_cfg.interactive) {
            g_completed_shots.push_back(m);
            for (const auto& fs : captured) g_all_frametimes_ms.push_back(fs.dt_ms);
            append_shot_results(playlist_pos, m, captured);
        }

        if (!advance) return;

        if (g_cfg.interactive) {
            // Loop current shot in interactive preview mode without duplicating CSV rows
            begin_shot(now);
            return;
        }
        if (playlist_pos + 1 < g_cfg.playlist.size()) {
            ++playlist_pos;
            begin_shot(now);
        } else {
            restore_player_and_finish(false);
        }
    }

    void start_benchmark(Handle ped, double now) {
        if (!wake_done_sent) {
            wake_done_sent = true;
            signal_wake_done();
        }
        saved_ped = ped;
        n_set_player_invincible(true);
        n_set_police_ignore(ped, true);
        n_clear_wanted(ped);
        player_protected = true;
        playlist_pos = 0;
        begin_shot(now);
    }

    void tick(double now) {
        if (state == BenchState::FINISHED) return;

        const bool home_key = key_edge(VK_HOME,  prev_home);
        const bool pgdn_key = key_edge(VK_NEXT,  prev_pgdn);
        const bool pgup_key = key_edge(VK_PRIOR, prev_pgup);
        const bool end_key  = key_edge(VK_END,   prev_end);

        if (end_key && state != BenchState::WAIT_IN_WORLD) {
            log_write("[bench] End key pressed — stopping benchmark early.");
            if (state == BenchState::SWEEP) finish_current_shot(now, false);
            restore_player_and_finish(true);
            return;
        }

        if (state == BenchState::WAIT_IN_WORLD) {
            Handle ped = n_player_ped_id();
            Vec3 pos = ped.valid() ? n_get_entity_coords(ped) : Vec3{};
            bool in_world = ped.valid() && ((std::fabs(pos.x) + std::fabs(pos.y)) > 1.0f);
            bool loading  = n_is_loading_screen_active();
            bool faded_in = n_is_screen_faded_in();
            uintptr_t base = g_game_base.load(std::memory_order_acquire);
            bool paused_ui = seh_is_ui_or_paused(base);
            CamDirectorInfo dir{};
            seh_read_cam_directors(base, &dir);

            // Immediately stop menu A-button pulsing the moment player spawns in-world!
            if (in_world && !autoload_stopped) {
                autoload_stopped = true;
                signal_autoload_stop();
            }

            if (!in_world) {
                first_in_world = 0.0;
                gameplay_since = 0.0;
                stage3_since   = 0.0;
                saw_stage2_faded_in = false;
                saw_stage2_fade_out = false;
                return;
            }

            // Latch first_in_world once loading screen finishes; do NOT reset if loading/fade flickers
            // briefly during the Stage 2 -> Stage 3 transition!
            if (!loading && first_in_world == 0.0) {
                first_in_world = now;
            }
            if (loading || first_in_world == 0.0) {
                gameplay_since = 0.0;
                return;
            }

            // Track Stage 2 (8s save-load establisher) -> 1.8s fade-out -> Stage 3 (wake-up scene)
            if (!dir.gameplay_dom && faded_in && !paused_ui) {
                saw_stage2_faded_in = true;
            }
            if (saw_stage2_faded_in && !faded_in) {
                saw_stage2_fade_out = true;
            }

            if (!faded_in || paused_ui) {
                gameplay_since = 0.0;
                return;
            }

            // Manual start override via PageUp
            if (pgup_key) {
                log_write("[bench] PageUp pressed — starting %zu shots immediately (dom=%s[%d])...",
                          g_cfg.playlist.size(), dir.dom_name, dir.dom_idx);
                start_benchmark(ped, now);
                return;
            }

            // Path A: Gameplay camera is active (Stage 2 & Stage 3 both finished!)
            if (dir.gameplay_dom) {
                if (!wake_done_sent) {
                    wake_done_sent = true;
                    signal_wake_done();
                }
                if (gameplay_since == 0.0) {
                    gameplay_since = now;
                    log_write("[bench] Gameplay camera active at (%.1f, %.1f, %.1f); waiting %.1fs before starting %zu shots (PageUp to start now)...",
                              pos.x, pos.y, pos.z, g_cfg.start_delay_sec, g_cfg.playlist.size());
                }
                if ((now - gameplay_since) >= g_cfg.start_delay_sec) {
                    start_benchmark(ped, now);
                }
                return;
            }

            // Path B: Still in non-gameplay director (Stage 2 establisher or Stage 3 wake-up scene)
            gameplay_since = 0.0;
            bool stage2_done = saw_stage2_fade_out || dir.script_dom || ((now - first_in_world) >= 20.0);
            if (!stage2_done) {
                if (!logged_stage2_wait) {
                    logged_stage2_wait = true;
                    log_write("[bench] Save-load establishing shot active at (%.1f, %.1f, %.1f) [dom=%s(%d) script(%d)] — waiting for Stage 2 fade to complete (PageUp to start now)...",
                              pos.x, pos.y, pos.z, dir.dom_name, dir.dom_idx, dir.script_idx);
                }
                return;
            }

            // Stage 2 fade completed; now in Stage 3 (post-load safehouse/respawn idle scene).
            // Live logs + camScriptDirector::Update disassembly prove Stage 3 runs on
            // camScriptDirector (idx 4), where SET_CAM_ACTIVE(cam, true) pushes our camera to
            // the back of m_ActiveCameras and immediately wins rendering!
            if (stage3_since == 0.0) {
                stage3_since = now;
            }

            bool script_can_take_over = (dir.ok && dir.dom_idx >= 0 && dir.script_idx >= 0 &&
                                         dir.dom_idx <= dir.script_idx);
            if (script_can_take_over) {
                if (!logged_stage3_wait) {
                    logged_stage3_wait = true;
                    log_write("[bench] Post-load Stage 3 active [dom=%s(%d) <= script(%d)]; starting %zu shots in 0.5s...",
                              dir.dom_name, dir.dom_idx, dir.script_idx, g_cfg.playlist.size());
                }
                if ((now - stage3_since) >= 0.5) {
                    start_benchmark(ped, now);
                }
                return;
            }

            // Higher-priority director (e.g. camSwitchDirector[5] or camAnimSceneDirector_2/3[6/7])
            // is blocking camScriptDirector: send Left Stick wake nudge to exit into gameplay.
            if (!wake_nudge_sent) {
                wake_nudge_sent = true;
                bool nudged = signal_wake_nudge();
                if (!logged_stage3_wait) {
                    logged_stage3_wait = true;
                    log_write("[bench] Post-load Stage 3 blocked by higher-priority director [dom=%s(%d) > script(%d)]; wake_nudge=%s (waiting up to 6.0s, PageUp to start now)...",
                              dir.dom_name, dir.dom_idx, dir.script_idx, nudged ? "sent" : "unavailable");
                }
            }

            if ((now - stage3_since) >= 6.0) {
                log_write("[bench] Starting %zu shots from Stage 3 after %.1fs [dom=%s(%d) vs script(%d)]...",
                          g_cfg.playlist.size(), now - stage3_since, dir.dom_name, dir.dom_idx, dir.script_idx);
                start_benchmark(ped, now);
            }
            return;
        }

        if (g_cfg.interactive && (home_key || pgdn_key || pgup_key)) {
            g_recording.store(false, std::memory_order_release);
            g_frame_valid.store(false, std::memory_order_release);
            size_t n = g_cfg.playlist.size();
            if (pgup_key) playlist_pos = (playlist_pos + 1) % n;
            else if (pgdn_key) playlist_pos = (playlist_pos + n - 1) % n;
            else if (home_key) playlist_pos = (playlist_pos + 10) % n;
            begin_shot(now);
            return;
        }

        const auto& s = current_shot();

        if (state == BenchState::PRELOAD) {
            double elapsed = now - state_enter_qpc;
            CameraSample cs = sample_shot(s, 0.0f);
            ensure_camera(cs, now);
            n_set_focus_pos_and_vel(s.start_pos, Vec3{0.0f, 0.0f, 0.0f});

            bool loaded = n_is_load_scene_loaded();
            if ((loaded && elapsed >= g_cfg.preload_min_sec) || elapsed >= g_cfg.preload_max_sec || (!g_cfg.interactive && pgup_key)) {
                preload_ms = elapsed * 1000.0;
                n_load_scene_stop();
                log_write("[bench] [%zu/%zu] Preload %s in %.0f ms; settling %.1fs...",
                          playlist_pos + 1, g_cfg.playlist.size(),
                          loaded ? "complete" : "timed out", preload_ms, g_cfg.settle_sec);
                state = BenchState::SETTLE;
                state_enter_qpc = now;
            }
            return;
        }

        if (state == BenchState::SETTLE) {
            double elapsed = now - state_enter_qpc;
            CameraSample cs = sample_shot(s, 0.0f);
            ensure_camera(cs, now);
            n_set_focus_pos_and_vel(s.start_pos, Vec3{0.0f, 0.0f, 0.0f});

            if (elapsed >= g_cfg.settle_sec || (!g_cfg.interactive && pgup_key)) {
                bool rendering = (cam_handle >= 0 && n_is_cam_rendering(cam_handle));
                bool faded_in  = n_is_screen_faded_in();
                if (!rendering) {
                    CamDirectorInfo dir{};
                    seh_read_cam_directors(g_game_base.load(std::memory_order_acquire), &dir);
                    log_write("[bench] WARNING: shot #%u starting sweep while IS_CAM_RENDERING=0 (dom=%s[%d] script[%d])",
                              s.index, dir.dom_name, dir.dom_idx, dir.script_idx);
                }
                {
                    std::lock_guard<std::mutex> lk(g_ft_mutex);
                    g_present_samples.clear();
                    g_present_samples.reserve(2048);
                }
                script_fallback_samples.clear();
                script_fallback_samples.reserve(2048);
                g_saw_pause_during_sweep.store(false, std::memory_order_release);
                g_sweep_start_qpc.store(now, std::memory_order_relaxed);
                g_discard_first_frame.store(true, std::memory_order_release);
                g_frame_valid.store(faded_in && rendering, std::memory_order_release);
                g_recording.store(true, std::memory_order_release);
                state = BenchState::SWEEP;
                state_enter_qpc = now;
                sweep_elapsed = 0.0;
                last_tick_qpc = now;
            }
            return;
        }

        if (state == BenchState::SWEEP) {
            double dt_s = now - last_tick_qpc;
            last_tick_qpc = now;
            bool resumed_from_pause = g_saw_pause_during_sweep.exchange(false, std::memory_order_acq_rel);
            if (!resumed_from_pause && dt_s > 0.0 && dt_s < 30.0) {
                sweep_elapsed += dt_s;
            }
            double elapsed = sweep_elapsed;

            float run_dur = effective_duration(s);
            float sample_t = (run_dur > 0.0f) ? static_cast<float>((elapsed / run_dur) * s.duration_sec) : 0.0f;
            CameraSample cs = sample_shot(s, sample_t);
            Vec3 vel{
                (s.end_pos.x - s.start_pos.x) / std::max(run_dur, 0.1f),
                (s.end_pos.y - s.start_pos.y) / std::max(run_dur, 0.1f),
                (s.end_pos.z - s.start_pos.z) / std::max(run_dur, 0.1f)
            };
            ensure_camera(cs, now);
            n_set_focus_pos_and_vel(cs.pos, vel);

            bool faded_in  = n_is_screen_faded_in();
            bool rendering = (cam_handle >= 0 && n_is_cam_rendering(cam_handle));
            bool valid     = faded_in && rendering;
            g_frame_valid.store(valid, std::memory_order_release);

            if (valid && !resumed_from_pause && dt_s > 0.0001 && dt_s < 30.0 && elapsed > 0.05) {
                script_fallback_samples.push_back(FrameSample{elapsed * 1000.0, dt_s * 1000.0});
            }

            if (!faded_in && (now - last_fade_warn >= 2.0)) {
                last_fade_warn = now;
                log_write("[bench] NOTE: screen faded out during shot #%u at %.2fs (frames excluded from metrics)", s.index, elapsed);
            }

            if (elapsed >= run_dur || (!g_cfg.interactive && pgup_key)) {
                finish_current_shot(now, true);
            } else if (!g_cfg.interactive && pgdn_key) {
                g_recording.store(false, std::memory_order_release);
                g_frame_valid.store(false, std::memory_order_release);
                begin_shot(now);
            }
        }
    }
};

BenchRunner       g_runner;
InlineHook        g_script_tick_hook;
std::atomic<bool> g_tick_busy{false};
HANDLE            g_instance_mutex = nullptr;

// Persistent GtaThread pinner: binds all benchmark camera/scene natives to a single
// long-lived script thread (lowest ticking m_ScriptId with a valid CGameScriptHandler)
// so transient script termination never destroys our camera or leaves stale entries
// in camScriptDirector->m_RenderingScriptIds.
struct SeenScriptSlot {
    uint32_t id    = 0;
    uint32_t ticks = 0;
};
SeenScriptSlot g_seen_scripts[64] = {};
uint32_t       g_seen_script_cnt  = 0;
uint32_t       g_pinned_script_id = 0;
double         g_last_pinned_qpc  = 0.0;

void reset_script_pin() {
    g_pinned_script_id = 0;
    g_seen_script_cnt  = 0;
}

bool match_or_pin_persistent_script(uintptr_t base, double now) {
    uint32_t cur_id = seh_get_current_script_id(base);
    if (cur_id == 0) return false;

    if (g_pinned_script_id != 0) {
        if (cur_id == g_pinned_script_id) {
            g_last_pinned_qpc = now;
            return true;
        }
        // Pausing the game freezes world scripts while UI/pause scripts may still tick;
        // never treat pause time as pinned-thread silence or re-pin onto a transient pause script.
        if (seh_is_ui_or_paused(base)) {
            g_last_pinned_qpc = now;
            return false;
        }
        // If our pinned thread ever stopped ticking (e.g. startup thread ended on save load),
        // release the pin and re-acquire the new lowest persistent thread cleanly.
        if (g_last_pinned_qpc > 0.0 && (now - g_last_pinned_qpc) >= 1.5) {
            log_write("[bench] Pinned script_id=%u went silent for %.1fs; re-pinning to active persistent script...",
                      g_pinned_script_id, now - g_last_pinned_qpc);
            reset_script_pin();
        } else {
            return false;
        }
    }

    // Observation phase: only consider threads with a valid CGameScriptHandler
    if (seh_get_script_handler(base) == nullptr) return false;

    uint32_t max_ticks = 0;
    bool found = false;
    for (uint32_t i = 0; i < g_seen_script_cnt; ++i) {
        if (g_seen_scripts[i].id == cur_id) {
            ++g_seen_scripts[i].ticks;
            found = true;
        }
        if (g_seen_scripts[i].ticks > max_ticks) max_ticks = g_seen_scripts[i].ticks;
    }
    if (!found && g_seen_script_cnt < 64) {
        g_seen_scripts[g_seen_script_cnt++] = SeenScriptSlot{cur_id, 1};
        if (max_ticks == 0) max_ticks = 1;
    }

    if (max_ticks >= 12) {
        uint32_t best_id = 0xFFFFFFFFu;
        uint32_t best_ticks = 0;
        for (uint32_t i = 0; i < g_seen_script_cnt; ++i) {
            if (g_seen_scripts[i].ticks >= 8 && g_seen_scripts[i].id < best_id) {
                best_id = g_seen_scripts[i].id;
                best_ticks = g_seen_scripts[i].ticks;
            }
        }
        if (best_id != 0xFFFFFFFFu) {
            g_pinned_script_id = best_id;
            g_last_pinned_qpc  = now;
            log_write("[bench] Pinned benchmark execution to persistent script_id=%u (ticks=%u, observed=%u threads)",
                      g_pinned_script_id, best_ticks, g_seen_script_cnt);
            return (cur_id == g_pinned_script_id);
        }
    }
    return false;
}

using ScriptTickFn = void(*)(void* script_thread);

void detour_script_tick(void* script_thread) {
    auto orig = g_script_tick_hook.original<ScriptTickFn>();

    uintptr_t base = g_game_base.load(std::memory_order_acquire);
    if (base && !g_finished.load(std::memory_order_acquire) &&
        seh_is_vm_running(script_thread) &&
        !g_tick_busy.exchange(true, std::memory_order_acq_rel)) {

        double now = qpc_now_sec();
        if (match_or_pin_persistent_script(base, now)) {
            // Sync 1:1 with DXGI Presents when active, WITH a 50ms wall-clock safety fallback
            // so the state machine can never starve even if swapchain momentarily pauses.
            uint64_t pseq = g_present_seq.load(std::memory_order_acquire);
            static double s_last_gate_qpc = 0.0;
            bool should_step = (pseq > 0)
                ? ((pseq != g_runner.last_present_seq) || ((now - s_last_gate_qpc) >= 0.05))
                : ((now - s_last_gate_qpc) >= 0.016);

            if (should_step) {
                void* handler = seh_get_script_handler(base);
                if (handler != nullptr) {
                    ScopedGcMutatorLock gc_lock(base);
                    if (gc_lock.acquired()) {
                        g_runner.last_present_seq = pseq;
                        s_last_gate_qpc = now;
                        g_runner.tick(now);
                    }
                }
            }
        }
        g_tick_busy.store(false, std::memory_order_release);
    }

    if (orig) orig(script_thread);
}

uintptr_t find_gta6_module_base() {
    HMODULE mods[1024] = {};
    DWORD needed = 0;
    if (!EnumProcessModules(GetCurrentProcess(), mods, sizeof(mods), &needed)) return 0;
    DWORD count = std::min<DWORD>(needed / sizeof(HMODULE), 1024);

    for (DWORD i = 0; i < count; ++i) {
        auto* base = reinterpret_cast<const uint8_t*>(mods[i]);
        if (!base) continue;
        __try {
            auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
            if (dos->e_magic != IMAGE_DOS_SIGNATURE) continue;
            auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
            if (nt->Signature != IMAGE_NT_SIGNATURE) continue;
            if (nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC) continue;
            if (nt->OptionalHeader.SizeOfImage != rva::kExpectedImageSize) continue;
            uint64_t cam_native_hash = 0;
            std::memcpy(&cam_native_hash, base + 0x03CCFF5Bu, 8);
            bool hash_ok = (cam_native_hash == 0xD81D29F467466460ull);
            bool pro_ok  = (std::memcmp(base + rva::kScriptTick, kScriptTickPrologue, sizeof(kScriptTickPrologue)) == 0);
            bool jmp_ok  = InlineHook::is_abs_jmp14(base + rva::kScriptTick);
            if (hash_ok && (pro_ok || jmp_ok)) {
                return reinterpret_cast<uintptr_t>(base);
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            continue;
        }
    }
    return 0;
}

DWORD WINAPI watcher_thread_proc(LPVOID) {
    log_write("[bench] Watcher started — waiting for GTA VI 1.0.2.1 (SizeOfImage=%u)...", rva::kExpectedImageSize);
    while (!g_stop_threads.load(std::memory_order_acquire)) {
        uintptr_t base = find_gta6_module_base();
        if (base != 0) {
            g_game_base.store(base, std::memory_order_release);
            void* target = reinterpret_cast<void*>(base + rva::kScriptTick);
            bool ok = g_script_tick_hook.install(target, reinterpret_cast<void*>(&detour_script_tick),
                                                 sizeof(kScriptTickPrologue),
                                                 kScriptTickPrologue, sizeof(kScriptTickPrologue));
            log_write("[bench] GTA VI 1.0.2.1 found at 0x%016llX; script_tick hook=%s (chained=%d)",
                      static_cast<unsigned long long>(base), ok ? "OK" : "FAILED",
                      g_script_tick_hook.chained ? 1 : 0);
            return 0;
        }
        Sleep(250);
    }
    return 0;
}

DWORD WINAPI bootstrap_thread(LPVOID) {
    init_qpc();
    load_config();
    if (!g_cfg.enabled) {
        return 0; // Strictly inert by default
    }

    // Per-process single-instance guard (prevents double execution if loaded from 2 paths)
    char mtx_name[96];
    std::snprintf(mtx_name, sizeof(mtx_name), "Local\\GTA6_FreecamBench_%lu", GetCurrentProcessId());
    HANDLE mtx = CreateMutexA(nullptr, FALSE, mtx_name);
    if (mtx && GetLastError() == ERROR_ALREADY_EXISTS) {
        CloseHandle(mtx);
        return 0;
    }
    g_instance_mutex = mtx;

    log_write("======================================================================");
    log_write("[bench] GTA VI Loading Freecam Benchmark v1.4 starting");
    log_write("[bench] mode=%s shots=%zu dur=%.2fs settle=%.2fs hour=%d tc=%d auto_exit=%d",
              g_cfg.mode.c_str(), g_cfg.playlist.size(), g_cfg.duration_override,
              g_cfg.settle_sec, g_cfg.lock_hour, g_cfg.use_timecycle ? 1 : 0, g_cfg.auto_exit ? 1 : 0);
    log_write("[bench] output=%s", g_cfg.out_dir.c_str());

    // Use detached Win32 threads (never global std::thread -> avoids std::terminate on ExitProcess!)
    HANDLE td = CreateThread(nullptr, 0, dx12_probe_thread_proc, nullptr, 0, nullptr);
    if (td) CloseHandle(td);
    HANDLE tw = CreateThread(nullptr, 0, watcher_thread_proc, nullptr, 0, nullptr);
    if (tw) CloseHandle(tw);
    return 0;
}

} // namespace

BOOL WINAPI DllMain(HINSTANCE hinst, DWORD reason, LPVOID reserved) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(hinst);
        HANDLE t = CreateThread(nullptr, 0, bootstrap_thread, nullptr, 0, nullptr);
        if (t) CloseHandle(t);
    } else if (reason == DLL_PROCESS_DETACH) {
        g_stop_threads.store(true, std::memory_order_release);
        if (reserved == nullptr) {
            // FreeLibrary unload only (never join threads under the Windows Loader Lock!)
            g_script_tick_hook.remove();
            PresentFn  orig8  = g_orig_present.load(std::memory_order_acquire);
            Present1Fn orig22 = g_orig_present1.load(std::memory_order_acquire);
            if (g_sc_vtable && orig8) {
                unpatch_vtable_slot_if_ours(g_sc_vtable, 8, reinterpret_cast<void*>(&hook_present), reinterpret_cast<void*>(orig8));
            }
            if (g_sc_vtable && orig22) {
                unpatch_vtable_slot_if_ours(g_sc_vtable, 22, reinterpret_cast<void*>(&hook_present1), reinterpret_cast<void*>(orig22));
            }
            if (g_instance_mutex) {
                CloseHandle(g_instance_mutex);
                g_instance_mutex = nullptr;
            }
        }
    }
    return TRUE;
}
