// Generic xinput1_4.dll proxy & mods\ loader for the LARP compatibility layer.
// Forwards all 14 System32\xinput1_4.dll exports and loads *.dll / *.asi plugins
// from <dll_dir>\mods\ and <dll_dir>\..\mods\ outside the Windows loader lock.

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdint.h>
#include <stddef.h>
#include <string.h>

enum {
    FN_XInputGetState = 0,
    FN_XInputSetState,
    FN_XInputGetCapabilities,
    FN_XInputEnable,
    FN_XInputGetBatteryInformation,
    FN_XInputGetKeystroke,
    FN_XInputGetAudioDeviceIds,
    FN_Ord100,
    FN_Ord101,
    FN_Ord102,
    FN_Ord103,
    FN_Ord104,
    FN_Ord108,
    FN_Ord109,
    FN_COUNT
};

static INIT_ONCE g_xinput_once = INIT_ONCE_STATIC_INIT;
static HMODULE   g_real_xinput = NULL;
static HMODULE   g_self_module = NULL;
void*            g_real_fn[FN_COUNT] = { 0 };

static BOOL CALLBACK init_real_xinput_cb(PINIT_ONCE once, PVOID param, PVOID* ctx) {
    (void)once; (void)param; (void)ctx;
    wchar_t path[MAX_PATH];
    UINT len = GetSystemDirectoryW(path, MAX_PATH - 16);
    if (len == 0 || len >= MAX_PATH - 16) return TRUE;
    if (path[len - 1] != L'\\') path[len++] = L'\\';
    const wchar_t* name = L"xinput1_4.dll";
    for (int i = 0; name[i]; ++i) path[len++] = name[i];
    path[len] = L'\0';

    g_real_xinput = LoadLibraryW(path);
    if (!g_real_xinput) return TRUE;

    g_real_fn[FN_XInputGetState]              = (void*)GetProcAddress(g_real_xinput, "XInputGetState");
    g_real_fn[FN_XInputSetState]              = (void*)GetProcAddress(g_real_xinput, "XInputSetState");
    g_real_fn[FN_XInputGetCapabilities]       = (void*)GetProcAddress(g_real_xinput, "XInputGetCapabilities");
    g_real_fn[FN_XInputEnable]                = (void*)GetProcAddress(g_real_xinput, "XInputEnable");
    g_real_fn[FN_XInputGetBatteryInformation] = (void*)GetProcAddress(g_real_xinput, "XInputGetBatteryInformation");
    g_real_fn[FN_XInputGetKeystroke]          = (void*)GetProcAddress(g_real_xinput, "XInputGetKeystroke");
    g_real_fn[FN_XInputGetAudioDeviceIds]     = (void*)GetProcAddress(g_real_xinput, "XInputGetAudioDeviceIds");
    g_real_fn[FN_Ord100]                      = (void*)GetProcAddress(g_real_xinput, MAKEINTRESOURCEA(100));
    g_real_fn[FN_Ord101]                      = (void*)GetProcAddress(g_real_xinput, MAKEINTRESOURCEA(101));
    g_real_fn[FN_Ord102]                      = (void*)GetProcAddress(g_real_xinput, MAKEINTRESOURCEA(102));
    g_real_fn[FN_Ord103]                      = (void*)GetProcAddress(g_real_xinput, MAKEINTRESOURCEA(103));
    g_real_fn[FN_Ord104]                      = (void*)GetProcAddress(g_real_xinput, MAKEINTRESOURCEA(104));
    g_real_fn[FN_Ord108]                      = (void*)GetProcAddress(g_real_xinput, MAKEINTRESOURCEA(108));
    g_real_fn[FN_Ord109]                      = (void*)GetProcAddress(g_real_xinput, MAKEINTRESOURCEA(109));
    return TRUE;
}

void ensure_real_xinput(void) {
    InitOnceExecuteOnce(&g_xinput_once, init_real_xinput_cb, NULL, NULL);
}

#define DEFINE_THUNK(sym, idx) \
    __attribute__((naked)) void sym(void) { \
        __asm__ volatile( \
            "leaq g_real_fn(%%rip), %%rax\n\t" \
            "movq " #idx "*8(%%rax), %%rax\n\t" \
            "testq %%rax, %%rax\n\t" \
            "jz 1f\n\t" \
            "jmpq *%%rax\n\t" \
            "1:\n\t" \
            "subq $0x48, %%rsp\n\t" \
            "movq %%rcx, 0x20(%%rsp)\n\t" \
            "movq %%rdx, 0x28(%%rsp)\n\t" \
            "movq %%r8,  0x30(%%rsp)\n\t" \
            "movq %%r9,  0x38(%%rsp)\n\t" \
            "callq ensure_real_xinput\n\t" \
            "movq 0x20(%%rsp), %%rcx\n\t" \
            "movq 0x28(%%rsp), %%rdx\n\t" \
            "movq 0x30(%%rsp), %%r8\n\t" \
            "movq 0x38(%%rsp), %%r9\n\t" \
            "addq $0x48, %%rsp\n\t" \
            "leaq g_real_fn(%%rip), %%rax\n\t" \
            "movq " #idx "*8(%%rax), %%rax\n\t" \
            "testq %%rax, %%rax\n\t" \
            "jz 2f\n\t" \
            "jmpq *%%rax\n\t" \
            "2:\n\t" \
            "movl $1167, %%eax\n\t" \
            "retq\n\t" \
            ::: \
        ); \
    }

// ---------------------------------------------------------------------------
// Opt-in benchmark auto-load (pulses XINPUT_GAMEPAD_A on slot 0 at title/menus
// until 3D world begins; 100% pass-through unless GTA6_BENCH_AUTOLOAD=1)
// ---------------------------------------------------------------------------

typedef struct {
    DWORD dwPacketNumber;
    WORD  wButtons;
    BYTE  bLeftTrigger;
    BYTE  bRightTrigger;
    SHORT sThumbLX;
    SHORT sThumbLY;
    SHORT sThumbRX;
    SHORT sThumbRY;
} XInputStateRaw;

typedef DWORD (WINAPI *fn_XInputGetState_t)(DWORD, void*);

static INIT_ONCE     g_autoload_once       = INIT_ONCE_STATIC_INIT;
static SRWLOCK       g_autoload_lock       = SRWLOCK_INIT;
static int           g_autoload_enabled    = 0;
static volatile LONG g_autoload_done       = 0;
static int           g_autoload_phase      = 0; // 0 = menu A-pulse, 1 = standby pass-through, 2 = wake stick nudge
static HANDLE        g_autoload_stop_ev    = NULL;
static HANDLE        g_wake_nudge_ev       = NULL;
static HANDLE        g_wake_done_ev        = NULL;
static wchar_t       g_autoload_go_path[MAX_PATH]   = { 0 };
static wchar_t       g_autoload_stop_path[MAX_PATH] = { 0 };
static ULONGLONG     g_autoload_first_ms   = 0;
static ULONGLONG     g_autoload_go_ms      = 0;
static ULONGLONG     g_autoload_last_poll  = 0;
static ULONGLONG     g_phase1_done_ms      = 0;
static ULONGLONG     g_wake_start_ms       = 0;
static DWORD         g_autoload_pkt        = 1;
static WORD          g_autoload_last_btn   = 0;
static SHORT         g_wake_last_y         = 0;

static int is_truthy_env(const wchar_t* name);

static __declspec(noinline) HANDLE create_pid_event(const wchar_t* prefix) {
    wchar_t ev_name[96] = { 0 };
    DWORD pid = GetCurrentProcessId();
    size_t pos = 0;
    while (prefix[pos] && pos < 76) { ev_name[pos] = prefix[pos]; ++pos; }
    wchar_t digits[16];
    int dcnt = 0;
    if (pid == 0) {
        digits[dcnt++] = L'0';
    } else {
        while (pid > 0 && dcnt < 15) {
            digits[dcnt++] = (wchar_t)(L'0' + (pid % 10));
            pid /= 10;
        }
    }
    while (dcnt > 0) ev_name[pos++] = digits[--dcnt];
    ev_name[pos] = L'\0';
    return CreateEventW(NULL, TRUE, FALSE, ev_name);
}

static BOOL CALLBACK init_autoload_cb(PINIT_ONCE once, PVOID param, PVOID* ctx) {
    (void)once; (void)param; (void)ctx;
    if (!is_truthy_env(L"GTA6_BENCH_AUTOLOAD")) {
        g_autoload_enabled = 0;
        return TRUE;
    }
    g_autoload_enabled = 1;
    DWORD ng = GetEnvironmentVariableW(L"GTA6_BENCH_AUTOLOAD_GO", g_autoload_go_path, MAX_PATH);
    if (ng == 0 || ng >= MAX_PATH) g_autoload_go_path[0] = L'\0';
    DWORD ns = GetEnvironmentVariableW(L"GTA6_BENCH_AUTOLOAD_STOP", g_autoload_stop_path, MAX_PATH);
    if (ns == 0 || ns >= MAX_PATH) g_autoload_stop_path[0] = L'\0';

    // Manual-reset events coordinated with freecam-benchmark.dll:
    //   AutoLoadStop: signaled immediately when player spawns in-world (stops A-pulse)
    //   WakeNudge:    signaled after Stage 2 establisher fade if Stage 3 wake-up scene needs stick input
    //   WakeDone:     signaled once gameplay camera is active or benchmark starts (permanent pass-through)
    g_autoload_stop_ev = create_pid_event(L"Local\\GTA6_BenchAutoLoadStop_");
    g_wake_nudge_ev    = create_pid_event(L"Local\\GTA6_BenchWakeNudge_");
    g_wake_done_ev     = create_pid_event(L"Local\\GTA6_BenchWakeDone_");
    return TRUE;
}

DWORD WINAPI proxy_XInputGetState(DWORD dwUserIndex, void* pState) {
    ensure_real_xinput();
    fn_XInputGetState_t real_fn = (fn_XInputGetState_t)g_real_fn[FN_XInputGetState];
    DWORD ret = real_fn ? real_fn(dwUserIndex, pState) : ERROR_DEVICE_NOT_CONNECTED;

    InitOnceExecuteOnce(&g_autoload_once, init_autoload_cb, NULL, NULL);
    if (!g_autoload_enabled || dwUserIndex != 0 || !pState ||
        InterlockedCompareExchange(&g_autoload_done, 0, 0) != 0) {
        return ret;
    }

    AcquireSRWLockExclusive(&g_autoload_lock);
    if (InterlockedCompareExchange(&g_autoload_done, 0, 0) != 0) {
        ReleaseSRWLockExclusive(&g_autoload_lock);
        return ret;
    }

    ULONGLONG now = GetTickCount64();
    if (g_autoload_first_ms == 0) g_autoload_first_ms = now;
    XInputStateRaw* st = (XInputStateRaw*)pState;

    // Phase 0: Menu A-button pulse until player enters 3D world
    if (g_autoload_phase == 0) {
        int stopped = 0;
        if ((g_autoload_stop_ev && WaitForSingleObject(g_autoload_stop_ev, 0) == WAIT_OBJECT_0) ||
            (g_wake_done_ev && WaitForSingleObject(g_wake_done_ev, 0) == WAIT_OBJECT_0)) {
            stopped = 1;
        } else if ((now - g_autoload_first_ms) >= 600000ULL ||
                   (g_autoload_go_ms > 0 && (now - g_autoload_go_ms) >= 180000ULL)) {
            stopped = 1;
        } else if ((g_autoload_stop_path[0] || g_autoload_go_path[0]) &&
                   (g_autoload_last_poll == 0 || (now - g_autoload_last_poll) >= 250ULL)) {
            g_autoload_last_poll = now;
            if (g_autoload_stop_path[0] &&
                GetFileAttributesW(g_autoload_stop_path) != INVALID_FILE_ATTRIBUTES) {
                stopped = 1;
            } else if (g_autoload_go_ms == 0 && g_autoload_go_path[0] &&
                       GetFileAttributesW(g_autoload_go_path) != INVALID_FILE_ATTRIBUTES) {
                g_autoload_go_ms = now;
            }
        }

        if (stopped) {
            int was_holding = (g_autoload_last_btn != 0);
            g_autoload_last_btn = 0;
            g_autoload_phase = 1;
            g_phase1_done_ms = now;
            if (g_wake_done_ev && WaitForSingleObject(g_wake_done_ev, 0) == WAIT_OBJECT_0) {
                InterlockedExchange(&g_autoload_done, 1);
            }
            if (was_holding) {
                ++g_autoload_pkt;
                if (ret != ERROR_SUCCESS) {
                    memset(st, 0, sizeof(*st));
                    st->dwPacketNumber = g_autoload_pkt;
                    ret = ERROR_SUCCESS;
                } else {
                    st->wButtons &= (WORD)(~0x1000u);
                    st->dwPacketNumber += g_autoload_pkt;
                }
            }
            ReleaseSRWLockExclusive(&g_autoload_lock);
            return ret;
        }

        // Wait for title-ready trigger (autoload.go) or 20s fallback before pulsing A
        if (g_autoload_go_ms == 0) {
            if (!g_autoload_go_path[0] || (now - g_autoload_first_ms) >= 20000ULL) {
                g_autoload_go_ms = now;
            }
        }

        if (g_autoload_go_ms > 0) {
            ULONGLONG elapsed = now - g_autoload_go_ms;
            // Pulse XINPUT_GAMEPAD_A (0x1000) for 250ms every 3.5 seconds
            WORD pulse = ((elapsed % 3500ULL) < 250ULL) ? 0x1000u : 0u;
            if (pulse != g_autoload_last_btn) {
                g_autoload_last_btn = pulse;
                ++g_autoload_pkt;
            }
            if (ret != ERROR_SUCCESS) {
                memset(st, 0, sizeof(*st));
                st->dwPacketNumber = g_autoload_pkt;
                st->wButtons = pulse;
                ret = ERROR_SUCCESS;
            } else {
                st->wButtons |= pulse;
                st->dwPacketNumber += g_autoload_pkt;
            }
        }

        ReleaseSRWLockExclusive(&g_autoload_lock);
        return ret;
    }

    // Phase 1: Pure pass-through waiting for optional Stage 3 wake-up stick nudge
    if (g_autoload_phase == 1) {
        if ((g_wake_done_ev && WaitForSingleObject(g_wake_done_ev, 0) == WAIT_OBJECT_0) ||
            (now - g_phase1_done_ms) >= 90000ULL) {
            InterlockedExchange(&g_autoload_done, 1);
            ReleaseSRWLockExclusive(&g_autoload_lock);
            return ret;
        }
        if (g_wake_nudge_ev && WaitForSingleObject(g_wake_nudge_ev, 0) == WAIT_OBJECT_0) {
            g_autoload_phase = 2;
            g_wake_start_ms = now;
            g_wake_last_y = 0;
        } else {
            ReleaseSRWLockExclusive(&g_autoload_lock);
            return ret;
        }
    }

    // Phase 2: Gentle Left Stick forward pulse to exit Stage 3 safehouse wake-up scene
    if (g_autoload_phase == 2) {
        int done = 0;
        if ((g_wake_done_ev && WaitForSingleObject(g_wake_done_ev, 0) == WAIT_OBJECT_0) ||
            (now - g_wake_start_ms) >= 6000ULL) {
            done = 1;
        }
        if (done) {
            int was_nudging = (g_wake_last_y != 0);
            g_wake_last_y = 0;
            InterlockedExchange(&g_autoload_done, 1);
            if (was_nudging) {
                ++g_autoload_pkt;
                if (ret != ERROR_SUCCESS) {
                    memset(st, 0, sizeof(*st));
                    st->dwPacketNumber = g_autoload_pkt;
                    ret = ERROR_SUCCESS;
                } else {
                    st->sThumbLY = 0;
                    st->dwPacketNumber += g_autoload_pkt;
                }
            }
            ReleaseSRWLockExclusive(&g_autoload_lock);
            return ret;
        }

        ULONGLONG elapsed = now - g_wake_start_ms;
        SHORT y = ((elapsed % 1200ULL) < 500ULL) ? (SHORT)30000 : (SHORT)0;
        if (ret != ERROR_SUCCESS) {
            if (y != g_wake_last_y) {
                g_wake_last_y = y;
                ++g_autoload_pkt;
            }
            memset(st, 0, sizeof(*st));
            st->dwPacketNumber = g_autoload_pkt;
            st->sThumbLY = y;
            ret = ERROR_SUCCESS;
        } else if (st->sThumbLY > -8000 && st->sThumbLY < 8000) {
            if (y != g_wake_last_y) {
                g_wake_last_y = y;
                ++g_autoload_pkt;
            }
            st->sThumbLY = y;
            st->dwPacketNumber += g_autoload_pkt;
        } else {
            // User is actively moving physical stick: do not override or arm a synthetic release
            g_wake_last_y = 0;
        }
    }

    ReleaseSRWLockExclusive(&g_autoload_lock);
    return ret;
}

DEFINE_THUNK(proxy_XInputSetState,              1)
DEFINE_THUNK(proxy_XInputGetCapabilities,       2)
DEFINE_THUNK(proxy_XInputEnable,                3)
DEFINE_THUNK(proxy_XInputGetBatteryInformation, 4)
DEFINE_THUNK(proxy_XInputGetKeystroke,          5)
DEFINE_THUNK(proxy_XInputGetAudioDeviceIds,     6)
DEFINE_THUNK(proxy_Ord100,                      7)
DEFINE_THUNK(proxy_Ord101,                      8)
DEFINE_THUNK(proxy_Ord102,                      9)
DEFINE_THUNK(proxy_Ord103,                      10)
DEFINE_THUNK(proxy_Ord104,                      11)
DEFINE_THUNK(proxy_Ord108,                      12)
DEFINE_THUNK(proxy_Ord109,                      13)

// ---------------------------------------------------------------------------
// Generic mods\ loader (runs on a helper thread outside the loader lock)
// ---------------------------------------------------------------------------

static int ends_with_ci(const wchar_t* s, const wchar_t* suffix) {
    size_t slen = wcslen(s);
    size_t xlen = wcslen(suffix);
    if (slen < xlen) return 0;
    const wchar_t* a = s + (slen - xlen);
    for (size_t i = 0; i < xlen; ++i) {
        wchar_t ca = a[i];
        wchar_t cb = suffix[i];
        if (ca >= L'A' && ca <= L'Z') ca = (wchar_t)(ca + (L'a' - L'A'));
        if (cb >= L'A' && cb <= L'Z') cb = (wchar_t)(cb + (L'a' - L'A'));
        if (ca != cb) return 0;
    }
    return 1;
}

static int name_in_allowlist(const wchar_t* filename, const wchar_t* allowlist) {
    if (!allowlist || !allowlist[0]) return 1;
    const wchar_t* p = allowlist;
    while (*p) {
        while (*p == L',' || *p == L';' || *p == L' ' || *p == L'\t') ++p;
        if (!*p) break;
        const wchar_t* start = p;
        while (*p && *p != L',' && *p != L';') ++p;
        const wchar_t* end = p;
        while (end > start && (end[-1] == L' ' || end[-1] == L'\t')) --end;
        size_t tok_len = (size_t)(end - start);
        if (tok_len == 1 && start[0] == L'*') return 1;
        if (tok_len == wcslen(filename)) {
            int match = 1;
            for (size_t i = 0; i < tok_len; ++i) {
                wchar_t ca = filename[i];
                wchar_t cb = start[i];
                if (ca >= L'A' && ca <= L'Z') ca = (wchar_t)(ca + (L'a' - L'A'));
                if (cb >= L'A' && cb <= L'Z') cb = (wchar_t)(cb + (L'a' - L'A'));
                if (ca != cb) { match = 0; break; }
            }
            if (match) return 1;
        }
    }
    return 0;
}

static const wchar_t* path_basename(const wchar_t* path) {
    const wchar_t* last = path;
    for (const wchar_t* p = path; *p; ++p) {
        if (*p == L'\\' || *p == L'/') last = p + 1;
    }
    return last;
}

static int is_truthy_env(const wchar_t* name) {
    wchar_t buf[32] = { 0 };
    DWORD n = GetEnvironmentVariableW(name, buf, 32);
    if (n == 0 || n >= 32) return 0;
    // Trim leading spaces
    const wchar_t* p = buf;
    while (*p == L' ' || *p == L'\t') ++p;
    if (!*p) return 0;
    if ((p[0] == L'0' && p[1] == L'\0') ||
        _wcsicmp(p, L"false") == 0 ||
        _wcsicmp(p, L"off") == 0 ||
        _wcsicmp(p, L"no") == 0) {
        return 0;
    }
    return 1;
}

static void load_mods_in_dir(const wchar_t* dir, const wchar_t* allowlist) {
    wchar_t pattern[MAX_PATH];
    size_t dlen = wcslen(dir);
    if (dlen + 4 >= MAX_PATH) return;
    memcpy(pattern, dir, dlen * sizeof(wchar_t));
    pattern[dlen]     = L'\\';
    pattern[dlen + 1] = L'*';
    pattern[dlen + 2] = L'\0';

    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(pattern, &fd);
    if (h == INVALID_HANDLE_VALUE) return;

    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        if (!ends_with_ci(fd.cFileName, L".dll") && !ends_with_ci(fd.cFileName, L".asi")) continue;
        if (!name_in_allowlist(fd.cFileName, allowlist)) continue;

        // Deduplicate by basename so a DLL present in multiple locations (or already
        // loaded via LARP_MODS_EXTRA) is never double-loaded into the same process!
        if (GetModuleHandleW(fd.cFileName) != NULL) continue;

        wchar_t full[MAX_PATH];
        size_t flen = wcslen(fd.cFileName);
        if (dlen + 1 + flen + 1 >= MAX_PATH) continue;
        memcpy(full, dir, dlen * sizeof(wchar_t));
        full[dlen] = L'\\';
        memcpy(full + dlen + 1, fd.cFileName, (flen + 1) * sizeof(wchar_t));

        LoadLibraryW(full);
    } while (FindNextFileW(h, &fd));

    FindClose(h);
}

static void load_extra_mods(const wchar_t* extra) {
    if (!extra || !extra[0]) return;
    const wchar_t* p = extra;
    while (*p) {
        while (*p == L';' || *p == L' ' || *p == L'\t') ++p;
        if (!*p) break;
        const wchar_t* start = p;
        while (*p && *p != L';') ++p;
        const wchar_t* end = p;
        while (end > start && (end[-1] == L' ' || end[-1] == L'\t')) --end;
        size_t len = (size_t)(end - start);
        if (len > 0 && len < MAX_PATH) {
            wchar_t path[MAX_PATH];
            memcpy(path, start, len * sizeof(wchar_t));
            path[len] = L'\0';
            if (GetModuleHandleW(path_basename(path)) == NULL) {
                LoadLibraryW(path);
            }
        }
    }
}

static DWORD WINAPI load_mods_thread(LPVOID param) {
    (void)param;
    wchar_t allowlist[1024] = { 0 };
    DWORD alen = GetEnvironmentVariableW(L"LARP_MODS_ONLY", allowlist, 1024);
    if (alen >= 1024) allowlist[0] = L'\0';

    wchar_t extra[2048] = { 0 };
    DWORD elen = GetEnvironmentVariableW(L"LARP_MODS_EXTRA", extra, 2048);
    if (elen >= 2048) extra[0] = L'\0';

    // 1. Load explicit extra DLL paths FIRST so they take precedence over older copies in mods/
    load_extra_mods(extra);

    wchar_t mod_path[MAX_PATH];
    DWORD len = GetModuleFileNameW(g_self_module, mod_path, MAX_PATH);
    if (len > 0 && len < MAX_PATH) {
        wchar_t* slash = wcsrchr(mod_path, L'\\');
        if (slash) {
            // 2. <dll_dir>\mods (e.g. bin\mods)
            wchar_t dir[MAX_PATH];
            size_t dlen = (size_t)(slash - mod_path);
            if (dlen + 6 < MAX_PATH) {
                memcpy(dir, mod_path, dlen * sizeof(wchar_t));
                memcpy(dir + dlen, L"\\mods", 6 * sizeof(wchar_t));
                load_mods_in_dir(dir, allowlist);
            }

            // 3. <dll_dir>\..\mods (e.g. <larp_root>\mods when DLL is in <larp_root>\bin\)
            *slash = L'\0';
            wchar_t* parent_slash = wcsrchr(mod_path, L'\\');
            if (parent_slash) {
                size_t plen = (size_t)(parent_slash - mod_path);
                if (plen + 6 < MAX_PATH) {
                    memcpy(dir, mod_path, plen * sizeof(wchar_t));
                    memcpy(dir + plen, L"\\mods", 6 * sizeof(wchar_t));
                    load_mods_in_dir(dir, allowlist);
                }
            }
        }
    }

    return 0;
}

BOOL WINAPI DllMain(HINSTANCE hinst, DWORD reason, LPVOID reserved) {
    (void)reserved;
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(hinst);
        g_self_module = hinst;
        // Opt-out switch: LARP_MODS_DISABLE=1 (or true/yes/on) skips loading mods/
        if (!is_truthy_env(L"LARP_MODS_DISABLE")) {
            HANDLE t = CreateThread(NULL, 0, load_mods_thread, NULL, 0, NULL);
            if (t) CloseHandle(t);
        }
    }
    return TRUE;
}
