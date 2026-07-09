# DisarmTool

A KenshiLib / RE_Kenshi plugin that strips the equipped weapon(s) off the
selected character and drops them on the ground in one keypress — so you can
disarm a downed enemy without the manual loot → grab weapon → drop dance.

By default it acts on the character you've clicked (and any multi-selected
units), **non-player characters only**, and **drops** the weapons on the ground.

## Default controls

- **F10** — disarm the current selection.
- A small draggable **"Disarm Tool"** window with a *Disarm selected* button
  also appears (a guaranteed-safe trigger). Disable it once you trust the
  hotkey by setting `ENABLE_BUTTON 0`.

## Configuration

All toggles are `#define`s at the top of `DisarmTool.cpp`:

| Define | Default | Meaning |
| --- | --- | --- |
| `DISARM_HOTKEY` | `VK_F10` | Hotkey (any Windows VK_ code). |
| `ENABLE_HOTKEY` | `1` | Bind the hotkey. |
| `ENABLE_BUTTON` | `1` | Show the on-screen button. |
| `DESTROY_WEAPONS` | `0` | `0` drop on ground, `1` delete the weapon. |
| `ALLOW_DISARM_OWN` | `0` | `0` enemies/NPCs only, `1` allow your own squad. |

## Building

KenshiLib plugins **must** be compiled with the Visual Studio 2010 (v100)
compiler, driven from VS 2019+. See the example repo's setup notes:
https://github.com/BFrizzleFoShizzle/KenshiLib_Examples
and the community guide:
https://github.com/weisspure/re_kenshi-working-solution/blob/main/README.md

1. Install RE_Kenshi 0.3.1+ and the KenshiLib SDK/deps.
2. Set the env vars the build expects: `KENSHILIB_DIR`, `KENSHILIB_DEPS_DIR`,
   `BOOST_INCLUDE_PATH`, `DXSDK_DIR`.
3. Open `DisarmTool.vcxproj`, build **Release | x64**. (Debug is broken in the
   examples; build Release.)
4. Output is `DisarmTool.dll`.

## Installing

1. Copy the built `DisarmTool.dll` into the `DisarmTool/` mod folder
   (next to `RE_Kenshi.json`).
2. Put that `DisarmTool/` folder in your Kenshi `mods/` directory.
3. Enable the `DisarmTool` mod in the launcher, with RE_Kenshi active.

`RE_Kenshi.json` already lists `DisarmTool.dll`, so RE_Kenshi will load it.

## How it works

- `ou->player->selectedCharacter` + `selectedCharacters` → the target set.
- `Character::getInventory()->getEquippedWeapons(...)` → the equipped weapons.
- `Inventory::dropItem(...)` (or `removeItemAutoDestroy`) → remove them.
- Hotkey is polled in a hook on `GameWorld::mainLoop_GPUSensitiveStuff`
  (edge-detected, gated on `controlEnabled`); the button hooks the
  `TitleScreen` constructor, both following the KenshiLib examples.

## Caveats

- **Version-locked.** The KenshiLib headers carry hardcoded addresses for a
  specific Kenshi build (the one RE_Kenshi targets). It won't load on a
  different patch.
- The on-screen window persists from the main menu into the game (same
  behavior as the KillButton example); drag it out of the way or disable it.
- If you ever see instability from the hotkey path, the button runs in the
  UI-callback context (the proven-safe path) and does the exact same thing.
