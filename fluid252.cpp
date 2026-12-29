#define NOMINMAX
#include <windows.h>
#include <math.h>
#include <algorithm>
#include <map>
#include <memory>
#include <mutex>
#include <vector>
#include "fluid252.h"
#include "sprites.h"
using namespace px252;

static BridgeLogFn g_log;
static int g_mode;
static float g_maxEdge;
static bool g_verbose, g_smooth;
static std::recursive_mutex g_mutex;
#define LOCK std::lock_guard<std::recursive_mutex> lock(g_mutex)

struct Vec3 { float x, y, z; };
struct Mat33 { float m[9]; };
struct Bounds { Vec3 min, max; };
struct Mask { unsigned bits[4]; };
static Vec3 ToVec(const float* p) { return {p[0], p[1], p[2]}; }
static void FromVec(float* p, const Vec3& v) { p[0] = v.x; p[1] = v.y; p[2] = v.z; }
static bool Finite(float f) { return _finite(f) != 0; }

class Fluid;

// A game object that can move. Its copy in the fluid scene is made when the first fluid needs it.
struct Mover {
    std::vector<BrShape> shapes; std::vector<std::vector<Vec3>> points; std::vector<unsigned> index;   // index: which game shape each came from
    void* twin = nullptr; bool failed = false; float pose[12];
};

struct FxScene {
    void* scene; void* twin;
    std::map<void*, std::vector<void*>> statics;    // game actor -> collision copies
    std::map<void*, Mover> movers;                  // game actor -> moving copy
    bool moversSynced = false;                      // false: fluids were idle, so place the copies without sweeping them
    std::vector<Fluid*> fluids;
    Timing timing = {0, 0, 0}, applied = {0, 0, 0}, wanted = {0, 0, 0};   // the game's, and what is set now if that differs
    unsigned groups[32];
    bool running = false;
    // totals since the scene was last empty, and for the current log window
    unsigned triangles = 0, copied = 0, skippedShapes = 0, failed = 0;
    unsigned moved = 0; double moveMs = 0, moveMax = 0;
    double cookMs = 0, waitMs = 0, waitMax = 0; double simulated = 0; unsigned steps = 0, notReady = 0; DWORD windowStart = 0;
};
static std::vector<std::unique_ptr<FxScene>> g_scenes;
static FxScene* Find(void* scene) { for (auto& s : g_scenes) if (s->scene == scene) return s.get(); return nullptr; }

static double Ms() {
    static double k = 0; LARGE_INTEGER t;
    if (!k) { QueryPerformanceFrequency(&t); k = 1000.0 / (double)t.QuadPart; }
    QueryPerformanceCounter(&t); return t.QuadPart * k;
}

// ---------------------------------------------------------------- fluid objects
// The virtual functions below are in PhysX 2.5.2 vtable order (NpFluidEmitter at
// PhysXCore+0x203908, NpFluid at +0x203618). Never reorder them.
class Emitter {
public:
    virtual ~Emitter() {}
    virtual Fluid& getFluid() const { return owner; }
    virtual void setGlobalPose(const Pose& p) { e.relPose = p; }
    virtual void setGlobalPosition(const Vec3& v) { FromVec(e.relPose.m + 9, v); }
    virtual void setGlobalOrientation(const Mat33& r) { memcpy(e.relPose.m, r.m, 36); }
    virtual Pose getGlobalPose() const { return e.relPose; }
    virtual Vec3 getGlobalPosition() const { return ToVec(e.relPose.m + 9); }
    virtual Mat33 getGlobalOrientation() const { Mat33 r; memcpy(r.m, e.relPose.m, 36); return r; }
    // Emitters are never attached to an actor here, so local and global are the same.
    virtual void setLocalPose(const Pose& p) { e.relPose = p; }
    virtual void setLocalPosition(const Vec3& v) { FromVec(e.relPose.m + 9, v); }
    virtual void setLocalOrientation(const Mat33& r) { memcpy(e.relPose.m, r.m, 36); }
    virtual Pose getLocalPose() const { return e.relPose; }
    virtual Vec3 getLocalPosition() const { return ToVec(e.relPose.m + 9); }
    virtual Mat33 getLocalOrientation() const { Mat33 r; memcpy(r.m, e.relPose.m, 36); return r; }
    virtual void setFrameActor(void* a) { e.frameActor = a; if (a) g_log("fluid: emitter attached to an actor (not supported, stays in place)"); }
    virtual void* getFrameActor() const { return e.frameActor; }
    virtual float getDimensionX() const { return e.dimX; }
    virtual float getDimensionY() const { return e.dimY; }
    virtual void setRandomPos(Vec3 v) { FromVec(e.randomPos, v); }
    virtual Vec3 getRandomPos() const { return ToVec(e.randomPos); }
    virtual void setRandomAngle(float v) { e.randomAngle = v; }
    virtual float getRandomAngle() const { return e.randomAngle; }
    virtual void setFluidVelocityMagnitude(float v) { e.velocity = v; }
    virtual float getFluidVelocityMagnitude() const { return e.velocity; }
    virtual void setRate(float v) { e.rate = v; }
    virtual float getRate() const { return e.rate; }
    virtual void setParticleLifetime(float v) { e.lifetime = v; }
    virtual float getParticleLifetime() const { return e.lifetime; }
    virtual void setFlag(unsigned f, bool on) { if (on) e.flags |= f; else e.flags &= ~f; }
    virtual int getFlag(unsigned f) const { return (e.flags & f) != 0; }
    virtual int getShape(unsigned s) const { return (e.shape & s) != 0; }
    virtual int getType(unsigned t) const { return (e.type & t) != 0; }
    virtual bool loadFromDesc(const EmitterDesc& d) { e = d; return true; }
    virtual bool saveToDesc(EmitterDesc& d) const { d = e; return true; }
    virtual void setName(const char* n) { e.name = n; }
    virtual const char* getName() const { return e.name; }

    void* userData;                  // +4, public in the real class
    Fluid& owner; EmitterDesc e;
    Emitter(Fluid& f, const EmitterDesc& d) : userData(d.userData), owner(f), e(d) {}
    BrEmitter Bridge() const {
        BrEmitter b; memcpy(b.pose, e.relPose.m, 48);
        b.type = e.type; b.shape = e.shape; b.maxParticles = e.maxParticles; b.flags = e.flags; b.dimX = e.dimX; b.dimY = e.dimY;
        memcpy(b.randomPos, e.randomPos, 12); b.randomAngle = e.randomAngle; b.velocity = e.velocity; b.rate = e.rate; b.lifetime = e.lifetime;
        return b;
    }
};

class Fluid {
public:
    virtual ~Fluid() { for (Emitter* x : emitters) delete x; }
    virtual Emitter* createEmitter(const EmitterDesc& d) {
        LOCK; std::unique_ptr<Emitter> x(new Emitter(*this, d));
        if (!Bridge_AddEmitter(twin, x->Bridge())) return nullptr;
        emitters.push_back(x.get()); return x.release();
    }
    virtual void releaseEmitter(Emitter& x) {
        LOCK; auto it = std::find(emitters.begin(), emitters.end(), &x);
        if (it == emitters.end()) return;
        Bridge_RemoveEmitter(twin, (unsigned)(it - emitters.begin())); emitters.erase(it); delete &x;
    }
    virtual unsigned getNbEmitters() const { return (unsigned)emitters.size(); }
    virtual Emitter** getEmitters() const { return const_cast<Emitter**>(emitters.data()); }
    // Hardware-only screen meshes (PPU_mesh_generation 1). The game uses the software one by default.
    virtual void* createScreenSurfaceMesh(const void*) { g_log("fluid: createScreenSurfaceMesh needs a real PPU; keep PPU_mesh_generation 0"); return nullptr; }
    virtual void releaseScreenSurfaceMesh(void*) {}
    virtual unsigned getNbScreenSurfaceMeshes() const { return 0; }
    virtual void** getScreenSurfaceMeshes() const { return nullptr; }
    virtual void addParticles(const ParticleData& p) {
        LOCK; if (p.numParticlesPtr && p.pos) Bridge_AddParticles(twin, p.pos, p.posStride, p.vel, p.velStride, p.life, p.lifeStride, *p.numParticlesPtr);
    }
    virtual void setParticlesWriteData(const ParticleData& p) { LOCK; d.write = p; if (p.numParticlesPtr) *p.numParticlesPtr = 0; }
    virtual ParticleData getParticlesWriteData() const { return d.write; }
    virtual float getStiffness() const { return d.stiffness; }
    virtual void setStiffness(float v) { d.stiffness = v; }
    virtual float getViscosity() const { return d.viscosity; }
    virtual void setViscosity(float v) { d.viscosity = v; }
    virtual float getDamping() const { return d.damping; }
    virtual void setDamping(float v) { d.damping = v; }
    virtual Vec3 getExternalAcceleration() const { return ToVec(d.externalAcceleration); }
    virtual void setExternalAcceleration(const Vec3& v) { FromVec(d.externalAcceleration, v); }
    virtual float getStaticCollisionRestitution() const { return d.staticRestitution; }
    virtual void setStaticCollisionRestitution(float v) { d.staticRestitution = v; }
    virtual float getStaticCollisionAdhesion() const { return d.staticAdhesion; }
    virtual void setStaticCollisionAdhesion(float v) { d.staticAdhesion = v; }
    virtual float getDynamicCollisionRestitution() const { return d.dynamicRestitution; }
    virtual void setDynamicCollisionRestitution(float v) { d.dynamicRestitution = v; }
    virtual float getDynamicCollisionAdhesion() const { return d.dynamicAdhesion; }
    virtual void setDynamicCollisionAdhesion(float v) { d.dynamicAdhesion = v; }
    virtual void setCollisionResponseCoefficient(float v) { d.collisionResponse = v; }
    virtual float getCollisionResponseCoefficient() const { return d.collisionResponse; }
    virtual void setFlag(unsigned f, bool on) { if (on) d.flags |= f; else d.flags &= ~f; }
    virtual int getFlag(unsigned f) const { return (d.flags & f) != 0; }
    virtual void* getScene() const { return fx.scene; }
    virtual unsigned getMaxParticles() const { return d.maxParticles; }
    virtual float getKernelRadiusMultiplier() const { return d.kernelRadiusMultiplier; }
    virtual float getMotionLimitMultiplier() const { return d.motionLimitMultiplier; }
    virtual unsigned getPacketSizeMultiplier() const { return d.packetSizeMultiplier; }
    virtual float getRestParticlesPerMeter() const { return d.restParticlesPerMeter; }
    virtual float getRestDensity() const { return d.restDensity; }
    virtual float getRestParticleDistance() const { return 1 / d.restParticlesPerMeter; }
    virtual float getParticleMass() const { float r = 1 / d.restParticlesPerMeter; return d.restDensity * r * r * r; }
    virtual unsigned getSimulationMethod() const { return d.simulationMethod; }
    virtual unsigned getCollisionMethod() const { return d.collisionMethod; }
    virtual void setGroup(unsigned short g) { d.collisionGroup = g; }
    virtual unsigned short getGroup() const { return d.collisionGroup; }
    virtual void setGroupsMask(const Mask& m) { memcpy(d.groupsMask, m.bits, 16); }
    virtual Mask getGroupsMask() const { Mask m; memcpy(m.bits, d.groupsMask, 16); return m; }
    virtual void getWorldBounds(Bounds& b) const { b = bounds; }
    virtual bool loadFromDesc(const void*) { g_log("fluid: loadFromDesc is not supported"); return false; }
    virtual bool saveToDesc(FluidDesc& out) const {   // everything but the emitter list
        const EmitterDesc *a = out.emBegin, *b = out.emEnd, *c = out.emCap; unsigned x = out.unknownD4;
        out = d; out.emBegin = a; out.emEnd = b; out.emCap = c; out.unknownD4 = x; return true;
    }
    virtual void setName(const char* n) { d.name = n; }
    virtual const char* getName() const { return d.name; }

    void* userData;                  // +4, public in the real class
    FxScene& fx; FluidDesc d; void* twin = nullptr; bool gpu = false;
    std::vector<Emitter*> emitters;
    // The bridge writes here; Publish copies into the game's own vertex-like buffer.
    unsigned count = 0, peak = 0; DWORD lastDetail = 0;
    std::vector<float> pos, vel, life, density, lastDensity; std::vector<unsigned> id;
    // The flame changes when it touches something (see Age): there it burns out quickly instead of rolling on through the
    // room. ownLife is 0 for all other fluids: they keep the game's own values.
    float ownLife = 0, afterTouch = 0, ownerTime = 0, lift = 0;
    struct Point { float x, y, z; }; std::vector<Point> touchedPos;          // only for the detailed log
    std::vector<unsigned> touch; std::vector<float> touchedAt, lastLife; std::vector<Vec3> lastVel;   // the last three by particle id
    std::vector<unsigned> pushId; std::vector<Vec3> push;                  // see Spread
    float meanDensity = 0; Bounds bounds;

    Fluid(FxScene& s, const FluidDesc& desc) : userData(desc.userData), fx(s), d(desc) {
        const unsigned n = d.maxParticles;
        pos.resize(n * 3); vel.resize(n * 3); life.resize(n); density.resize(n); lastDensity.resize(n); id.resize(n);
        for (const EmitterDesc* e = desc.emBegin; e != desc.emEnd; ++e) emitters.push_back(new Emitter(*this, *e));
        d.emBegin = d.emEnd = d.emCap = nullptr;
        EmptyBounds();
        const auto is = [](float a, float b) { return fabsf(a - b) < .01f * b; };
        // The effect files only set how a fluid bounces and sticks on the level. On moving objects PhysX then uses .5 for
        // both: water splashes back like rubber, and the flame returns at 10 m/s. So use the same values there.
        d.dynamicRestitution = d.staticRestitution; d.dynamicAdhesion = d.staticAdhesion;
        if (emitters.size() == 1 && is(d.restParticlesPerMeter, 25)) {
            const float rate = emitters[0]->getRate(), life = emitters[0]->getParticleLifetime();
            if (is(rate, 444) && is(life, 1.5f) && is(d.stiffness, 20)) {
                // An unfinished effect: it leaves at 20 m/s and flies flat (its upward pull only cancels gravity), so its
                // particles leave the jet that the released game shows and go on one by one for 30 m. That jet is made of
                // small bodies with painted flames (StartFlameExplosion); measured: 10 m/s, no drag, 40 % of gravity. So the
                // fluid flies the same way. At that speed the particles leave closer together than their rest distance and
                // would push each other out of the stream, so they ignore each other.
                Emitter& e = *emitters[0]; e.setFluidVelocityMagnitude(10); e.setRandomAngle(.06f);
                d.simulationMethod = 2; lift = -4.1f;
                ownLife = 1.5f; afterTouch = .4f; ownerTime = .08f;
            }
        }
        if (ownLife > 0) { touch.resize(n); touchedAt.assign(n, -1); lastLife.assign(n, 0); lastVel.assign(n, Vec3{0, 0, 0}); touchedPos.resize(n); }
    }
    // 0..1 of a particle's visible life; past 1 it is gone but not yet removed.
    float Age(unsigned i) const {
        const float total = emitters.empty() ? 0 : emitters[0]->getParticleLifetime(); if (!(total > 0)) return 0;
        const float t = total - life[i]; if (!(ownLife > 0) || id[i] >= touchedAt.size()) return t / total;
        const float at = touchedAt[id[i]]; if (at < 0) return t / ownLife;
        const float rest = afterTouch > 0 ? std::min(afterTouch, total - at) : total - at;
        return at / ownLife + (1 - at / ownLife) * (t - at) / rest;
    }
    // A hit takes nearly all the speed that points into the surface, so the stream would end in a spot no wider than
    // itself. A real flame fans out there: give each particle a small part of its speed back along the surface, once, in
    // a direction of its own.
    void Spread(unsigned i) {
        const unsigned k = id[i]; const Vec3 v = ToVec(&vel[i * 3]), &o = lastVel[k]; Vec3 n = {v.x - o.x, v.y - o.y, v.z - o.z};
        const float hit = sqrtf(n.x * n.x + n.y * n.y + n.z * n.z); if (!(hit > .3f) || !Finite(hit)) return;
        n = {n.x / hit, n.y / hit, n.z / hit};                                                                  // straight out of the surface
        const unsigned h = (k * 2654435761u) ^ (GetTickCount() * 40503u); const float angle = (h >> 16) * (6.2831853f / 65536), speed = sqrtf(o.x * o.x + o.y * o.y + o.z * o.z) * (.09f + .15f * ((h & 1023) / 1023.f));
        const Vec3 a = fabsf(n.y) < .9f ? Vec3{0, 1, 0} : Vec3{1, 0, 0}; Vec3 p = {a.y * n.z - a.z * n.y, a.z * n.x - a.x * n.z, a.x * n.y - a.y * n.x};
        const float l = sqrtf(p.x * p.x + p.y * p.y + p.z * p.z), c = cosf(angle) * speed / l, s = sinf(angle) * speed / l;
        const Vec3 q = {n.y * p.z - n.z * p.y, n.z * p.x - n.x * p.z, n.x * p.y - n.y * p.x};
        pushId.push_back(k); push.push_back({p.x * c + q.x * s, p.y * c + q.y * s, p.z * c + q.z * s});
    }
    void Touches(unsigned n) {
        pushId.clear(); push.clear();
        const float total = emitters.empty() ? 0 : emitters[0]->getParticleLifetime();
        for (unsigned i = 0; i < n; i++) {
            const unsigned k = id[i]; if (k >= touchedAt.size()) continue;
            const bool fresh = life[i] > lastLife[k]; if (fresh) touchedAt[k] = -1;    // ids are used again for new particles
            lastLife[k] = life[i]; const float t = total - life[i];
            // It leaves right next to its wearer, so contact with a moving object counts only a little later.
            if (touchedAt[k] < 0 && t < ownLife && ((touch[i] & 1) || ((touch[i] & 2) && t > ownerTime))) { touchedAt[k] = t; memcpy(&touchedPos[k], &pos[i * 3], 12); if (!fresh) Spread(i); }
            lastVel[k] = ToVec(&vel[i * 3]);
        }
        if (!pushId.empty()) Bridge_PushParticles(twin, pushId.data(), &push[0].x, (unsigned)pushId.size());
    }
    BrFluid Bridge() {
        BrFluid b;
        b.maxParticles = d.maxParticles; b.packetSizeMultiplier = d.packetSizeMultiplier; b.simulationMethod = d.simulationMethod;
        b.collisionMethod = d.collisionMethod; b.flags = d.flags; b.collisionGroup = d.collisionGroup;
        b.restParticlesPerMeter = d.restParticlesPerMeter; b.restDensity = d.restDensity; b.kernelRadiusMultiplier = d.kernelRadiusMultiplier;
        b.motionLimitMultiplier = d.motionLimitMultiplier; b.stiffness = d.stiffness; b.viscosity = d.viscosity; b.damping = d.damping;
        memcpy(b.externalAcceleration, d.externalAcceleration, 12); b.externalAcceleration[1] += lift;
        b.staticRestitution = d.staticRestitution; b.staticAdhesion = d.staticAdhesion; b.dynamicRestitution = d.dynamicRestitution;
        b.dynamicAdhesion = d.dynamicAdhesion; b.collisionResponse = d.collisionResponse;
        b.numParticles = &count; b.pos = pos.data(); b.vel = vel.data(); b.life = life.data(); b.density = density.data(); b.id = id.data(); b.touch = touch.empty() ? nullptr : touch.data();
        return b;
    }
    std::vector<BrEmitter> BridgeEmitters() const { std::vector<BrEmitter> v; for (Emitter* e : emitters) v.push_back(e->Bridge()); return v; }
    void EmptyBounds() {
        Vec3 c = emitters.empty() ? Vec3{0, 0, 0} : emitters[0]->getGlobalPosition();
        bounds = {{c.x - .5f, c.y - .5f, c.z - .5f}, {c.x + .5f, c.y + .5f, c.z + .5f}};
    }
    // 2.8.4 writes density 0 on steps without particle interaction (every other step in mixed
    // mode). The PPU always wrote one and the game fades particles by it, so each particle
    // keeps its last real density; new ones get the fluid's mean.
    void FixDensity(unsigned n) {
        double sum = 0; unsigned known = 0;
        for (unsigned i = 0; i < n; i++) if (density[i] > 0 && Finite(density[i])) { if (id[i] < lastDensity.size()) lastDensity[id[i]] = density[i]; sum += density[i]; known++; }
        if (known == n) return;
        if (known) meanDensity = (float)(sum / known);
        const float fallback = meanDensity > 0 ? meanDensity : d.restDensity;
        for (unsigned i = 0; i < n; i++) if (!(density[i] > 0) || !Finite(density[i])) {
            const float last = id[i] < lastDensity.size() ? lastDensity[id[i]] : 0;
            density[i] = last > 0 ? last : fallback;
        }
    }
    void Publish() {
        const unsigned have = std::min(count, d.maxParticles); peak = std::max(peak, have);
        FixDensity(have); if (ownLife > 0) Touches(have);
        const ParticleData& w = d.write; unsigned out = 0; const unsigned room = w.maxParticles ? std::min(w.maxParticles, d.maxParticles) : d.maxParticles;
        Bounds b = {{FLT_MAX, FLT_MAX, FLT_MAX}, {-FLT_MAX, -FLT_MAX, -FLT_MAX}};
        auto at = [&](float* p, unsigned stride) { return (float*)((char*)p + out * stride); };
        for (unsigned i = 0; i < have; i++) {
            const float* p = &pos[i * 3];
            if (!Finite(p[0]) || !Finite(p[1]) || !Finite(p[2])) continue;
            b.min.x = std::min(b.min.x, p[0]); b.min.y = std::min(b.min.y, p[1]); b.min.z = std::min(b.min.z, p[2]);
            b.max.x = std::max(b.max.x, p[0]); b.max.y = std::max(b.max.y, p[1]); b.max.z = std::max(b.max.z, p[2]);
            if (!w.numParticlesPtr || out >= room) continue;
            if (w.pos) memcpy(at(w.pos, w.posStride), p, 12);
            if (w.vel) memcpy(at(w.vel, w.velStride), &vel[i * 3], 12);
            if (w.life) *at(w.life, w.lifeStride) = life[i];
            if (w.density) *at(w.density, w.densityStride) = density[i];
            out++;
        }
        if (w.numParticlesPtr) *w.numParticlesPtr = out;
        if (b.min.x <= b.max.x) bounds = b; else EmptyBounds();
        if (g_verbose && GetTickCount() - lastDetail > 500) {
            lastDetail = GetTickCount(); float lo = FLT_MAX, hi = 0; double sum = 0;
            for (unsigned i = 0; i < have; i++) { lo = std::min(lo, density[i]); hi = std::max(hi, density[i]); sum += density[i]; }
            const Vec3 e = emitters.empty() ? Vec3{0, 0, 0} : emitters[0]->getGlobalPosition();
            g_log("  %p: %u particles (%u given to the game), emitter %.1f %.1f %.1f %s rate %.0f, box %.1f %.1f %.1f .. %.1f %.1f %.1f, density %.0f/%.0f/%.0f", this, have, out,
                  e.x, e.y, e.z, emitters.empty() ? "none" : emitters[0]->getFlag(0x10) ? "on" : "off", emitters.empty() ? 0 : emitters[0]->getRate(),
                  bounds.min.x, bounds.min.y, bounds.min.z, bounds.max.x, bounds.max.y, bounds.max.z, have ? lo : 0, have ? sum / have : 0, hi);
            if (ownLife > 0) {                                // how far the visible part gets after touching, and how much of that is back towards the nozzle
                unsigned a = 0, t = 0; std::vector<float> away, back;
                for (unsigned i = 0; i < have; i++) if (id[i] < touchedAt.size() && Age(i) < 1) {
                    a++; if (touchedAt[id[i]] < 0) continue; t++;
                    const Point& c = touchedPos[id[i]]; const float m[3] = {pos[i * 3] - c.x, pos[i * 3 + 1] - c.y, pos[i * 3 + 2] - c.z}, n[3] = {e.x - c.x, e.y - c.y, e.z - c.z};
                    away.push_back(sqrtf(m[0] * m[0] + m[1] * m[1] + m[2] * m[2])); back.push_back((m[0] * n[0] + m[1] * n[1] + m[2] * n[2]) / std::max(.01f, sqrtf(n[0] * n[0] + n[1] * n[1] + n[2] * n[2])));
                }
                std::sort(away.begin(), away.end()); std::sort(back.begin(), back.end());
                if (t) g_log("    contact: %u visible, %u have touched something, moved since: half %.2f m, 90%% %.2f m, back: 90%% %.2f m, most %.2f m", a, t, away[t / 2], away[t * 9 / 10], back[t * 9 / 10], back[t - 1]);
            }
            float l0 = FLT_MAX, l1 = 0; for (unsigned i = 0; i < have; i++) { l0 = std::min(l0, life[i]); l1 = std::max(l1, life[i]); }
            const ParticleData& w = d.write;
            g_log("    game buffers: pos %u vel %u life %u density %u (stride, 0 = not asked for), life %.2f..%.2f s", w.pos ? w.posStride : 0, w.vel ? w.velStride : 0, w.life ? w.lifeStride : 0, w.density ? w.densityStride : 0, have ? l0 : 0, l1);
        }
    }
};

// ---------------------------------------------------------------- static collision copy
// 2.8.4 GPU fluids ignore boxes, planes and very large triangles, so every shape
// becomes a triangle mesh whose edges are split down to g_maxEdge.
static void Split(std::vector<Vec3>& pts, std::vector<unsigned>& idx, float maxEdge) {
    std::map<std::pair<unsigned, unsigned>, unsigned> mids;
    auto mid = [&](unsigned a, unsigned b) {
        auto key = std::make_pair(std::min(a, b), std::max(a, b)); auto it = mids.find(key);
        if (it != mids.end()) return it->second;
        pts.push_back({(pts[a].x + pts[b].x) / 2, (pts[a].y + pts[b].y) / 2, (pts[a].z + pts[b].z) / 2});
        return mids[key] = (unsigned)pts.size() - 1;
    };
    auto len = [&](unsigned a, unsigned b) { float x = pts[a].x - pts[b].x, y = pts[a].y - pts[b].y, z = pts[a].z - pts[b].z; return x * x + y * y + z * z; };
    const float limit = maxEdge * maxEdge; std::vector<unsigned> done, work(idx); done.reserve(idx.size());
    while (!work.empty()) {
        const unsigned c = work.back(); work.pop_back(); const unsigned b = work.back(); work.pop_back(); const unsigned a = work.back(); work.pop_back();
        const float ab = len(a, b), bc = len(b, c), ca = len(c, a), longest = std::max(ab, std::max(bc, ca));
        if (!(longest > limit) || done.size() > (1u << 22)) done.insert(done.end(), {a, b, c});
        else if (longest == ab) { unsigned m = mid(a, b); work.insert(work.end(), {a, m, c, m, b, c}); }
        else if (longest == bc) { unsigned m = mid(b, c); work.insert(work.end(), {a, b, m, a, m, c}); }
        else { unsigned m = mid(c, a); work.insert(work.end(), {a, b, m, m, b, c}); }
    }
    idx.swap(done);
}

static Vec3 Apply(const float* m, const Vec3& v) {
    return {m[0] * v.x + m[1] * v.y + m[2] * v.z + m[9], m[3] * v.x + m[4] * v.y + m[5] * v.z + m[10], m[6] * v.x + m[7] * v.y + m[8] * v.z + m[11]};
}

struct MeshDesc { unsigned numVertices, numTriangles, pointStride, triangleStride; const char* points; const char* triangles; unsigned flags; unsigned rest[16]; };

static bool ReadMesh(void* mesh, std::vector<Vec3>& v, std::vector<unsigned>& t) {
    MeshDesc m; memset(&m, 0, sizeof m);
    if (!Call<bool>(mesh, 0, (void*)&m) || !m.points || !m.triangles || !m.numTriangles) return false;
    v.resize(m.numVertices); t.resize(m.numTriangles * 3);
    for (unsigned i = 0; i < m.numVertices; i++) memcpy(&v[i], m.points + i * m.pointStride, 12);
    for (unsigned i = 0; i < m.numTriangles; i++) for (int k = 0; k < 3; k++) {
        const char* p = m.triangles + i * m.triangleStride;
        unsigned x = (m.flags & 2) ? ((const unsigned short*)p)[k] : ((const unsigned*)p)[k];   // NX_MF_16_BIT_INDICES
        if (x >= m.numVertices) return false;
        t[i * 3 + k] = x;
    }
    if (m.flags & 1) for (size_t i = 0; i < t.size(); i += 3) std::swap(t[i + 1], t[i + 2]);      // NX_MF_FLIPNORMALS
    return true;
}

// NxShapeDesc: vtable, type +4, local pose +8, flags +0x38, group +0x3c, shape data from +0x68.
static void CopyShape(FxScene& fx, const ActorDescView& actor, const char* sd, std::vector<void*>& out) {
    const unsigned type = *(const unsigned*)(sd + 4), flags = *(const unsigned*)(sd + 0x38), group = *(const unsigned short*)(sd + 0x3c);
    if ((flags & 7) || (flags & (1 << 10))) return;      // trigger, or fluid collision disabled
    std::vector<Vec3> v; std::vector<unsigned> t;
    if (type == ST_BOX) {
        const float* h = (const float*)(sd + 0x68);
        for (int i = 0; i < 8; i++) v.push_back({(i & 1) ? h[0] : -h[0], (i & 2) ? h[1] : -h[1], (i & 4) ? h[2] : -h[2]});
        t = {0,2,3, 0,3,1, 4,5,7, 4,7,6, 0,1,5, 0,5,4, 2,6,7, 2,7,3, 0,4,6, 0,6,2, 1,3,7, 1,7,5};
    } else if (type == ST_MESH || type == ST_CONVEX) {
        void* mesh = *(void* const*)(sd + 0x68);
        if (!mesh || !ReadMesh(mesh, v, t)) { fx.failed++; return; }
    } else { fx.skippedShapes++; return; }
    const float* local = (const float*)(sd + 8);
    for (Vec3& p : v) p = Apply(actor.pose, Apply(local, p));
    Split(v, t, g_maxEdge);
    void* s = Bridge_CreateStatic(fx.twin, &v[0].x, (unsigned)v.size(), t.data(), (unsigned)t.size() / 3, group);
    if (s) { out.push_back(s); fx.triangles += (unsigned)t.size() / 3; } else fx.failed++;
}

// Characters are capsules, loose props are boxes and convex hulls. The game keeps kinematic copies of
// them in its effects scene and moves those every step, so it is enough to follow them.
static void CopyMover(FxScene& fx, const ActorDescView& a, void* actor) {
    Mover m; memcpy(m.pose, a.pose, sizeof m.pose); unsigned at = 0;
    for (const char* const* it = a.shapesBegin; it != a.shapesEnd; ++it, ++at) {
        const char* sd = *it; if (!sd) continue;
        const unsigned type = *(const unsigned*)(sd + 4), flags = *(const unsigned*)(sd + 0x38);
        if ((flags & 7) || (flags & (1 << 10))) continue;      // trigger, or fluid collision disabled
        BrShape s; memset(&s, 0, sizeof s); s.group = *(const unsigned short*)(sd + 0x3c);
        memcpy(s.pose, sd + 8, sizeof s.pose); memcpy(s.dims, sd + 0x68, sizeof s.dims);
        std::vector<Vec3> v; std::vector<unsigned> t;
        if (type == ST_SPHERE) s.type = BR_SPHERE;
        else if (type == ST_BOX) s.type = BR_BOX;
        else if (type == ST_CAPSULE) s.type = BR_CAPSULE;
        else if (type == ST_CONVEX && ReadMesh(*(void* const*)(sd + 0x68), v, t)) s.type = BR_CONVEX;
        else { fx.skippedShapes++; continue; }
        m.shapes.push_back(s); m.points.push_back(v); m.index.push_back(at);
    }
    if (!m.shapes.empty()) fx.movers[actor] = m;
}

static void SyncMovers(FxScene& fx) {
    const double t0 = Ms(); unsigned made = 0;
    for (auto& it : fx.movers) {
        Mover& m = it.second; if (m.failed) continue;
        float pose[12]; Call<void*>(it.first, Actor::GetGlobalPose, (void*)pose);
        bool ok = true; for (float f : pose) ok &= Finite(f); if (!ok) continue;
        if (!m.twin) {
            void** live = Call<void**>(it.first, Actor::GetShapes); const unsigned n = Call<unsigned>(it.first, Actor::GetNbShapes);
            for (size_t i = 0; i < m.shapes.size(); i++) {
                if (live && m.index[i] < n) m.shapes[i].group = Call<unsigned short>(live[m.index[i]], Shape::GetGroup);
                if (!m.points[i].empty()) { m.shapes[i].verts = &m.points[i][0].x; m.shapes[i].nv = (unsigned)m.points[i].size(); }
            }
            m.twin = Bridge_CreateMover(fx.twin, pose, m.shapes.data(), (unsigned)m.shapes.size());
            if (!m.twin) { m.failed = true; fx.failed++; continue; }
            memcpy(m.pose, pose, sizeof pose); std::vector<std::vector<Vec3>>().swap(m.points); made++; continue;
        }
        if (!memcmp(pose, m.pose, sizeof pose)) continue;
        // A move becomes a velocity. A jump would sweep the object through everything in between, so place it instead.
        const float x = pose[9] - m.pose[9], y = pose[10] - m.pose[10], z = pose[11] - m.pose[11];
        Bridge_MoveMover(fx.twin, m.twin, pose, !fx.moversSynced || x * x + y * y + z * z > 4); fx.moved++;
        memcpy(m.pose, pose, sizeof pose);
    }
    fx.moversSynced = true;
    const double ms = Ms() - t0;
    if (made) { if (g_verbose || made > 20) g_log("collision: %u moving objects added in %.0f ms (%u in total)", made, ms, (unsigned)fx.movers.size()); }
    else { fx.moveMs += ms; fx.moveMax = std::max(fx.moveMax, ms); }
}

void Fluids_ActorCreated(void* scene, const void* desc, void* actor) {
    LOCK; FxScene* fx = Find(scene); if (!fx || !actor) return;
    const ActorDescView& a = *(const ActorDescView*)desc;
    if (a.body) { CopyMover(*fx, a, actor); return; }
    const double t0 = Ms(); std::vector<void*> copies;
    for (const char* const* s = a.shapesBegin; s != a.shapesEnd; ++s) if (*s) CopyShape(*fx, a, *s, copies);
    if (!copies.empty()) { fx->copied++; fx->statics[actor] = copies; }
    const double ms = Ms() - t0; fx->cookMs += ms;
    if (ms > 1000) g_log("collision: one actor took %.0f ms to copy (%u triangles so far)", ms, fx->triangles);
}

void Fluids_ActorReleased(void* scene, void* actor) {
    LOCK; FxScene* fx = Find(scene); if (!fx) return;
    auto mv = fx->movers.find(actor);
    if (mv != fx->movers.end()) { Bridge_ReleaseMover(fx->twin, mv->second.twin); fx->movers.erase(mv); return; }
    auto it = fx->statics.find(actor); if (it == fx->statics.end()) return;
    for (void* s : it->second) Bridge_ReleaseStatic(fx->twin, s);
    fx->statics.erase(it);
    if (fx->statics.empty()) {
        g_log("collision: level removed (%u actors, %u triangles were copied)", fx->copied, fx->triangles);
        fx->triangles = fx->copied = fx->skippedShapes = fx->failed = 0; fx->cookMs = 0;
    }
}

// ---------------------------------------------------------------- scenes
void Fluids_Init(BridgeLogFn log, int mode, float maxEdge, bool verbose, bool smooth) { g_log = log; g_mode = mode; g_maxEdge = maxEdge; g_verbose = verbose; g_smooth = smooth; }

void Fluids_AttachScene(void* scene, const SceneDesc& desc) {
    LOCK; std::unique_ptr<FxScene> fx(new FxScene());
    fx->scene = scene; fx->twin = Bridge_CreateScene(desc.gravity);
    if (!fx->twin) { g_log("fluid: no 2.8.4 scene, fluids are off"); return; }
    for (unsigned& g : fx->groups) g = ~0u;               // both SDKs start with every pair enabled
    g_scenes.push_back(std::move(fx));
}
bool Fluids_IsScene(void* scene) { LOCK; return Find(scene) != nullptr; }

void Fluids_DetachScene(void* scene) {
    LOCK;
    for (size_t i = 0; i < g_scenes.size(); i++) if (g_scenes[i]->scene == scene) {
        FxScene& fx = *g_scenes[i];
        for (Fluid* f : fx.fluids) { Sprites_FluidReleased(f); Bridge_ReleaseFluid(fx.twin, f->twin); delete f; }
        for (auto& m : fx.movers) Bridge_ReleaseMover(fx.twin, m.second.twin);
        Bridge_Fetch(fx.twin); Bridge_ReleaseScene(fx.twin);
        g_scenes.erase(g_scenes.begin() + i); g_log("fluid: effects scene released"); return;
    }
}

static void SyncScene(FxScene& fx, float dt = 0) {
    Timing t = {1 / 60.f, 8, 0}; unsigned* sub = nullptr;
    Call<void>(fx.scene, Scene::GetTiming, &t.maxTimestep, &t.maxIter, &t.method, sub);
    if (g_smooth) {
        if (memcmp(&t, &fx.applied, sizeof t)) {
            if (memcmp(&t, &fx.timing, sizeof t)) g_log("fluid: the game's timestep is %.5f x%u, method %u", t.maxTimestep, t.maxIter, t.method);
            fx.timing = t;
        }
        if (!(dt > 0) || !(fx.timing.maxTimestep > 0)) return;
        // Equal steps that fill dt exactly, never longer than the game's own. With fixed steps of another length
        // the scenes would skip a step on some frames and catch up on others, which looks like stutter.
        const unsigned n = std::min(std::max(1u, (unsigned)ceilf(dt / fx.timing.maxTimestep * 0.999f)), std::max(1u, fx.timing.maxIter));
        Timing want = {dt / n * 0.99999f, n, 0}; if (!memcmp(&want, &fx.wanted, sizeof want) && !memcmp(&t, &fx.applied, sizeof t)) return;
        Call<void>(fx.scene, Scene::SetTiming, want.maxTimestep, want.maxIter, want.method);
        Call<void>(fx.scene, Scene::GetTiming, &fx.applied.maxTimestep, &fx.applied.maxIter, &fx.applied.method, sub);
        Bridge_SetTiming(fx.twin, want.maxTimestep, want.maxIter, want.method); fx.wanted = want; return;
    }
    if (memcmp(&t, &fx.timing, sizeof t)) { fx.timing = t; Bridge_SetTiming(fx.twin, t.maxTimestep, t.maxIter, t.method); g_log("fluid: timestep %.5f x%u, method %u", t.maxTimestep, t.maxIter, t.method); }
}
static void SyncGroups(FxScene& fx) {
    for (unsigned a = 0; a < 32; a++) for (unsigned b = a; b < 32; b++) {
        const bool on = Call<bool>(fx.scene, Scene::GetGroupCollisionFlag, a, b), had = (fx.groups[a] >> b) & 1;
        if (on != had) { Bridge_SetGroupCollision(fx.twin, a, b, on); fx.groups[a] ^= 1u << b; }
    }
}

void* Fluids_Create(void* scene, const FluidDesc& desc) {
    LOCK; FxScene* fx = Find(scene); if (!fx) return nullptr;
    if (!desc.maxParticles || desc.maxParticles > 32767) return nullptr;
    SyncGroups(*fx); SyncScene(*fx);
    const double t0 = Ms();
    std::unique_ptr<Fluid> f(new Fluid(*fx, desc));
    // The game attaches its buffers and moves the fluid to group 2 right after this call. 2.8.4 wants the
    // group from the start, so set it now.
    f->d.collisionGroup = 2;
    std::vector<BrEmitter> em = f->BridgeEmitters(); const BrFluid b = f->Bridge();
    if (g_mode == BRIDGE_GPU) { f->twin = Bridge_CreateFluid(fx->twin, b, em.data(), (unsigned)em.size(), true); f->gpu = f->twin != nullptr; if (!f->twin) g_log("fluid: GPU refused this fluid, using the CPU"); }
    if (!f->twin) f->twin = Bridge_CreateFluid(fx->twin, b, em.data(), (unsigned)em.size(), false);
    if (!f->twin) { g_log("fluid: could not be created"); return nullptr; }
    if (fx->fluids.empty()) { fx->windowStart = GetTickCount(); fx->steps = fx->notReady = 0; fx->waitMs = fx->waitMax = fx->simulated = fx->moveMs = fx->moveMax = 0; fx->moved = 0; }
    fx->fluids.push_back(f.get());
    g_log("fluid: %p on the %s, max %u, spacing %.3f m, kernel x%.2f, method %u, rate %.0f, life %.1f s (%.1f ms) | collision: %u actors, %u triangles, %.0f ms to copy, %u shapes skipped, %u failed, %u moving",
          f.get(), f->gpu ? "GPU" : "CPU", desc.maxParticles, 1 / desc.restParticlesPerMeter, desc.kernelRadiusMultiplier, f->d.simulationMethod,
          em.empty() ? 0 : em[0].rate, em.empty() ? 0 : em[0].lifetime, Ms() - t0, fx->copied, fx->triangles, fx->cookMs, fx->skippedShapes, fx->failed, (unsigned)fx->movers.size());
    if (g_verbose) {
        g_log("  %p: stiffness %.2f, viscosity %.2f, damping %.2f, density %.0f, motion limit x%.1f, packet x%u, acceleration %.2f %.2f %.2f, static %.2f/%.2f, dynamic %.2f/%.2f, collision %u, flags %x", f.get(), desc.stiffness, desc.viscosity, desc.damping,
              desc.restDensity, desc.motionLimitMultiplier, desc.packetSizeMultiplier, desc.externalAcceleration[0], desc.externalAcceleration[1], desc.externalAcceleration[2], desc.staticRestitution, desc.staticAdhesion, desc.dynamicRestitution, desc.dynamicAdhesion, desc.collisionMethod, desc.flags);
        for (const EmitterDesc* e = desc.emBegin; e != desc.emEnd; ++e)
            g_log("  %p: emitter type %u, shape %u, %.2f x %.2f, random %.2f %.2f %.2f, angle %.2f, velocity %.2f, flags %x", f.get(), e->type, e->shape, e->dimX, e->dimY, e->randomPos[0], e->randomPos[1], e->randomPos[2], e->randomAngle, e->velocity, e->flags);
    }
    return f.release();
}

bool Fluids_Release(void* scene, void* fluid) {
    LOCK; FxScene* fx = Find(scene); if (!fx) return false;
    auto it = std::find(fx->fluids.begin(), fx->fluids.end(), (Fluid*)fluid); if (it == fx->fluids.end()) return false;
    Fluid* f = *it; fx->fluids.erase(it);
    Sprites_FluidReleased(f);
    Bridge_ReleaseFluid(fx->twin, f->twin);
    g_log("fluid: %p released, peak %u particles", f, f->peak);
    delete f; return true;
}

bool Fluids_List(void* scene, void*** list, unsigned* count) {
    LOCK; FxScene* fx = Find(scene); if (!fx) return false;
    if (list) *list = (void**)fx->fluids.data();
    if (count) *count = (unsigned)fx->fluids.size();
    return true;
}

void Fluids_Simulate(void* scene, float dt) {
    LOCK; FxScene* fx = Find(scene); if (!fx || !(dt > 0) || !Finite(dt)) return;
    if (fx->fluids.empty()) { fx->moversSynced = false; if (g_smooth) { if (fx->running) { Bridge_Fetch(fx->twin); fx->running = false; } SyncScene(*fx, dt); } return; }
    if (fx->running) { Bridge_Fetch(fx->twin); fx->running = false; }
    SyncScene(*fx, dt);
    for (Fluid* f : fx->fluids) { std::vector<BrEmitter> em = f->BridgeEmitters(); Bridge_SyncFluid(f->twin, f->Bridge(), em.data(), (unsigned)em.size()); }
    SyncMovers(*fx);
    Bridge_Simulate(fx->twin, dt); fx->running = true; fx->simulated += dt;
}

bool Fluids_Fetch(void* scene, bool block) {
    LOCK; FxScene* fx = Find(scene); if (!fx || !fx->running) return true;
    if (!block && !Bridge_Ready(fx->twin)) { fx->notReady++; return false; }
    const double t0 = Ms(); Bridge_Fetch(fx->twin); const double ms = Ms() - t0;
    fx->running = false; fx->waitMs += ms; fx->waitMax = std::max(fx->waitMax, ms); fx->steps++;
    for (Fluid* f : fx->fluids) f->Publish();
    const DWORD now = GetTickCount(); if (!fx->windowStart) fx->windowStart = now;
    if (now - fx->windowStart > 10000) {
        unsigned n = 0; for (Fluid* f : fx->fluids) n += f->count;
        MEMORYSTATUSEX m; m.dwLength = sizeof m; GlobalMemoryStatusEx(&m);
        g_log("fluid: %u fluids, %u particles | %u frames, %u steps, %.1f s simulated in %.1f s, wait avg %.2f ms max %.2f, not ready %u | %u moving objects, %.1f moved per step, %.2f ms max %.2f | address space free %u of %u MB", (unsigned)fx->fluids.size(), n, Rate_Frames(),
              fx->steps, fx->simulated, (now - fx->windowStart) / 1000.0, fx->waitMs / fx->steps, fx->waitMax, fx->notReady, (unsigned)fx->movers.size(), (double)fx->moved / fx->steps, fx->moveMs / fx->steps, fx->moveMax, (unsigned)(m.ullAvailVirtual >> 20), (unsigned)(m.ullTotalVirtual >> 20));
        fx->windowStart = now; fx->steps = fx->notReady = 0; fx->waitMs = fx->waitMax = fx->simulated = fx->moveMs = fx->moveMax = 0; fx->moved = 0;
    }
    return true;
}

bool Fluids_EmitterPose(void* fluid, float pose[12], bool set) {
    LOCK;
    for (auto& fx : g_scenes) for (Fluid* f : fx->fluids) if (f == fluid) {
        if (f->emitters.empty()) return false;
        Pose p = f->emitters[0]->getGlobalPose();
        if (set) { memcpy(p.m, pose, 48); f->emitters[0]->setGlobalPose(p); } else memcpy(pose, p.m, 48);
        return true;
    }
    return false;
}
bool Fluids_Particles(void* fluid, std::vector<FluidParticle>& out) {
    LOCK; out.clear();
    for (auto& fx : g_scenes) for (Fluid* f : fx->fluids) if (f == fluid) {
        const unsigned n = std::min(f->count, f->d.maxParticles); out.reserve(n);
        for (unsigned i = 0; i < n; i++) {
            const float* p = &f->pos[i * 3]; if (!Finite(p[0]) || !Finite(p[1]) || !Finite(p[2])) continue;
            const float age = f->Age(i); if (age <= 1) out.push_back({{p[0], p[1], p[2]}, age, 0, f->id[i], {f->vel[i * 3], f->vel[i * 3 + 1], f->vel[i * 3 + 2]}});
        }
        return true;
    }
    return false;
}
