// The game updates its effects scene (fluids and small debris) only about 25 times a second, however fast it
// draws: it steps in whole blocks of Timestep_Fixed (0.02 s), and it asks for the result only on frames with
// such a block and always one too early. This steps once per frame, before anything is drawn, by the time that
// really passed, and takes the result at once. The game's main physics is not touched.
#define NOMINMAX
#include <windows.h>
#include <algorithm>
#include <cstring>
#include "sprites.h"

// Fixed addresses in the 1.0 game.exe.
typedef void  (__thiscall* StartFn)(char* physics);                       // steps the effects scene if it is idle
typedef void  (__thiscall* FetchFn)(char* physics, bool block);           // takes the result, if it is ready
typedef void  (__thiscall* FrameFn)(char* physics);                       // finishes the main physics, once per frame
typedef float (__thiscall* SinceFn)(const void* now, const void* then);   // seconds; "now" is set once per frame
static const StartFn Start = (StartFn)0x4251f0;
static const FetchFn Fetch = (FetchFn)0x425310;
static const FrameFn Frame = (FrameFn)0x42d9e0;
static const SinceFn Since = (SinceFn)0x4028e0;

static float g_step = 0.02f, g_least;
static unsigned g_frames;
static char* const g_settings = (char*)&g_step - 0x580;   // Start reads Timestep_Fixed at +0x580 of the settings

static void __fastcall h_start(char*) {}   // the game's own starting points: h_frame does it instead
static void __fastcall h_frame(char* physics) {
    Frame(physics); g_frames++;
    // +0x38: the effects scene, +0x3c: it is running, +0x16c: 0 or 1 if the game itself would step it
    if (!*(void**)(physics + 0x38) || *(unsigned*)(physics + 0x16c) > 1) return;
    if (physics[0x3c]) Fetch(physics, true);
    const float passed = Since((void*)0xafe400, physics + 0x110), fixed = *(float*)(*(char**)0xb0fcc8 + 0x580);
    if (passed < g_least) return;          // too soon, or the game is paused (its clock stands still)
    // One block as long as the frame. Too long: the game's own limit of four blocks.
    g_step = passed > 4 * fixed ? fixed : passed * 0.999999f;
    Start(physics);
    // Wait for it here: while +0x3c is set the game skips whatever touches this scene, such as moving its copies of
    // characters and props, or creating new pieces and fluids.
    if (physics[0x3c]) Fetch(physics, true);
}
unsigned Rate_Frames() { const unsigned n = g_frames; g_frames = 0; return n; }

static bool Same(size_t at, const char* bytes, size_t n) { __try { return !memcmp((void*)at, bytes, n); } __except (1) { return false; } }
static bool Write(size_t at, const void* value) {
    DWORD old; if (!VirtualProtect((void*)at, 4, PAGE_EXECUTE_READWRITE, &old)) return false;
    memcpy((void*)at, value, 4); VirtualProtect((void*)at, 4, old, &old); FlushInstructionCache(GetCurrentProcess(), (void*)at, 4); return true;
}

bool Rate_Init(BridgeLogFn log, int most) {
    if (!Same(0x4251f0, "\x83\xec\x08\x57\x8b\xf9\x80\x7f\x3c\x00", 10) || !Same(0x425310, "\x51\x56\x8b\xf1\x83\x7e\x38\x00", 8) ||
        !Same(0x4028e0, "\x83\xec\x08\x8b\x11\x8b\x44\x24\x0c\x2b\x10", 11) || !Same(0x425225, "\x8b\x1d\xc8\xfc\xb0\x00\xd8\xb3\x80\x05\x00\x00", 12) ||
        !Same(0x4252a3, "\x8b\x1d\xc8\xfc\xb0\x00\xd9\x83\x80\x05\x00\x00", 12) || !Same(0x427af0, "\xe9\xfb\xd6\xff\xff", 5) ||
        !Same(0x42d9cf, "\xe9\x1c\x78\xff\xff", 5) || !Same(0x42da48, "\xe8\xa3\x77\xff\xff", 5) ||
        !Same(0x408e30, "\xe8\xab\x4b\x02\x00", 5) || !Same(0x42d9e0, "\x83\xec\x54\x53\x57\x8b\xf9", 7)) {
        log("rate: this game.exe is different, effects keep the game's own update rate"); return false;
    }
    g_least = 1.0f / std::min(std::max(most, 25), 1000) * 0.98f;
    const char* const* settings = &g_settings;
    const auto call = [](size_t at, void* target) { const int d = (int)((size_t)target - (at + 5)); return Write(at + 1, &d); };
    const bool ok = Write(0x425227, &settings) && Write(0x4252a5, &settings) &&
                    call(0x427af0, (void*)h_start) && call(0x42d9cf, (void*)h_start) && call(0x42da48, (void*)h_start) && call(0x408e30, (void*)h_frame);
    log("rate: effects update every frame, at most %d times a second%s", most, ok ? "" : " (failed)");
    return ok;
}
