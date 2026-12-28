// Drives build\PhysXLoader.dll the way game.exe does and checks the fluids.
//   harness.exe [mode auto|gpu|cpu|off] [test name|all] [steps]
// Needs PhysXLoader_original.dll (the game's own loader) and NxCooking.dll beside it.
#include <windows.h>
#include <math.h>
#include <stdio.h>
#include <string>
#include <vector>
#include "../px252.h"
using namespace px252;

struct Out {
    virtual void reportError(int c, const char* m, const char*, int) { printf("  [2.5.2 err %d] %s\n", c, m); errors++; }
    virtual int reportAssertViolation(const char* m, const char* f, int l) { printf("  [2.5.2 assert] %s (%s:%d)\n", m, f, l); errors++; return 0; }
    virtual void print(const char* m) { printf("  [2.5.2] %s\n", m); }
    int errors = 0;
} g_out;
struct Stream { // NxStream
    std::vector<unsigned char> d; mutable size_t at = 0;
    virtual ~Stream() {}
    virtual unsigned char readByte() const { unsigned char v; readBuffer(&v, 1); return v; }
    virtual unsigned short readWord() const { unsigned short v; readBuffer(&v, 2); return v; }
    virtual unsigned readDword() const { unsigned v; readBuffer(&v, 4); return v; }
    virtual float readFloat() const { float v; readBuffer(&v, 4); return v; }
    virtual double readDouble() const { double v; readBuffer(&v, 8); return v; }
    virtual void readBuffer(void* b, unsigned n) const { if (at + n <= d.size()) memcpy(b, &d[at], n); else memset(b, 0, n); at += n; }
    virtual Stream& storeByte(unsigned char v) { return storeBuffer(&v, 1); }
    virtual Stream& storeWord(unsigned short v) { return storeBuffer(&v, 2); }
    virtual Stream& storeDword(unsigned v) { return storeBuffer(&v, 4); }
    virtual Stream& storeFloat(float v) { return storeBuffer(&v, 4); }
    virtual Stream& storeDouble(double v) { return storeBuffer(&v, 8); }
    virtual Stream& storeBuffer(const void* b, unsigned n) { d.insert(d.end(), (const char*)b, (const char*)b + n); return *this; }
};
struct ShapeDesc { // NxShapeDesc + room for the derived part
    void* vt; unsigned type; Pose local; unsigned flags; unsigned short group, material; void* skeleton; float density, mass, skin; void* user; const char* name; unsigned mask[4];
    union { float f[8]; unsigned u[8]; void* p[8]; };
    static bool __fastcall Valid(void*, void*) { return true; }
    static void __fastcall Nop(void*, void*) {}
    ShapeDesc(unsigned t) { memset(this, 0, sizeof *this); static void* v[] = {(void*)Nop, (void*)Nop, (void*)Valid, (void*)Valid}; vt = v; type = t; local.id(); flags = 8; density = 1; mass = -1; skin = -1; }
};
static_assert(offsetof(ShapeDesc, flags) == 0x38 && offsetof(ShapeDesc, f) == 0x68, "");
struct ActorDesc { ActorDescView v; const char* const* cap; void* alloc; unsigned tail[8];
    ActorDesc(const ShapeDesc* const* b, int n) { memset(this, 0, sizeof *this); for (int i = 0; i < 9; i += 4) v.pose[i] = 1; v.unknown48[1] = 1; v.shapesBegin = (const char* const*)b; v.shapesEnd = cap = v.shapesBegin + n; } };

struct Template { const char* name; unsigned max; float kernel; unsigned packet; float rpm, motion, stiff, visc, rho, damp, srest, sadh; unsigned sim; float dim, vel, angle, rpos, accel, life, rate; };
static const Template T[] = { // values from templates.zap; sizes are in cm there
    {"beam",    2000, 40,   8, 10, 4.f, .1f, 1,    1000, .5f, .1f,  .1f,  4, .1f, 50,   .7f,  2,  -5, 3,    4000},
    {"water",   2000, 1.8f, 8, 10, .8f, 1,   .01f, 1000, 0,   .01f, .01f, 4, .1f, 2,    1.4f, 1,  0,  2,    1000},
    {"channel", 2111, 1.8f, 8, 10, 2.f, 1,   2,    111,  0,   .01f, .01f, 4, 1,   1111, .2f,  11, 0,  2,    1000},
    {"flame",   5000, 1.8f, 16,25, 5.5f,20,  22,   2000, 0,   .1f,  0,    4, .5f, 20,   .1f,  1,  10, 1.5f, 444},
    {"smoke",   5000, 1.8f, 16,25, 5.5f,200, 22,   2000, 0,   .1f,  0,    4, .5f, 5,    .1f,  1,  5,  1,    211},
    {"tubes",   4000, 1.8f, 16,10, 4,   1,   22,   222,  .1f, 0,    0,    2, 2,   11,   .24f, .1f,0,  3,    144},
};
struct P { float p[3], v[3], life, density, extra; };   // the game's 0x24-byte particle

static double Now() { LARGE_INTEGER f, t; QueryPerformanceFrequency(&f); QueryPerformanceCounter(&t); return t.QuadPart * 1e3 / f.QuadPart; }
static int g_fail;
static void Check(bool ok, const char* what) { printf("  %s %s\n", ok ? "ok  " : "FAIL", what); if (!ok) g_fail++; }

int main(int argc, char** argv) {
    setvbuf(stdout, 0, _IONBF, 0);
    const std::string mode = argc > 1 ? argv[1] : "auto", only = argc > 2 ? argv[2] : "all"; const int steps = argc > 3 ? atoi(argv[3]) : 240;
    const char* floorKind = argc > 4 ? argv[4] : "mesh";
    SetEnvironmentVariableA("INFERNAL_PHYSX_MODE", mode.c_str());
    char dir[MAX_PATH]; GetModuleFileNameA(0, dir, MAX_PATH); strrchr(dir, '\\')[1] = 0; SetDllDirectoryA(dir);
    HMODULE ld = LoadLibraryA((std::string(dir) + "PhysXLoader.dll").c_str()), ck = LoadLibraryA((std::string(dir) + "NxCooking.dll").c_str());
    if (!ld || !ck) { printf("cannot load loader %p cooking %p (%lu)\n", ld, ck, GetLastError()); return 2; }
    SdkDesc sd; double t0 = Now();
    void* sdk = ((void*(__cdecl*)(unsigned, void*, void*, const void*))GetProcAddress(ld, "NxCreatePhysicsSDK"))(kVersion, 0, &g_out, &sd);
    if (!sdk) { printf("no SDK\n"); return 2; }
    const unsigned hw = Call<unsigned>(sdk, Sdk::GetHWVersion); printf("mode %s: SDK in %.0f ms, reported hardware %u\n", mode.c_str(), Now() - t0, hw);
    if (mode == "off") { Check(hw == 0, "off mode reports no card"); return g_fail; }
    Check(hw == 1, "a card is reported");
    SceneDesc md; md.flags = 0x54; void* mainScene = Call<void*>(sdk, Sdk::CreateScene, &md);
    SceneDesc fd; fd.simType = 1; void* sc = Call<void*>(sdk, Sdk::CreateScene, &fd);
    Check(mainScene && sc, "both scenes created"); if (!sc) return 1;
    Call<void>(sc, Scene::SetTiming, 1 / 60.f, 8u, 0u);
    Call<void>(sc, Scene::SetGroupCollisionFlag, 1u, 1u, false);

    // floor at y = 0, built like the level: a box, or a cooked mesh of two huge triangles
    void* floor = 0;
    if (!strcmp(floorKind, "box")) {
        ShapeDesc b(ST_BOX); b.f[0] = 50; b.f[1] = 1; b.f[2] = 50; const ShapeDesc* l[] = {&b}; ActorDesc a(l, 1); a.v.pose[10] = -1; floor = Call<void*>(sc, Scene::CreateActor, (const void*)&a);
    } else {
        ((bool(__cdecl*)(void*, void*))GetProcAddress(ck, "NxInitCooking"))(0, &g_out);
        const float v[] = {-50, 0, -50, 50, 0, -50, 50, 0, 50, -50, 0, 50}; const unsigned t[] = {0, 2, 1, 0, 3, 2};
        struct { unsigned nv, nt, ps, ts; const void *p, *t; unsigned flags, mstride; const void* mats; unsigned axis; float extent; void* pmap; float edge; unsigned more[4]; } m = {4, 2, 12, 12, v, t, 0, 0, 0, 0xff, 0, 0, .001f};
        Stream s; const bool cooked = ((bool(__cdecl*)(const void*, void*))GetProcAddress(ck, "NxCookTriangleMesh"))(&m, &s);
        void* mesh = cooked ? Call<void*>(sdk, Sdk::CreateTriangleMesh, (const void*)&s) : 0; printf("floor mesh: cooked %d (%u bytes), %p\n", cooked, (unsigned)s.d.size(), mesh);
        if (mesh) { ShapeDesc b(ST_MESH); b.p[0] = mesh; b.f[3] = 1; const ShapeDesc* l[] = {&b}; ActorDesc a(l, 1); floor = Call<void*>(sc, Scene::CreateActor, (const void*)&a); }
    }
    Check(floor != 0, "floor actor created");
    if (floor) { float bb[6]; void* sh = Call<void**>(floor, Actor::GetShapes)[0]; Call<void>(sh, 4, (float*)bb); printf("floor bounds %.1f %.1f %.1f .. %.1f %.1f %.1f, type %u\n", bb[0], bb[1], bb[2], bb[3], bb[4], bb[5], Call<unsigned>(sh, Shape::GetType)); }

    for (const Template& t : T) {
        if (only != "all" && only != t.name) continue;
        EmitterDesc e; e.type = 2; e.dimX = e.dimY = t.dim * .01f; e.randomPos[0] = e.randomPos[1] = t.rpos * .01f; e.randomAngle = t.angle; e.velocity = t.vel; e.rate = t.rate; e.lifetime = t.life;
        // emit along +z, tilted down 45 degrees, 2 m above the floor
        const float c = .7071f; const float m[12] = {1, 0, 0, 0, c, -c, 0, c, c, 0, 2, 0}; memcpy(e.relPose.m, m, 48);
        FluidDesc f; f.maxParticles = t.max; f.kernelRadiusMultiplier = t.kernel; f.packetSizeMultiplier = t.packet; f.restParticlesPerMeter = t.rpm; f.motionLimitMultiplier = t.motion;
        f.stiffness = t.stiff; f.viscosity = t.visc; f.restDensity = t.rho; f.damping = t.damp; f.staticRestitution = t.srest; f.staticAdhesion = t.sadh; f.simulationMethod = t.sim;
        f.emBegin = &e; f.emEnd = f.emCap = &e + 1;
        double c0 = Now(); void* fl = Call<void*>(sc, Scene::CreateFluid, &f); printf("\n%s: fluid %p, created in %.1f ms\n", t.name, fl, Now() - c0);
        Check(fl != 0, "fluid created"); if (!fl) continue;
        std::vector<P> buf(t.max + 1); memset(buf.data(), 0xcd, buf.size() * sizeof(P)); unsigned n = 0; ParticleData w; w.maxParticles = t.max; w.numParticlesPtr = &n;
        w.pos = buf[0].p; w.vel = buf[0].v; w.life = &buf[0].life; w.density = &buf[0].density; w.posStride = w.velStride = w.lifeStride = w.densityStride = sizeof(P);
        const float acc[3] = {0, t.accel, 0};
        Call<void>(fl, 43, 2u); Call<void>(fl, 19, (const float*)acc); Call<void>(fl, 30, 8u, true); Call<void>(fl, 10, &w);
        ParticleData back; Call<ParticleData*>(fl, 11, &back); Check(!memcmp(&back, &w, sizeof w) && Call<unsigned>(fl, 3) == 1 && Call<unsigned short>(fl, 44) == 2, "buffers, emitters and group read back");
        double sum = 0, worst = 0; unsigned peak = 0; int bad = 0, below = 0, zeroDensity = 0, badLife = 0; float lowest = 1e9f, far_ = 0;
        for (int i = 0; i < steps; i++) {
            const double a = Now(); Call<void>(sc, Scene::Simulate, 1 / 60.f); Call<void>(sc, Scene::FlushStream);
            unsigned er = 0; while (!Call<bool>(sc, Scene::FetchResults, 1u, false, &er)) { if (Now() - a > 5000) { printf("  stuck\n"); return 3; } Sleep(0); }
            const double ms = Now() - a; if (i > 5) { sum += ms; if (ms > worst) worst = ms; }
            if (n > peak) peak = n;
            for (unsigned k = 0; k < n; k++) { const P& q = buf[k]; if (!(fabsf(q.p[0]) < 1e4f && fabsf(q.p[1]) < 1e4f && fabsf(q.p[2]) < 1e4f)) { bad++; continue; }
                const bool over = fabsf(q.p[0]) < 49 && fabsf(q.p[2]) < 49; if (over && q.p[1] < lowest) lowest = q.p[1]; if (over && q.p[1] < -.1f) below++;
                if (q.p[2] > far_) far_ = q.p[2]; if (!(q.density > 0)) zeroDensity++; if (!(q.life >= -.05f && q.life <= t.life + .05f)) badLife++; }
            if ((i + 1) % (steps / 4) == 0) { float bb[6]; Call<void>(fl, 47, (float*)bb); printf("  step %3d: %4u particles, y %.2f..%.2f, z %.2f..%.2f\n", i + 1, n, bb[1], bb[4], bb[2], bb[5]); }
        }
        printf("  %.2f ms/step avg, %.2f worst | peak %u, lowest %.3f, furthest %.1f m, density of first %.0f\n", sum / (steps - 6), worst, peak, lowest, far_, n ? buf[0].density : 0);
        Check(peak > 20, "particles appear"); Check(!bad, "positions are finite"); Check(!below, "nothing falls through the floor");
        Check(!zeroDensity, "every particle has a density"); Check(!badLife, "lifetimes make sense");
        unsigned char* guard = (unsigned char*)&buf[t.max]; bool intact = true; for (size_t k = 0; k < sizeof(P); k++) intact &= guard[k] == 0xcd; Check(intact, "no write past the game's buffer");
        void* em = Call<void**>(fl, 4)[0]; Call<void>(em, 28, 0x10u, false);   // stop the emitter; everything must die out
        for (int i = 0; i < (int)(t.life * 60) + 30; i++) { Call<void>(sc, Scene::Simulate, 1 / 60.f); Call<void>(sc, Scene::FlushStream); unsigned er; Call<bool>(sc, Scene::FetchResults, 1u, true, &er); }
        printf("  after stopping: %u particles\n", n); Check(n == 0, "particles die after the emitter stops");
        Call<void>(sc, Scene::ReleaseFluid, fl); Check(Call<unsigned>(sc, Scene::GetNbFluids) == 0, "fluid released");
    }
    if (floor) Call<void>(sc, Scene::ReleaseActor, floor);
    Call<void>(sdk, Sdk::ReleaseScene, sc); Call<void>(sdk, Sdk::ReleaseScene, mainScene);
    ((void(__cdecl*)(void*))GetProcAddress(ld, "NxReleasePhysicsSDK"))(sdk);
    Check(g_out.errors == 0, "no PhysX 2.5.2 errors"); printf("%s: %d failed\n", mode.c_str(), g_fail); return g_fail;
}
