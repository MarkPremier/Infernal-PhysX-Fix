// Interface between the game side (PhysX 2.5.2, hand-written layouts) and the
// PhysX 2.8.4 side that really simulates the fluids. Plain C types only.
#pragma once

typedef void (*BridgeLogFn)(const char* fmt, ...);

struct BrFluid {
    unsigned maxParticles, packetSizeMultiplier, simulationMethod, collisionMethod, flags, collisionGroup;
    float restParticlesPerMeter, restDensity, kernelRadiusMultiplier, motionLimitMultiplier;
    float stiffness, viscosity, damping, externalAcceleration[3];
    float staticRestitution, staticAdhesion, dynamicRestitution, dynamicAdhesion, collisionResponse;
    // Output buffers owned by the caller: tightly packed, maxParticles entries each.
    unsigned* numParticles; float* pos; float* vel; float* life; float* density; unsigned* id;
};

struct BrEmitter {
    float pose[12];      // world pose: row-major 3x3 rotation, then translation
    unsigned type, shape, maxParticles, flags;
    float dimX, dimY, randomPos[3], randomAngle, velocity, rate, lifetime;
};

enum { BRIDGE_NONE = 0, BRIDGE_CPU = 1, BRIDGE_GPU = 2 };

int   Bridge_Init(BridgeLogFn log, bool allowGpu);   // returns BRIDGE_*
void* Bridge_CreateScene(const float* gravity);
void  Bridge_ReleaseScene(void* scene);
void  Bridge_SetTiming(void* scene, float maxTimestep, unsigned maxIter, unsigned method);
void  Bridge_SetGroupCollision(void* scene, unsigned a, unsigned b, bool enable);
void  Bridge_SetGravity(void* scene, const float* gravity);

// Static collision: one triangle mesh, already in world space.
void* Bridge_CreateStatic(void* scene, const float* verts, unsigned nv, const unsigned* tris, unsigned nt, unsigned group);
void  Bridge_ReleaseStatic(void* scene, void* actor);

void* Bridge_CreateFluid(void* scene, const BrFluid& f, const BrEmitter* e, unsigned ne, bool gpu);
void  Bridge_SyncFluid(void* fluid, const BrFluid& f, const BrEmitter* e, unsigned ne);
bool  Bridge_AddEmitter(void* fluid, const BrEmitter& e);
void  Bridge_RemoveEmitter(void* fluid, unsigned index);
void  Bridge_AddParticles(void* fluid, const float* pos, unsigned posStride, const float* vel, unsigned velStride,
                          const float* life, unsigned lifeStride, unsigned count);
void  Bridge_ReleaseFluid(void* scene, void* fluid);

void  Bridge_Simulate(void* scene, float dt);
bool  Bridge_Ready(void* scene);     // true when Bridge_Fetch will not block
void  Bridge_Fetch(void* scene);
