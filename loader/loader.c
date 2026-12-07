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

DEFINE_THUNK(proxy_XInputGetState,              0)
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

static void load_mods_in_dir(const wchar_t* dir) {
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

        wchar_t full[MAX_PATH];
        size_t flen = wcslen(fd.cFileName);
        if (dlen + 1 + flen + 1 >= MAX_PATH) continue;
        memcpy(full, dir, dlen * sizeof(wchar_t));
        full[dlen] = L'\\';
        memcpy(full + dlen + 1, fd.cFileName, (flen + 1) * sizeof(wchar_t));

        // Skip if already loaded (e.g. shared mods folder referenced twice)
        if (GetModuleHandleW(full) != NULL) continue;
        LoadLibraryW(full);
    } while (FindNextFileW(h, &fd));

    FindClose(h);
}

static DWORD WINAPI load_mods_thread(LPVOID param) {
    (void)param;
    wchar_t mod_path[MAX_PATH];
    DWORD len = GetModuleFileNameW(g_self_module, mod_path, MAX_PATH);
    if (len == 0 || len >= MAX_PATH) return 0;

    wchar_t* slash = wcsrchr(mod_path, L'\\');
    if (!slash) return 0;

    // 1. <dll_dir>\mods (e.g. bin\mods)
    wchar_t dir[MAX_PATH];
    size_t dlen = (size_t)(slash - mod_path);
    if (dlen + 6 < MAX_PATH) {
        memcpy(dir, mod_path, dlen * sizeof(wchar_t));
        memcpy(dir + dlen, L"\\mods", 6 * sizeof(wchar_t));
        load_mods_in_dir(dir);
    }

    // 2. <dll_dir>\..\mods (e.g. <larp_root>\mods when DLL is in <larp_root>\bin\)
    *slash = L'\0';
    wchar_t* parent_slash = wcsrchr(mod_path, L'\\');
    if (parent_slash) {
        size_t plen = (size_t)(parent_slash - mod_path);
        if (plen + 6 < MAX_PATH) {
            memcpy(dir, mod_path, plen * sizeof(wchar_t));
            memcpy(dir + plen, L"\\mods", 6 * sizeof(wchar_t));
            load_mods_in_dir(dir);
        }
    }

    return 0;
}

BOOL WINAPI DllMain(HINSTANCE hinst, DWORD reason, LPVOID reserved) {
    (void)reserved;
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(hinst);
        g_self_module = hinst;
        // Opt-out switch: LARP_MODS_DISABLE=1 skips loading mods/
        if (GetEnvironmentVariableW(L"LARP_MODS_DISABLE", NULL, 0) == 0) {
            HANDLE t = CreateThread(NULL, 0, load_mods_thread, NULL, 0, NULL);
            if (t) CloseHandle(t);
        }
    }
    return TRUE;
}
