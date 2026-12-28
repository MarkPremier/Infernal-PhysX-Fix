// Draws the three fluids that the finished game cannot show (see sprites.h).
#define NOMINMAX
#include <windows.h>
#include <math.h>
#include <algorithm>
#include <map>
#include <vector>
#include "fluid252.h"
#include "sprites.h"

static BridgeLogFn g_log;

// ---------------------------------------------------------------- looks
// Copied from the "Look" and "Color_and_size" settings that are still in the game's own templates.
struct Key { float time, size, color[4]; };                       // time 0..1 of the particle's life
struct Look { const char* id /* the template's internal name */; const char* name; const char* texture; int blend, tiles; bool alphaWrite, along /* its flight */; float aspect; int keys; Key key[4]; };
static const Look g_looks[] = {
    {"Test-Fluid:2", "Fluid-Flame", "sfx\\Fire_Torch_07_A.tga", 2, 2, true, true, .34f, 4,
        {{0, 1, {.478f, .478f, .478f, 0}}, {.1f, 5, {.514f, .514f, .514f, .475f}}, {.77f, 9, {.514f, .514f, .514f, .475f}}, {1, 9, {.404f, .404f, .404f, 0}}}},
    {"Test-Fluid:6", "Fluid-JetPack-Smoke", "sfx\\Explosion_05_Wall_D2.tga", 4, 2, true, false, .34f, 4,
        {{0, 0, {.290f, .290f, .290f, 0}}, {.21f, 7, {.584f, .584f, .584f, .173f}}, {.47f, 14, {.620f, .620f, .620f, .435f}}, {1, 17, {0, 0, 0, 0}}}},
    {"Test-Fluid:5", "Fluid_Tubes_02_PION", "Particles\\Particle_DYM_04_ALFA.tga", 4, 1, false, false, 1, 3,
        {{0, 14, {.918f, .882f, .808f, .435f}}, {.2f, 17, {.769f, .706f, .592f, .388f}}, {1, 14, {.224f, .184f, .133f, 0}}}},
};

// ---------------------------------------------------------------- the game's own drawing code
// Fixed addresses in the 1.0 game.exe. Sprites_Init checks them before anything is hooked.
template <class T> static T& At(size_t a) { return *(T*)a; }
static char* const kPool = (char*)0x9fec28;                       // vertex/index pool shared by all dynamic effects
template <class T> static T& Pool(int off) { return *(T*)(kPool + off); }
typedef bool  (__thiscall* BeginFn)(void*, unsigned format, int vertices, int indices);
typedef bool  (__thiscall* BeginPartFn)(void*, int primitive);
typedef void  (__thiscall* EndPartFn)(void*);
typedef void  (__thiscall* EndFn)(void*, int);
typedef void  (__thiscall* FlushFn)(void*);
typedef void  (__thiscall* IndicesFn)(void*, const unsigned short*, int count, int base);
typedef void  (__thiscall* BoxFn)(void*, const float* loHi, int);
typedef void  (__thiscall* SetPtrFn)(void*, void*);
typedef void* (__thiscall* ShaderFn)(void*, int kind, int);
typedef int   (__thiscall* TexLoadFn)(void*, const char*, int);
typedef int   (__thiscall* TexUseFn)(void*, int, int, int);
typedef int   (__thiscall* TexGetFn)(void*, int);
typedef void  (__thiscall* TexFreeFn)(void*, int, int);
typedef void  (__thiscall* BlendFn)(void*, int, int);
static const BeginFn     Begin     = (BeginFn)0x7da2c0;
static const BeginPartFn BeginPart = (BeginPartFn)0x7d9ae0;
static const EndPartFn   EndPart   = (EndPartFn)0x7da7e0;
static const EndFn       End       = (EndFn)0x7da730;
static const FlushFn     Flush     = (FlushFn)0x7d9bd0;
static const IndicesFn   Indices   = (IndicesFn)0x7da530;
static const BoxFn       SetBox    = (BoxFn)0x827a70;
static const SetPtrFn    SetShader = (SetPtrFn)0x827200;
static const ShaderFn    GetShader = (ShaderFn)0x81c510;
static const TexLoadFn   TexLoad   = (TexLoadFn)0x47bde0;
static const TexUseFn    TexUse    = (TexUseFn)0x47aaf0;
static const TexGetFn    TexGet    = (TexGetFn)0x47b0c0;
static const TexFreeFn   TexFree   = (TexFreeFn)0x47b150;

static void Vertex(const float* p, unsigned color, float u, float v) {
    char* out = At<char*>(0xbcb22c) + At<int>(0xbcb238);
    memcpy(out + Pool<int>(0x68), p, 12);
    *(unsigned*)(out + Pool<int>(0x80)) = color;
    float* uv = (float*)(out + Pool<int>(0x70)); uv[0] = u; uv[1] = v;
    const int stride = Pool<int>(0x88);
    Pool<int>(0x48)++; Pool<int>(0x5c) += stride;
    if ((At<int>(0xbcb238) += stride) > 0xff80) Flush(kPool);
}

static unsigned Byte(float f) { return (unsigned)(std::min(1.f, std::max(0.f, f)) * 255); }

struct State { const Look* look; int texture; bool drawn; };
static std::map<void*, State> g_state;                            // fluid -> look, touched only by the game's main thread

static void Draw(const char* object, void* fluid, State& s, float fade) {
    static std::vector<FluidParticle> parts;
    if (!Fluids_Particles(fluid, parts) || parts.empty()) return;
    const Look& look = *s.look;
    const float* view = At<const float*>(0xafe5c0); if (!view) return;
    const float right[3] = {view[0], view[4], view[8]}, up[3] = {view[1], view[5], view[9]};
    if (look.blend != 2) {                                        // smoke: far ones first
        for (FluidParticle& p : parts) p.depth = fabsf(p.pos[0] * 10 * view[2] + p.pos[1] * 10 * view[6] + p.pos[2] * 10 * view[10] + view[14]);
        std::sort(parts.begin(), parts.end(), [](const FluidParticle& a, const FluidParticle& b) { return a.depth > b.depth; });
    }
    // Asking the pool for too much switches it off for every effect, so stay within what is left.
    const int room = std::min((Pool<int>(0x40) - Pool<int>(0x5c)) / 24 / 4 - 1, (Pool<int>(0x24) - Pool<int>(0x58)) / 6);
    const int n = std::min((int)parts.size(), std::min(room, 8000)); if (n <= 0) return;
    if (!Begin(kPool, 0x45 /* position, colour, texture */, n * 4, n * 6)) return;

    static const float identity[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    memcpy(Pool<void*>(0xa0), identity, 64);
    char* m = Pool<char*>(0x94);
    unsigned& flags = *(unsigned*)(m + 0x144);
    flags = (flags | 0x80 | 0x100 | 1 /* two-sided */) & ~(0x200 | 8 | 0x400);
    if (look.alphaWrite) flags |= 0x200;
    ((BlendFn)(*(void***)m)[1])(m, look.blend, 1);
    m[0xf] = 0;                                                   // no forced sort mode
    m[0x13c] = 1; *(float*)(m + 0x134) = 0;                       // Alpha_test 1
    *(int*)(m + 0x168) = 4;                                       // Z_test 1
    *(float*)(m + 0x158) = 1;                                     // Line_width
    float box[6] = {1e30f, 1e30f, 1e30f, -1e30f, -1e30f, -1e30f};
    for (int i = 0; i < n; i++) for (int k = 0; k < 3; k++) { const float v = parts[i].pos[k] * 10; box[k] = std::min(box[k], v - 17); box[k + 3] = std::max(box[k + 3], v + 17); }
    SetBox(m, box, 1);
    SetShader(m, GetShader((void*)0xbe5410, 2, 0));
    *(int*)(m + 0x34) = TexGet(At<void*>(0xb6ada8), s.texture); m[0x138] |= 1;

    const bool fadeAlpha = At<unsigned char>(0xbe529b + look.blend * 28) != 0;
    if (BeginPart(kPool, 0 /* triangles */)) {
        int base = Pool<int>(0x48) - Pool<int>(0x64);
        for (int i = 0; i < n; i++) {
            const FluidParticle& p = parts[i];
            const float t = std::min(1.f, std::max(0.f, p.age));
            int k = 1; while (k < look.keys - 1 && look.key[k].time < t) k++;
            const Key &a = look.key[k - 1], &b = look.key[k];
            const float f = (t - a.time) / (b.time - a.time); auto mix = [&](float x, float y) { return x + (y - x) * f; };
            const float h = mix(a.size, b.size) * .70710678f, w = h * look.aspect;
            float c[4]; for (int j = 0; j < 4; j++) c[j] = mix(a.color[j], b.color[j]);
            if (fadeAlpha) c[3] *= fade; else for (int j = 0; j < 3; j++) c[j] *= fade;
            const unsigned color = Byte(c[3]) << 24 | Byte(c[0]) << 16 | Byte(c[1]) << 8 | Byte(c[2]);
            const unsigned tile = (p.id * 2654435761u >> 16) % (look.tiles * look.tiles); const float d = 1.f / look.tiles;
            const float u = (tile % look.tiles) * d, v = (tile / look.tiles) * d;
            // Along the flight they join into one jet. Upright ones look like a row of separate candles.
            float across[3] = {right[0], right[1], right[2]}, along[3] = {up[0], up[1], up[2]};
            if (look.along) {
                const float x = p.vel[0] * right[0] + p.vel[1] * right[1] + p.vel[2] * right[2], y = p.vel[0] * up[0] + p.vel[1] * up[1] + p.vel[2] * up[2], l = sqrtf(x * x + y * y);
                if (l > .01f) for (int j = 0; j < 3; j++) { along[j] = (right[j] * x + up[j] * y) / l; across[j] = (right[j] * y - up[j] * x) / l; }
            }
            float q[4][3];
            for (int j = 0; j < 3; j++) {
                const float o = p.pos[j] * 10, x = across[j] * w, y = along[j] * h;
                q[0][j] = o - x + y; q[1][j] = o + x + y; q[2][j] = o + x - y; q[3][j] = o - x - y;
            }
            Vertex(q[0], color, u, v); Vertex(q[1], color, u + d, v); Vertex(q[2], color, u + d, v + d); Vertex(q[3], color, u, v + d);
            static const unsigned short quad[6] = {0, 1, 2, 0, 2, 3};
            Indices(kPool, quad, 6, base); base += 4;
        }
        EndPart(kPool);
    }
    End(kPool, 0);
    if (!s.drawn) { s.drawn = true; g_log("sprites: drawing %s, %d particles, texture %d, room for %d", look.name, n, s.texture, room); }
}

// ---------------------------------------------------------------- hook on the fluid object's render function
typedef void (__fastcall* RenderFn)(char*, void*, int pass, int mode);
static RenderFn o_render;
static void __fastcall h_render(char* object, void* edx, int pass, int mode) {
    o_render(object, edx, pass, mode);
    if ((pass != 0xb && pass != 0x14) || mode == 3) return;
    char* impl = *(char**)(object + 0x334); const char* tmpl = *(const char**)(object + 0x1b0);
    const float fade = *(float*)(object + 0x35c);
    if (!impl || !tmpl || !(fade > 0)) return;
    void* fluid = *(void**)(impl + 0xc); if (!fluid) return;
    auto it = g_state.find(fluid);
    if (it == g_state.end()) {
        State s = {nullptr, -1, false};
        for (const Look& l : g_looks) if (!strcmp(l.id, tmpl + 0x10)) s.look = &l;
        if (s.look) {
            void* textures = At<void*>(0xb6ada8);
            s.texture = TexLoad(textures, s.look->texture, 0);
            if (s.texture >= 0) s.texture = TexUse(textures, s.texture, 0, 0);
            if (s.texture < 0) g_log("sprites: %s is missing", s.look->texture);
        }
        it = g_state.emplace(fluid, s).first;
    }
    if (it->second.look && it->second.texture >= 0) Draw(object, fluid, it->second, fade);
}

// ---------------------------------------------------------------- moving effects
// The game places a fluid's emitter once and never moves it. The flame and the jetpack smoke hang on
// something that moves, so their emitters are carried along with the game object every frame.
struct Follow { float rot[9], pos[3]; };                          // emitter relative to its object
static std::map<void*, Follow> g_follow;
static const char kFlame[] = "Test-Fluid:2";
static const char* const kFollow[] = {kFlame, "Test-Fluid:6"};
typedef void* (__thiscall* CreateFn)(char*, const char* tmpl, const float* world);
typedef void  (__thiscall* UpdateFn)(char*);
static const CreateFn o_create = (CreateFn)0x7b0e20;
static const UpdateFn o_update = (UpdateFn)0x7aebd0;

// world: 4x4, one local axis per row, the position in the last row, 10 units per metre
static void* __fastcall h_create(char* impl, void*, const char* tmpl, const float* world) {
    void* result = o_create(impl, tmpl, world);
    void* fluid = *(void**)(impl + 0xc); float e[12]; bool moves = false;
    for (const char* id : kFollow) moves |= !strcmp(id, tmpl + 0x10);
    if (!fluid || !moves || !Fluids_EmitterPose(fluid, e, false)) return result;
    Follow f; const float d[3] = {e[9] - world[12] / 10, e[10] - world[13] / 10, e[11] - world[14] / 10};
    for (int a = 0; a < 3; a++) {
        f.pos[a] = d[0] * world[a * 4] + d[1] * world[a * 4 + 1] + d[2] * world[a * 4 + 2];
        for (int c = 0; c < 3; c++) f.rot[a * 3 + c] = world[a * 4] * e[c] + world[a * 4 + 1] * e[3 + c] + world[a * 4 + 2] * e[6 + c];
    }
    // The game's leftover aiming code turns the flame's own z axis towards the shooter, and the fluid leaves
    // along z. So turn the nozzle half a circle around y, or the flame goes straight back into the player.
    if (!strcmp(tmpl + 0x10, kFlame)) {
        for (int a = 0; a < 3; a++) { f.rot[a * 3] = -f.rot[a * 3]; f.rot[a * 3 + 2] = -f.rot[a * 3 + 2]; e[a * 3] = -e[a * 3]; e[a * 3 + 2] = -e[a * 3 + 2]; }
        Fluids_EmitterPose(fluid, e, true);       // the first puff leaves before the first update
    }
    g_follow[fluid] = f;
    return result;
}
static void __fastcall h_update(char* object, void*) {
    char* impl = *(char**)(object + 0x334); void* fluid = impl ? *(void**)(impl + 0xc) : nullptr;
    auto it = g_follow.empty() || !fluid ? g_follow.end() : g_follow.find(fluid);
    if (it != g_follow.end()) {
        const float* world = (const float*)(object + 0x234); const Follow& f = it->second; float e[12];
        for (int r = 0; r < 3; r++) {
            e[9 + r] = world[12 + r] / 10 + f.pos[0] * world[r] + f.pos[1] * world[4 + r] + f.pos[2] * world[8 + r];
            for (int c = 0; c < 3; c++) e[r * 3 + c] = world[r] * f.rot[c] + world[4 + r] * f.rot[3 + c] + world[8 + r] * f.rot[6 + c];
        }
        Fluids_EmitterPose(fluid, e, true);
    }
    o_update(object);
}

void Sprites_FluidReleased(void* fluid) {
    g_follow.erase(fluid);
    auto it = g_state.find(fluid); if (it == g_state.end()) return;
    if (it->second.texture >= 0 && At<void*>(0xb6ada8)) TexFree(At<void*>(0xb6ada8), it->second.texture, 0);
    g_state.erase(it);
}

bool Sprites_Init(BridgeLogFn log) {
    g_log = log;
    static const struct { size_t at; unsigned char bytes[8]; } known[] = {
        {0x7aeaf0, {0x83, 0xec, 0x28, 0x53, 0x8b, 0x5c, 0x24, 0x34}}, {0x7da2c0, {0x8b, 0x44, 0x24, 0x04, 0x53, 0x56, 0x8b, 0xf1}},
        {0x7da530, {0x51, 0x55, 0x8b, 0xe9, 0x80, 0xbd, 0x90, 0x00}}, {0x47aaf0, {0x8b, 0x54, 0x24, 0x04, 0x83, 0xc8, 0xff, 0x85}},
        {0x7b0e20, {0x6a, 0xff, 0x68, 0xf8, 0xea, 0x93, 0x00, 0x64}}, {0x7aebd0, {0x83, 0xec, 0x40, 0x56, 0x8b, 0xf1, 0x8b, 0x86}}, {0x7b0f3e, {0x8b, 0xc8, 0xe8, 0xdb, 0xfe, 0xff, 0xff, 0xeb}}};
    if (GetModuleHandleA(nullptr) != (HMODULE)0x400000) return false;
    __try {
        for (auto& k : known) if (memcmp((void*)k.at, k.bytes, 8)) { log("sprites: other build of game.exe, not used"); return false; }
        void** slot = (void**)0x9a58d8; if (*slot != (void*)0x7aeaf0 || slot[43] != (void*)0x7aebd0) return false;
        DWORD old, codeOld; int* call = (int*)0x7b0f41;                 // the only place that builds a fluid
        if (!VirtualProtect(call, 4, PAGE_EXECUTE_READWRITE, &codeOld)) return false;
        *call = (int)((char*)h_create - (char*)(call + 1)); VirtualProtect(call, 4, codeOld, &codeOld); FlushInstructionCache(GetCurrentProcess(), call, 4);
        if (!VirtualProtect(slot, 44 * 4, PAGE_READWRITE, &old)) return false;
        o_render = (RenderFn)*slot; *slot = (void*)h_render; slot[43] = (void*)h_update; VirtualProtect(slot, 44 * 4, old, &old);
    } __except (1) { return false; }
    return true;
}
