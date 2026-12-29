# Infernal PhysX fix

Re-enables the AGEIA PhysX card effects in *Infernal* (2007) without a PhysX card, and adds three effects that are in the game's files but were never visible in the released game.

**Re-enabled:** the game's hardware fluids, such as water, wine, fire and the fluid parts of explosions and beams.
**Never seen before:** a fluid flame on flamethrowers, smoke trails behind jetpack enemies, and steam in the Tubes level.

The fluids run on an NVIDIA GPU, or on the CPU when that is not possible.

## Requirements

- *Infernal* for PC. No game files are included here.
- NVIDIA's free **PhysX Legacy System Software** (it contains the PhysX 2.8.4 runtime) and the AGEIA 2.5.2 runtime that the game installs.
- For GPU fluids: a GeForce with 32-bit GPU PhysX (RTX 40 series or older). Otherwise the CPU is used.

Tested with an RTX 4080 SUPER and one `game.exe` (MD5 `53e72809b9c97ed254cf1c34f688b667`, before the 4 GB flag). With a different `game.exe` the three added effects, the faster updates and the finer water switch themselves off; the rest does not depend on the version, but has not been tested with others.

## Install

1. Download the zip from [Releases](https://github.com/MarkPremier/Infernal-PhysX-Fix/releases) and extract it to its own folder. Do not copy the files over the game's by hand.
2. Close the game and run `Install.cmd "X:\path\to\Infernal\game"`. If the extracted folder is inside the `game` folder, a double-click is enough.

`Uninstall.cmd` works the same way and puts the original files back.

The installer keeps what it replaces:

| File | What happens |
|---|---|
| `PhysXLoader.dll` | replaced; the original becomes `PhysXLoader_original.dll` |
| `game.exe` | gets the "large address aware" flag (4 GB instead of 2 GB); the original is kept as `game.exe.physxfix-backup` |
| `InfernalPhysX.ini` | added; an existing one is not overwritten |

## Settings (`InfernalPhysX.ini`)

- `Mode`: `auto` (GPU, otherwise CPU), `gpu` (same as auto), `cpu`, `off`
- `Log`: `0` off, `1` normal, `2` adds details about every fluid (`InfernalPhysX.log`)
- `Rate`: most effect updates per second (default 120). Effects are updated on every frame up to this. `0` = as the original game, about 25
- `MaxTriangleEdge`: level triangles with a longer edge, in metres, are split before they are used for fluid collision

GPU mode needs the 4 GB flag. Without it `auto` uses the CPU. If neither works, the game is told that there is no card, as before.

## Window mode

The game has its own window mode: start `game.exe window`. The size is `ScreenWidth` and `ScreenHeight` in `standard_game.feel`, and it must be smaller than the desktop.

## How it works

- The game asks PhysX for a card (`getHWVersion`) before it creates any fluid. The proxy answers yes to the game, and gives the true answer to PhysX itself and to the game's cloth code, so cloth stays in software.
- PhysX 2.5.2 has no software fluids. The proxy gives the game its own `NxFluid` and `NxFluidEmitter` objects, backed by a second scene in PhysX 2.8.4. Particles are copied into the game's buffers each step and the game draws them itself.
- Static level geometry is copied into the second scene. Characters and loose props get copies that follow them on every physics step, so fluids splash off them.
- The game also asks for its loose effect pieces, such as the wood splinters of a barrel, to be simulated on the card. PhysX refuses that without one, and the game then shows them hanging in the air. The fix has them simulated in software instead (`PhysXLoader.cpp`).
- The game updates its effects scene only about 25 times a second, however fast it draws. The fix does one step on every frame (`rate.cpp`), as long as the frame, and waits for the result, because the game skips its own updates of that scene while it is busy. Only the effects scene is changed; the main physics keeps its own rate. This also needs the known `game.exe`.
- The 2.8.4 core is loaded through `PhysXUpdateLoader.dll`. NVIDIA's `PhysXLoader.dll` depends on the registry value `PhysXCore Path`, which the old AGEIA installer can point at the wrong folder.
- The kernel radius multiplier is capped at 2.4. The explosion and beam effects ask for 40, which overflows the solver's triangle limit on the GPU and stalls the CPU.
- 10 game units are 1 metre.
- Water and wine (`water.cpp`) are made of about six times as many, smaller drops than the effect files ask for, with a finer surface, so they look like liquid instead of fog. The amount stays about the same. The restaurant's water columns also start slightly lower and as wide as the glass, the puddle stays one second longer, and the painted white splash that hid the water is thinned out. This needs the known `game.exe`.
- The effect files set how a fluid bounces off the level, but not off moving objects, where PhysX then uses a much higher default. The fix uses the level's values for both.

## Three effects the finished game never shows

`Fluid-Flame`, `Fluid-JetPack-Smoke` and `Fluid_Tubes_02_PION` are in the game files, but the released game cannot draw them and nothing starts them. The fix does both:

- **Drawing** (`sprites.cpp`): particles are drawn as camera-facing sprites through the game's own effect pool, with the textures, sizes and colours from the effect files.
- **Flamethrower flame**: attached to the barrel of every flamethrower, inside the jet that the game shows itself. It does no damage of its own. With the values from the unfinished effect file it flies at 20 m/s in a flat line, out of the game's own jet, as single upright sprites. The game's jet is made of small physical bodies that carry painted flames; the fluid now flies like them (10 m/s, 40 % of gravity, both measured in the game), its particles do not push each other, and the sprites lie along their flight. Where it touches something it fans out along the surface, about 0.6 m to each side, and burns out within 0.4 seconds. The fan is an addition of this fix.
- **Jetpack smoke**: attached to the back of jetpack enemies while they fly. The spot is an estimate, taken from the game's own rear exhaust. It fades after one second, as in the effect file, and collides with the level and with objects.
- **Tubes steam**: `Fluid_Tubes_02_PION` stands in the Tubes level under a ceiling grate; the fix switches it on.

The connections are a short Lua script inside the DLL (`script.cpp`), run after the game's own `global.luc`. No game script is changed. This part checks the code of `game.exe` first and stays off if it is a different version. Saves made with the fix also load without it.

## Where to look

| Effect | Levels |
|---|---|
| Flamethrower flame | Restaurant (`Level_00_A`), Steelworks Inside (`Level_03_B`) |
| Jetpack smoke | Ambush (`Level_02_A`), Tubes (`Level_02_B`), Pump Station (`Level_02_C`) |
| Tubes steam | Tubes (`Level_02_B`) |

## Known limits

- The three added effects were tested in scripted scenes in the Tubes level, not in a full playthrough.
- The Tubes steam can turn the screen almost white for a moment when the camera is inside it.
- Fluids bounce off moving objects but do not push them. Characters are simple upright capsules, as in the game's own physics.
- Cloth stays in software, as in the original game without a card.

## Build and test

`build.cmd` builds `build\PhysXLoader.dll` and the test program (Visual Studio, x86). It needs the PhysX 2.8.4 SDK headers in `sdk284\`, which are not included.
`tests\run.ps1 -Game "X:\path\to\Infernal\game" -Modes gpu,cpu,off` runs every fluid template outside the game.

## License

MIT, see [LICENSE](LICENSE). It covers this project only, not the game or the PhysX runtimes.
