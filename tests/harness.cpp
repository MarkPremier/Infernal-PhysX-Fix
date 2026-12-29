// Drives build\PhysXLoader.dll the way game.exe does and checks the fluids.
//   harness.exe [mode auto|gpu|cpu|off] [test name|all] [steps]
// Needs PhysXLoader_original.dll (the game's own loader) and NxCooking.dll beside it.
#define NOMINMAX
#include <windows.h>
#include <math.h>
#include <stdio.h>
#include <algorithm>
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
                if (q.p[2] > far_) far_ = q.p[2]; if (!(q.density > 0)) zeroDensity++; if (!(q.life >= -.05f && q.life <= (t.rate == 211 ? 3.5f : t.life) + .05f)) badLife++; }
            if ((i + 1) % (steps / 4) == 0) { float bb[6]; Call<void>(fl, 47, (float*)bb); printf("  step %3d: %4u particles, y %.2f..%.2f, z %.2f..%.2f\n", i + 1, n, bb[1], bb[4], bb[2], bb[5]); }
        }
        printf("  %.2f ms/step avg, %.2f worst | peak %u, lowest %.3f, furthest %.1f m, density of first %.0f\n", sum / (steps - 6), worst, peak, lowest, far_, n ? buf[0].density : 0);
        Check(peak > 20, "particles appear"); Check(!bad, "positions are finite"); Check(!below, "nothing falls through the floor");
        Check(!zeroDensity, "every particle has a density"); Check(!badLife, "lifetimes make sense");
        unsigned char* guard = (unsigned char*)&buf[t.max]; bool intact = true; for (size_t k = 0; k < sizeof(P); k++) intact &= guard[k] == 0xcd; Check(intact, "no write past the game's buffer");
        void* em = Call<void**>(fl, 4)[0]; Call<void>(em, 28, 0x10u, false);   // stop the emitter; everything must die out
        for (int i = 0; i < (int)((t.rate == 211 ? 3.5f : t.life) * 60) + 30; i++) { Call<void>(sc, Scene::Simulate, 1 / 60.f); Call<void>(sc, Scene::FlushStream); unsigned er; Call<bool>(sc, Scene::FetchResults, 1u, true, &er); }
        printf("  after stopping: %u particles\n", n); Check(n == 0, "particles die after the emitter stops");
        Call<void>(sc, Scene::ReleaseFluid, fl); Check(Call<unsigned>(sc, Scene::GetNbFluids) == 0, "fluid released");
    }
    // Moving objects: a thin jet along +z at a shape 1.2 m away. Nothing may get inside it; when the shape
    // moves aside or is released the jet must pass, and when it moves back the jet must be stopped again.
    for (unsigned type : {(unsigned)ST_SPHERE, (unsigned)ST_BOX, (unsigned)ST_CAPSULE, (unsigned)ST_CONVEX}) {
        const char* names[] = {"", "sphere", "box", "capsule", "", "convex"}; if (only != "all" && only != "moving" && only != names[type]) continue;
        printf("\nmoving %s\n", names[type]);
        ShapeDesc s(type); const float half = .4f;
        if (type == ST_SPHERE) s.f[0] = half; else if (type == ST_BOX) s.f[0] = s.f[1] = s.f[2] = half; else if (type == ST_CAPSULE) { s.f[0] = half; s.f[1] = 1; }
        else {
            float v[24]; for (int i = 0; i < 8; i++) { v[i * 3] = (i & 1) ? half : -half; v[i * 3 + 1] = (i & 2) ? half : -half; v[i * 3 + 2] = (i & 4) ? half : -half; }
            struct { unsigned nv, nt, ps, ts; const void *p, *t; unsigned flags; unsigned more[8]; } m = {8, 0, 12, 0, v, 0, 4};
            Stream st; const bool cooked = ((bool(__cdecl*)(const void*, void*))GetProcAddress(ck, "NxCookConvexMesh"))(&m, &st);
            void* mesh = cooked ? Call<void*>(sdk, Sdk::CreateConvexMesh, (const void*)&st) : 0; Check(mesh != 0, "convex mesh cooked"); if (!mesh) continue;
            s.p[0] = mesh;
        }
        struct Body { Pose massPose; float inertia[3], mass, lin[3], ang[3], wake, ld, ad, maxAng, ccd; unsigned flags; float sl, sa; unsigned iter; unsigned more[8]; } body; memset(&body, 0, sizeof body);
        body.massPose.id(); body.inertia[0] = body.inertia[1] = body.inertia[2] = 1; body.mass = 1; body.wake = .4f; body.ad = .05f; body.maxAng = body.sl = body.sa = -1; body.flags = 0x980; body.iter = 4;
        const ShapeDesc* l[] = {&s}; ActorDesc a(l, 1); a.v.body = &body; a.v.density = 0; a.v.pose[10] = 1; a.v.pose[11] = 1.2f;
        void* actor = Call<void*>(sc, Scene::CreateActor, (const void*)&a); Check(actor != 0, "moving actor created"); if (!actor) continue;
        EmitterDesc e; e.type = 2; e.dimX = e.dimY = .05f; e.velocity = 6; e.rate = 400; e.lifetime = 1; const float m[12] = {1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 1, 0}; memcpy(e.relPose.m, m, 48);
        FluidDesc f; f.maxParticles = 1000; f.restParticlesPerMeter = 10; f.kernelRadiusMultiplier = 1.8f; f.packetSizeMultiplier = 16; f.motionLimitMultiplier = 4; f.simulationMethod = 2;
        f.dynamicRestitution = .1f; f.flags |= FF_DISABLE_GRAVITY; f.emBegin = &e; f.emEnd = f.emCap = &e + 1;
        void* fl = Call<void*>(sc, Scene::CreateFluid, &f); Check(fl != 0, "fluid created"); if (!fl) continue;
        std::vector<P> buf(1000); unsigned n = 0; ParticleData w; w.maxParticles = 1000; w.numParticlesPtr = &n; w.pos = buf[0].p; w.vel = buf[0].v; w.life = &buf[0].life; w.density = &buf[0].density; w.posStride = w.velStride = w.lifeStride = w.densityStride = sizeof(P);
        Call<void>(fl, 43, 2u); Call<void>(fl, 30, 8u, true); Call<void>(fl, 10, &w);
        float x = 0; void* live = actor;
        auto run = [&](int count, float toX, int& inside, int& behind, int& fast) {
            inside = behind = fast = 0; const float from = x;
            for (int i = 0; i < count; i++) {
                if (live && i < 20 && toX != from) { x = from + (toX - from) * (i + 1) / 20; Pose q; q.id(); q.m[9] = x; q.m[10] = 1; q.m[11] = 1.2f; Call<void>(live, Actor::SetGlobalPose, (const Pose*)&q); }
                Call<void>(sc, Scene::Simulate, 1 / 60.f); Call<void>(sc, Scene::FlushStream); unsigned er; Call<bool>(sc, Scene::FetchResults, 1u, true, &er);
                if (i < count * 3 / 4) continue;  // until every particle from before the move (it takes 20 updates, they live 1 s) is gone
                for (unsigned k = 0; k < n; k++) { const float* p = buf[k].p, dx = p[0] - x, dy = p[1] - 1, dz = p[2] - 1.2f, r = half - .06f; const float* v = buf[k].v;
                    const float cy = type == ST_CAPSULE ? (dy > .5f ? dy - .5f : dy < -.5f ? dy + .5f : 0) : dy;
                    inside += type == ST_SPHERE || type == ST_CAPSULE ? dx * dx + cy * cy + dz * dz < r * r : fabsf(dx) < r && fabsf(dy) < r && fabsf(dz) < r;
                    behind += p[2] > 1.7f && fabsf(p[0]) < .15f && fabsf(p[1] - 1) < .15f; fast += v[0] * v[0] + v[1] * v[1] + v[2] * v[2] > 20 * 20; }
            }
        };
        int in, past, fast;
        run(120, 0, in, past, fast);   printf("  in the way : %d inside, %d past, %d fast\n", in, past, fast);   Check(n > 100 && in == 0 && past == 0, "the jet is stopped"); int flung = fast;
        run(120, 1.5f, in, past, fast); printf("  moved away : %d inside, %d past, %d fast\n", in, past, fast);  Check(in == 0 && past > 500, "the jet passes when the object moves away"); flung += fast;
        float back[12]; Call<void*>(actor, Actor::GetGlobalPose, (void*)back); Check(fabsf(back[9] - 1.5f) < .01f, "the game's object really moved");
        run(120, 0, in, past, fast);   printf("  moved back : %d inside, %d past, %d fast\n", in, past, fast);   Check(in == 0 && past == 0, "the jet is stopped again"); flung += fast; Check(!flung, "nothing is flung away");
        Call<void>(sc, Scene::ReleaseActor, actor); live = 0;
        run(120, 0, in, past, fast);   printf("  released   : %d past\n", past); Check(past > 500, "the jet passes when the object is gone");
        Call<void>(sc, Scene::ReleaseFluid, fl);
    }
    // A loose splinter in the effects scene: it must fall like one in free fall at every update rate.
    if (only == "all" || only == "splinter") {
        printf("\nsplinter\n");
        for (float dt : {.04f, 1 / 60.f, 1 / 120.f, 1 / 144.f}) for (int late = 0; late < 2; late++) {
            struct Body { Pose massPose; float inertia[3], mass, lin[3], ang[3], wake, ld, ad, maxAng, ccd; unsigned flags; float sl, sa; unsigned iter; unsigned more[8]; } body; memset(&body, 0, sizeof body);
            body.massPose.id(); body.inertia[0] = body.inertia[1] = body.inertia[2] = 1; body.mass = 1; body.wake = .4f; body.ad = .05f; body.maxAng = body.sl = body.sa = -1; body.flags = 0x900; body.iter = 4;
            ShapeDesc box(ST_BOX); box.f[0] = box.f[1] = box.f[2] = .05f; const ShapeDesc* l[] = {&box}; ActorDesc a(l, 1); a.v.body = &body; a.v.density = 0; a.v.pose[10] = 9; unsigned er;
            a.v.simType = 1;      // the game asks for these on the card
            if (late) Call<void>(sc, Scene::Simulate, dt);      // created while a step is running, as the game does
            void* actor = Call<void*>(sc, Scene::CreateActor, (const void*)&a);
            if (late) { Call<void>(sc, Scene::FlushStream); Call<bool>(sc, Scene::FetchResults, 1u, true, &er); }
            Check(a.v.simType == 1, "the description is left as it was"); Check(actor != 0, "splinter created"); if (!actor) continue;
            const int n = (int)(1 / dt + .5f); for (int i = 0; i < n; i++) { Call<void>(sc, Scene::Simulate, dt); Call<void>(sc, Scene::FlushStream); Call<bool>(sc, Scene::FetchResults, 1u, true, &er); }
            float pose[12]; Call<void*>(actor, Actor::GetGlobalPose, (void*)pose); printf("  %.0f a second%s: fell %.2f m in %.2f s\n", 1 / dt, late ? ", created during a step" : "", 9 - pose[10], n * dt);
            Check(9 - pose[10] > 4.5f && 9 - pose[10] < 4.9f * (1 + 2 * dt) * (1 + 2 * dt) + .3f, "it falls");   // one or two steps more if created during one
            Call<void>(sc, Scene::ReleaseActor, actor);
        }
    }
    // The jetpack smoke with the game's own values, straight down onto the floor and level against a box.
    if (only == "all" || only == "rolling") {
        printf("\nrolling smoke\n");
        for (int c = 0; c < 3; c++) {
            const float h = c == 0 ? 1.3f : c == 1 ? 4.f : 2.f; void* wall = 0;
            ShapeDesc box(ST_BOX); box.f[0] = box.f[1] = 2; box.f[2] = .2f;
            struct Body { Pose massPose; float inertia[3], mass, lin[3], ang[3], wake, ld, ad, maxAng, ccd; unsigned flags; float sl, sa; unsigned iter; unsigned more[8]; } body; memset(&body, 0, sizeof body);
            body.massPose.id(); body.inertia[0] = body.inertia[1] = body.inertia[2] = 1; body.mass = 1; body.wake = .4f; body.ad = .05f; body.maxAng = body.sl = body.sa = -1; body.flags = 0x980; body.iter = 4;
            if (c == 2) { const ShapeDesc* l[] = {&box}; ActorDesc a(l, 1); a.v.body = &body; a.v.density = 0; a.v.pose[10] = 2; a.v.pose[11] = 2.2f; wall = Call<void*>(sc, Scene::CreateActor, (const void*)&a); Check(wall != 0, "wall created"); }
            EmitterDesc e; e.type = 2; e.dimX = e.dimY = .05f; e.randomPos[0] = e.randomPos[1] = .1f; e.randomAngle = .1f; e.velocity = 5; e.rate = 211; e.lifetime = 1;
            const float down[12] = {1, 0, 0, 0, 0, -1, 0, 1, 0, 0, h, 0}, level[12] = {1, 0, 0, 0, 1, 0, 0, 0, 1, 0, h, 0}; memcpy(e.relPose.m, c == 2 ? level : down, 48);
            FluidDesc f; f.maxParticles = 5000; f.restParticlesPerMeter = 25; f.restDensity = 2000; f.kernelRadiusMultiplier = 1.8f; f.motionLimitMultiplier = 5.5f; f.packetSizeMultiplier = 16;
            f.stiffness = 200; f.viscosity = 22; f.staticRestitution = .1f; f.staticAdhesion = 0; f.simulationMethod = 4; f.emBegin = &e; f.emEnd = f.emCap = &e + 1;
            void* fl = Call<void*>(sc, Scene::CreateFluid, &f); Check(fl != 0, "fluid created"); if (!fl) break;
            std::vector<P> buf(5000); unsigned n = 0; ParticleData w; w.maxParticles = 5000; w.numParticlesPtr = &n; w.pos = buf[0].p; w.vel = buf[0].v; w.life = &buf[0].life; w.density = &buf[0].density; w.posStride = w.velStride = w.lifeStride = w.densityStride = sizeof(P);
            Call<void>(fl, 43, 2u); Call<void>(fl, 30, 8u, true); Call<void>(fl, 10, &w);
            for (int i = 0; i < 330; i++) { Call<void>(sc, Scene::Simulate, 1 / 90.f); Call<void>(sc, Scene::FlushStream); unsigned er; Call<bool>(sc, Scene::FetchResults, 1u, true, &er); }
            std::vector<float> r; float lo = 1e9f, hi = -1e9f; int through = 0; double speed = 0; std::vector<float> air;
            for (unsigned k = 0; k < n; k++) { const float* q = buf[k].p; lo = std::min(lo, q[1]); hi = std::max(hi, q[1]); if (c < 2 ? q[1] < .5f : q[2] > 1) { r.push_back(c < 2 ? sqrtf(q[0] * q[0] + q[2] * q[2]) : fabsf(q[0])); speed += sqrtf(buf[k].v[0] * buf[k].v[0] + buf[k].v[2] * buf[k].v[2]); } if (c == 1 && q[1] > 1.5f && q[1] < 2.5f) air.push_back(sqrtf(q[0] * q[0] + q[2] * q[2])); through += c == 2 && fabsf(q[0]) < 1.8f && q[1] > .2f && q[1] < 3.8f && q[2] > 2.1f && q[2] < 2.35f; }
            std::sort(r.begin(), r.end()); printf("  %-14s: %u particles, %u near it, spread half %.2f m, 90%% %.2f m, sideways %.2f m/s, height %.2f .. %.2f, %d inside, trail 90%% %.2f m\n", c == 0 ? "floor at 1.3 m" : c == 1 ? "floor at 4 m" : "box at 2 m", n, (unsigned)r.size(), r.empty() ? 0 : r[r.size() / 2], r.empty() ? 0 : r[r.size() * 9 / 10], r.empty() ? 0 : speed / r.size(), lo, hi, through, (std::sort(air.begin(), air.end()), air.empty() ? 0 : air[air.size() * 9 / 10]));
            Check(lo > -.05f && through == 0, "nothing passes through"); Check(n > 200 && n < 222, "it lives one second, as in the effect file"); if (c < 2) Check(!r.empty() && r[r.size() * 9 / 10] < 1, "it fades where it lands"); if (c == 1) Check(!air.empty() && air[air.size() * 9 / 10] < .4f, "the trail in the air stays narrow"); Call<void>(sc, Scene::ReleaseFluid, fl); if (wall) Call<void>(sc, Scene::ReleaseActor, wall);
        }
    }
    // The flamethrower's flame, straight at a wall 3 m away. How far it comes back is in the detailed log.
    if (only == "all" || only == "flamewall") {
        for (int still = 0; still < 3; still++) {
            printf("\nflame at a %s\n", still == 2 ? "distance, nothing in the way" : still ? "floor" : "loose wall");
            struct Body { Pose massPose; float inertia[3], mass, lin[3], ang[3], wake, ld, ad, maxAng, ccd; unsigned flags; float sl, sa; unsigned iter; unsigned more[8]; } body; memset(&body, 0, sizeof body);
            body.massPose.id(); body.inertia[0] = body.inertia[1] = body.inertia[2] = 1; body.mass = 1; body.wake = .4f; body.ad = .05f; body.maxAng = body.sl = body.sa = -1; body.flags = 0x980; body.iter = 4;
            ShapeDesc box(ST_BOX); box.f[0] = box.f[1] = 6; box.f[2] = .2f; const ShapeDesc* l[] = {&box}; ActorDesc a(l, 1); a.v.body = &body; a.v.density = 0; a.v.pose[10] = 2; a.v.pose[11] = 3.2f;
            void* wall = still ? 0 : Call<void*>(sc, Scene::CreateActor, (const void*)&a); Check(still || wall, "wall created");
            EmitterDesc e; e.type = 2; e.dimX = e.dimY = .05f; e.randomPos[0] = e.randomPos[1] = .1f; e.randomAngle = .1f; e.velocity = 20; e.rate = 444; e.lifetime = 1.5f; const float m[12] = {1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 1.5f, 0}, down[12] = {1, 0, 0, 0, 0, -1, 0, 1, 0, 0, 3, 0}; memcpy(e.relPose.m, still == 1 ? down : m, 48);
            FluidDesc f; f.maxParticles = 5000; f.restParticlesPerMeter = 25; f.restDensity = 2000; f.kernelRadiusMultiplier = 1.8f; f.motionLimitMultiplier = 5.5f; f.packetSizeMultiplier = 16;
            f.stiffness = 20; f.viscosity = 22; f.externalAcceleration[1] = 10; f.staticRestitution = .1f; f.staticAdhesion = 0; f.simulationMethod = 4; f.emBegin = &e; f.emEnd = f.emCap = &e + 1;
            void* fl = Call<void*>(sc, Scene::CreateFluid, &f); Check(fl != 0, "fluid created"); if (!fl) break;
            std::vector<P> buf(5000); unsigned n = 0; ParticleData w; w.maxParticles = 5000; w.numParticlesPtr = &n; w.pos = buf[0].p; w.vel = buf[0].v; w.life = &buf[0].life; w.density = &buf[0].density; w.posStride = w.velStride = w.lifeStride = w.densityStride = sizeof(P);
            Call<void>(fl, 43, 2u); Call<void>(fl, 30, 8u, true); Call<void>(fl, 10, &w);
            for (int i = 0; i < 270; i++) { if (i == 269) Sleep(520); Call<void>(sc, Scene::Simulate, 1 / 90.f); Call<void>(sc, Scene::FlushStream); unsigned er; Call<bool>(sc, Scene::FetchResults, 1u, true, &er); }
            if (still == 2) {                                 // like the bodies of the game's own jet: after half a second 5 m ahead and 0.6 m lower
                float ahead = 0, side = 0, drop = 0; int k5 = 0; for (unsigned k = 0; k < n; k++) if (fabsf(buf[k].life - 1) < .05f) { ahead += buf[k].p[2]; side = std::max(side, fabsf(buf[k].p[0])); drop += 1.5f - buf[k].p[1]; k5++; }
                if (k5) { ahead /= k5; drop /= k5; } printf("  %u particles, after 0.5 s: %.2f m ahead, %.2f m lower, at most %.2f m to the side\n", n, ahead, drop, side);
                Check(k5 > 20 && ahead > 4.7f && ahead < 5.3f && drop > .35f && drop < .7f && side < .6f, "it stays in the game's own jet"); Call<void>(sc, Scene::ReleaseFluid, fl); continue;
            }
            int through = 0; for (unsigned k = 0; k < n; k++) through += still ? buf[k].p[1] < -.05f : buf[k].p[2] > 3.05f && fabsf(buf[k].p[0]) < 5.5f;
            printf("  %u particles, %d through the wall\n", n, through); Check(n > 400 && !through, "the wall stops the flame");
            std::vector<float> v; for (unsigned k = 0; k < n; k++) if (buf[k].life < .8f /* .6 s old, all have arrived */) { const float* q = buf[k].v; v.push_back(sqrtf(q[0] * q[0] + q[1] * q[1] + q[2] * q[2])); }
            std::sort(v.begin(), v.end()); printf("  after the wall: half %.1f m/s, 90%% %.1f m/s\n", v[v.size() / 2], v[v.size() * 9 / 10]); Check(v[v.size() * 9 / 10] < 5, "it does not fly back");
            // The splash, at the end of its visible life (.4 s after the hit): how far from its middle, along the surface.
            const float hit = still ? .29f : .3f; const int u = 0, w2 = still ? 2 : 1; float c[2] = {0, 0}; std::vector<const float*> late; for (unsigned k = 0; k < n; k++) { const float age = 1.5f - buf[k].life; if (age > hit + .3f && age < hit + .4f) { late.push_back(buf[k].p); c[0] += buf[k].p[u]; c[1] += buf[k].p[w2]; } }
            std::vector<float> r; for (const float* q : late) r.push_back(hypotf(q[u] - c[0] / late.size(), q[w2] - c[1] / late.size())); std::sort(r.begin(), r.end());
            Check(r.size() > 10, "the splash has particles"); if (r.size() > 10) { printf("  splash: %u particles, half within %.2f m, 90%% within %.2f m, farthest %.2f m\n", (unsigned)r.size(), r[r.size() / 2], r[r.size() * 9 / 10], r.back()); Check(r[r.size() / 2] > .4f && r[r.size() * 9 / 10] < 1.3f, "it fans out, but not far"); }
            Call<void>(sc, Scene::ReleaseFluid, fl); if (wall) Call<void>(sc, Scene::ReleaseActor, wall);
        }
    }
    // The restaurant's water column with free space around it: how fast it comes down. WATERCOL = drops per metre, rate, most
    // drops, motion limit, viscosity, stiffness, damping, half height, centre height, speed, spread angle, extra pull, updates a second, half width.
    if (only == "all" || only == "column") {
        float v[14] = {18, 5000, 1550, 1.5f, .01f, 1, 0, 1.2f, 2.4f, 2, 1.4f, 0, 120, .16f}; char text[200];
        if (GetEnvironmentVariableA("WATERCOL", text, 200)) sscanf(text, "%f,%f,%f,%f,%f,%f,%f,%f,%f,%f,%f,%f,%f,%f", v, v + 1, v + 2, v + 3, v + 4, v + 5, v + 6, v + 7, v + 8, v + 9, v + 10, v + 11, v + 12, v + 13);
        EmitterDesc e; e.type = 2; e.dimX = .1f; e.dimY = .01f; e.randomPos[0] = e.randomPos[1] = v[13]; e.randomPos[2] = v[7]; e.randomAngle = v[10]; e.velocity = v[9]; e.rate = v[1]; e.lifetime = 3.4f;
        const float m[12] = {1, 0, 0, 0, 0, -1, 0, 1, 0, 0, v[8], 0}; memcpy(e.relPose.m, m, 48);      // straight down
        const unsigned most = (unsigned)v[2]; FluidDesc f; f.maxParticles = most; f.restParticlesPerMeter = v[0]; f.restDensity = 1000; f.kernelRadiusMultiplier = 1.8f; f.motionLimitMultiplier = v[3]; f.packetSizeMultiplier = 16;
        f.stiffness = v[5]; f.viscosity = v[4]; f.damping = v[6]; f.externalAcceleration[1] = v[11]; f.staticRestitution = f.staticAdhesion = .01f; f.simulationMethod = 4; f.emBegin = &e; f.emEnd = f.emCap = &e + 1;
        void* fl = Call<void*>(sc, Scene::CreateFluid, &f); printf("\nwater column\n"); Check(fl != 0, "fluid created");
        if (fl) {
            std::vector<P> buf(most); unsigned n = 0; ParticleData w; w.maxParticles = most; w.numParticlesPtr = &n; w.pos = buf[0].p; w.vel = buf[0].v; w.life = &buf[0].life; w.density = &buf[0].density; w.posStride = w.velStride = w.lifeStride = w.densityStride = sizeof(P);
            Call<void>(fl, 43, 2u); Call<void>(fl, 30, 8u, true); Call<void>(fl, 10, &w); float down = 9, wide = 0;
            for (int i = 1; i <= (int)(2 * v[12]); i++) {
                Call<void>(sc, Scene::Simulate, 1 / v[12]); Call<void>(sc, Scene::FlushStream); unsigned er; Call<bool>(sc, Scene::FetchResults, 1u, true, &er);
                std::vector<float> h, side; float fastest = 0; for (unsigned k = 0; k < n; k++) { h.push_back(buf[k].p[1]); side.push_back(sqrtf(buf[k].p[0] * buf[k].p[0] + buf[k].p[2] * buf[k].p[2])); fastest = std::max(fastest, -buf[k].v[1]); } std::sort(h.begin(), h.end());
                if (h.empty()) continue; const float t = i / v[12]; std::sort(side.begin(), side.end()); const float s50 = side[side.size() / 2], s90 = side[side.size() * 9 / 10]; if (t < .3f) wide = s90; if (h[h.size() * 95 / 100] < .5f && down == 9) down = t;
                if (i % (int)(v[12] / 10) == 0 && t < 1.65f) printf("  %.1f s: %4u drops, half below %.2f m, 95%% below %.2f m, highest %.2f m, fastest %.1f m/s down, sideways half %.2f m, 90%% %.2f m\n", t, n, h[h.size() / 2], h[h.size() * 95 / 100], h.back(), fastest, s50, s90);
            }
            printf("  down after %.2f s\n", down); Check(down < 1.2f, "the water comes down"); Check(wide < .8f, "it falls as one column"); Call<void>(sc, Scene::ReleaseFluid, fl);
        }
    }
    // The same jet at the game's old update rate, at 60 and 144 a second, and with uneven frames: it must look the same.
    if (only == "all" || only == "rates") {
        float ref[3] = {0, 0, 0}; unsigned refN = 0; printf("\nrates\n");
        for (int r = 0; r < 4; r++) {
            const char* names[] = {"25 a second", "60 a second", "144 a second", "uneven"}; const float dts[] = {.04f, 1 / 60.f, 1 / 144.f, 0};
            EmitterDesc e; e.type = 2; e.dimX = e.dimY = .1f; e.velocity = 5; e.rate = 800; e.lifetime = 1.5f; e.randomAngle = .2f; const float m[12] = {1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 1.5f, 0}; memcpy(e.relPose.m, m, 48);
            FluidDesc f; f.maxParticles = 2000; f.restParticlesPerMeter = 10; f.kernelRadiusMultiplier = 1.8f; f.packetSizeMultiplier = 8; f.motionLimitMultiplier = 2; f.emBegin = &e; f.emEnd = f.emCap = &e + 1;
            void* fl = Call<void*>(sc, Scene::CreateFluid, &f); Check(fl != 0, "fluid created"); if (!fl) break;
            std::vector<P> buf(2000); unsigned n = 0; ParticleData w; w.maxParticles = 2000; w.numParticlesPtr = &n; w.pos = buf[0].p; w.vel = buf[0].v; w.life = &buf[0].life; w.density = &buf[0].density; w.posStride = w.velStride = w.lifeStride = w.densityStride = sizeof(P);
            Call<void>(fl, 43, 2u); Call<void>(fl, 30, 8u, true); Call<void>(fl, 10, &w);
            double t = 0, sum[3] = {0, 0, 0}, moved = 0, cost = 0; unsigned samples = 0, still = 0, seen = 0, calls = 0; unsigned rnd = 1;
            while (t < 5) {
                float dt = dts[r]; if (!dt) { rnd = rnd * 1103515245 + 12345; dt = .006f + ((rnd >> 16) % 1000) * .00002f; }
                const std::vector<P> old = buf; const double c = Now(); Call<void>(sc, Scene::Simulate, dt); Call<void>(sc, Scene::FlushStream); unsigned er; Call<bool>(sc, Scene::FetchResults, 1u, true, &er); cost += Now() - c; calls++; t += dt;
                if (t < 2.5) continue;
                seen++; unsigned same = 0; for (unsigned k = 0; k < n; k++) same += !memcmp(old[k].p, buf[k].p, 12); still += same > n / 2; samples++; double a[3] = {0, 0, 0}; for (unsigned k = 0; k < n; k++) { a[0] += buf[k].p[1]; a[1] += buf[k].p[2]; a[2] += sqrtf(buf[k].v[0] * buf[k].v[0] + buf[k].v[1] * buf[k].v[1] + buf[k].v[2] * buf[k].v[2]); }
                for (int k = 0; k < 3; k++) sum[k] += n ? a[k] / n : 0; moved += n;
            }
            const float avg[3] = {(float)(sum[0] / samples), (float)(sum[1] / samples), (float)(sum[2] / samples)}; const unsigned count = (unsigned)(moved / samples);
            printf("  %-12s: %4u particles, mean height %.2f m, mean distance %.2f m, mean speed %.2f m/s, %u of %u updates without movement, %.2f ms each\n", names[r], count, avg[0], avg[1], avg[2], still, seen, cost / calls);
            if (!r) { memcpy(ref, avg, sizeof ref); refN = count; }
            else Check(abs((int)count - (int)refN) < (int)refN / 20 && fabsf(avg[0] - ref[0]) < .15f && fabsf(avg[1] - ref[1]) < .3f && fabsf(avg[2] - ref[2]) < .5f, "behaves like the game's own rate");
            Check(!still, "moves on every update"); Call<void>(sc, Scene::ReleaseFluid, fl);
        }
    }
    // Cost of a full level: 300 boxes and capsules, first standing still, then all moving on every step.
    if (only == "all" || only == "crowd") {
        printf("\ncrowd\n"); std::vector<void*> crowd;
        struct Body { Pose massPose; float inertia[3], mass, more1[10]; float ccd; unsigned flags; float sl, sa; unsigned iter; unsigned more[8]; };
        for (int i = 0; i < 300; i++) {
            Body body; memset(&body, 0, sizeof body); body.massPose.id(); body.inertia[0] = body.inertia[1] = body.inertia[2] = 1; body.mass = 1; body.more1[6] = .4f; body.more1[8] = .05f; body.more1[9] = body.sl = body.sa = -1; body.flags = 0x980; body.iter = 4;
            ShapeDesc s(i % 10 ? ST_BOX : ST_CAPSULE); s.f[0] = s.f[1] = s.f[2] = .4f; const ShapeDesc* l[] = {&s}; ActorDesc a(l, 1); a.v.body = &body; a.v.density = 0;
            a.v.pose[9] = (float)(i % 20) * 2 - 20; a.v.pose[10] = .5f; a.v.pose[11] = (float)(i / 20) * 2 + 1; if (void* x = Call<void*>(sc, Scene::CreateActor, (const void*)&a)) crowd.push_back(x);
        }
        Check(crowd.size() == 300, "300 moving actors created");
        EmitterDesc e; e.type = 2; e.dimX = e.dimY = .1f; e.velocity = 5; e.rate = 1000; e.lifetime = 2; e.randomAngle = .5f; const float m[12] = {1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 1.5f, 0}; memcpy(e.relPose.m, m, 48);
        FluidDesc f; f.maxParticles = 2000; f.restParticlesPerMeter = 10; f.kernelRadiusMultiplier = 1.8f; f.packetSizeMultiplier = 8; f.motionLimitMultiplier = 2; f.emBegin = &e; f.emEnd = f.emCap = &e + 1;
        void* fl = Call<void*>(sc, Scene::CreateFluid, &f); Check(fl != 0, "fluid created");
        std::vector<P> buf(2000); unsigned n = 0; ParticleData w; w.maxParticles = 2000; w.numParticlesPtr = &n; w.pos = buf[0].p; w.vel = buf[0].v; w.life = &buf[0].life; w.density = &buf[0].density; w.posStride = w.velStride = w.lifeStride = w.densityStride = sizeof(P);
        if (fl) {
            Call<void>(fl, 43, 2u); Call<void>(fl, 30, 8u, true); Call<void>(fl, 10, &w); double avg[2] = {0, 0}, first = 0;
            for (int part = 0; part < 2; part++) { double worst = 0;
                for (int i = 0; i < 360; i++) {
                    if (part) for (size_t k = 0; k < crowd.size(); k++) { Pose q; q.id(); q.m[9] = (float)(k % 20) * 2 - 20 + sinf(i * .05f) * .5f; q.m[10] = .5f; q.m[11] = (float)(k / 20) * 2 + 1; Call<void>(crowd[k], Actor::SetGlobalPose, (const Pose*)&q); }
                    const double t = Now(); Call<void>(sc, Scene::Simulate, 1 / 60.f); Call<void>(sc, Scene::FlushStream); unsigned er; Call<bool>(sc, Scene::FetchResults, 1u, true, &er);
                    const double ms = Now() - t; if (!part && !i) first = ms; if (i >= 120) { avg[part] += ms / 240; if (ms > worst) worst = ms; }
                }
                printf("  %s: %.2f ms/step, %.2f worst, %u particles\n", part ? "all moving    " : "standing still", avg[part], worst, n);
            }
            printf("  first step, which copies all of them: %.1f ms\n", first); Check(n > 500, "particles appear"); Check(avg[1] < 8, "300 moving objects fit in half a frame");
            Call<void>(sc, Scene::ReleaseFluid, fl);
        }
        for (void* x : crowd) Call<void>(sc, Scene::ReleaseActor, x);
    }
    if (floor) Call<void>(sc, Scene::ReleaseActor, floor);
    Call<void>(sdk, Sdk::ReleaseScene, sc); Call<void>(sdk, Sdk::ReleaseScene, mainScene);
    ((void(__cdecl*)(void*))GetProcAddress(ld, "NxReleasePhysicsSDK"))(sdk);
    Check(g_out.errors == 0, "no PhysX 2.5.2 errors"); printf("%s: %d failed\n", mode.c_str(), g_fail); return g_fail;
}
