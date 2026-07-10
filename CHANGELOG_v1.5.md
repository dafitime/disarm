# Disarm v1.5 — Changelog

## New: Kick
Right-click (or hold right-click) a loose weapon on the ground to bring up a
small menu with two options:
- **Pickup** — walk over and pick it up, same as normal.
- **Kick** — walk over and kick it further away, in whatever direction your
  character is facing. Distance is randomized and won't send it clipping
  through walls or floors.

Items that would count as theft to take show their Pickup option in red, and
picking them up quickly (without deliberately opening this menu) now
correctly requires holding Alt, matching how theft works everywhere else in
the game.

## New: Knockout Weapon Drop
Knocked-out characters now have a chance to drop their weapon on the spot —
their main weapon if it happens outdoors, their sidearm/crossbow if indoors.
Higher Strength and Athletics make this less likely; weaker characters are
more likely to lose their grip.

## New: Smarter AI Rearming
Characters you've disarmed will now make a genuine effort to go grab a
replacement weapon while they're still fighting, instead of the inconsistent
behavior vanilla sometimes shows.

## New Settings
- Enable Kick
- Kick Distance
- Allow AI Rearm
- Enable KO Weapon Drop
- KO Drop Chance Multiplier

## Notes
- All new features can be individually toggled off in the settings tab if
  you just want the original Disarm behavior.
- Feedback on the KO drop chance and rearm behavior is especially welcome —
  the default numbers are a starting point, not a final balance pass.
