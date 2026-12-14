// Automated test harness for mods\title-patch.dll.
//
// Build mock title image:
//   clang-cl /O2 /MT /W4 /DBUILD_MOCK_TITLE /c tests\test_title_patch.c /Fomock_title.obj
//   lld-link /DLL /OUT:larp-image-0123456789abcdef.dll mock_title.obj kernel32.lib libcmt.lib libvcruntime.lib libucrt.lib
//
// Build test runner:
//   clang-cl /O2 /MT /W4 /c tests\test_title_patch.c /Fotest_title_patch.obj
//   lld-link /OUT:test_title_patch.exe test_title_patch.obj kernel32.lib libcmt.lib libvcruntime.lib libucrt.lib

#define _CRT_SECURE_NO_WARNINGS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#ifdef BUILD_MOCK_TITLE

#pragma section(".text", read, execute)

__declspec(dllexport) __declspec(allocate(".text"))
const uint8_t g_rva_target[8] = { 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88 };

__declspec(dllexport) __declspec(allocate(".text"))
const uint8_t g_rva_mismatch[8] = { 0xA1, 0xA2, 0xA3, 0xA4, 0xA5, 0xA6, 0xA7, 0xA8 };

__declspec(dllexport) __declspec(allocate(".text"))
const uint8_t g_pat_unique[8] = { 0xDE, 0xAD, 0xBE, 0xEF, 0xCA, 0xFE, 0xBA, 0xBE };

__declspec(dllexport) __declspec(allocate(".text"))
const uint8_t g_pat_dup_a[8] = { 0x5A, 0x5B, 0x5C, 0x5D, 0x5E, 0x5F, 0x60, 0x61 };

__declspec(dllexport) __declspec(allocate(".text"))
const uint8_t g_pat_dup_b[8] = { 0x5A, 0x5B, 0x5C, 0x5D, 0x5E, 0x5F, 0x60, 0x61 };

__declspec(dllexport) __declspec(allocate(".text"))
const uint8_t g_env_target_a[8] = { 0x71, 0x72, 0x73, 0x74, 0x75, 0x76, 0x77, 0x78 };

__declspec(dllexport) __declspec(allocate(".text"))
const uint8_t g_env_target_b[8] = { 0x81, 0x82, 0x83, 0x84, 0x85, 0x86, 0x87, 0x88 };

__declspec(dllexport) __declspec(allocate(".text"))
const uint8_t g_fake_sec_target[8] = { 0x91, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x98 };

__declspec(dllexport) __declspec(allocate(".text"))
const uint8_t g_trunc_rva_target[8] = { 0x31, 0x32, 0x33, 0x34, 0x35, 0x36, 0x37, 0x38 };

__declspec(dllexport) __declspec(allocate(".text"))
const uint8_t g_big200_target[200] = {
    0xB0,0xB1,0xB2,0xB3,0xB4,0xB5,0xB6,0xB7,0xB8,0xB9,0xBA,0xBB,0xBC,0xBD,0xBE,0xBF,
    0xC0,0xC1,0xC2,0xC3,0xC4,0xC5,0xC6,0xC7,0xC8,0xC9,0xCA,0xCB,0xCC,0xCD,0xCE,0xCF,
    0xD0,0xD1,0xD2,0xD3,0xD4,0xD5,0xD6,0xD7,0xD8,0xD9,0xDA,0xDB,0xDC,0xDD,0xDE,0xDF,
    0xE0,0xE1,0xE2,0xE3,0xE4,0xE5,0xE6,0xE7,0xE8,0xE9,0xEA,0xEB,0xEC,0xED,0xEE,0xEF,
    0x10,0x11,0x12,0x13,0x14,0x15,0x16,0x17,0x18,0x19,0x1A,0x1B,0x1C,0x1D,0x1E,0x1F,
    0x20,0x21,0x22,0x23,0x24,0x25,0x26,0x27,0x28,0x29,0x2A,0x2B,0x2C,0x2D,0x2E,0x2F,
    0x30,0x31,0x32,0x33,0x34,0x35,0x36,0x37,0x38,0x39,0x3A,0x3B,0x3C,0x3D,0x3E,0x3F,
    0x40,0x41,0x42,0x43,0x44,0x45,0x46,0x47,0x48,0x49,0x4A,0x4B,0x4C,0x4D,0x4E,0x4F,
    0x50,0x51,0x52,0x53,0x54,0x55,0x56,0x57,0x58,0x59,0x5A,0x5B,0x5C,0x5D,0x5E,0x5F,
    0x60,0x61,0x62,0x63,0x64,0x65,0x66,0x67,0x68,0x69,0x6A,0x6B,0x6C,0x6D,0x6E,0x6F,
    0x70,0x71,0x72,0x73,0x74,0x75,0x76,0x77,0x78,0x79,0x7A,0x7B,0x7C,0x7D,0x7E,0x7F,
    0x80,0x81,0x82,0x83,0x84,0x85,0x86,0x87,0x88,0x89,0x8A,0x8B,0x8C,0x8D,0x8E,0x8F,
    0x90,0x91,0x92,0x93,0x94,0x95,0x96,0x97
};

/* Two consecutive 4KB pages in a dedicated RW data section for cross-page protection tests. */
#pragma data_seg(".mpage")
__declspec(dllexport) __declspec(align(4096))
uint8_t g_multipage_buf[8192] = { 1 };
#pragma data_seg()

BOOL WINAPI DllMain(HINSTANCE hinst, DWORD reason, LPVOID reserved) {
    (void)hinst; (void)reason; (void)reserved;
    return TRUE;
}

#else

static uint32_t sym_rva(HMODULE mod, const char* name) {
    const uint8_t* p = (const uint8_t*)GetProcAddress(mod, name);
    if (!p) {
        printf("FAIL: missing export %s\n", name);
        return 0;
    }
    return (uint32_t)(p - (const uint8_t*)mod);
}

static int wait_for_log_substr(const char* log_path, const char* needle, int timeout_ms) {
    for (int elapsed = 0; elapsed < timeout_ms; elapsed += 25) {
        FILE* f = fopen(log_path, "rb");
        if (f) {
            char buf[8192];
            size_t n = fread(buf, 1, sizeof(buf) - 1, f);
            fclose(f);
            buf[n] = '\0';
            if (strstr(buf, needle) != NULL) return 1;
        }
        Sleep(25);
    }
    return 0;
}

static int check_bytes(const char* label, const uint8_t* actual, const uint8_t* expected, size_t len) {
    if (memcmp(actual, expected, len) != 0) {
        printf("FAIL: %s mismatch! actual=", label);
        for (size_t i = 0; i < len; ++i) printf("%02x", actual[i]);
        printf(" expected=");
        for (size_t i = 0; i < len; ++i) printf("%02x", expected[i]);
        printf("\n");
        return 0;
    }
    return 1;
}

int main(int argc, char** argv) {
    if (argc < 4) {
        printf("Usage: test_title_patch <mode: inert|mods_conf|env|legacy|large8k|big200|multipage> <title_dll> <patch_dll>\n");
        return 2;
    }
    const char* mode = argv[1];
    const char* title_dll_path = argv[2];
    const char* patch_dll_path = argv[3];

    HMODULE title = LoadLibraryA(title_dll_path);
    if (!title) {
        printf("FAIL: LoadLibraryA(%s) failed (%lu)\n", title_dll_path, GetLastError());
        return 1;
    }

    uint32_t rva_target    = sym_rva(title, "g_rva_target");
    uint32_t rva_mismatch  = sym_rva(title, "g_rva_mismatch");
    uint32_t rva_env_a     = sym_rva(title, "g_env_target_a");
    uint32_t rva_env_b     = sym_rva(title, "g_env_target_b");
    uint32_t rva_fake_sec  = sym_rva(title, "g_fake_sec_target");
    uint32_t rva_trunc     = sym_rva(title, "g_trunc_rva_target");
    uint32_t rva_big200    = sym_rva(title, "g_big200_target");
    uint8_t* p_multipage   = (uint8_t*)GetProcAddress(title, "g_multipage_buf");
    if (!rva_target || !rva_mismatch || !rva_env_a || !rva_env_b || !rva_fake_sec || !rva_trunc || !rva_big200 || !p_multipage) return 1;

    uint32_t rva_cross = (uint32_t)((p_multipage + 4092) - (uint8_t*)title);
    if (strcmp(mode, "multipage") == 0) {
        /* Set up known bytes spanning page0 (PAGE_READONLY) -> page1 (PAGE_READWRITE). */
        uint8_t init_cross[8] = { 0x41, 0x42, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48 };
        memcpy(p_multipage + 4092, init_cross, 8);
        DWORD tmp_prot = 0;
        if (!VirtualProtect(p_multipage, 4096, PAGE_READONLY, &tmp_prot) ||
            !VirtualProtect(p_multipage + 4096, 4096, PAGE_READWRITE, &tmp_prot)) {
            printf("FAIL: VirtualProtect setup failed (%lu)\n", GetLastError());
            return 1;
        }
    }

    char patch_dir[MAX_PATH];
    strncpy(patch_dir, patch_dll_path, sizeof(patch_dir) - 1);
    patch_dir[sizeof(patch_dir) - 1] = '\0';
    char* slash = strrchr(patch_dir, '\\');
    if (slash) slash[1] = '\0'; else patch_dir[0] = '\0';

    char log_path[MAX_PATH];
    snprintf(log_path, sizeof(log_path), "%stitle-patch.log", patch_dir);

    if (strcmp(mode, "mods_conf") == 0) {
        char conf_path[MAX_PATH];
        snprintf(conf_path, sizeof(conf_path), "%smods.conf", patch_dir);
        FILE* f = fopen(conf_path, "wb");
        if (!f) { printf("FAIL: cannot write %s\n", conf_path); return 1; }
        /* Write UTF-8 BOM + sections including decoy [patches_disabled] and 9-digit RVA */
        const uint8_t bom[3] = { 0xEF, 0xBB, 0xBF };
        fwrite(bom, 1, 3, f);
        fprintf(f,
            "# Shared config test\r\n"
            "[durables]\r\n"
            "9TESTID00001\r\n"
            "\r\n"
            "[patches_disabled]\r\n"
            "0x%x:91 92 93 94:ff ff\r\n"
            "\r\n"
            "[patches],\r\n"
            "0x%x:91 92 93 94:ee ee\r\n"
            "\r\n"
            "[patches]\r\n"
            "0x00000000%08x : 11 22 33 44 : 90 90  # leading zeros + inline comment\r\n"
            "0x%x:00 00 00 00:ff ff      ; expected bytes mismatch\r\n"
            "pat:DE AD BE EF CA FE BA BE:c3 90\r\n"
            "pat:5A 5B 5C 5D 5E 5F 60 61:cc cc ; non-unique pattern\r\n"
            "0x7ffffff0:11 22 33 44:90   # out-of-image RVA\r\n"
            "0x1%08x:31 32 33 44:ff ff   # >32-bit RVA must be rejected (not truncated!)\r\n",
            rva_fake_sec, rva_fake_sec, rva_target, rva_mismatch, rva_trunc);
        fclose(f);
    } else if (strcmp(mode, "large8k") == 0) {
        char conf_path[MAX_PATH];
        snprintf(conf_path, sizeof(conf_path), "%smods.conf", patch_dir);
        FILE* f = fopen(conf_path, "wb");
        if (!f) { printf("FAIL: cannot write %s\n", conf_path); return 1; }
        fprintf(f, "[patches]\r\n");
        /* Pad past 9 KB with comments so the patch sits well beyond 8192 bytes */
        for (int i = 0; i < 150; ++i) {
            fprintf(f, "# padding comment line %03d -------------------------------------\r\n", i);
        }
        fprintf(f, "0x%x:11 22 33 44 55 66 77 88:90 90 90 90 90 90 90 90\r\n", rva_target);
        fclose(f);
    } else if (strcmp(mode, "big200") == 0) {
        char conf_path[MAX_PATH];
        snprintf(conf_path, sizeof(conf_path), "%smods.conf", patch_dir);
        FILE* f = fopen(conf_path, "wb");
        if (!f) { printf("FAIL: cannot write %s\n", conf_path); return 1; }
        const uint8_t* p_big = (const uint8_t*)GetProcAddress(title, "g_big200_target");
        fprintf(f, "[patches]\r\n0x%x:", rva_big200);
        for (int i = 0; i < 200; ++i) fprintf(f, "%s%02x", i ? " " : "", p_big[i]);
        fprintf(f, ":");
        for (int i = 0; i < 200; ++i) fprintf(f, "%s90", i ? " " : "");
        fprintf(f, "\r\n");
        fclose(f);
    } else if (strcmp(mode, "multipage") == 0) {
        char conf_path[MAX_PATH];
        snprintf(conf_path, sizeof(conf_path), "%smods.conf", patch_dir);
        FILE* f = fopen(conf_path, "wb");
        if (!f) { printf("FAIL: cannot write %s\n", conf_path); return 1; }
        fprintf(f, "[patches]\r\n0x%x:41 42 43 44 45 46 47 48:11 22 33 44 55 66 77 88\r\n", rva_cross);
        fclose(f);
    } else if (strcmp(mode, "env") == 0) {
        char env_val[512];
        snprintf(env_val, sizeof(env_val),
            "0x%x:71 72 73 74:aa bb;0x%x:81 82 83 84:cc dd,pat:DE AD BE EF CA FE BA BE:90 90",
            rva_env_a, rva_env_b);
        SetEnvironmentVariableA("LARP_TITLE_PATCHES", env_val);
    } else if (strcmp(mode, "legacy") == 0) {
        char txt_path[MAX_PATH];
        snprintf(txt_path, sizeof(txt_path), "%stitle-patches.txt", patch_dir);
        FILE* f = fopen(txt_path, "wb");
        if (!f) { printf("FAIL: cannot write %s\n", txt_path); return 1; }
        /* Include exact duplicate line to verify deduplication */
        fprintf(f,
            "0x%x:11 22 33 44:cc dd\r\n"
            "0x%x:11 22 33 44:cc dd\r\n",
            rva_target, rva_target);
        fclose(f);
    }

    HMODULE tp = LoadLibraryA(patch_dll_path);
    if (!tp) {
        printf("FAIL: LoadLibraryA(%s) failed (%lu)\n", patch_dll_path, GetLastError());
        return 1;
    }

    const uint8_t* p_rva      = (const uint8_t*)GetProcAddress(title, "g_rva_target");
    const uint8_t* p_mismatch = (const uint8_t*)GetProcAddress(title, "g_rva_mismatch");
    const uint8_t* p_pat      = (const uint8_t*)GetProcAddress(title, "g_pat_unique");
    const uint8_t* p_dup_a    = (const uint8_t*)GetProcAddress(title, "g_pat_dup_a");
    const uint8_t* p_dup_b    = (const uint8_t*)GetProcAddress(title, "g_pat_dup_b");
    const uint8_t* p_env_a    = (const uint8_t*)GetProcAddress(title, "g_env_target_a");
    const uint8_t* p_env_b    = (const uint8_t*)GetProcAddress(title, "g_env_target_b");
    const uint8_t* p_fake_sec = (const uint8_t*)GetProcAddress(title, "g_fake_sec_target");
    const uint8_t* p_trunc    = (const uint8_t*)GetProcAddress(title, "g_trunc_rva_target");

    int ok = 1;
    if (strcmp(mode, "inert") == 0) {
        if (!wait_for_log_substr(log_path, "staying inert", 2000)) {
            printf("FAIL: expected inert log line\n");
            ok = 0;
        }
        const uint8_t exp_rva[8] = { 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88 };
        ok &= check_bytes("inert rva_target", p_rva, exp_rva, 8);
    } else if (strcmp(mode, "mods_conf") == 0) {
        if (!wait_for_log_substr(log_path, "2 of 5 patch(es) applied", 3000)) {
            printf("FAIL: expected '2 of 5 patch(es) applied' in log\n");
            ok = 0;
        }
        const uint8_t exp_rva[8]      = { 0x90, 0x90, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88 };
        const uint8_t exp_mismatch[8] = { 0xA1, 0xA2, 0xA3, 0xA4, 0xA5, 0xA6, 0xA7, 0xA8 };
        const uint8_t exp_pat[8]      = { 0xC3, 0x90, 0xBE, 0xEF, 0xCA, 0xFE, 0xBA, 0xBE };
        const uint8_t exp_dup[8]      = { 0x5A, 0x5B, 0x5C, 0x5D, 0x5E, 0x5F, 0x60, 0x61 };
        const uint8_t exp_fake[8]     = { 0x91, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x98 };
        const uint8_t exp_trunc[8]    = { 0x31, 0x32, 0x33, 0x34, 0x35, 0x36, 0x37, 0x38 };
        ok &= check_bytes("rva_target",      p_rva,      exp_rva,      8);
        ok &= check_bytes("rva_mismatch",    p_mismatch, exp_mismatch, 8);
        ok &= check_bytes("pat_unique",      p_pat,      exp_pat,      8);
        ok &= check_bytes("pat_dup_a",       p_dup_a,    exp_dup,      8);
        ok &= check_bytes("pat_dup_b",       p_dup_b,    exp_dup,      8);
        ok &= check_bytes("fake_sec_target", p_fake_sec, exp_fake,     8);
        ok &= check_bytes("trunc_rva_target",p_trunc,    exp_trunc,    8);
    } else if (strcmp(mode, "env") == 0) {
        if (!wait_for_log_substr(log_path, "3 of 3 patch(es) applied", 3000)) {
            printf("FAIL: expected '3 of 3 patch(es) applied' in log\n");
            ok = 0;
        }
        const uint8_t exp_a[8]   = { 0xAA, 0xBB, 0x73, 0x74, 0x75, 0x76, 0x77, 0x78 };
        const uint8_t exp_b[8]   = { 0xCC, 0xDD, 0x83, 0x84, 0x85, 0x86, 0x87, 0x88 };
        const uint8_t exp_pat[8] = { 0x90, 0x90, 0xBE, 0xEF, 0xCA, 0xFE, 0xBA, 0xBE };
        ok &= check_bytes("env_a",   p_env_a, exp_a,   8);
        ok &= check_bytes("env_b",   p_env_b, exp_b,   8);
        ok &= check_bytes("env_pat", p_pat,   exp_pat, 8);
    } else if (strcmp(mode, "legacy") == 0) {
        if (!wait_for_log_substr(log_path, "1 of 1 patch(es) applied", 3000)) {
            printf("FAIL: expected '1 of 1 patch(es) applied' (deduplicated) in log\n");
            ok = 0;
        }
        const uint8_t exp_rva[8] = { 0xCC, 0xDD, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88 };
        ok &= check_bytes("legacy rva_target", p_rva, exp_rva, 8);
    } else if (strcmp(mode, "large8k") == 0) {
        if (!wait_for_log_substr(log_path, "1 of 1 patch(es) applied", 3000)) {
            printf("FAIL: expected '1 of 1 patch(es) applied' for >8KB config\n");
            ok = 0;
        }
        const uint8_t exp_rva[8] = { 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90 };
        ok &= check_bytes("large8k rva_target", p_rva, exp_rva, 8);
    } else if (strcmp(mode, "big200") == 0) {
        if (!wait_for_log_substr(log_path, "1 of 1 patch(es) applied", 3000)) {
            printf("FAIL: expected '1 of 1 patch(es) applied' for 200-byte patch\n");
            ok = 0;
        }
        const uint8_t* p_big = (const uint8_t*)GetProcAddress(title, "g_big200_target");
        uint8_t exp_big[200];
        memset(exp_big, 0x90, sizeof(exp_big));
        ok &= check_bytes("big200", p_big, exp_big, 200);
    } else if (strcmp(mode, "multipage") == 0) {
        if (!wait_for_log_substr(log_path, "1 of 1 patch(es) applied", 3000)) {
            printf("FAIL: expected '1 of 1 patch(es) applied' for multipage patch\n");
            ok = 0;
        }
        const uint8_t exp_cross[8] = { 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88 };
        ok &= check_bytes("multipage bytes", p_multipage + 4092, exp_cross, 8);
        MEMORY_BASIC_INFORMATION m0, m1;
        VirtualQuery(p_multipage, &m0, sizeof(m0));
        VirtualQuery(p_multipage + 4096, &m1, sizeof(m1));
        if ((m0.Protect & 0xFF) != PAGE_READONLY || (m1.Protect & 0xFF) != PAGE_READWRITE) {
            printf("FAIL: multipage protections corrupted! page0=0x%lx page1=0x%lx\n", m0.Protect, m1.Protect);
            ok = 0;
        }
    }

    if (!ok) {
        FILE* f = fopen(log_path, "rb");
        if (f) {
            printf("--- title-patch.log ---\n");
            int ch;
            while ((ch = fgetc(f)) != EOF) putchar(ch);
            fclose(f);
        }
        return 1;
    }

    printf("PASS (%s)\n", mode);
    return 0;
}

#endif
