# Provenance

A race overhaul for Skyrim SE/AE (1.5.97, 1.6.1170, and 1.7.104). Light plugin (`Provenance.esp`), packed VFX archive (`Provenance.bsa`), and SKSE DLL, built on CommonLibSSE-NG.

Author: Apodeictic

[Interactive Race Explorer](https://akryllic.github.io/Provenance/)

Every race trades a strength for a weakness, and each has a reactive ability that answers its own drawback.
All active combat loops, counters, timers, menus, and HUD rendering run natively in C++ and record conditions with zero Papyrus polling.

## What it does

- **Ten reactive racial kits.** No Greater Powers and no Powers menu. Abilities trigger directly from combat cadence, spell absorption, stealth pounces, stance combos, and crisis thresholds.
- **Earned drawback mastery.** Every racial weakness starts as a real early-game constraint, halves and clears through base skill or perk mastery, or turns off cleanly via `RacialDrawbacks = 0` while leaving all racial positives active.
- **Per-race attribute growth & NPC isolation.** Playable `RACE` records stay at `50/50/50` so humanoid NPCs keep vanilla pools, while the player starts from `Player (00000007)` offsets (`+40/+10/+40`) plus `Apo_Prov_Core_PlayerStatsAb` (reconciled in memory on load and new game so Quick Start and Alternate Start mods keep their outfits and inventories). Each race receives a bounded 30-point level-up spread and survival-scaled Carry Weight (`150` to `200` living, `+15` vampire), with `ReconcileSurvivalCarryWeight = 1` deduplicating flat Survival Mode Carry Weight penalties.
- **Racial counter HUD, overhead marks & combat VFX/audio** through FLICK (`1.8+`), across **My Bloodline**, **Gameplay & Balance**, **Level-Up Attributes**, and **Diagnostics** pages. Features pre-centred race emblems (`emblem_atlas.png`), TrueHUD-aware floating **Overhead Marks** with a clockwise diamond timer ring, bloodline combat VFX/audio cues (including Dunmer's custom procedural *Veloth's Pyre* shockwave packed in `Provenance.bsa`), and optional read-only theme/layout/VFX sidecars (`Provenance_Theme.ini`, `Provenance_Layout.ini`, `Provenance_VFX.ini`). Menu edits write straight back to `Data/SKSE/Plugins/Provenance.ini`.
- **The Green Pact.** Blocks Bosmer plant harvesting and woodcutting across `TESFlora`, `TESObjectTREE`, `TESObjectACTI`, `TESFurniture`, and `TESObjectREFR::ActivateRef` without breaking Invisibility, unwraps leveled-list (`LVLI`) produce up to 4 levels deep, spares quest-essential flora, defaults to misclick-safe harvest refusal (`bCastPenaltySpell = 0`), warns clearly on the crosshair for forbidden flora, trees, woodcutting stations, and loose plant foods, delivers a one-time post-chargen onboarding MessageBox with the *Tenets of the Green Pact* book, tracks a live **Green Pact Ledger** and deduplicated **Recent Diet & Pact History** on FLICK's **My Bloodline** page, ships `Data/Provenance_FLM.ini` for FormList Manipulator, and exports `Provenance_IsGreenPactForbidden` and `ProvenanceAPI` v1 for external SKSE plugins.

## Requirements

- SKSE64
- Address Library for SKSE Plugins
- powerofthree's Tweaks, for runtime EditorID lookup
- Actor Value Generator, for per-actor stacking counters
- FLICK (`1.8+`), optional. Adds the F7 settings menu, My Bloodline card, and racial counter HUD; without it everything runs via `Provenance.ini`
- FormList Manipulator (FLM), optional. Loads bundled `Data/Provenance_FLM.ini` (`33` plugin-guarded filters covering `1,011` flora, tree, ingredient, and food forms across WardenWood, Nature of the Wild Lands, Beyond Skyrim: Bruma, More Plantable Plants for Creation Club, Interesting NPCs, Vigilant, Creation Club, Extended Cut: Saints and Seducers, and world overhauls; inert when FLM is absent)
- Optional FOMOD ESL patch suite (`14` zero-ITM patches): **Paths of Empyrean** (`Provenance - Paths of Empyrean.esp`), the **SimonRim Suite** (`9` modular patches covering **Adamant** & **Mysticism**, **Hand to Hand** with automatic non-brawler skill remaps, **Apprentice** Simon's Cut and Standard `app_traits.json` variants plus `+50` H/M/S `Versatile` trait bloodline swap, **Scion**, **Stormcrown**, and **Gourmet**), **Racial Body Morphs** (with automatic Apprentice and Hand to Hand combo patches), and **Disable Racial Load Screens**
- Vel'dun UI, optional. Supported via read-only `Provenance_Theme.ini` and `Provenance_Layout.ini` FOMOD presets (Palette Only, plus Bottom and Top HUD alignments for `16:9`, `21:9`, and `32:9`)
- Light Placer, optional. Loads bundled `Data/LightPlacer/Provenance/veloths_pyre_ring.json` for dynamic point-light illumination during Dunmer's *Veloth's Pyre* eruption
- Precision, optional. Scales Orsimer Bloodthirst off computed blow damage (capped at `1.25x` the max-Health share) instead of max Health
- Core Impact Framework, optional. Layers Orsimer Bloodthirst gore impact audio onto melee hits via `HM_Bloodthirst.json`
- TK Dodge RE (with TK Dodge RE Addon), optional. Feeds combat dodges into Redguard and Khajiit counters and applies Redguard's `25%` dodge cost reduction; when TK Dodge RE is absent, Redguard weapon bashes/blocks and Khajiit bashes/sprinting strikes feed stacks natively
- Woodcutting Tweaks, optional. Extends Bosmer Green Pact refusals to trees in `ANDR_ChoppableTreeList` and `ANDR_TreeLog_MISC`

## Configuration & Cross-DLL Interop

`Data/SKSE/Plugins/Provenance.ini`.

`[Settings]` holds the defaults applied to new games (or every load when `ForceOnLoad = 1`), `[GreenPact]` configures harvest notifications and `ExtraForbiddenForms`, and `[Default]` plus per-race `[<RaceEditorID>]` sections define level-up attribute spreads (adding any modded race's EditorID section exposes it on the FLICK **Level-Up Attributes** page on the next launch).

External SKSE plugins can query Bosmer Green Pact blocks and Provenance's combat state (`include/ProvenanceAPI.h`, API v1) without linking an import library:

```cpp
// Resolve via GetModuleHandleW(L"Provenance.dll") + GetProcAddress:
//   Provenance_GetAPIVersion / Provenance_GetMomentumRatio / Provenance_AddMomentum
//   Provenance_PauseDecay / Provenance_SetDecayMultiplier / Provenance_GetRawDrawbackStage
//   Provenance_GetLastWindUpCounterMs / Provenance_GetLastCrisisSurgeMs
//   Provenance_IsGreenPactActive / Provenance_IsGreenPactForbidden(RE::TESObjectREFR*)
```

## Building

```
cmake --preset release
cmake --build build/release
```

Needs CMake, vcpkg with `VCPKG_ROOT` set, and CommonLibSSE-NG (`v19.0.0+`) with `COMMONLIB_SSE_FOLDER` set.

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
- [Seb263](https://www.nexusmods.com/skyrimspecialedition/mods/148388) for [Core Impact Framework](https://www.nexusmods.com/skyrimspecialedition/mods/146873) and Bloodthirst gore impact audio from Sanguine Symphony, used under its asset-use terms
- [Chequered Ink](https://www.dafont.com/arcane-nine.font) for the Arcane Nine typeface (100% Free), pre-baked as a raster HUD glyph atlas
- [game-icons.net](https://game-icons.net/) (CC BY 3.0) for the pre-centred HUD and bloodline card race emblems (`emblem_atlas.png`)
- Nithog (Vel'dun UI) and ItzIvy for optional Vel'dun UI theme palette alignment
