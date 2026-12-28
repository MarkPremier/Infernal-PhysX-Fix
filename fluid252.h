// Game side: PhysX 2.5.2 fluid objects backed by the 2.8.4 bridge, and the copy of
// the effects scene's static collision.
#pragma once
#include <vector>
#include "px252.h"
#include "bridge284.h"

struct Timing { float maxTimestep; unsigned maxIter, method; };

void  Fluids_Init(BridgeLogFn log, int mode /* BRIDGE_* */, float maxEdge, bool verbose, bool smooth);
void  Fluids_AttachScene(void* scene, const px252::SceneDesc& desc);
bool  Fluids_IsScene(void* scene);
void  Fluids_DetachScene(void* scene);            // scene released: drop everything in it
void  Fluids_ActorCreated(void* scene, const void* actorDesc, void* actor);
void  Fluids_ActorReleased(void* scene, void* actor);
void* Fluids_Create(void* scene, const px252::FluidDesc& desc);
bool  Fluids_Release(void* scene, void* fluid);   // false: not one of ours
bool  Fluids_List(void* scene, void*** list, unsigned* count);
void  Fluids_Simulate(void* scene, float dt);
bool  Fluids_Fetch(void* scene, bool block);      // false: still running

struct FluidParticle { float pos[3], age /* 0..1 of its life */, depth; unsigned id; float vel[3]; };
bool  Fluids_EmitterPose(void* fluid, float pose[12], bool set);       // first emitter: 3x3 rows, then the position
bool  Fluids_Particles(void* fluid, std::vector<FluidParticle>& out);  // false: not one of ours
