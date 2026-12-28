// Fluid-Flame, Fluid-JetPack-Smoke and Fluid_Tubes_02_PION are set up to be drawn as small
// sprites, but the finished game only draws fluids as a liquid surface. This draws the sprites.
#pragma once
#include "bridge284.h"
bool Sprites_Init(BridgeLogFn log);          // false: unknown game.exe, nothing changed
bool Script_Init(BridgeLogFn log);         // script.cpp: gives the flamethrower and the jetpacks their fluids
bool Water_Init(BridgeLogFn log);              // more and smaller drops for water and wine (water.cpp)
bool Rate_Init(BridgeLogFn log, int most);  // rate.cpp: updates the effects on every frame, at most so many times a second
unsigned Rate_Frames();                    // frames drawn since the last call, for the log
void Sprites_FluidReleased(void* fluid);
