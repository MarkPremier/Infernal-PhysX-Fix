// Three effects are in the game data but nothing in the finished game starts them:
//   Fluid-Flame          the flamethrower preloads it and still has the code to aim, start and stop a flame called
//                        self.flames, but self.flames is never set.
//   Fluid-JetPack-Smoke  its emitter angle (90 0 -90.5) is the one the enemy jetpack uses for its rear exhaust.
//   Fluid_Tubes_02_PION  stands in the Tubes level, but no zone or script there ever switches it on.
// This adds the missing links to the game's own scripts right after they are loaded (once per level start).
#include <windows.h>
#include <cstring>
#include "sprites.h"

static BridgeLogFn g_log;

static const char g_lua[] = R"LUA(
if not (FlamethrowerWeaponObject and CFlameFluidObject and CDiaboliqueNPCObject and CHWGlassObject) then return end
local ready = {}

function ready.Flame(weapon, flame)
  if weapon.flames then flame:DeleteMe() return end
  weapon.flames = flame
  local pos = CVector3:instance(weapon:GetMountPositionVectorOnly(SFXM_BARREL))
  local dir = CVector3:instance(weapon:GetMountPosition(SFXM_BARREL)[2])
  flame:SetGlobalLocation(LoadLookAtMatrix(pos, pos - dir))
  flame:ChangeParent(weapon)
  flame:Activate()
  if weapon.powerOn then flame:StartSpawning() else flame:StopSpawning() end
end

function ready.Smoke(npc, smoke)
  local data = npc.JetpackData
  if not data or data.FireSmoke then smoke:DeleteMe() return end
  data.FireSmoke = smoke
  smoke:SetPosition(CVector3:instance(-0.42, 0, -1.78))
  npc:MountToHierarchy(smoke, "jnt_klata", HIERARCHY_MOUNT_SET_CURRENT_POS_AS_REL)
  smoke:ChangeParent(npc)
  smoke:Activate()
  smoke:StartSpawning()
end

-- While the physics runs the game postpones new hardware effects: it hands out a placeholder
-- and calls OnCreateHardwarePhysics on the real object a moment later.
local function create(kind, owner, template, pos)
  local object, placeholder = gObjectManager:CreateObject(template, nil, pos)
  if object then object.PhysXFix = kind; ready[kind](owner, object)
  elseif placeholder then placeholder.PhysXFix = kind; placeholder.PhysXFixOwner = owner end
end

local onCreate = CFlameFluidObject.OnCreateHardwarePhysics
function CFlameFluidObject:OnCreateHardwarePhysics(placeholder)
  if onCreate then onCreate(self, placeholder) end
  local kind = placeholder.PhysXFix
  if kind then self.PhysXFix = kind; ready[kind](placeholder.PhysXFixOwner, self) end
end

-- The weapon's own explosions already do the damage; without this the player would burn in their own flame.
local touched = CFlameFluidObject.NumberOfParticlesTouchedPlayer
function CFlameFluidObject:NumberOfParticlesTouchedPlayer(n)
  if not self.PhysXFix then return touched(self, n) end
end

local createFlames = FlamethrowerWeaponObject.CreateFlames
function FlamethrowerWeaponObject:CreateFlames(...)
  createFlames(self, ...)
  if not self.flames and self.FluidFireOnTemplate then
    create("Flame", self, self.FluidFireOnTemplate, CVector3:instance(self:GetMountPositionVectorOnly(SFXM_BARREL)))
  end
end

local setMode = CDiaboliqueNPCObject.JetpackFlying_SetMode
function CDiaboliqueNPCObject:JetpackFlying_SetMode(mode, ...)
  local before = self.JetpackData and self.JetpackData.Mode
  setMode(self, mode, ...)
  if mode == "Start" and before ~= mode and self.JetpackData and not self.JetpackData.FireSmoke then
    create("Smoke", self, "Fluid-JetPack-Smoke", self:LocalToGlobalCoordinates3())
  end
end

local deleteData = CDiaboliqueNPCObject.JetpackFlying_DeleteJetpackData
function CDiaboliqueNPCObject:JetpackFlying_DeleteJetpackData(...)
  if self.JetpackData and self.JetpackData.FireSmoke then self.JetpackData.FireSmoke:DeleteMe() end
  return deleteData(self, ...)
end

-- The restaurant's water starts so high that some of it hangs on the frame above (see water.cpp).
local explode = CHWGlassObject.Explode
function CHWGlassObject:Explode(...)
  if self.AgeiaFluidSplashEffect == "Woda_restaurant_01" then self.AgeiaFluidSplashPosition = CVector3:instance(0, 24, 0) end
  return explode(self, ...)
end

local fluidInit = CFluidObject.OnInit   -- ends by switching the fluid off
function CFluidObject:OnInit(...)
  fluidInit(self, ...)
  local id = self:GetTemplateID()
  if id == gTemplateManager:FindTemplateByFileName("Fluid_Tubes_02_PION") then self:Activate() end
  -- The restaurant's water columns also play a painted splash of 999 big white sprites a second, made for PCs without
  -- the card. It hides the real water, so only a little spray is kept. The columns load their water with the level.
  if not ready.spray and id == gTemplateManager:FindTemplateByFileName("Woda_restaurant_01") then
    ready.spray = true
    local splash = gObjectManager:CreateObject("Splash_Water_02_Restaurant", nil, self:LocalToGlobalCoordinates3())
    if splash then
      splash:SetTemplateAttribute("Spawning_rate", "150")
      splash:DeleteMe()
    end
  end
end
)LUA";

// Fixed addresses in the 1.0 game.exe: the Lua library and the call that loads globals\scripts\global.luc.
static const auto lua_load  = (int (__cdecl*)(void* L, const char* text, size_t size, const char* name))0x8d5df0;
static const auto lua_pcall = (int (__cdecl*)(void* L, int args, int results, int errfunc))0x8d4ed0;
static const auto lua_str   = (const char* (__cdecl*)(void* L, int index, size_t* size))0x8d4560;
static const auto lua_pop   = (void (__cdecl*)(void* L, int index))0x8d40e0;       // lua_settop
typedef void (__thiscall* RunFn)(char* scripts, const char* name, int kind);
static const RunFn RunScript = (RunFn)0x451900;

static void __fastcall h_run(char* scripts, void*, const char* name, int kind) {
    RunScript(scripts, name, kind);
    void* L = *(void**)(scripts + 0x14); if (!L || !scripts[0x10]) return;
    if (lua_load(L, g_lua, sizeof g_lua - 1, "=InfernalPhysX") || lua_pcall(L, 0, 0, 0)) {
        const char* e = lua_str(L, -1, nullptr); g_log("script: %s", e ? e : "failed"); lua_pop(L, -2); return;
    }
    static bool once; if (!once) { once = true; g_log("script: flamethrower flame, jetpack smoke and Tubes steam connected"); }
}

bool Script_Init(BridgeLogFn log) {
    g_log = log;
    static const unsigned char call[] = {0xe8, 0xc2, 0xc4, 0xfd, 0xff}, run[] = {0x6a, 0xff, 0x68, 0x7b, 0x4f, 0x92, 0x00},
                               load[] = {0x83, 0xec, 0x08, 0x8b, 0x44, 0x24, 0x10}, pcall[] = {0x8b, 0x44, 0x24, 0x10, 0x83, 0xec, 0x08};
    unsigned char* at = (unsigned char*)0x475439;
    if (GetModuleHandleA(nullptr) != (HMODULE)0x400000 || memcmp(at, call, 5) || memcmp((void*)0x451900, run, 7) ||
        memcmp((void*)0x8d5df0, load, 7) || memcmp((void*)0x8d4ed0, pcall, 7)) { log("script: this game.exe is different, flame, jetpack smoke and steam stay off"); return false; }
    DWORD old; if (!VirtualProtect(at, 5, PAGE_EXECUTE_READWRITE, &old)) return false;
    *(int*)(at + 1) = (int)((unsigned char*)h_run - (at + 5));
    VirtualProtect(at, 5, old, &old); FlushInstructionCache(GetCurrentProcess(), at, 5);
    return true;
}
