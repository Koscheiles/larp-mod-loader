// Strictly opt-in title-image byte patcher for the LARP compatibility layer.
//
// Applies user-configured byte patches to the mapped title image
// (`larp-image-<hash>.dll`) without modifying LARP or game files on disk.
//
// Configuration (checked in order; strictly opt-in with no hardcoded patches):
//   1. <mod_dir>\mods.conf       ([patches] section, preferred shared config)
//   2. <mod_dir>\..\mods.conf    (LARP root)
//   3. <mod_dir>\title-patches.txt / <mod_dir>\..\title-patches.txt
//                                (legacy files, read when mods.conf is absent)
//   4. LARP_TITLE_PATCHES env var (entries separated by ';', ',', or newlines)
//
// Entry format (all hex, optional 0x prefix on RVA):
//   * `rva:expected:new`  -- verify `expected` at title+<rva>, then write `new`
//   * `pat:expected:new`  -- locate `expected` uniquely in `.text`, then write `new`
//
// `expected` is always verified before writing, and `new` must be 1..=len(expected)
// bytes, so a mismatched build is left untouched.
//
// Note on timing: the plugin polls every 50 ms for `larp-image-<hash>.dll` to
// appear after LARP starts and patches it once mapped. This works for code paths
// reached after startup, though early entry-point/TLS code may execute before the
// polling thread observes the module.

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <tlhelp32.h>
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <stdio.h>
#include <stdarg.h>

#define MAX_PATCHES    32
#define MAX_BYTES      256
#define MAX_ENTRY_LEN  4096
#define MAX_CONFIG_SZ  (1024u * 1024u)

static wchar_t g_log_path[MAX_PATH] = { 0 };

static int build_path_in_dir(wchar_t* out, size_t out_cap, const wchar_t* dir, size_t dir_len, const wchar_t* filename) {
    size_t fn_len = wcslen(filename) + 1; /* include NUL terminator */
    if (dir_len + fn_len > out_cap) return 0;
    memcpy(out, dir, dir_len * sizeof(wchar_t));
    memcpy(out + dir_len, filename, fn_len * sizeof(wchar_t));
    return 1;
}

static void init_log_path(HMODULE self_mod) {
    wchar_t mod_path[MAX_PATH];
    DWORD len = GetModuleFileNameW(self_mod, mod_path, MAX_PATH);
    if (len == 0 || len >= MAX_PATH) return;
    wchar_t* slash = wcsrchr(mod_path, L'\\');
    if (!slash) return;
    size_t dir_len = (size_t)(slash - mod_path + 1);
    if (!build_path_in_dir(g_log_path, MAX_PATH, mod_path, dir_len, L"title-patch.log")) return;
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

/* Reads an entire file into a HeapAlloc buffer (up to MAX_CONFIG_SZ).
 * Returns:
 *   1 if file was opened and read (out_buf is non-NULL only when size > 0; caller frees with HeapFree)
 *   0 if file does not exist / could not be opened
 *  -1 if file existed but failed size/read/alloc checks (refuses partial/truncated parse) */
static int read_entire_file(const wchar_t* path, char** out_buf, size_t* out_len) {
    *out_buf = NULL;
    *out_len = 0;
    HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) return 0;

    LARGE_INTEGER fsz;
    if (!GetFileSizeEx(f, &fsz) || fsz.QuadPart < 0) {
        CloseHandle(f);
        log_line("[title-patch] config file size query failed; skipping");
        return -1;
    }
    if (fsz.QuadPart == 0) {
        CloseHandle(f);
        return 1;
    }
    if ((uint64_t)fsz.QuadPart > (uint64_t)MAX_CONFIG_SZ) {
        CloseHandle(f);
        log_line("[title-patch] config file exceeds %u bytes; refusing truncated read", MAX_CONFIG_SZ);
        return -1;
    }

    size_t sz = (size_t)fsz.QuadPart;
    char* buf = (char*)HeapAlloc(GetProcessHeap(), 0, sz + 1);
    if (!buf) {
        CloseHandle(f);
        log_line("[title-patch] out of memory reading config (%zu bytes)", sz);
        return -1;
    }

    size_t total = 0;
    while (total < sz) {
        DWORD chunk = (DWORD)((sz - total > 65536) ? 65536 : (sz - total));
        DWORD rd = 0;
        if (!ReadFile(f, buf + total, chunk, &rd, NULL)) {
            HeapFree(GetProcessHeap(), 0, buf);
            CloseHandle(f);
            log_line("[title-patch] ReadFile failed (err=%lu); skipping", GetLastError());
            return -1;
        }
        if (rd == 0) break;
        total += rd;
    }
    /* Verify no extra unread bytes remain (e.g. file grew while reading). */
    char extra = 0;
    DWORD extra_rd = 0;
    if (ReadFile(f, &extra, 1, &extra_rd, NULL) && extra_rd > 0) {
        HeapFree(GetProcessHeap(), 0, buf);
        CloseHandle(f);
        log_line("[title-patch] config file grew during read; refusing truncated parse");
        return -1;
    }
    CloseHandle(f);
    buf[total] = '\0';
    *out_buf = buf;
    *out_len = total;
    return 1;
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

static void trim_ws_inplace(char** start) {
    char* s = *start;
    while (*s == ' ' || *s == '\t') ++s;
    size_t n = strlen(s);
    while (n > 0 && (s[n - 1] == ' ' || s[n - 1] == '\t')) s[--n] = '\0';
    *start = s;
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

    char* target = entry;
    trim_ws_inplace(&target);
    trim_ws_inplace(&expected);
    trim_ws_inplace(&repl);

    if (!*target || !*expected || !*repl) return 0;

    Patch p;
    memset(&p, 0, sizeof(p));

    if (_stricmp(target, "pat") == 0) {
        p.by_pattern = 1;
    } else {
        /* rva: 32-bit hex (0x optional; leading zeros permitted, > 0xFFFFFFFF rejected) */
        const char* r = target;
        if (r[0] == '0' && (r[1] == 'x' || r[1] == 'X')) r += 2;
        if (!*r) return 0;
        uint32_t v = 0;
        for (; *r; ++r) {
            int d = hex_val(*r);
            if (d < 0) return 0;
            if (v > 0x0FFFFFFFu) return 0;
            v = (v << 4) | (uint32_t)d;
        }
        p.rva = v;
    }

    int ne = parse_hex(expected, p.expected, sizeof(p.expected));
    if (ne <= 0) return 0;
    int nr = parse_hex(repl, p.repl, sizeof(p.repl));
    if (nr <= 0 || nr > ne) return 0;   /* never write past what was checked */

    p.expected_len = (size_t)ne;
    p.repl_len = (size_t)nr;

    /* Deduplicate identical entries (e.g., if both mods\ and root legacy files exist). */
    for (int i = 0; i < g_patch_count; ++i) {
        const Patch* q = &g_patches[i];
        if (q->by_pattern == p.by_pattern &&
            q->rva == p.rva &&
            q->expected_len == p.expected_len &&
            q->repl_len == p.repl_len &&
            memcmp(q->expected, p.expected, p.expected_len) == 0 &&
            memcmp(q->repl, p.repl, p.repl_len) == 0) {
            return 1;
        }
    }

    if (g_patch_count >= MAX_PATCHES) {
        log_line("[title-patch] patch limit (%d) reached; ignoring additional entry", MAX_PATCHES);
        return 0;
    }

    g_patches[g_patch_count++] = p;
    return 1;
}

static void submit_entry(const char* src, size_t len, const char* source_name) {
    if (len == 0) return;
    if (len >= MAX_ENTRY_LEN) {
        log_line("[title-patch] %s: entry too long (%zu >= %d bytes), skipped", source_name, len, MAX_ENTRY_LEN);
        return;
    }
    char buf[MAX_ENTRY_LEN];
    memcpy(buf, src, len);
    buf[len] = '\0';
    if (!parse_patch(buf)) {
        log_line("[title-patch] %s: ignored malformed/invalid entry: %.64s", source_name, src);
    }
}

static void parse_config_text(const char* text, size_t text_len, const char* source_name) {
    const char* p = text;
    const char* all_end = text + text_len;
    if (text_len >= 3 && (unsigned char)p[0] == 0xEF && (unsigned char)p[1] == 0xBB && (unsigned char)p[2] == 0xBF) p += 3;
    while (p < all_end) {
        const char* line = p;
        while (p < all_end && *p != '\n' && *p != '\r' && *p != '\0') ++p;
        const char* end = p;
        while (p < all_end && (*p == '\n' || *p == '\r' || *p == '\0')) ++p;

        for (const char* c = line; c < end; ++c) {
            if (*c == '#' || *c == ';') { end = c; break; }
        }
        while (line < end && (line[0] == ' ' || line[0] == '\t')) ++line;
        while (end > line && (end[-1] == ' ' || end[-1] == '\t' || end[-1] == ',')) --end;
        if (line == end) continue;

        submit_entry(line, (size_t)(end - line), source_name);
    }
}

/* Parses LARP_TITLE_PATCHES where entries are separated by ';', ',', or newlines. */
static void parse_env_patches(const char* text, size_t text_len) {
    const char* p = text;
    const char* all_end = text + text_len;
    while (p < all_end) {
        while (p < all_end && (*p == ';' || *p == ',' || *p == '\n' || *p == '\r' || *p == ' ' || *p == '\t' || *p == '\0')) ++p;
        if (p >= all_end) break;
        const char* start = p;
        while (p < all_end && *p != ';' && *p != ',' && *p != '\n' && *p != '\r' && *p != '\0') ++p;
        const char* end = p;
        while (end > start && (end[-1] == ' ' || end[-1] == '\t')) --end;
        submit_entry(start, (size_t)(end - start), "LARP_TITLE_PATCHES");
    }
}

static void load_config_file(const wchar_t* path) {
    char* buf = NULL;
    size_t rd = 0;
    if (read_entire_file(path, &buf, &rd) == 1 && buf) {
        parse_config_text(buf, rd, "title-patches.txt");
        HeapFree(GetProcessHeap(), 0, buf);
    }
}

/* Reads `mods.conf`'s `[patches]` section; returns 1 if the file exists and was opened. */
static int load_mods_conf_file(const wchar_t* path) {
    char* buf = NULL;
    size_t rd = 0;
    int r = read_entire_file(path, &buf, &rd);
    if (r == 0) return 0;
    if (r < 0 || !buf) return 1;

    const char* p = buf;
    const char* all_end = buf + rd;
    if (rd >= 3 && (unsigned char)p[0] == 0xEF && (unsigned char)p[1] == 0xBB && (unsigned char)p[2] == 0xBF) p += 3;
    int in_patches = 0;
    while (p < all_end) {
        const char* line = p;
        while (p < all_end && *p != '\n' && *p != '\r' && *p != '\0') ++p;
        const char* end = p;
        while (p < all_end && (*p == '\n' || *p == '\r' || *p == '\0')) ++p;
        for (const char* c = line; c < end; ++c) { if (*c == '#' || *c == ';') { end = c; break; } }
        while (line < end && (line[0] == ' ' || line[0] == '\t')) ++line;
        while (end > line && (end[-1] == ' ' || end[-1] == '\t')) --end;
        if (line == end) continue;
        if (line[0] == '[') {
            in_patches = ((size_t)(end - line) == 9 && _strnicmp(line, "[patches]", 9) == 0) ? 1 : 0;
            continue;
        }
        if (!in_patches) continue;
        while (end > line && (end[-1] == ' ' || end[-1] == '\t' || end[-1] == ',')) --end;
        submit_entry(line, (size_t)(end - line), "mods.conf");
    }
    HeapFree(GetProcessHeap(), 0, buf);
    return 1;
}

static void load_config(HMODULE self_mod) {
    // Strictly opt-in: no hardcoded values.
    //   1. <mod_dir>\mods.conf          shared sections (preferred)
    //   2. <mod_dir>\..\mods.conf       LARP root
    //   3. <mod_dir>\title-patches.txt  legacy file (only when mods.conf is absent)
    //   4. <mod_dir>\..\title-patches.txt
    //   5. LARP_TITLE_PATCHES env var   (';' or ',' separated entries)
    wchar_t mod_path[MAX_PATH];
    DWORD len = GetModuleFileNameW(self_mod, mod_path, MAX_PATH);
    int shared = 0;
    if (len > 0 && len < MAX_PATH) {
        wchar_t* slash = wcsrchr(mod_path, L'\\');
        if (slash) {
            wchar_t cfg[MAX_PATH];
            size_t dir_len = (size_t)(slash - mod_path + 1);

            wchar_t parent[MAX_PATH];
            size_t p_len = 0;
            int has_parent = 0;
            memcpy(parent, mod_path, dir_len * sizeof(wchar_t));
            parent[dir_len - 1] = L'\0';
            wchar_t* ps = wcsrchr(parent, L'\\');
            if (ps) {
                p_len = (size_t)(ps - parent + 1);
                has_parent = 1;
            }

            if (build_path_in_dir(cfg, MAX_PATH, mod_path, dir_len, L"mods.conf")) {
                shared = load_mods_conf_file(cfg);
            }
            if (!shared && has_parent && build_path_in_dir(cfg, MAX_PATH, parent, p_len, L"mods.conf")) {
                shared = load_mods_conf_file(cfg);
            }
            if (!shared) {
                if (build_path_in_dir(cfg, MAX_PATH, mod_path, dir_len, L"title-patches.txt")) {
                    load_config_file(cfg);
                }
                if (has_parent && build_path_in_dir(cfg, MAX_PATH, parent, p_len, L"title-patches.txt")) {
                    load_config_file(cfg);
                }
            }
        }
    }

    DWORD req = GetEnvironmentVariableA("LARP_TITLE_PATCHES", NULL, 0);
    if (req > 1) {
        if (req > MAX_CONFIG_SZ) {
            log_line("[title-patch] LARP_TITLE_PATCHES exceeds %u bytes; ignored", MAX_CONFIG_SZ);
        } else {
            char* env = (char*)HeapAlloc(GetProcessHeap(), 0, req);
            if (env) {
                DWORD elen = GetEnvironmentVariableA("LARP_TITLE_PATCHES", env, req);
                if (elen > 0 && elen < req) {
                    parse_env_patches(env, elen);
                }
                HeapFree(GetProcessHeap(), 0, env);
            }
        }
    }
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

/* PE SizeOfImage of the title, or 0. */
static size_t image_size(HMODULE module) {
    uint8_t* base = (uint8_t*)module;
    const IMAGE_DOS_HEADER* dos = (const IMAGE_DOS_HEADER*)base;
    if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew < 0) return 0;
    const IMAGE_NT_HEADERS64* nt = (const IMAGE_NT_HEADERS64*)(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE || nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC) return 0;
    return nt->OptionalHeader.SizeOfImage;
}

/* `.text` of `module` as [start, start + size), clamped to SizeOfImage. */
static int text_range(HMODULE module, uint8_t** start, size_t* size) {
    uint8_t* base = (uint8_t*)module;
    const IMAGE_DOS_HEADER* dos = (const IMAGE_DOS_HEADER*)base;
    if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew < 0) return 0;
    const IMAGE_NT_HEADERS64* nt = (const IMAGE_NT_HEADERS64*)(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE || nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC) return 0;
    size_t img_sz = nt->OptionalHeader.SizeOfImage;
    const IMAGE_SECTION_HEADER* sec = IMAGE_FIRST_SECTION(nt);
    for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i) {
        if (memcmp(sec[i].Name, ".text", 5) == 0 && sec[i].Name[5] == '\0') {
            if (sec[i].VirtualAddress >= img_sz) return 0;
            size_t avail = img_sz - sec[i].VirtualAddress;
            size_t vsz = sec[i].Misc.VirtualSize ? sec[i].Misc.VirtualSize : sec[i].SizeOfRawData;
            if (vsz > avail) vsz = avail;
            *start = base + sec[i].VirtualAddress;
            *size = vsz;
            return *size > 0;
        }
    }
    return 0;
}

static int is_readable_protect(DWORD protect) {
    if (protect & (PAGE_GUARD | PAGE_NOACCESS)) return 0;
    switch (protect & 0xFF) {
        case PAGE_READONLY:
        case PAGE_READWRITE:
        case PAGE_WRITECOPY:
        case PAGE_EXECUTE_READ:
        case PAGE_EXECUTE_READWRITE:
        case PAGE_EXECUTE_WRITECOPY:
            return 1;
        default:
            return 0;
    }
}

static int is_exec_protect(DWORD protect) {
    switch (protect & 0xFF) {
        case PAGE_EXECUTE:
        case PAGE_EXECUTE_READ:
        case PAGE_EXECUTE_READWRITE:
        case PAGE_EXECUTE_WRITECOPY:
            return 1;
        default:
            return 0;
    }
}

/* Returns 1 if every page in [addr, addr + len) is committed and readable. */
static int is_readable_range(const uint8_t* addr, size_t len) {
    if (len == 0) return 0;
    if ((uintptr_t)addr + len < (uintptr_t)addr) return 0;
    const uint8_t* cur = addr;
    const uint8_t* end = addr + len;
    while (cur < end) {
        MEMORY_BASIC_INFORMATION mbi;
        if (VirtualQuery(cur, &mbi, sizeof(mbi)) == 0) return 0;
        if (mbi.State != MEM_COMMIT || !is_readable_protect(mbi.Protect)) return 0;
        const uint8_t* next = (const uint8_t*)mbi.BaseAddress + mbi.RegionSize;
        if (next <= cur) return 0;
        cur = next;
    }
    return 1;
}

typedef struct {
    uint8_t* addr;
    size_t   len;
    DWORD    old_prot;
} ProtSpan;

/* Writes `repl` at `at` while preserving per-region page protections across page boundaries. */
static int write_patched_bytes(uint8_t* at, const uint8_t* repl, size_t len, DWORD* out_err) {
    ProtSpan spans[8];
    int span_count = 0;
    uint8_t* cur = at;
    uint8_t* end = at + len;

    while (cur < end) {
        if (span_count >= 8) {
            if (out_err) *out_err = ERROR_INSUFFICIENT_BUFFER;
            return 0;
        }
        MEMORY_BASIC_INFORMATION mbi;
        if (VirtualQuery(cur, &mbi, sizeof(mbi)) == 0 || mbi.State != MEM_COMMIT) {
            if (out_err) *out_err = GetLastError();
            return 0;
        }
        uint8_t* region_end = (uint8_t*)mbi.BaseAddress + mbi.RegionSize;
        if (region_end <= cur) {
            if (out_err) *out_err = ERROR_INVALID_ADDRESS;
            return 0;
        }
        uint8_t* chunk_end = (region_end < end) ? region_end : end;
        spans[span_count].addr     = cur;
        spans[span_count].len      = (size_t)(chunk_end - cur);
        spans[span_count].old_prot = mbi.Protect;
        span_count++;
        cur = chunk_end;
    }

    int protected_count = 0;
    for (int i = 0; i < span_count; ++i) {
        DWORD new_prot = is_exec_protect(spans[i].old_prot) ? PAGE_EXECUTE_READWRITE : PAGE_READWRITE;
        DWORD prev = 0;
        if (!VirtualProtect(spans[i].addr, spans[i].len, new_prot, &prev)) {
            if (out_err) *out_err = GetLastError();
            for (int j = 0; j < protected_count; ++j) {
                DWORD tmp = 0;
                VirtualProtect(spans[j].addr, spans[j].len, spans[j].old_prot, &tmp);
            }
            return 0;
        }
        spans[i].old_prot = prev;
        protected_count++;
    }

    memcpy(at, repl, len);

    for (int i = 0; i < protected_count; ++i) {
        DWORD tmp = 0;
        VirtualProtect(spans[i].addr, spans[i].len, spans[i].old_prot, &tmp);
    }
    FlushInstructionCache(GetCurrentProcess(), at, len);
    return 1;
}

/* Where a `pat:` patch's expected bytes occur in `.text`; must be unique. */
static uint8_t* find_unique(uint8_t* text, size_t size, const uint8_t* needle, size_t len) {
    uint8_t* hit = NULL;
    if (len == 0 || size < len) return NULL;
    const uint8_t* cur = text;
    const uint8_t* limit = text + (size - len) + 1;
    while (cur < limit) {
        const uint8_t* match = (const uint8_t*)memchr(cur, needle[0], (size_t)(limit - cur));
        if (!match) break;
        if (len == 1 || memcmp(match + 1, needle + 1, len - 1) == 0) {
            if (hit) return NULL;   /* more than once: refuse */
            hit = (uint8_t*)match;
        }
        cur = match + 1;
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
            if (!have_text || !is_readable_range(text, text_size)) {
                log_line("[title-patch] #%d: no readable .text", i);
                continue;
            }
            at = find_unique(text, text_size, p->expected, p->expected_len);
        } else {
            if ((uint64_t)p->rva + p->expected_len > (uint64_t)image) {
                log_line("[title-patch] #%d: rva +%#x out of image bounds (%#zx), skipped", i, p->rva, image);
                continue;
            }
            at = (uint8_t*)title + p->rva;
            if (!is_readable_range(at, p->expected_len)) {
                log_line("[title-patch] #%d: rva +%#x not readable, skipped", i, p->rva);
                continue;
            }
        }
        if (!at) { log_line("[title-patch] #%d: not found or non-unique (expected %zu bytes)", i, p->expected_len); continue; }
        if (memcmp(at, p->expected, p->expected_len) != 0) {
            log_line("[title-patch] #%d: expected bytes differ, left untouched", i);
            continue;
        }
        DWORD err = 0;
        if (!write_patched_bytes(at, p->repl, p->repl_len, &err)) {
            log_line("[title-patch] #%d: VirtualProtect failed (err=%lu)", i, err);
            continue;
        }
        log_line("[title-patch] #%d applied at %p", i, (void*)at);
        applied++;
    }
    log_line("[title-patch] %d of %d patch(es) applied", applied, g_patch_count);
}

static DWORD WINAPI patch_thread(LPVOID param) {
    HMODULE self_ref = (HMODULE)param;
    HMODULE title = NULL;
    /* The title is mapped after LARP starts; wait for it (up to ~120 s). */
    for (int i = 0; i < 2400; ++i) {
        title = find_title_module();
        if (title) break;
        Sleep(50);
    }
    if (!title) {
        log_line("[title-patch] title image never appeared");
    } else {
        log_line("[title-patch] title image at %p", (void*)title);
        apply_all(title);
    }
    if (self_ref) FreeLibraryAndExitThread(self_ref, 0);
    return 0;
}

BOOL WINAPI DllMain(HINSTANCE hinst, DWORD reason, LPVOID reserved) {
    (void)reserved;
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(hinst);
        init_log_path(hinst);
        load_config(hinst);
        if (g_patch_count == 0) {
            log_line("[title-patch] no patches configured (mods.conf / title-patches.txt / LARP_TITLE_PATCHES empty); staying inert");
            return TRUE;
        }
        log_line("[title-patch] loaded %d patch(es)", g_patch_count);
        /* Hold an extra refcount so the DLL cannot be unloaded while patch_thread is alive. */
        HMODULE self_ref = NULL;
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, (LPCWSTR)(uintptr_t)&patch_thread, &self_ref);
        HANDLE t = CreateThread(NULL, 0, patch_thread, (LPVOID)self_ref, 0, NULL);
        if (t) {
            CloseHandle(t);
        } else if (self_ref) {
            /* CreateThread failed; cannot safely FreeLibrary inside DllMain, so leave refcount. */
            log_line("[title-patch] CreateThread failed (err=%lu)", GetLastError());
        }
    }
    return TRUE;
}
