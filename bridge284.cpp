// PhysX 2.8.4 side: runs the game's fluids on the GPU (CUDA), or on the CPU when
// the GPU is not available. Based on the bridge from the CellFactor and Bet on
// Soldier fixes. Only this file includes PhysX headers.
#define NOMINMAX
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <map>
#include <mutex>
#include <string>
#include <vector>
#include "NxPhysics.h"
#include "NxCooking.h"
#include "NxStream.h"
#include "bridge284.h"

typedef HMODULE (__cdecl* GetUpdatedModuleFn)(const char* dll, const char* guid);
typedef NxPhysicsSDK* (__cdecl* CreateSdkFn)(NxU32, NxUserAllocator*, NxUserOutputStream*, const NxPhysicsSDKDesc&, NxSDKCreateError*);
typedef bool (__cdecl* CookInitFn)(NxUserAllocator*, NxUserOutputStream*);
typedef bool (__cdecl* CookTriFn)(const NxTriangleMeshDesc&, NxStream&);
typedef bool (__cdecl* CookConvexFn)(const NxConvexMeshDesc&, NxStream&);

static BridgeLogFn g_log;
static NxPhysicsSDK* g_sdk;
static CookTriFn g_cookTri;
static CookConvexFn g_cookConvex;
static int g_mode = -1;

// Passes PhysX messages to the log, each different text at most three times.
class Output : public NxUserOutputStream {
    std::mutex lock; std::map<std::string, int> seen;
    void Say(const char* kind, int code, const char* text) {
        std::lock_guard<std::mutex> l(lock);
        if (seen.size() > 200) return;
        const int n = ++seen[text];
        if (n <= 3) g_log("  [2.8.4 %s %d] %s%s", kind, code, text, n == 3 ? " (not repeated from here on)" : "");
    }
    void reportError(NxErrorCode code, const char* text, const char*, int) override { Say("message", (int)code, text); }
    NxAssertResponse reportAssertViolation(const char* text, const char*, int line) override { Say("assert", line, text); return NX_AR_CONTINUE; }
    void print(const char* text) override { Say("print", 0, text); }
};
static Output g_out;

class MemStream : public NxStream {
public:
    std::vector<NxU8> data; mutable size_t at = 0;
    NxU8 readByte() const override { NxU8 v; readBuffer(&v, 1); return v; }
    NxU16 readWord() const override { NxU16 v; readBuffer(&v, 2); return v; }
    NxU32 readDword() const override { NxU32 v; readBuffer(&v, 4); return v; }
    float readFloat() const override { float v; readBuffer(&v, 4); return v; }
    double readDouble() const override { double v; readBuffer(&v, 8); return v; }
    void readBuffer(void* b, NxU32 n) const override { if (at + n <= data.size()) memcpy(b, data.data() + at, n); else memset(b, 0, n); at += n; }
    NxStream& storeByte(NxU8 v) override { return storeBuffer(&v, 1); }
    NxStream& storeWord(NxU16 v) override { return storeBuffer(&v, 2); }
    NxStream& storeDword(NxU32 v) override { return storeBuffer(&v, 4); }
    NxStream& storeFloat(NxReal v) override { return storeBuffer(&v, 4); }
    NxStream& storeDouble(NxF64 v) override { return storeBuffer(&v, 8); }
    NxStream& storeBuffer(const void* b, NxU32 n) override { const NxU8* p = (const NxU8*)b; data.insert(data.end(), p, p + n); return *this; }
};

struct TwinScene { NxScene* s; bool simulating; };
struct TwinFluid { NxFluid* f; TwinScene* scene; BrFluid last; std::vector<BrEmitter> em; std::vector<NxFluidEmitter*> native; };

static NxMat34 Pose(const float* p) { NxMat34 m; m.M.setRowMajor(p); m.t = NxVec3(p[9], p[10], p[11]); return m; }
static NxVec3 V(const float* p) { return NxVec3(p[0], p[1], p[2]); }
static void Wait(TwinScene* t) { if (t->simulating) { t->s->fetchResults(NX_RIGID_BODY_FINISHED, true); t->simulating = false; } }

// ---------------------------------------------------------------- SDK
static NxPhysicsSDK* CreateSdk(CreateSdkFn create, bool gpu) {
    NxPhysicsSDKDesc desc;
    if (gpu) {
        desc.flags &= ~NX_SDKF_NO_HARDWARE;
        // MB, powers of two. 64/16 ran out with twelve fluids in a real level (84,000 collision triangles).
        desc.gpuHeapSize = 256;
        desc.meshCacheSize = 64;
    }
    NxSDKCreateError error = NXCE_NO_ERROR;
    NxPhysicsSDK* sdk = create(NX_PHYSICS_SDK_VERSION, nullptr, &g_out, desc, &error);
    g_log("bridge: 2.8.4 SDK (%s) %p, error %d", gpu ? "GPU" : "CPU", sdk, (int)error);
    return sdk;
}

int Bridge_Init(BridgeLogFn log, bool allowGpu) {
    if (g_mode >= 0) return g_mode;
    g_log = log; g_mode = BRIDGE_NONE;
    char root[MAX_PATH] = "C:\\Program Files (x86)", path[MAX_PATH];
    GetEnvironmentVariableA("ProgramFiles(x86)", root, MAX_PATH);
    // NVIDIA's PhysXLoader.dll finds its other files through the registry value "PhysXCore Path", which
    // old AGEIA installers (such as the one that comes with this game) point at their own folder. It then
    // reports that PhysX is not installed. So ask the update loader for the core directly, by the GUID
    // that NVIDIA's PhysX system software registers for 2.8.4.
    _snprintf_s(path, _TRUNCATE, "%s\\NVIDIA Corporation\\PhysX\\Common\\PhysXUpdateLoader.dll", root);
    HMODULE updater = LoadLibraryExA(path, nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!updater) log("bridge: %s is missing or unusable (error %lu)", path, GetLastError());
    GetUpdatedModuleFn get = updater ? (GetUpdatedModuleFn)GetProcAddress(updater, "GetUpdatedModule") : nullptr;
    HMODULE core = get ? get("PhysXCore.dll", "B1BD90FB-BC49-428a-8FF1-549B931E903E") : nullptr;
    CreateSdkFn create = core ? (CreateSdkFn)GetProcAddress(core, "NpCreatePhysicsSDK") : nullptr;
    if (!create) { log("bridge: the PhysX 2.8.4 core is not available; install NVIDIA's PhysX system software"); return g_mode; }
    GetModuleFileNameA(core, path, MAX_PATH); log("bridge: core %s", path);

    bool gpu = false;
    if (allowGpu && (g_sdk = CreateSdk(create, true)) != nullptr) {
        gpu = g_sdk->getHWVersion() != NX_HW_VERSION_NONE;
        if (!gpu) log("bridge: no GPU PhysX (see 'Set PhysX configuration' in the NVIDIA control panel)");
    }
    if (!g_sdk) g_sdk = CreateSdk(create, false);
    if (!g_sdk) return g_mode;

    _snprintf_s(path, _TRUNCATE, "%s\\NVIDIA Corporation\\PhysX\\Engine\\v2.8.3\\PhysXCooking.dll", root);
    HMODULE cooking = LoadLibraryExA(path, nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    CookInitFn init = cooking ? (CookInitFn)GetProcAddress(cooking, "NxInitCooking") : nullptr;
    g_cookTri = cooking ? (CookTriFn)GetProcAddress(cooking, "NxCookTriangleMesh") : nullptr;
    g_cookConvex = cooking ? (CookConvexFn)GetProcAddress(cooking, "NxCookConvexMesh") : nullptr;
    if (!init || !g_cookTri || !g_cookConvex || !init(nullptr, &g_out)) { log("bridge: %s is missing or unusable", path); return g_mode; }

    g_mode = gpu ? BRIDGE_GPU : BRIDGE_CPU;
    return g_mode;
}

// ---------------------------------------------------------------- scene
void* Bridge_CreateScene(const float* gravity) {
    if (!g_sdk) return nullptr;
    NxSceneDesc desc; desc.gravity = V(gravity); desc.simType = NX_SIMULATION_SW;
    desc.flags |= NX_SF_SIMULATE_SEPARATE_THREAD;
    NxScene* s = g_sdk->createScene(desc);
    g_log("bridge: fluid scene %p", s);
    if (!s) return nullptr;
    TwinScene* t = new TwinScene(); t->s = s; t->simulating = false;
    return t;
}
void Bridge_ReleaseScene(void* p) { TwinScene* t = (TwinScene*)p; if (!t) return; Wait(t); g_sdk->releaseScene(*t->s); delete t; }
void Bridge_SetTiming(void* p, float ts, unsigned iter, unsigned method) { TwinScene* t = (TwinScene*)p; Wait(t); t->s->setTiming(ts, iter, (NxTimeStepMethod)method); }
void Bridge_SetGroupCollision(void* p, unsigned a, unsigned b, bool on) { TwinScene* t = (TwinScene*)p; Wait(t); t->s->setGroupCollisionFlag((NxCollisionGroup)a, (NxCollisionGroup)b, on); }
void Bridge_SetGravity(void* p, const float* g) { TwinScene* t = (TwinScene*)p; Wait(t); t->s->setGravity(V(g)); }

void* Bridge_CreateStatic(void* p, const float* verts, unsigned nv, const unsigned* tris, unsigned nt, unsigned group) {
    TwinScene* t = (TwinScene*)p; Wait(t);
    NxTriangleMeshDesc md; md.numVertices = nv; md.points = verts; md.pointStrideBytes = 12;
    md.numTriangles = nt; md.triangles = tris; md.triangleStrideBytes = 12;
    MemStream stream;
    NxTriangleMesh* mesh = g_cookTri(md, stream) ? g_sdk->createTriangleMesh(stream) : nullptr;
    if (!mesh) return nullptr;
    NxTriangleMeshShapeDesc sd; sd.meshData = mesh; sd.group = (NxCollisionGroup)group;
    NxActorDesc ad; ad.shapes.pushBack(&sd);
    NxActor* a = t->s->createActor(ad);
    if (a) a->userData = mesh; else g_sdk->releaseTriangleMesh(*mesh);
    return a;
}
void Bridge_ReleaseStatic(void* p, void* actor) {
    TwinScene* t = (TwinScene*)p; if (!actor) return; Wait(t);
    NxActor* a = (NxActor*)actor; NxTriangleMesh* mesh = (NxTriangleMesh*)a->userData;
    t->s->releaseActor(*a);
    if (mesh) g_sdk->releaseTriangleMesh(*mesh);
}

// ---------------------------------------------------------------- moving objects
struct TwinMover { NxActor* a; std::vector<NxConvexMesh*> meshes; };

void* Bridge_CreateMover(void* p, const float* pose, const BrShape* sh, unsigned n) {
    TwinScene* t = (TwinScene*)p; Wait(t);
    std::vector<NxSphereShapeDesc> sph(n); std::vector<NxBoxShapeDesc> box(n); std::vector<NxCapsuleShapeDesc> cap(n); std::vector<NxConvexShapeDesc> cvx(n);
    TwinMover* m = new TwinMover(); NxActorDesc ad; NxBodyDesc body;
    for (unsigned i = 0; i < n; i++) {
        const BrShape& s = sh[i]; NxShapeDesc* d = nullptr;
        if (s.type == BR_SPHERE) { sph[i].radius = s.dims[0]; d = &sph[i]; }
        else if (s.type == BR_BOX) { box[i].dimensions = V(s.dims); d = &box[i]; }
        else if (s.type == BR_CAPSULE) { cap[i].radius = s.dims[0]; cap[i].height = s.dims[1]; d = &cap[i]; }
        else if (s.type == BR_CONVEX) {
            NxConvexMeshDesc cd; cd.numVertices = s.nv; cd.points = s.verts; cd.pointStrideBytes = 12; cd.flags = NX_CF_COMPUTE_CONVEX;
            MemStream stream; NxConvexMesh* mesh = g_cookConvex(cd, stream) ? g_sdk->createConvexMesh(stream) : nullptr;
            if (mesh) { m->meshes.push_back(mesh); cvx[i].meshData = mesh; d = &cvx[i]; }
        }
        if (!d) continue;
        d->localPose = Pose(s.pose); d->group = (NxCollisionGroup)s.group; ad.shapes.pushBack(d);
    }
    body.flags |= NX_BF_KINEMATIC; body.mass = 1; body.massSpaceInertia = NxVec3(1, 1, 1);
    ad.body = &body; ad.density = 0; ad.globalPose = Pose(pose);
    m->a = ad.shapes.size() ? t->s->createActor(ad) : nullptr;
    if (m->a) return m;
    for (NxConvexMesh* x : m->meshes) g_sdk->releaseConvexMesh(*x);
    delete m; return nullptr;
}
void Bridge_MoveMover(void* p, void* mover, const float* pose, bool teleport) {
    Wait((TwinScene*)p); NxActor* a = ((TwinMover*)mover)->a;
    if (teleport) a->setGlobalPose(Pose(pose)); else a->moveGlobalPose(Pose(pose));
}
void Bridge_ReleaseMover(void* p, void* mover) {
    TwinScene* t = (TwinScene*)p; TwinMover* m = (TwinMover*)mover; if (!m) return; Wait(t);
    t->s->releaseActor(*m->a);
    for (NxConvexMesh* x : m->meshes) g_sdk->releaseConvexMesh(*x);
    delete m;
}

// ---------------------------------------------------------------- fluids
static void EmitterDesc(NxFluidEmitterDesc& d, const BrEmitter& e) {
    d.relPose = Pose(e.pose); d.frameShape = nullptr;
    d.type = e.type; d.shape = e.shape; d.maxParticles = e.maxParticles; d.flags = e.flags;
    d.dimensionX = e.dimX; d.dimensionY = e.dimY; d.randomPos = V(e.randomPos); d.randomAngle = e.randomAngle;
    d.fluidVelocityMagnitude = e.velocity; d.rate = e.rate; d.particleLifetime = e.lifetime;
}

void* Bridge_CreateFluid(void* p, const BrFluid& f, const BrEmitter* e, unsigned ne, bool gpu) {
    TwinScene* t = (TwinScene*)p; if (!t) return nullptr; Wait(t);
    NxFluidDesc d;
    d.maxParticles = f.maxParticles; d.packetSizeMultiplier = f.packetSizeMultiplier;
    d.restParticlesPerMeter = f.restParticlesPerMeter; d.restDensity = f.restDensity;
    d.kernelRadiusMultiplier = f.kernelRadiusMultiplier; d.motionLimitMultiplier = f.motionLimitMultiplier;
    // The explosion and beam effects ask for a kernel of 40 particle spacings. That makes a fluid packet 32 m wide,
    // so PhysX finds too many level triangles in it and drops some, and on the CPU all particles interact with
    // each other. PhysX itself recommends less than 2.5.
    if (d.kernelRadiusMultiplier > 2.4f) d.kernelRadiusMultiplier = 2.4f;
    d.stiffness = f.stiffness; d.viscosity = f.viscosity; d.damping = f.damping; d.externalAcceleration = V(f.externalAcceleration);
    d.restitutionForStaticShapes = f.staticRestitution; d.dynamicFrictionForStaticShapes = f.staticAdhesion;
    d.restitutionForDynamicShapes = f.dynamicRestitution; d.dynamicFrictionForDynamicShapes = f.dynamicAdhesion;
    d.collisionResponseCoefficient = f.collisionResponse;
    d.simulationMethod = f.simulationMethod; d.collisionMethod = f.collisionMethod; d.collisionGroup = (NxCollisionGroup)f.collisionGroup;
    d.flags = (f.flags & (NX_FF_VISUALIZATION | NX_FF_DISABLE_GRAVITY | NX_FF_ENABLED)) | (gpu ? NX_FF_HARDWARE : 0);
    NxParticleData& w = d.particlesWriteData;
    w.numParticlesPtr = f.numParticles;
    w.bufferPos = f.pos; w.bufferPosByteStride = 12; w.bufferVel = f.vel; w.bufferVelByteStride = 12;
    w.bufferLife = f.life; w.bufferLifeByteStride = 4; w.bufferDensity = f.density; w.bufferDensityByteStride = 4;
    w.bufferId = f.id; w.bufferIdByteStride = 4; if (f.touch) { w.bufferFlag = f.touch; w.bufferFlagByteStride = 4; }
    for (unsigned i = 0; i < ne; i++) { NxFluidEmitterDesc ed; EmitterDesc(ed, e[i]); d.emitters.pushBack(ed); }
    if (NxU32 code = d.checkValid()) {
        g_log("bridge: fluid settings rejected by 2.8.4 (check %u, write data %u)", code, w.checkValid());
        for (unsigned i = 0; i < ne; i++) if (NxU32 ec = d.emitters[i].checkValid()) g_log("bridge:   emitter %u rejected (check %u)", i, ec);
        return nullptr;
    }
    NxFluid* n = t->s->createFluid(d);
    if (!n) return nullptr;
    if (gpu && !n->getFlag(NX_FF_HARDWARE)) { t->s->releaseFluid(*n); return nullptr; }
    TwinFluid* tf = new TwinFluid(); tf->f = n; tf->scene = t; tf->last = f; tf->em.assign(e, e + ne);
    for (unsigned i = 0; i < n->getNbEmitters(); i++) tf->native.push_back(n->getEmitters()[i]);
    return tf;
}

static bool Differs(const float* a, const float* b) { return a[0] != b[0] || a[1] != b[1] || a[2] != b[2]; }

void Bridge_SyncFluid(void* h, const BrFluid& p, const BrEmitter* e, unsigned ne) {
    TwinFluid* tf = (TwinFluid*)h; if (!tf) return; Wait(tf->scene);
    NxFluid* f = tf->f; BrFluid& l = tf->last;
    if (Differs(p.externalAcceleration, l.externalAcceleration)) f->setExternalAcceleration(V(p.externalAcceleration));
    if (p.stiffness != l.stiffness) f->setStiffness(p.stiffness);
    if (p.viscosity != l.viscosity) f->setViscosity(p.viscosity);
    if (p.damping != l.damping) f->setDamping(p.damping);
    if (p.staticRestitution != l.staticRestitution) f->setRestitutionForStaticShapes(p.staticRestitution);
    if (p.staticAdhesion != l.staticAdhesion) f->setDynamicFrictionForStaticShapes(p.staticAdhesion);
    if (p.dynamicRestitution != l.dynamicRestitution) f->setRestitutionForDynamicShapes(p.dynamicRestitution);
    if (p.dynamicAdhesion != l.dynamicAdhesion) f->setDynamicFrictionForDynamicShapes(p.dynamicAdhesion);
    if (p.collisionResponse != l.collisionResponse) f->setCollisionResponseCoefficient(p.collisionResponse);
    if (p.collisionGroup != l.collisionGroup) f->setGroup((NxCollisionGroup)p.collisionGroup);
    if ((p.flags ^ l.flags) & NX_FF_ENABLED) f->setFlag(NX_FF_ENABLED, (p.flags & NX_FF_ENABLED) != 0);
    if ((p.flags ^ l.flags) & NX_FF_DISABLE_GRAVITY) f->setFlag(NX_FF_DISABLE_GRAVITY, (p.flags & NX_FF_DISABLE_GRAVITY) != 0);
    l = p;
    for (unsigned i = 0; i < ne && i < tf->native.size(); i++) {
        NxFluidEmitter* x = tf->native[i]; BrEmitter& o = tf->em[i]; const BrEmitter& n = e[i];
        if (memcmp(n.pose, o.pose, sizeof n.pose)) x->setGlobalPose(Pose(n.pose));
        if (Differs(n.randomPos, o.randomPos)) x->setRandomPos(V(n.randomPos));
        if (n.randomAngle != o.randomAngle) x->setRandomAngle(n.randomAngle);
        if (n.velocity != o.velocity) x->setFluidVelocityMagnitude(n.velocity);
        if (n.rate != o.rate) x->setRate(n.rate);
        if (n.lifetime != o.lifetime) x->setParticleLifetime(n.lifetime);
        if ((n.flags ^ o.flags) & NX_FEF_ENABLED) x->setFlag(NX_FEF_ENABLED, (n.flags & NX_FEF_ENABLED) != 0);
        o = n;
    }
}

bool Bridge_AddEmitter(void* h, const BrEmitter& e) {
    TwinFluid* tf = (TwinFluid*)h; Wait(tf->scene);
    NxFluidEmitterDesc d; EmitterDesc(d, e);
    NxFluidEmitter* x = tf->f->createEmitter(d);
    if (!x) return false;
    tf->em.push_back(e); tf->native.push_back(x);
    return true;
}
void Bridge_RemoveEmitter(void* h, unsigned i) {
    TwinFluid* tf = (TwinFluid*)h; if (i >= tf->native.size()) return; Wait(tf->scene);
    tf->f->releaseEmitter(*tf->native[i]);
    tf->native.erase(tf->native.begin() + i); tf->em.erase(tf->em.begin() + i);
}
void Bridge_AddParticles(void* h, const float* pos, unsigned ps, const float* vel, unsigned vs, const float* life, unsigned ls, unsigned count) {
    TwinFluid* tf = (TwinFluid*)h; Wait(tf->scene);
    NxU32 n = count; NxParticleData d; d.numParticlesPtr = &n;
    d.bufferPos = (NxF32*)pos; d.bufferPosByteStride = ps; d.bufferVel = (NxF32*)vel; d.bufferVelByteStride = vs;
    d.bufferLife = (NxF32*)life; d.bufferLifeByteStride = ls;
    tf->f->addParticles(d);
}
void Bridge_PushParticles(void* h, const unsigned* ids, const float* dv, unsigned count) {
    TwinFluid* tf = (TwinFluid*)h; if (!tf || !count) return; Wait(tf->scene);
    NxParticleUpdateData d; d.forceMode = NX_VELOCITY_CHANGE; d.numUpdates = count;
    d.bufferForce = (NxF32*)dv; d.bufferForceByteStride = 12; d.bufferId = (NxU32*)ids; d.bufferIdByteStride = 4;
    tf->f->updateParticles(d);
}
void Bridge_ReleaseFluid(void* p, void* h) {
    TwinScene* t = (TwinScene*)p; TwinFluid* tf = (TwinFluid*)h; if (!t || !tf) return;
    Wait(t); t->s->releaseFluid(*tf->f); delete tf;
}

// ---------------------------------------------------------------- stepping
void Bridge_Simulate(void* p, float dt) { TwinScene* t = (TwinScene*)p; Wait(t); t->s->simulate(dt); t->s->flushStream(); t->simulating = true; }
bool Bridge_Ready(void* p) { TwinScene* t = (TwinScene*)p; return !t->simulating || t->s->checkResults(NX_RIGID_BODY_FINISHED, false); }
void Bridge_Fetch(void* p) { Wait((TwinScene*)p); }
