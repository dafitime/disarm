# Disarm

A native code plugin for Kenshi, built on RE_Kenshi and KenshiLib by BFrizzleFoShizzle.

Disarm lets you take a weapon off a downed, sleeping, or unaware enemy without the vanilla loot into inventory then drop it back out routine. Right click a valid target, select Disarm, and the weapon drops straight to the ground. Doing this is not treated as stealing.

## Features

**Disarm**
Right click a downed, sleeping, or unaware enemy while sneaking. A Disarm row appears in the context menu with your success chance, based on your Thievery and Stealth skills against the target. Success trains your skill and drops the weapon with no theft flag. Failure wakes the target and marks you as a thief, same as getting caught stealing.

**Kick**
Right click, or hold right click, a loose weapon on the ground to open a small menu with two options: Pickup, or Kick it further away. Kick distance is randomized and will not clip through walls or floors.

**Knockout Weapon Drop**
Knocked out characters have a chance to drop whatever weapon they were actually wielding. Higher Strength and Athletics make this less likely. This is on by default and applies to any character in the game, not just ones you personally knock out.

**AI Rearming (Beta)**
Characters you have disarmed will try to grab a replacement weapon once they are back on their feet, instead of relying on inconsistent vanilla behavior. Off by default. It depends on reading the game's internal state text, which has only been tested in English.

## Settings

All settings are configurable in game through a Disarm tab in the Options menu.

| Setting | Default | Notes |
| --- | --- | --- |
| Enable Disarm | On | Master toggle |
| Chance Multiplier | 1.0 | Scales the Disarm success chance |
| Destroy Instead Of Drop | Off | Delete the weapon instead of dropping it |
| Enable Kick | On | |
| Kick Distance | 25 | Base distance a kicked weapon travels |
| Enable KO Weapon Drop | On | |
| KO Drop Chance Multiplier | 1.0 | |
| Allow Stolen Flag | On | Whether disarmed weapons can be flagged as stolen if picked up later |
| Allow On Own Squad | Off | Lets Disarm, Kick, and KO Weapon Drop apply to your own squad too |
| Allow AI Rearm (Beta) | Off | See AI Rearming above |

## Building

This plugin must be compiled with the Visual Studio 2010 (v100) toolset, driven from a newer Visual Studio.

1. Install RE_Kenshi 0.3.1 or newer.
2. Set up the KenshiLib SDK and dependencies. See https://github.com/BFrizzleFoShizzle/KenshiLib and https://github.com/BFrizzleFoShizzle/KenshiLib_Examples for setup instructions.
3. Set the environment variables the build expects: `KENSHILIB_DIR`, `KENSHILIB_DEPS_DIR`, `BOOST_INCLUDE_PATH`.
4. Open `Disarm.vcxproj` and build Release, x64. Debug is not supported.
5. Output is `Disarm.dll`.

## Installing

1. Copy `Disarm.dll` into a `Disarm` folder inside your Kenshi `mods` directory, alongside a `RE_Kenshi.json` file listing the plugin.
2. Enable the Disarm mod in the Kenshi launcher, with RE_Kenshi active.

## Bug reports

If something breaks, please include:
- Your Kenshi version and RE_Kenshi version, both printed at the top of `RE_Kenshi_log.txt`.
- All lines containing `Disarm:` from that log for the session where it happened.
- What you did, what you expected, and what happened instead.

The log file lives next to your Kenshi executable.

## License

This project is licensed under the GNU General Public License v3.0. See the `LICENSE` file for the full text.
