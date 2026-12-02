# Provenance

A race overhaul for Skyrim SE/AE (1.5.97, 1.6.1170, and 1.7.104). Light plugin (`Provenance.esp`) plus SKSE DLL, built on CommonLibSSE-NG.

Author: Apodeictic

[Interactive Race Explorer](https://akryllic.github.io/Provenance/) | [GitHub Wiki](https://github.com/Akryllic/Provenance/wiki)

Every race trades a strength for a weakness, and each has an ability that answers its own drawback.
Most of the behaviour that used to live in Papyrus now runs in C++.

## What it does

- **Per-race attribute gains on level up.** Vanilla gives +10 of whichever attribute you pick. Each
  race gets its own spread instead.
- **Racial passives and drawbacks**, on records rather than scripts wherever the engine allows it. One
  toggle turns every drawback off, and drawbacks can be halved and overcome through skill and perk mastery.
- **Triggered racial abilities.** No Powers menu. You do something in ordinary play and the ability
  answers.
- **Racial counter HUD** and **in-game configuration** through FLICK, on My Bloodline,
  Gameplay & Balance, Level-Up Attributes, and Diagnostics pages. Menu edits write straight back to the
  INI so a modlist author can configure a list in game and ship the result.
- **The Green Pact.** A Bosmer cannot harvest plants, and the refusal shows on the crosshair before
  you press rather than after.

## Requirements

- SKSE
- Address Library for SKSE Plugins
- powerofthree's Tweaks, for editor ID lookup at runtime
- Actor Value Generator, for per-actor stacking counters
- FLICK, optional. Adds the in-game settings menu, My Bloodline card, and racial counter HUD; without it
  everything still works via INI
- Paths of Empyrean, optional. Install the bundled `Provenance - Paths of Empyrean.esp` ESL patch so
  drawback mastery exits target PoE perks instead of vanilla perks and skills
- Precision, optional. With it Bloodthirst scales on the damage a blow deals rather than on max health
- Core Impact Framework, optional. Layers Orsimer Bloodthirst gore audio onto melee hits via `HM_Bloodthirst.json`
- TK Dodge RE (with TK Dodge Addon), optional. Lets combat dodges build Khajiit and Redguard stacks
- Woodcutting Tweaks, optional. Extends Bosmer Green Pact refusals to trees in `ANDR_ChoppableTreeList`

## Configuration

`Data/SKSE/Plugins/Provenance.ini`.

`[Settings]` holds what a new game starts each menu option at. Changing an option in game writes back
to the INI. `[Default]` covers any race the file does not name, including modded ones, and adding a
section named after a race's EditorID makes it appear on the Level-Up Attributes page at the next load.

## Building

```
cmake --preset release
cmake --build build/release
```

Needs CMake, vcpkg with `VCPKG_ROOT` set, and CommonLibSSE-NG with `COMMONLIB_SSE_FOLDER` set.

## License

GPL-3.0. See [LICENSE](LICENSE).

CommonLibSSE-NG is GPL-3.0-or-later from its v5.0.0 release onward, which is what this plugin links.
The bundled Actor Value Generator header is Apache-2.0, whose notice stands.

## Credits

- [CharmedBaryon](https://github.com/CharmedBaryon/CommonLibSSE-NG) and
  [alandtse](https://github.com/alandtse/CommonLibSSE-NG) for CommonLibSSE-NG
- [powerofthree](https://www.nexusmods.com/skyrimspecialedition/mods/51073) for po3's Tweaks
- [NoahBoddie](https://www.nexusmods.com/skyrimspecialedition/mods/84743) for Actor Value Generator
- [Fuzzlesz](https://www.nexusmods.com/skyrimspecialedition/mods/181603) for FLICK
- [Ersh](https://www.nexusmods.com/skyrimspecialedition/mods/72347) for Precision
- [Chequered Ink](https://www.dafont.com/arcane-nine.font) for the Arcane Nine typeface (100% Free), pre-baked as a raster HUD glyph atlas
