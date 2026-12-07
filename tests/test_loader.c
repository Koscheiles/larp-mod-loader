#define _CRT_SECURE_NO_WARNINGS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef struct { void* q; void* c; void* cb; uintptr_t internal[4]; } XAsyncBlock;
typedef struct {
    uint8_t sku_store_id[18];
    uint8_t is_active, is_trial_owned, is_disc, is_trial;
    uint32_t trial_sec;
    uint8_t trial_uid[64];
    int64_t exp;
} GameLicense;

static int g_pkg_calls = 0;
static int g_dur_calls = 0;
static char g_last_pkg[128] = {0};

static int32_t __stdcall mock_stub(void) { return 0; }
static int32_t __stdcall mock_license_for_package(void* self, void* ctx, const char* pkg, void* block) {
    (void)self; (void)ctx; (void)block;
    g_pkg_calls++;
    strncpy(g_last_pkg, pkg ? pkg : "", sizeof(g_last_pkg) - 1);
    return 0x1111;
}
static int32_t __stdcall mock_game_license_async(void* self, void* ctx, void* block) {
    (void)self; (void)ctx; (void)block;
    return 0;
}
static int32_t __stdcall mock_game_license_result(void* self, void* block, void* out) {
    (void)self; (void)block;
    GameLicense* gl = (GameLicense*)out;
    memset(gl, 0, sizeof(*gl));
    memcpy(gl->sku_store_id, "9TITLEID0001/0010", 18);
    gl->is_active = 1;
    return 0;
}
static int32_t __stdcall mock_package_identifier(void* self, const char* store_id, size_t size, uint8_t* buf) {
    (void)self;
    if (store_id && strcmp(store_id, "9TITLEID0001") == 0) {
        const char* pkg = "ExamplePublisher.ExampleTitle_pkgid";
        if (size > strlen(pkg)) {
            strcpy((char*)buf, pkg);
            return 0;
        }
    }
    return (int32_t)0x80070002;
}
static int32_t __stdcall mock_license_for_durables(void* self, void* ctx, const char* store_id, void* block) {
    (void)self; (void)ctx; (void)store_id; (void)block;
    g_dur_calls++;
    return 0x2222;
}

static void* const g_vtable[76] = {
    [0 ... 75] = (void*)mock_stub,
    [20] = (void*)mock_license_for_package,
    [28] = (void*)mock_game_license_async,
    [29] = (void*)mock_game_license_result,
    [65] = (void*)mock_package_identifier,
    [71] = (void*)mock_license_for_durables,
};

typedef struct { void* const* vtable; const char* name; } MockObject;
static const MockObject g_object = { g_vtable, "store" };

#pragma pack(push, 1)
typedef struct {
    uint8_t provider[16];
    uint8_t iid[16];
    const MockObject* obj;
} MockInterface;
#pragma pack(pop)

static const MockInterface g_interfaces = {
    { 0xac, 0x12, 0xd1, 0x0d, 0x24, 0x7c, 0x8c, 0x44, 0xb9, 0x2b, 0x39, 0x60, 0xfb, 0x5b, 0xd3, 0x0c },
    { 0x3c, 0x80, 0x9d, 0xb0, 0x14, 0x24, 0x05, 0x4a, 0x82, 0xc6, 0x66, 0xdf, 0xdc, 0x9e, 0x9a, 0x44 },
    &g_object
};

typedef int32_t (__stdcall *fn_dur)(void*, void*, const char*, void*);
typedef DWORD (WINAPI *fn_xigs)(DWORD, void*);

int main(int argc, char** argv) {
    int expect_hook = (argc > 1 && strcmp(argv[1], "--expect-hook") == 0);
    printf("g_interfaces=%p expect_hook=%d\n", (const void*)&g_interfaces, expect_hook);

    void* volatile* vt = (void* volatile*)g_vtable;
    void* before = vt[71];

    HMODULE dll = LoadLibraryW(L"dist\\xinput1_4.dll");
    if (!dll) { printf("FAIL: LoadLibraryW(dist\\xinput1_4.dll) failed (%lu)\n", GetLastError()); return 1; }

    // 1. Test XInput forwarding
    fn_xigs xigs = (fn_xigs)GetProcAddress(dll, "XInputGetState");
    if (!xigs) { printf("FAIL: XInputGetState export missing\n"); return 1; }
    uint8_t state[32] = {0};
    DWORD xr = xigs(0, state);
    printf("XInputGetState(0) returned %lu\n", xr);
    if (xr != 0 && xr != 1167) { printf("FAIL: unexpected XInputGetState return %lu\n", xr); return 1; }

    // Wait briefly for loader's background thread to load mods\xstore-durables.dll
    for (int i = 0; i < 50; ++i) {
        if (GetModuleHandleW(L"xstore-durables.dll") != NULL && (!expect_hook || vt[71] != before)) {
            break;
        }
        Sleep(10);
    }

    if (GetModuleHandleW(L"xstore-durables.dll") == NULL) {
        printf("FAIL: mods\\xstore-durables.dll was not loaded by xinput1_4.dll\n");
        return 1;
    }

    void* after = vt[71];
    if (!expect_hook) {
        if (after != before) {
            printf("FAIL: expected inert mod (no durables configured), but vtable[71] was hooked!\n");
            return 1;
        }
        printf("PASS (inert opt-in mode): vtable[71] untouched.\n");
        return 0;
    }

    if (after == before) {
        printf("FAIL: expected vtable[71] to be hooked, but it was unchanged!\n");
        return 1;
    }
    printf("Hooked vtable[71]: %p -> %p\n", before, after);

    fn_dur dur = (fn_dur)after;
    XAsyncBlock blk = {0};

    int32_t r1 = dur((void*)&g_object, NULL, "9TESTID00001", &blk);
    int32_t r2 = dur((void*)&g_object, NULL, "9testid00002", &blk);
    int32_t r3 = dur((void*)&g_object, NULL, "9UNLISTED999", &blk);
    int32_t r4 = dur((void*)&g_object, NULL, NULL, &blk);

    printf("r1=0x%x r2=0x%x r3=0x%x r4=0x%x pkg_calls=%d dur_calls=%d last_pkg=%s\n",
           r1, r2, r3, r4, g_pkg_calls, g_dur_calls, g_last_pkg);

    if (r1 != 0x1111 || r2 != 0x1111 || r3 != 0x2222 || r4 != 0x2222 ||
        g_pkg_calls != 2 || g_dur_calls != 2 ||
        strcmp(g_last_pkg, "ExamplePublisher.ExampleTitle_pkgid") != 0) {
        printf("FAIL: assertions failed!\n");
        return 1;
    }

    printf("PASS (configured opt-in mode): all assertions passed!\n");
    return 0;
}
