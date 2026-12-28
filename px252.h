// The parts of the PhysX 2.5.2 ABI this fix needs. No 2.5.2 headers were used: the
// layouts come from Infernal's game.exe (which builds these descriptors inline) and
// from PhysXCore 2.5.2's vtables, and tests\harness.cpp checks them at run time.
#pragma once
#include <stddef.h>
#include <string.h>
#include <float.h>
#include <vector>

namespace px252 {

const unsigned kVersion = 0x02050200;
struct SdkDesc { unsigned hwPageSize = 0x10000, hwPageMax = 0x100, hwConvexMax = 0x800, flags = 0; };

// Row-major 3x3 rotation, then translation: 12 floats, as NxMat34.
struct Pose { float m[12]; void id() { memset(m, 0, sizeof m); m[0] = m[4] = m[8] = 1; } };

struct SceneDesc { // 0x6c bytes used by game.exe 0x42e228 / 0x42e36b
    float gravity[3] = {0, -9.81f, 0};
    void* notify = nullptr; void* triggerReport = nullptr; void* contactReport = nullptr;
    void* contactModify = nullptr;                       // 0x18
    float maxTimestep = 1 / 60.f; unsigned maxIter = 8, timeStepMethod = 0; // 0x1c 0x20 0x24
    void* maxBounds = nullptr; void* limits = nullptr;   // 0x28 0x2c
    unsigned unknown30[3] = {0, 0, 0};                   // 0x30
    unsigned flags = 0x44;                               // 0x3c
    unsigned unknown40[3] = {0, 0, 0};                   // 0x40
    unsigned threadMask = 0x55555554, backgroundMask = 0x55555554; // 0x4c 0x50
    unsigned unknown54 = 0, upAxisOrOne58 = 1, unknown5c = 0, unknown60 = 1; // 0x54
    unsigned simType = 0;                                // 0x64: 0 software, 1 hardware
    void* userData = nullptr;                            // 0x68
};
static_assert(offsetof(SceneDesc, maxTimestep) == 0x1c, "");
static_assert(offsetof(SceneDesc, flags) == 0x3c, "");
static_assert(offsetof(SceneDesc, threadMask) == 0x4c, "");
static_assert(offsetof(SceneDesc, simType) == 0x64, "");

struct ParticleData { // 0x2c
    unsigned maxParticles = 0; unsigned* numParticlesPtr = nullptr;
    float* pos = nullptr; float* vel = nullptr; float* life = nullptr; float* density = nullptr;
    unsigned posStride = 0, velStride = 0, lifeStride = 0, densityStride = 0;
    const char* name = nullptr;
};
static_assert(sizeof(ParticleData) == 0x2c, "");

struct EmitterDesc { // 0x70
    Pose relPose; void* frameActor = nullptr;
    unsigned type = 1, maxParticles = 0, shape = 1;
    float dimX = .25f, dimY = .25f, randomPos[3] = {0, 0, 0}, randomAngle = 0, velocity = 1, rate = 100, lifetime = 0;
    unsigned flags = 0x19; void* userData = nullptr; const char* name = nullptr;
    EmitterDesc() { relPose.id(); }
};
static_assert(sizeof(EmitterDesc) == 0x70, "");

enum { FF_VISUALIZATION = 1, FF_DISABLE_GRAVITY = 2, FF_COLLISION_TWOWAY = 4, FF_ENABLED = 8, FF_HARDWARE = 16 };

struct FluidDesc { // 0xd8, game.exe 0x7afbfd..0x7afd79
    ParticleData initial;
    unsigned maxParticles = 32767;                       // 0x2c
    float restParticlesPerMeter = 50, restDensity = 1000, kernelRadiusMultiplier = 1.2f, motionLimitMultiplier = 3.6f;
    unsigned packetSizeMultiplier = 16;                  // 0x40
    float stiffness = 20, viscosity = 6, damping = 0, externalAcceleration[3] = {0, 0, 0};
    float staticRestitution = .5f, staticAdhesion = .05f, dynamicRestitution = .5f, dynamicAdhesion = .5f, collisionResponse = .2f;
    unsigned simulationMethod = 1, collisionMethod = 3;  // 0x70
    unsigned short collisionGroup = 0, pad = 0;          // 0x78
    unsigned groupsMask[4] = {0, 0, 0, 0};
    ParticleData write;                                  // 0x8c
    unsigned flags = FF_VISUALIZATION | FF_ENABLED | FF_HARDWARE; // 0xb8
    void* userData = nullptr; const char* name = nullptr; unsigned unknownC4 = 0;
    const EmitterDesc* emBegin = nullptr; const EmitterDesc* emEnd = nullptr; const EmitterDesc* emCap = nullptr; // 0xc8
    unsigned unknownD4 = 0;
};
static_assert(offsetof(FluidDesc, maxParticles) == 0x2c, "");
static_assert(offsetof(FluidDesc, simulationMethod) == 0x70, "");
static_assert(offsetof(FluidDesc, write) == 0x8c, "");
static_assert(offsetof(FluidDesc, flags) == 0xb8, "");
static_assert(sizeof(FluidDesc) == 0xd8, "");

// The start of NxActorDesc (game.exe 0x4236d0..0x4239f4 reads body, density and the shape list).
struct ActorDescView { float pose[12]; const void* body; float density; unsigned flags, group;
                       unsigned simType; /* 0x40: 0 software, 1 hardware */ void* unknown44; unsigned unknown48[2];
                       const char* const* shapesBegin; const char* const* shapesEnd; };
static_assert(offsetof(ActorDescView, body) == 0x30 && offsetof(ActorDescView, simType) == 0x40, "");
static_assert(offsetof(ActorDescView, shapesBegin) == 0x50, "");

// ---- vtable calls
template <class R, class... A> inline R Call(const void* o, int slot, A... a) {
    typedef R(__thiscall * F)(const void*, A...);
    return ((F)(*(void***)o)[slot])(o, a...);
}

namespace Sdk { enum { SetParameter = 2, GetParameter = 3, CreateScene = 4, ReleaseScene = 5, CreateTriangleMesh = 8, CreateConvexMesh = 15,
                       GetHWVersion = 23, GetFoundation = 24 }; }
namespace Scene { enum { SetGravity = 4, GetGravity = 5, CreateActor = 6, ReleaseActor = 7, CreateJoint = 8, SetGroupCollisionFlag = 20, GetGroupCollisionFlag = 21,
                         GetNbActors = 28, GetActors = 29, SetTiming = 47, GetTiming = 48, CreateFluid = 80, ReleaseFluid = 81, GetNbFluids = 82, GetFluids = 83,
                         CreateCloth = 88, ReleaseCloth = 89, FlushStream = 92, Simulate = 93, CheckResults = 94, FetchResults = 95 }; }
namespace Actor { enum { SetGlobalPose = 5, GetGlobalPose = 9, GetNbShapes = 19, GetShapes = 20, IsDynamic = 26 }; }
namespace Shape { enum { GetGroup = 3, GetFlag = 6, GetLocalPose = 10, GetType = 23 }; }
enum { ST_PLANE, ST_SPHERE, ST_BOX, ST_CAPSULE, ST_WHEEL, ST_CONVEX, ST_MESH };
}
