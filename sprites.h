// Fluid-Flame, Fluid-JetPack-Smoke and Fluid_Tubes_02_PION are set up to be drawn as small
// sprites, but the finished game only draws fluids as a liquid surface. This draws the sprites.
#pragma once
#include "bridge284.h"
bool Sprites_Init(BridgeLogFn log);          // false: unknown game.exe, nothing changed
bool Script_Init(BridgeLogFn log);         // script.cpp: gives the flamethrower and the jetpacks their fluids
void Sprites_FluidReleased(void* fluid);
