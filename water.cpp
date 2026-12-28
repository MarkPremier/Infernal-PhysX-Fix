// Water and wine splashes. The effect files ask for about 300 drops, each drawn 30 cm in radius, on a surface grid of
// 64 x 64 cells for the whole screen. That is what a 2006 card could do, and it looks like fog. Here about the same amount
// of liquid is made of more and smaller drops, and its surface gets a finer grid.
#include <windows.h>
#include <cstring>
#include <cstddef>
#include "sprites.h"

static BridgeLogFn g_log;

// The part of the game's fluid template that its fluid object reads (0x7afbb0, 0x7b0da4).
struct Look {                                            // +0x268
    unsigned maxParticles; float life, rate, kernel; unsigned packet; float perMeter, motionLimit, stiffness, viscosity, density, damping,
        restitution, adhesion; unsigned method;          // +0x29c
    float dimX, dimY, speed, spread, randomPos[4], turn[4], pull[4];                                      // +0x2a0
    float radius, spacing, threshold; unsigned depthSmoothing, outlineSmoothing, gridWidth, gridHeight;   // +0x2e0
};
static_assert(offsetof(Look, method) == 0x29c - 0x268 && offsetof(Look, radius) == 0x2e0 - 0x268 && offsetof(Look, gridHeight) == 0x2f8 - 0x268, "");

static void __cdecl Improve(char* fluidTemplate) {
    Look& l = *(Look*)(fluidTemplate + 0x268);
    // Only the splashes that still have the values of the effect files.
    if (l.maxParticles != 2000 || l.perMeter != 10 || l.rate != 1000 || l.kernel != 1.8f || l.gridWidth != 256 || l.spacing != 4) return;
    const bool column = l.randomPos[2] == 14;                    // the restaurant's water columns, 14 = 1.4 m up and down
    l.perMeter = 18; l.rate = 6000; l.motionLimit = 1.5f;        // the same amount of liquid
    l.radius = .17f; l.spacing = 3.2f; l.gridWidth = l.gridHeight = 512; l.depthSmoothing = l.outlineSmoothing = 3;
    if (column) {
        // Speed, spread and pouring time stay the game's own. Its water starts at up to 4.3 m, where some of it catches on
        // the frame above and hangs there, and in a slot of 10 x 1 cm. So start a little lower (with script.cpp) and as wide
        // as the glass, with slightly less water, and let the puddle lie for a second longer.
        l.rate = 5000; l.randomPos[0] = l.randomPos[1] = 1.6f; l.randomPos[2] = 12; l.life = 3;
    }
}

static unsigned char* g_original;
static __declspec(naked) void h_create() {               // thiscall, the template is the first argument
    __asm {
        pushad
        push dword ptr [esp + 36]
        call Improve
        add esp, 4
        popad
        jmp dword ptr [g_original]
    }
}

bool Water_Init(BridgeLogFn log) {
    g_log = log;
    static const unsigned char start[] = {0x55, 0x8b, 0xec, 0x83, 0xe4, 0xc0, 0x6a, 0xff}, reads[] = {0xd9, 0x83, 0xe8, 0x02, 0x00, 0x00, 0x8b, 0x8b, 0xf8, 0x02, 0x00, 0x00};
    unsigned char* at = (unsigned char*)0x7afbb0;
    if (GetModuleHandleA(nullptr) != (HMODULE)0x400000 || memcmp(at, start, sizeof start) || memcmp((void*)0x7b0da4, reads, sizeof reads)) { log("water: this game.exe is different, water keeps its old look"); return false; }
    unsigned char* copy = (unsigned char*)VirtualAlloc(nullptr, 16, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE); if (!copy) return false;
    memcpy(copy, at, 6); copy[6] = 0xe9; *(int*)(copy + 7) = (int)(at + 6 - (copy + 11)); g_original = copy;
    DWORD old; if (!VirtualProtect(at, 6, PAGE_EXECUTE_READWRITE, &old)) return false;
    at[0] = 0xe9; *(int*)(at + 1) = (int)((unsigned char*)h_create - (at + 5)); at[5] = 0x90;
    VirtualProtect(at, 6, old, &old); FlushInstructionCache(GetCurrentProcess(), at, 6);
    return true;
}
