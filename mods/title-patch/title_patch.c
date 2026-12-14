// Offline title-image byte patches for the LARP compatibility layer.
//
// LARP applies `LARP_TITLE_PATCH` to the title image (the game, mapped in the
// process as `larp-image-<hash>.dll`) from its own config. This plugin does
// the same from a mod, so a title patch needs no LARP config or rebuild.
//
// Configuration: `title-patches.txt`, next to this DLL (e.g. `mods\`), in the
// LARP root (the parent of `mods\`), or in `LARP_TITLE_PATCHES` (a `;` or `,`
// separated list). Each entry is `rva:expected:new` or `pat:expected:new`, all
// hex with `0x` optional, exactly like LARP's own parser:
//
//   * `rva`   – the bytes live at title+<rva>.
//   * `pat`   – the bytes occur exactly once in the title's `.text`; the patch
//               is written where they are (build-independent).
//
// `expected` is checked before anything is written, and `new` is written over
// its first bytes, so a build whose bytes differ is left untouched.
//
// The plugin waits for the title image to be mapped (it appears after LARP
// starts), then patches it. It does nothing without a configuration file.

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <tlhelp32.h>
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <stdio.h>
#include <stdarg.h>

#define MAX_PATCHES 32
#define MAX_BYTES   256

static wchar_t g_log_path[MAX_PATH] = { 0 };

static void init_log_path(HMODULE self_mod) {
    wchar_t mod_path[MAX_PATH];
    DWORD len = GetModuleFileNameW(self_mod, mod_path, MAX_PATH);
    if (len == 0 || len >= MAX_PATH) return;
    wchar_t* slash = wcsrchr(mod_path, L'\\');
    if (!slash) return;
    size_t dir_len = (size_t)(slash - mod_path + 1);
    if (dir_len + 24 >= MAX_PATH) return;
    memcpy(g_log_path, mod_path, dir_len * sizeof(wchar_t));
    memcpy(g_log_path + dir_len, L"title-patch.log", 15 * sizeof(wchar_t));
    HANDLE f = CreateFileW(g_log_path, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                           NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f != INVALID_HANDLE_VALUE) CloseHandle(f);
}

static void log_line(const char* fmt, ...) {
    if (!g_log_path[0]) return;
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof(buf) - 2, fmt, ap);
    va_end(ap);
    if (n <= 0) return;
    if ((size_t)n > sizeof(buf) - 3) n = (int)(sizeof(buf) - 3);
    buf[n++] = '\r';
    buf[n++] = '\n';
    HANDLE f = CreateFileW(g_log_path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE,
                           NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f != INVALID_HANDLE_VALUE) {
        DWORD written = 0;
        WriteFile(f, buf, (DWORD)n, &written, NULL);
        CloseHandle(f);
    }
}

typedef struct {
    int      by_pattern;                 // 'pat:' rather than 'rva:'
    uint32_t rva;
    uint8_t  expected[MAX_BYTES];
    size_t   expected_len;
    uint8_t  repl[MAX_BYTES];
    size_t   repl_len;
} Patch;

static Patch g_patches[MAX_PATCHES];
static int   g_patch_count = 0;

static int hex_val(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

/* Parses hex bytes into `out`; returns the count, or -1 on bad input. */
static int parse_hex(const char* s, uint8_t* out, size_t cap) {
    size_t n = 0;
    while (*s) {
        if (*s == ' ' || *s == '\t') { ++s; continue; }
        int hi = hex_val(*s);
        if (hi < 0 || !s[1]) return -1;
        int lo = hex_val(s[1]);
        if (lo < 0) return -1;
        if (n >= cap) return -1;
        out[n++] = (uint8_t)((hi << 4) | lo);
        s += 2;
    }
    return (int)n;
}

/* One `rva:expected:new` / `pat:expected:new` entry (no comments). */
static int parse_patch(char* entry) {
    char* first = strchr(entry, ':');
    if (!first) return 0;
    *first = '\0';
    char* expected = first + 1;
    char* second = strchr(expected, ':');
    if (!second) return 0;
    *second = '\0';
    char* repl = second + 1;

    if (g_patch_count >= MAX_PATCHES) return 0;
    Patch p;
    memset(&p, 0, sizeof(p));

    if (strcmp(entry, "pat") == 0) {
        p.by_pattern = 1;
    } else {
        /* rva: hex digits (0x optional) */
        const char* r = entry;
        if (r[0] == '0' && (r[1] == 'x' || r[1] == 'X')) r += 2;
        if (!*r) return 0;
        uint32_t v = 0;
        size_t digits = 0;
        for (; *r; ++r, ++digits) {
            int d = hex_val(*r);
            if (d < 0) return 0;
            v = (v << 4) | (uint32_t)d;
            if (digits > 8) return 0;
        }
        p.rva = v;
    }

    /* Trim whitespace around the byte lists. */
    while (*expected == ' ' || *expected == '\t') ++expected;
    size_t elen = strlen(expected);
    while (elen > 0 && (expected[elen - 1] == ' ' || expected[elen - 1] == '\t')) expected[--elen] = '\0';
    while (*repl == ' ' || *repl == '\t') ++repl;
    size_t rlen = strlen(repl);
    while (rlen > 0 && (repl[rlen - 1] == ' ' || repl[rlen - 1] == '\t')) repl[--rlen] = '\0';

    if (elen == 0 || rlen == 0) return 0;

    int ne = parse_hex(expected, p.expected, sizeof(p.expected));
    if (ne <= 0) return 0;
    int nr = parse_hex(repl, p.repl, sizeof(p.repl));
    if (nr <= 0 || nr > ne) return 0;   /* never write past what was checked */

    p.expected_len = (size_t)ne;
    p.repl_len = (size_t)nr;
    g_patches[g_patch_count++] = p;
    return 1;
}

static void parse_config_text(const char* text) {
    const char* p = text;
    if ((unsigned char)p[0] == 0xEF && (unsigned char)p[1] == 0xBB && (unsigned char)p[2] == 0xBF) p += 3;
    while (*p) {
        const char* line = p;
        while (*p && *p != '\n' && *p != '\r') ++p;
        const char* end = p;
        while (*p == '\n' || *p == '\r') ++p;

        for (const char* c = line; c < end; ++c) {
            if (*c == '#' || *c == ';') { end = c; break; }
        }
        size_t len = (size_t)(end - line);
        while (len > 0 && (line[0] == ' ' || line[0] == '\t')) { ++line; --len; }
        while (len > 0 && (line[len - 1] == ' ' || line[len - 1] == '\t' || line[len - 1] == ',')) --len;
        if (len == 0) continue;

        char buf[1024];
        if (len >= sizeof(buf)) continue;
        memcpy(buf, line, len);
        buf[len] = '\0';
        parse_patch(buf);
    }
}

static void load_config_file(const wchar_t* path) {
    HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) return;
    char buf[8192];
    DWORD rd = 0;
    if (ReadFile(f, buf, sizeof(buf) - 1, &rd, NULL) && rd > 0) {
        buf[rd] = '\0';
        parse_config_text(buf);
    }
    CloseHandle(f);
}


/* Reads `mods.conf`'s `[patches]` section; returns 1 if the file was read. */
static int load_mods_conf_file(const wchar_t* path) {
    HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) return 0;
    char buf[8192];
    DWORD rd = 0;
    if (!(ReadFile(f, buf, sizeof(buf) - 1, &rd, NULL) && rd > 0)) { CloseHandle(f); return 1; }
    buf[rd] = '\0';
    const char* p = buf;
    if (rd >= 3 && (unsigned char)p[0] == 0xEF && (unsigned char)p[1] == 0xBB && (unsigned char)p[2] == 0xBF) p += 3;
    int in_patches = 0;
    while (*p) {
        const char* line = p;
        while (*p && *p != '\n' && *p != '\r') ++p;
        const char* end = p;
        while (*p == '\n' || *p == '\r') ++p;
        for (const char* c = line; c < end; ++c) { if (*c == '#' || *c == ';') { end = c; break; } }
        while (line < end && (line[0] == ' ' || line[0] == '\t')) ++line;
        while (end > line && (end[-1] == ' ' || end[-1] == '\t' || end[-1] == ',')) --end;
        if (line == end) continue;
        if (line[0] == '[') {
            in_patches = ((size_t)(end - line) >= 9 && memcmp(line, "[patches]", 9) == 0) ? 1 : 0;
            continue;
        }
        if (!in_patches) continue;
        char entry[1024];
        size_t len = (size_t)(end - line);
        if (len >= sizeof(entry)) continue;
        memcpy(entry, line, len);
        entry[len] = '\0';
        parse_patch(entry);
    }
    CloseHandle(f);
    return 1;
}

static void load_config(HMODULE self_mod) {
    // Strictly opt-in: no hardcoded values.
    //   1. <mod_dir>/mods.conf        shared sections (preferred)
    //   2. <mod_dir>/../mods.conf    LARP root
    //   3. <mod_dir>/title-patches.txt   legacy file (only when mods.conf is absent)
    wchar_t mod_path[MAX_PATH];
    DWORD len = GetModuleFileNameW(self_mod, mod_path, MAX_PATH);
    int shared = 0;
    if (len > 0 && len < MAX_PATH) {
        wchar_t* slash = wcsrchr(mod_path, L'\\');
        if (slash) {
            wchar_t cfg[MAX_PATH];
            size_t dir_len = (size_t)(slash - mod_path + 1);

            if (dir_len + 10 < MAX_PATH) {
                memcpy(cfg, mod_path, dir_len * sizeof(wchar_t));
                memcpy(cfg + dir_len, L"mods.conf", 10 * sizeof(wchar_t));
                shared = load_mods_conf_file(cfg);
            }
            if (!shared) {
                wchar_t parent[MAX_PATH];
                memcpy(parent, mod_path, dir_len * sizeof(wchar_t));
                parent[dir_len - 1] = L'\0';
                wchar_t* ps = wcsrchr(parent, L'\\');
                if (ps) {
                    size_t p_len = (size_t)(ps - parent + 1);
                    memcpy(cfg, parent, p_len * sizeof(wchar_t));
                    memcpy(cfg + p_len, L"mods.conf", 10 * sizeof(wchar_t));
                    shared = load_mods_conf_file(cfg);
                }
            }
            if (!shared) {
                if (dir_len + 19 < MAX_PATH) {
                    memcpy(cfg, mod_path, dir_len * sizeof(wchar_t));
                    memcpy(cfg + dir_len, L"title-patches.txt", 19 * sizeof(wchar_t));
                    load_config_file(cfg);
                }
                wchar_t parent[MAX_PATH];
                memcpy(parent, mod_path, dir_len * sizeof(wchar_t));
                parent[dir_len - 1] = L'\0';
                wchar_t* ps = wcsrchr(parent, L'\\');
                if (ps) {
                    size_t p_len = (size_t)(ps - parent + 1);
                    memcpy(cfg, parent, p_len * sizeof(wchar_t));
                    memcpy(cfg + p_len, L"title-patches.txt", 19 * sizeof(wchar_t));
                    load_config_file(cfg);
                }
            }
        }
    }

    char env[1024];
    DWORD elen = GetEnvironmentVariableA("LARP_TITLE_PATCHES", env, sizeof(env));
    if (elen > 0 && elen < sizeof(env)) parse_config_text(env);
}

/* The title image's loaded module, `larp-image-<hash>.dll`. */
static HMODULE find_title_module(void) {
    HMODULE found = NULL;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE, GetCurrentProcessId());
    if (snap == INVALID_HANDLE_VALUE) return NULL;
    MODULEENTRY32W me;
    me.dwSize = sizeof(me);
    if (Module32FirstW(snap, &me)) {
        do {
            if (_wcsnicmp(me.szModule, L"larp-image-", 11) == 0) {
                found = me.hModule;
                break;
            }
        } while (Module32NextW(snap, &me));
    }
    CloseHandle(snap);
    return found;
}

/* `.text` of `module` as [start, end). */
static int text_range(HMODULE module, uint8_t** start, size_t* size) {
    uint8_t* base = (uint8_t*)module;
    const IMAGE_DOS_HEADER* dos = (const IMAGE_DOS_HEADER*)base;
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return 0;
    const IMAGE_NT_HEADERS64* nt = (const IMAGE_NT_HEADERS64*)(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE || nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC) return 0;
    const IMAGE_SECTION_HEADER* sec = IMAGE_FIRST_SECTION(nt);
    for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i) {
        if (memcmp(sec[i].Name, ".text", 5) == 0) {
            *start = base + sec[i].VirtualAddress;
            *size = sec[i].Misc.VirtualSize;
            return *size > 0;
        }
    }
    return 0;
}


/* PE SizeOfImage of the title, or 0. */
static size_t image_size(HMODULE module) {
    uint8_t* base = (uint8_t*)module;
    const IMAGE_DOS_HEADER* dos = (const IMAGE_DOS_HEADER*)base;
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return 0;
    const IMAGE_NT_HEADERS64* nt = (const IMAGE_NT_HEADERS64*)(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE || nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC) return 0;
    return nt->OptionalHeader.SizeOfImage;
}

/* Where a `pat:` patch's expected bytes occur in `.text`; must be unique. */
static uint8_t* find_unique(uint8_t* text, size_t size, const uint8_t* needle, size_t len) {
    uint8_t* hit = NULL;
    if (len == 0 || size < len) return NULL;
    for (size_t off = 0; off + len <= size; ++off) {
        if (memcmp(text + off, needle, len) != 0) continue;
        if (hit) return NULL;   /* more than once: refuse */
        hit = text + off;
    }
    return hit;
}

static void apply_all(HMODULE title) {
    uint8_t* text = NULL;
    size_t text_size = 0;
    int have_text = text_range(title, &text, &text_size);
    size_t image = image_size(title);

    int applied = 0;
    for (int i = 0; i < g_patch_count; ++i) {
        Patch* p = &g_patches[i];
        uint8_t* at = NULL;
        if (p->by_pattern) {
            if (!have_text) { log_line("[title-patch] #%d: no .text", i); continue; }
            at = find_unique(text, text_size, p->expected, p->expected_len);
        } else {
            if ((uint64_t)p->rva + p->expected_len > (uint64_t)image) {
                log_line("[title-patch] #%d: rva +%#x out of image bounds (%#zx), skipped", i, p->rva, image);
                continue;
            }
            at = (uint8_t*)title + p->rva;
        }
        if (!at) { log_line("[title-patch] #%d: not found (expected %zu bytes)", i, p->expected_len); continue; }
        if (memcmp(at, p->expected, p->expected_len) != 0) {
            log_line("[title-patch] #%d: expected bytes differ, left untouched", i);
            continue;
        }
        DWORD old = 0;
        if (!VirtualProtect(at, p->expected_len, PAGE_EXECUTE_READWRITE, &old)) {
            log_line("[title-patch] #%d: VirtualProtect failed (err=%lu)", i, GetLastError());
            continue;
        }
        memcpy(at, p->repl, p->repl_len);
        VirtualProtect(at, p->expected_len, old, &old);
        FlushInstructionCache(GetCurrentProcess(), at, p->expected_len);
        log_line("[title-patch] #%d applied at %p", i, (void*)at);
        applied++;
    }
    log_line("[title-patch] %d of %d patch(es) applied", applied, g_patch_count);
}

static DWORD WINAPI patch_thread(LPVOID param) {
    (void)param;
    HMODULE title = NULL;
    /* The title is mapped after LARP starts; wait for it (up to ~120 s). */
    for (int i = 0; i < 2400; ++i) {
        title = find_title_module();
        if (title) break;
        Sleep(50);
    }
    if (!title) {
        log_line("[title-patch] title image never appeared");
        return 0;
    }
    log_line("[title-patch] title image at %p", (void*)title);
    apply_all(title);
    return 0;
}

BOOL WINAPI DllMain(HINSTANCE hinst, DWORD reason, LPVOID reserved) {
    (void)reserved;
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(hinst);
        init_log_path(hinst);
        load_config(hinst);
        if (g_patch_count == 0) {
            log_line("[title-patch] no patches configured (title-patches.txt / LARP_TITLE_PATCHES empty); staying inert");
            return TRUE;
        }
        log_line("[title-patch] loaded %d patch(es)", g_patch_count);
        HANDLE t = CreateThread(NULL, 0, patch_thread, NULL, 0, NULL);
        if (t) CloseHandle(t);
    }
    return TRUE;
}
