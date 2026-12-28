// Infernal PhysX fix: stands in for the game's PhysXLoader.dll.
//   * loads the original loader (PhysXLoader_original.dll) and passes every call on to it
//   * tells the game that a PhysX card is present, so it uses its hardware effects
//   * keeps both game scenes in software and runs the fluids in PhysX 2.8.4 instead:
//     on the GPU, or on the CPU when the GPU cannot be used
// If neither is possible, nothing is faked and the game behaves as before.
#define NOMINMAX
#include <windows.h>
#include <intrin.h>
#include <stdarg.h>
#include <stdio.h>
#include "fluid252.h"
#include "sprites.h"
using namespace px252;

static HMODULE g_self, g_original, g_core;
static char g_dir[MAX_PATH];
static FILE* g_logFile;
static CRITICAL_SECTION g_logLock;
static int g_mode = BRIDGE_NONE;
static bool g_modeKnown;

static void Log(const char* fmt, ...) {
    if (!g_logFile) return;
    EnterCriticalSection(&g_logLock);
    SYSTEMTIME t; GetLocalTime(&t); fprintf(g_logFile, "%02u:%02u:%02u.%03u ", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
    va_list a; va_start(a, fmt); vfprintf(g_logFile, fmt, a); va_end(a);
    fputc('\n', g_logFile); fflush(g_logFile);
    LeaveCriticalSection(&g_logLock);
}

static HMODULE ModuleOf(const void* p) {
    HMODULE m = nullptr;
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)p, &m);
    return m;
}
static bool LargeAddressAware() {
    const char* base = (const char*)GetModuleHandleA(nullptr);
    const IMAGE_NT_HEADERS* nt = (const IMAGE_NT_HEADERS*)(base + ((const IMAGE_DOS_HEADER*)base)->e_lfanew);
    return (nt->FileHeader.Characteristics & IMAGE_FILE_LARGE_ADDRESS_AWARE) != 0;
}

static void Open() {
    if (g_original) return;
    char path[MAX_PATH], ini[MAX_PATH];
    _snprintf_s(ini, _TRUNCATE, "%sInfernalPhysX.ini", g_dir);
    if (GetPrivateProfileIntA("PhysX", "Log", 1, ini)) { _snprintf_s(path, _TRUNCATE, "%sInfernalPhysX.log", g_dir); g_logFile = _fsopen(path, "w", _SH_DENYNO); }
    _snprintf_s(path, _TRUNCATE, "%sPhysXLoader_original.dll", g_dir);
    g_original = LoadLibraryA(path);
    Log("Infernal PhysX fix; original loader %p%s", g_original, g_original ? "" : " - PhysXLoader_original.dll is missing");
}
static FARPROC Original(const char* name) { Open(); return g_original ? GetProcAddress(g_original, name) : nullptr; }

// Decides once how fluids run. BRIDGE_NONE leaves the game alone.
static int Mode() {
    if (g_modeKnown) return g_mode;
    g_modeKnown = true;
    char ini[MAX_PATH], want[16]; _snprintf_s(ini, _TRUNCATE, "%sInfernalPhysX.ini", g_dir);
    GetPrivateProfileStringA("PhysX", "Mode", "auto", want, sizeof want, ini);
    GetEnvironmentVariableA("INFERNAL_PHYSX_MODE", want, sizeof want);
    char edge[32]; GetPrivateProfileStringA("PhysX", "MaxTriangleEdge", "32", edge, sizeof edge, ini);
    GetEnvironmentVariableA("INFERNAL_PHYSX_EDGE", edge, sizeof edge);
    if (!_stricmp(want, "off")) { Log("mode: off"); return g_mode; }
    bool gpu = _stricmp(want, "cpu") != 0;
    if (gpu && !LargeAddressAware()) { Log("mode: the game is limited to 2 GB, so the GPU is not used (run Install.cmd to set the 4 GB flag)"); gpu = false; }
    g_mode = Bridge_Init(Log, gpu);
    char most[16]; GetPrivateProfileStringA("PhysX", "Rate", "120", most, sizeof most, ini);
    GetEnvironmentVariableA("INFERNAL_PHYSX_RATE", most, sizeof most); const int rate = atoi(most);
    float maxEdge = (float)atof(edge); if (!(maxEdge >= 1)) maxEdge = 32;
    Fluids_Init(Log, g_mode, maxEdge, GetPrivateProfileIntA("PhysX", "Log", 1, ini) >= 2 || GetEnvironmentVariableA("INFERNAL_PHYSX_VERBOSE", nullptr, 0), rate > 0);
    Log("mode: %s (asked for %s), triangles split to %.2f m", g_mode == BRIDGE_GPU ? "GPU" : g_mode == BRIDGE_CPU ? "CPU" : "none, effects stay off", want, maxEdge);
    if (g_mode != BRIDGE_NONE && Sprites_Init(Log)) Script_Init(Log);
    if (g_mode != BRIDGE_NONE && rate > 0) Rate_Init(Log, rate);
    if (g_mode != BRIDGE_NONE) Water_Init(Log);
    return g_mode;
}

// ---------------------------------------------------------------- hooks
static bool Patch(void** vt, int slot, void* hook, void** original) {
    if (vt[slot] == hook) return true;
    DWORD old; if (!VirtualProtect(&vt[slot], 4, PAGE_EXECUTE_READWRITE, &old)) { Log("hook: slot %d failed", slot); return false; }
    *original = vt[slot]; vt[slot] = hook; VirtualProtect(&vt[slot], 4, old, &old); return true;
}
#define HOOK(ret, name, ...) static ret (__fastcall* o_##name)(void*, void*, ##__VA_ARGS__); static ret __fastcall h_##name

// PhysX 2.5.2 refuses without a word, and the game carries on as if nothing happened. So say it here.
static void* Checked(void* made, void* scene, const char* what, unsigned a, unsigned b) {
    static LONG said; if (!made && InterlockedIncrement(&said) <= 40) Log("refused: %s in the %s scene (%x, %x)", what, Fluids_IsScene(scene) ? "effects" : "main", a, b);
    return made;
}
HOOK(void*, createJoint, const unsigned*)(void* self, void* edx, const unsigned* d) { return Checked(o_createJoint(self, edx, d), self, "joint", d ? d[1] : 0, d ? d[2] : 0); }
HOOK(void*, createCloth, const unsigned*)(void* self, void* edx, const unsigned* d) { return Checked(o_createCloth(self, edx, d), self, "cloth", d ? d[0] : 0, 0); }
HOOK(void*, createActor, const void*)(void* self, void* edx, const void* d) {
    if (!d || !Fluids_IsScene(self)) return Checked(o_createActor(self, edx, d), self, "actor", d ? ((ActorDescView*)d)->simType : 0, d ? ((ActorDescView*)d)->flags : 0);
    // The game asks for its loose effect pieces (splinters, shards) on the card, 0x4240bd. Without one PhysX refuses
    // them, and the game then shows the pieces hanging still in the air.
    unsigned& type = ((ActorDescView*)d)->simType; const unsigned asked = type; type = 0;
    void* a = o_createActor(self, edx, d); type = asked; Checked(a, self, "actor", asked, ((ActorDescView*)d)->flags);
    if (a) Fluids_ActorCreated(self, d, a); return a;
}
HOOK(void, releaseActor, void*)(void* self, void* edx, void* a) { Fluids_ActorReleased(self, a); o_releaseActor(self, edx, a); }
HOOK(void*, createFluid, const FluidDesc*)(void* self, void* edx, const FluidDesc* d) {
    if (d && Fluids_IsScene(self)) return Fluids_Create(self, *d);
    return o_createFluid(self, edx, d);
}
HOOK(void, releaseFluid, void*)(void* self, void* edx, void* f) { if (!Fluids_Release(self, f)) o_releaseFluid(self, edx, f); }
HOOK(unsigned, getNbFluids)(void* self, void* edx) { unsigned n; return Fluids_List(self, nullptr, &n) ? n : o_getNbFluids(self, edx); }
HOOK(void**, getFluids)(void* self, void* edx) { void** l; return Fluids_List(self, &l, nullptr) ? l : o_getFluids(self, edx); }
HOOK(void, simulate, float)(void* self, void* edx, float dt) { Fluids_Simulate(self, dt); o_simulate(self, edx, dt); }
HOOK(bool, fetchResults, unsigned, bool, unsigned*)(void* self, void* edx, unsigned status, bool block, unsigned* error) {
    if (!Fluids_Fetch(self, block)) return false;     // the game asks again next frame
    return o_fetchResults(self, edx, status, block, error);
}

static void PatchScene(void* scene) {
    void** vt = *(void***)scene;
    Patch(vt, Scene::ReleaseActor, (void*)h_releaseActor, (void**)&o_releaseActor);
    Patch(vt, Scene::CreateActor, (void*)h_createActor, (void**)&o_createActor);
    Patch(vt, Scene::CreateJoint, (void*)h_createJoint, (void**)&o_createJoint);
    Patch(vt, Scene::CreateCloth, (void*)h_createCloth, (void**)&o_createCloth);
    Patch(vt, Scene::ReleaseFluid, (void*)h_releaseFluid, (void**)&o_releaseFluid);
    Patch(vt, Scene::CreateFluid, (void*)h_createFluid, (void**)&o_createFluid);
    Patch(vt, Scene::GetNbFluids, (void*)h_getNbFluids, (void**)&o_getNbFluids);
    Patch(vt, Scene::GetFluids, (void*)h_getFluids, (void**)&o_getFluids);
    Patch(vt, Scene::Simulate, (void*)h_simulate, (void**)&o_simulate);
    Patch(vt, Scene::FetchResults, (void*)h_fetchResults, (void**)&o_fetchResults);
}

HOOK(void*, createScene, const SceneDesc*)(void* self, void* edx, const SceneDesc* d) {
    if (!d || g_mode == BRIDGE_NONE || d->simType != 1) return o_createScene(self, edx, d);
    char copy[0x100]; __try { memcpy(copy, d, sizeof copy); } __except (1) { memcpy(copy, d, sizeof *d); }
    ((SceneDesc*)copy)->simType = 0;                  // there is no card to run it on
    void* s = o_createScene(self, edx, (SceneDesc*)copy);
    Log("scene: hardware effects scene %p created in software", s);
    if (s) { PatchScene(s); Fluids_AttachScene(s, *d); }
    return s;
}
HOOK(void, releaseScene, void*)(void* self, void* edx, void* s) { Fluids_DetachScene(s); o_releaseScene(self, edx, s); }

// Cloth already works in software in this game, and needs a card only when one is reported.
// So its two hardware checks (through the helper at 0x4207e0, which leaves the stack
// untouched) get the true answer. Any other build of game.exe skips this test.
static bool FromCloth(void* const* ret) {
    static const unsigned char call[] = {0xff, 0xd0, 0x83, 0xe8, 0x01, 0xf7, 0xd8, 0x1b, 0xc0};   // call eax; sub eax,1; neg eax; sbb eax,eax
    if ((size_t)ret[0] != 0x4207f8 || memcmp((const void*)0x4207f6, call, sizeof call)) return false;
    return (size_t)ret[1] == 0x7cdb5a || (size_t)ret[1] == 0x7ce18c;
}
HOOK(unsigned, getHWVersion)(void* self, void* edx) {
    const unsigned real = o_getHWVersion(self, edx); void* const* ret = (void* const*)_AddressOfReturnAddress();
    if (real || g_mode == BRIDGE_NONE || ModuleOf(ret[0]) == g_core || FromCloth(ret)) return real;
    static LONG once; if (!InterlockedExchange(&once, 1)) Log("hardware: reporting a PhysX card to the game");
    return 1;
}

static void* Hooked(void* sdk) {
    if (!sdk) { Log("the original loader could not create the 2.5.2 SDK"); return sdk; }
    void** vt = *(void***)sdk; g_core = ModuleOf(vt);
    unsigned api = 0, desc = 0, branch = 0; Call<unsigned>(sdk, 21, &api, &desc, &branch);
    if (vt[Sdk::GetHWVersion] == (void*)h_getHWVersion) return sdk;
    Log("2.5.2 SDK %p, core %p, version %u.%u.%u", sdk, g_core, api, desc, branch);
    if (Mode() == BRIDGE_NONE) return sdk;
    Patch(vt, Sdk::ReleaseScene, (void*)h_releaseScene, (void**)&o_releaseScene);
    Patch(vt, Sdk::CreateScene, (void*)h_createScene, (void**)&o_createScene);
    Patch(vt, Sdk::GetHWVersion, (void*)h_getHWVersion, (void**)&o_getHWVersion);
    return sdk;
}

// ---------------------------------------------------------------- exports (see PhysXLoader.def)
extern "C" {
void* __cdecl Fix_NxCreatePhysicsSDK(unsigned v, void* alloc, void* out, const void* desc) {
    auto f = (void*(__cdecl*)(unsigned, void*, void*, const void*))Original("NxCreatePhysicsSDK"); return f ? Hooked(f(v, alloc, out, desc)) : nullptr;
}
void* __cdecl Fix_NxCreatePhysicsSDKWithID(unsigned v, char* company, char* app, char* appVersion, char* key, void* alloc, void* out, const void* desc) {
    auto f = (void*(__cdecl*)(unsigned, char*, char*, char*, char*, void*, void*, const void*))Original("NxCreatePhysicsSDKWithID");
    return f ? Hooked(f(v, company, app, appVersion, key, alloc, out, desc)) : nullptr;
}
void __cdecl Fix_NxReleasePhysicsSDK(void* sdk) { auto f = (void(__cdecl*)(void*))Original("NxReleasePhysicsSDK"); if (f) f(sdk); }
// The rest are passed on unchanged: a jump keeps whatever arguments the caller pushed.
static FARPROC p_cook, p_cookId, p_found, p_sdk, p_alloc, p_util;
static void Resolve() {
    p_cook = Original("NxGetCookingLib"); p_cookId = Original("NxGetCookingLibWithID"); p_found = Original("NxGetFoundationSDK");
    p_sdk = Original("NxGetPhysicsSDK"); p_alloc = Original("NxGetPhysicsSDKAllocator"); p_util = Original("NxGetUtilLib");
}
#define PASS(name, p) __declspec(naked) void Fix_##name() { __asm { cmp dword ptr [p], 0 } __asm { jne go } __asm { call Resolve } __asm { cmp dword ptr [p], 0 } __asm { jne go } __asm { xor eax, eax } __asm { ret } __asm { go: jmp dword ptr [p] } }
PASS(NxGetCookingLib, p_cook)
PASS(NxGetCookingLibWithID, p_cookId)
PASS(NxGetFoundationSDK, p_found)
PASS(NxGetPhysicsSDK, p_sdk)
PASS(NxGetPhysicsSDKAllocator, p_alloc)
PASS(NxGetUtilLib, p_util)
}

BOOL WINAPI DllMain(HINSTANCE self, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_self = self; InitializeCriticalSection(&g_logLock); DisableThreadLibraryCalls(self);
        GetModuleFileNameA(self, g_dir, MAX_PATH); if (char* s = strrchr(g_dir, '\\')) s[1] = 0;
    }
    return TRUE;
}
