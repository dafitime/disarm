# Changelog

## v1.6

### Fixed
- Knockout Weapon Drop was only triggering on one of the game's three knocked out states, so most real knockouts in a chaotic fight were missed. It now triggers on all three.
- Knockout Weapon Drop now drops whatever weapon a character was actually wielding instead of guessing based on indoors or outdoors.
- Fixed a case where an unarmed character could be affected by Knockout Weapon Drop with no real weapon to drop.
- Kick now correctly interrupts a character who is administering first aid, instead of getting queued up behind it.
- Animals, including pets and pack beasts, could previously trigger or be affected by Disarm and Kick. Both are human only now.
- Fixed the Disarm percentage text appearing dimmer than it should on Dark UI skins.

### Changed
- Knockout Weapon Drop is no longer marked experimental and is on by default.
- AI Rearming has been promoted from Experimental to Beta. It now reliably wins out over a character's own AI, respects higher priority behavior like first aid or active combat, and skips characters who are better off unarmed. Still Beta because it depends on reading the game's internal state text, which is untested outside English.
- Settings reorganized. All Allow toggles are grouped at the bottom, with Allow AI Rearm last.

### Known issues
- AI Rearming is Beta and off by default for the localization reason above.
- The Dark UI percentage text position, reported as shifted left, is still unresolved.

## v1.5

### Added
- Kick: right click, or hold right click, a loose weapon to open a menu with Pickup and Kick options.
- Kick distance is randomized and will not clip through walls, floors, or foundations.
- The Kick menu also triggers off the item's floating name label, not just the 3D model.
- The Kick menu supports press, hold, drag, release, matching the native context menu.
- While the Kick menu is open your character cannot be given a new order out from under it.
- Items that would count as theft show their Pickup option in red.
- Knockout Weapon Drop: knocked out characters have a chance to drop their weapon.
- Smarter AI Rearming, experimental and off by default.
- New settings: Enable Kick, Kick Distance, Enable KO Weapon Drop, KO Drop Chance Multiplier, Allow Stolen Flag, Allow On Own Squad, Allow AI Rearm.

### Changed
- Sneak disarm success chance now blends Thievery and Stealth instead of Stealth alone.
- Right click hold time for the Kick menu is shorter and snappier.

### Fixed
- Picking up a theft item via a quick click now correctly requires holding Alt.

## v1.3

- Dark UI percentage text positioning and color fixes.

## v1.2

- Rebalanced the Disarm success chance formula.

## v1.1

- Vanilla and Dark UI layout fixes, localization and color fixes.
