#include "PCH.h"
#include "MenuInternal.h"

namespace MenuDetail
{
    // Both Paths of Empyrean patch exits and standalone Provenance.esp exits live side by side so the card matches whichever plugin set is active
    const std::vector<RaceSpec>& RaceSpecs()
    {
        using AV = RE::ActorValue;

        static const std::vector<RaceSpec> specs = {
            { "OrcRace",
                {
                    { .text = "Healing spells are 50% less effective, and non-combat spells cost 15% more Magicka.",
                        .poe = { .halve = { { { AV::kRestoration, 50.0f } }, { "Respite", "PoE_PERK_RES_Paladin" } },
                            .overcome = { { { AV::kRestoration, 75.0f } }, { "PoE_PERK_RES_Urgency" } } },
                        .standalone = { .halve = { { { AV::kRestoration, 50.0f } }, { "Respite" } },
                            .overcome = { { { AV::kRestoration, 75.0f } }, {} } } },
                } },
            { "RedguardRace",
                {
                    { .text = "In Heavy Armour, spells deal 20% more damage to you.",
                        .poe = { .halve = { {}, { "IWP_PERK_HARM_ReflectiveCarapace" } },
                            .overcome = { {}, { "Conditioning" } } },
                        .standalone = { .halve = { { { AV::kHeavyArmor, 35.0f } }, {} },
                            .overcome = { {}, { "Conditioning" } } } },
                    { .text = "Conjuration spells cost 25% more Magicka.",
                        .poe = { .overcome = { {}, { "PoE_PERK_CON_StudentConjuration2" } } },
                        .standalone = { .overcome = { { { AV::kConjuration, 50.0f } }, {} } } },
                    { .text = "Illusion spells cost 25% more Magicka.",
                        .poe = { .overcome = { {}, { "PoE_PERK_ILL_StudentIllusion2" } } },
                        .standalone = { .overcome = { { { AV::kIllusion, 50.0f } }, {} } } },
                } },
            { "WoodElfRace",
                {
                    { .text = "Melee hits on unmarked enemies within reach deal 15% less damage, or 20% less with Two-Handed.",
                        .poe = { .halve = { { { AV::kOneHanded, 50.0f }, { AV::kTwoHanded, 50.0f } }, {} },
                            .overcome = { { { AV::kOneHanded, 75.0f }, { AV::kTwoHanded, 75.0f } }, {} } },
                        .standalone = { .halve = { { { AV::kOneHanded, 50.0f }, { AV::kTwoHanded, 50.0f } }, {} },
                            .overcome = { { { AV::kOneHanded, 75.0f }, { AV::kTwoHanded, 75.0f } }, {} } },
                        .note = "No penalty against a target marked by your arrows." },
                    { .text = "The Green Pact: no harvesting or woodcutting, and eating forbidden food cancels food benefits for 90 minutes.",
                        .greenPact = true },
                } },
            { "KhajiitRace",
                {
                    { .text = "Heavy Armour gives 35% less armour, and a heavy cuirass slows Stamina regeneration by 25%.",
                        .poe = { .halve = { {}, { "IWP_PERK_HARM_Trainee2" } },
                            .overcome = { {}, { "Conditioning" } },
                            .materialPerk = "IWP_PERK_HARM_HeavyMaterialMastery" },
                        .standalone = { .halve = { { { AV::kHeavyArmor, 50.0f } }, {} },
                            .overcome = { {}, { "Conditioning" } },
                            .materialSkill = SkillGate{ AV::kHeavyArmor, 25.0f } } },
                    { .text = "Unblocked enemy power attacks deal 15% more damage to you.",
                        .poe = { .halve = { { { AV::kLightArmor, 50.0f }, { AV::kHeavyArmor, 50.0f } }, {} },
                            .overcome = { {},
                                { "PoE_PERK_LARM_QuickReflexes", "PoE_PERK_LARM_Evasive", "IWP_PERK_HARM_Bulwark" } } },
                        // Standalone overcomes at 20/30 before any 50 halve band could ever apply, so track the real exit directly
                        .standalone = { .overcome = { { { AV::kLightArmor, 30.0f }, { AV::kHeavyArmor, 20.0f } }, {} } } },
                } },
            { "HighElfRace",
                {
                    { .text = "Magic Resistance is 25% lower, and below 25% Magicka you take 20% more physical damage.",
                        .poe = { .overcome = { {}, { "PoE_PERK_ALT_MagicResistance", "PoE_PERK_ALT_AetherialShield" } } },
                        .standalone = { .overcome = { { { AV::kAlteration, 40.0f } }, {} } },
                        .accommodation = Accommodation::kSiphon },
                } },
            { "BretonRace",
                {
                    { .text = "Physical armour gives 20% less armour.",
                        .poe = { .halve = { { { AV::kLightArmor, 50.0f }, { AV::kHeavyArmor, 50.0f } }, {} },
                            .overcome = { {},
                                { "PoE_PERK_LARM_LightMatchingSet2", "IWP_PERK_HARM_HeavyMatchingSet2" } } },
                        .standalone = { .halve = { { { AV::kLightArmor, 50.0f }, { AV::kHeavyArmor, 50.0f } }, {} },
                            .overcome = { {}, { "MatchingSet", "MatchingSetHeavy" } } },
                        .note = "No penalty in robes once you have Mage Armor (Alteration 30)." },
                    { .text = "Below 50% Magicka, your weapons deal 15% less physical damage.",
                        .poe = { .overcome = { {}, { "PoE_PERK_1H_WeavingDance", "PoE_PERK_BLOCK_Conduit" } } },
                        .standalone = { .overcome = { { { AV::kOneHanded, 60.0f }, { AV::kBlock, 60.0f } }, {} } },
                        .accommodation = Accommodation::kBoundWeapon },
                } },
            { "DarkElfRace",
                {
                    { .text = "Frost and Shock spells are 30% weaker, and Frost Resistance is 15% lower.",
                        .poe = { .halve = { {}, { "PoE_PERK_DES_Elementalist", "AugmentedFrost60", "AugmentedShock60" } },
                            .overcome = { {}, { "PoE_PERK_DES_ForceOfNature" } } },
                        .standalone = { .halve = { {}, { "AugmentedFrost60", "AugmentedShock60" } },
                            .overcome = { { { AV::kDestruction, 60.0f } }, {} } } },
                } },
            { "NordRace",
                {
                    { .text = "Above 85% Health, you take 20% more physical damage.",
                        .poe = { .overcome = { {}, { "IWP_PERK_HARM_Bulwark", "PoE_PERK_LARM_BattleRush1" } } },
                        .standalone = { .overcome = { { { AV::kHeavyArmor, 20.0f }, { AV::kLightArmor, 25.0f } }, {} } },
                        .accommodation = Accommodation::kMettle,
                        .note = "Shaken off at 3 stacks of Sovngarde's Mettle." },
                    { .text = "Health regeneration pauses above 70% Health.",
                        .poe = { .overcome = { {}, { "Conditioning", "PoE_PERK_LARM_LightMatchingSet2" } } },
                        .standalone = { .overcome = { {}, { "Conditioning", "MatchingSet" } } },
                        .accommodation = Accommodation::kMettleCombat,
                        .note = "Lifted in combat at 3 stacks of Sovngarde's Mettle." },
                    { .text = "Magic Resistance is 15% lower.",
                        .poe = { .overcome = { {},
                            { "IWP_PERK_HARM_ReflectiveCarapace", "PoE_PERK_LARM_ElusiveZephyr",
                                "ISP_PERK_SPEECH_Dovahziil" } } },
                        .standalone = { .overcome = {
                            { { AV::kHeavyArmor, 35.0f }, { AV::kLightArmor, 50.0f }, { AV::kSpeech, 30.0f } }, {} } } },
                } },
            { "ArgonianRace",
                {
                    { .text = "You take 25% more Frost damage.",
                        .poe = { .halve = { {},
                            { "PoE_PERK_LARM_LightMaterialMastery", "IWP_PERK_HARM_HeavyMaterialMastery",
                                "PoE_PERK_RES_AuroraShield" } },
                            .overcome = { {}, { "PoE_PERK_LARM_LightMatchingSet2", "Conditioning" } } },
                        .standalone = { .halve = {
                            { { AV::kLightArmor, 25.0f }, { AV::kHeavyArmor, 25.0f }, { AV::kRestoration, 40.0f } }, {} },
                            .overcome = { {}, { "MatchingSet", "Conditioning" } } } },
                    { .text = "Stamina potions are 30% weaker.",
                        .poe = { .overcome = { {}, { "ISP_PERK_ALCH_LongLasting" } } },
                        .standalone = { .overcome = { { { AV::kAlchemy, 45.0f } }, {} } } },
                } },
            { "ImperialRace",
                {
                    { .text = "Above 50% Health or Stamina, Health and Stamina potions are 40% weaker.",
                        .poe = { .overcome = { {}, { "ISP_PERK_ALCH_WhiteWitchery", "ISP_PERK_ALCH_LongLasting" } } },
                        .standalone = { .overcome = { { { AV::kAlchemy, 20.0f } }, {} } } },
                    { .text = "Sneak attacks deal 25% less damage.",
                        .poe = { .overcome = { { { AV::kSneak, 50.0f } }, {} } },
                        .standalone = { .overcome = { { { AV::kSneak, 50.0f } }, {} } } },
                    { .text = "Bows, not crossbows, draw 20% slower.",
                        .poe = { .overcome = { { { AV::kArchery, 50.0f } }, { "QuickShot" } } },
                        .standalone = { .overcome = { { { AV::kArchery, 50.0f } }, { "QuickShot" } } } },
                } },
        };
        return specs;
    }
}
