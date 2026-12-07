#include "PCH.h"
#include "Menu.h"
#include "MenuInternal.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <format>
#include <iterator>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "GreenPact.h"
#include "Hud.h"
#include "Racials.h"
#include "Settings.h"

namespace MenuDetail
{
    namespace
    {
        struct PerkRow
        {
            const char* race;
            const char* power;
            const char* editorID;
        };

        // One row per race already rebuilt in the plugin
        constexpr PerkRow PERK_ROWS[] = {
            { "Nord", "Sovngarde's Mettle", "Apo_Prov_Nord_MettlePerk" },
            { "Argonian", "Hist-Sap Surge", "Apo_Prov_Argonian_HistSapPerk" },
            { "Altmer", "Aetherial Resonance", "Apo_Prov_Altmer_ResonancePerk" },
            { "Dunmer", "Veloth's Flame", "Apo_Prov_Dunmer_FlamePerk" },
            { "Imperial", "Legion Discipline", "Apo_Prov_Imperial_LegionPerk" },
            { "Khajiit", "Rhythm of Jone and Jode", "Apo_Prov_Khajiit_RhythmPerk" },
            { "Breton", "Direnni Riposte", "Apo_Prov_Breton_RipostePerk" },
            { "Orsimer", "Oath-Forged", "Apo_Prov_Orsimer_OathForgedPerk" },
            { "Redguard", "Ansei's Gambit", "Apo_Prov_Redguard_GambitPerk" },
            { "Bosmer", "Green Pact", "Apo_Prov_Bosmer_GreenPactPerk" },
        };

        std::array<RE::BGSPerk*, std::size(PERK_ROWS)> g_racialPerks{};

        struct RaceStatOffset
        {
            const char* race;
            float health;
            float magicka;
            float stamina;
        };

        // Matches Apo_Prov_Core_PlayerStatsAb so My Bloodline displays true starting pools while RACE::DATA stays 50/50/50
        constexpr RaceStatOffset PLAYER_RACE_OFFSETS[] = {
            { "ArgonianRace", 15.0f, 30.0f, 30.0f },
            { "BretonRace", 5.0f, 60.0f, 5.0f },
            { "DarkElfRace", 15.0f, 45.0f, 15.0f },
            { "HighElfRace", 0.0f, 70.0f, 0.0f },
            { "ImperialRace", 20.0f, 45.0f, 20.0f },
            { "KhajiitRace", 5.0f, 30.0f, 35.0f },
            { "NordRace", 30.0f, 20.0f, 30.0f },
            { "OrcRace", 45.0f, 0.0f, 25.0f },
            { "RedguardRace", 20.0f, 20.0f, 30.0f },
            { "WoodElfRace", 10.0f, 40.0f, 30.0f },
        };

        [[nodiscard]] RaceStatOffset RacialOffsetFor(std::string_view a_baseRace)
        {
            for (const auto& entry : PLAYER_RACE_OFFSETS) {
                if (a_baseRace == entry.race) {
                    return entry;
                }
            }
            return { "", 0.0f, 0.0f, 0.0f };
        }

        // Bonemold, Chitin and Nordic heavy count as segmented or lined, and so does Orcish
        constexpr std::array SEGMENTED_MATERIALS{ "DLC2ArmorMaterialBonemoldHeavy", "DLC2ArmorMaterialChitinHeavy",
            "DLC2ArmorMaterialNordicHeavy", "ArmorMaterialOrcish" };

        struct CardForms
        {
            std::unordered_map<std::string_view, RE::BGSPerk*> perks;
            std::vector<RE::BGSKeyword*> segmented;
            RE::BGSKeyword* magicArmorSpell{ nullptr };
            RE::BGSKeyword* magicWard{ nullptr };
            RE::BGSKeyword* versatileTrait{ nullptr };
        };

        CardForms g_cardForms;

        // FLICK draws on its own thread, so the pages read the game only through this copy, which a game task builds
        std::mutex g_cardLock;
        std::shared_ptr<const Card> g_card;
        std::atomic<bool> g_cardQueued{ false };
        std::atomic<bool> g_switchesSynced{ false };
        std::atomic<bool> g_switchesQueued{ false };
        std::atomic<std::uint32_t> g_drawThread{ 0 };
        bool g_threadsLogged{ false };

        constexpr auto CARD_REFRESH = std::chrono::milliseconds(250);
        constexpr auto SWITCH_REFRESH = std::chrono::milliseconds(500);

        void RefreshSwitches()
        {
            auto& s = State();
            Refresh(s.negativesView, Menu::RacialNegativesEnabled() ? 1.0f : 0.0f);
            Refresh(s.masteryView, Menu::DrawbackMasteryEnabled() ? 1.0f : 0.0f);
            Refresh(s.meleeView, s.thuumMelee ? s.thuumMelee->value : 0.0f);
            Refresh(s.powerView, s.thuumPower ? s.thuumPower->value : 0.0f);
            g_switchesSynced.store(true, std::memory_order_release);
        }

        [[nodiscard]] bool IsPluginLoaded(RE::TESDataHandler* a_data, std::string_view a_mod)
        {
            return a_data && (a_data->LookupLoadedModByName(a_mod) != nullptr ||
                              a_data->LookupLoadedLightModByName(a_mod) != nullptr);
        }

        [[nodiscard]] std::string_view StripVampireSuffix(std::string_view a_raceEditorID)
        {
            constexpr std::string_view suffix = "Vampire";
            if (a_raceEditorID.size() > suffix.size() && a_raceEditorID.ends_with(suffix)) {
                return a_raceEditorID.substr(0, a_raceEditorID.size() - suffix.size());
            }
            return a_raceEditorID;
        }

        [[nodiscard]] RE::BGSPerk* ExitPerk(const char* a_editorID)
        {
            const auto it = g_cardForms.perks.find(a_editorID);
            return it != g_cardForms.perks.end() ? it->second : nullptr;
        }

        [[nodiscard]] std::string SkillName(RE::ActorValue a_skill)
        {
            if (const auto* info = RE::ActorValueList::GetActorValueInfo(a_skill)) {
                if (const char* name = info->GetFullName(); name && *name) {
                    return name;
                }
            }
            const char* name = RE::ActorValueList::GetActorValueName(a_skill);
            return name ? name : "?";
        }

        [[nodiscard]] std::string PerkName(const char* a_editorID)
        {
            if (auto* perk = ExitPerk(a_editorID)) {
                if (const char* name = perk->GetName(); name && *name) {
                    return name;
                }
            }
            return a_editorID;
        }

        [[nodiscard]] std::string DescribeExit(const Exit& a_exit)
        {
            std::string out;
            for (const auto& gate : a_exit.skills) {
                AppendPart(out, std::format("{} {:.0f}", SkillName(gate.skill), gate.level));
            }
            for (const auto* perk : a_exit.perks) {
                AppendPart(out, PerkName(perk));
            }
            return out;
        }

        [[nodiscard]] std::string UpperAscii(std::string_view a_text)
        {
            std::string out;
            out.reserve(a_text.size());
            for (const char ch : a_text) {
                out.push_back((ch >= 'a' && ch <= 'z') ? static_cast<char>(ch - 'a' + 'A') : ch);
            }
            return out;
        }

        // Trained skill level, without potions or enchantments
        [[nodiscard]] bool MeetsExit(RE::Actor* a_actor, const Exit& a_exit)
        {
            auto* owner = a_actor->AsActorValueOwner();
            for (const auto& gate : a_exit.skills) {
                if (owner && owner->GetBaseActorValue(gate.skill) >= gate.level) {
                    return true;
                }
            }
            for (const auto* editorID : a_exit.perks) {
                if (auto* perk = ExitPerk(editorID); perk && a_actor->HasPerk(perk)) {
                    return true;
                }
            }
            return false;
        }

        [[nodiscard]] std::string FirstMetPerkName(RE::Actor* a_actor, const Exit& a_exit)
        {
            for (const auto* editorID : a_exit.perks) {
                if (auto* perk = ExitPerk(editorID); perk && a_actor->HasPerk(perk)) {
                    return PerkName(editorID);
                }
            }
            return {};
        }

        // Reads the skill threshold straight from a perk's own conditions, so vanilla and PoE perks alike track live progress
        [[nodiscard]] bool PerkSkillRequirement(const RE::BGSPerk* a_perk, SkillGate& a_out)
        {
            if (!a_perk) return false;
            bool found = false;
            for (const auto* item = a_perk->perkConditions.head; item; item = item->next) {
                if (item->data.flags.global || item->data.object.get() != RE::CONDITIONITEMOBJECT::kSelf) continue;

                const auto op = item->data.flags.opCode;
                if (op != RE::CONDITION_ITEM_DATA::OpCode::kGreaterThanOrEqualTo &&
                    op != RE::CONDITION_ITEM_DATA::OpCode::kGreaterThan) {
                    continue;
                }

                const auto fn = item->data.functionData.function.get();
                if (fn != RE::FUNCTION_DATA::FunctionID::kGetBaseActorValue &&
                    fn != RE::FUNCTION_DATA::FunctionID::kGetPermanentActorValue) {
                    continue;
                }

                const auto rawAv = static_cast<std::int32_t>(
                    reinterpret_cast<std::uintptr_t>(item->data.functionData.params[0]) & 0xFFFFFFFFULL);
                const auto av = static_cast<RE::ActorValue>(rawAv);
                float req = item->data.comparisonValue.f;
                if (op == RE::CONDITION_ITEM_DATA::OpCode::kGreaterThan) {
                    req += 1.0f;
                }
                if (av >= RE::ActorValue::kOneHanded && av <= RE::ActorValue::kEnchanting && req > 0.0f) {
                    if (!found || req > a_out.level) {
                        a_out.skill = av;
                        a_out.level = req;
                        found = true;
                    }
                }
            }
            return found;
        }

        void FillExitProgress(RE::Actor* a_actor, const Exit& a_exit, CardLine& a_line,
                              const char* a_extraPerk = nullptr,
                              const std::optional<SkillGate>& a_extraSkill = std::nullopt)
        {
            auto* owner = a_actor->AsActorValueOwner();
            bool found = false;
            float bestFrac = -1.0f;
            float bestCur = 0.0f;
            SkillGate bestGate{};

            const auto consider = [&](const SkillGate& a_gate) {
                if (!owner || a_gate.level <= 0.0f) return;
                const float cur = std::max(0.0f, owner->GetBaseActorValue(a_gate.skill));
                const float frac = std::clamp(cur / a_gate.level, 0.0f, 1.0f);
                if (!found || frac > bestFrac) {
                    found = true;
                    bestFrac = frac;
                    bestCur = cur;
                    bestGate = a_gate;
                }
            };

            for (const auto& gate : a_exit.skills) {
                consider(gate);
            }
            for (const auto* editorID : a_exit.perks) {
                SkillGate gate{};
                if (PerkSkillRequirement(ExitPerk(editorID), gate)) {
                    consider(gate);
                }
            }
            if (a_extraPerk) {
                SkillGate gate{};
                if (PerkSkillRequirement(ExitPerk(a_extraPerk), gate)) {
                    consider(gate);
                }
            }
            if (a_extraSkill) {
                consider(*a_extraSkill);
            }

            a_line.showProgress = true;
            if (found) {
                a_line.progress = bestFrac;
                a_line.progressLabel =
                    std::format("{} {:.0f} / {:.0f}", SkillName(bestGate.skill), bestCur, bestGate.level);
            } else {
                a_line.progress = 0.0f;
                a_line.progressLabel = "Perk Needed";
            }
        }

        [[nodiscard]] bool WearsSegmentedCuirass(RE::Actor* a_actor)
        {
            auto* cuirass = a_actor->GetWornArmor(RE::BGSBipedObjectForm::BipedObjectSlot::kBody);
            if (!cuirass) {
                return false;
            }
            return std::ranges::any_of(g_cardForms.segmented,
                [cuirass](RE::BGSKeyword* a_keyword) { return a_keyword && cuirass->HasKeyword(a_keyword); });
        }

        [[nodiscard]] bool SiphonHolds(RE::Actor* a_actor)
        {
            auto* target = a_actor->AsMagicTarget();
            if (!target) {
                return false;
            }
            return (g_cardForms.magicArmorSpell &&
                    target->HasMagicEffectWithKeyword(g_cardForms.magicArmorSpell, nullptr)) ||
                   (g_cardForms.magicWard && target->HasMagicEffectWithKeyword(g_cardForms.magicWard, nullptr));
        }

        [[nodiscard]] bool HoldsBoundWeapon(RE::Actor* a_actor)
        {
            for (const bool leftHand : { false, true }) {
                auto* object = a_actor->GetEquippedObject(leftHand);
                auto* weapon = object ? object->As<RE::TESObjectWEAP>() : nullptr;
                if (weapon && weapon->IsBound()) {
                    return true;
                }
            }
            return false;
        }

        // Mirrors the records: the damage band needs 3 stacks, the regen pause needs them in combat too
        [[nodiscard]] bool MettleLifts(RE::Actor* a_actor, Accommodation a_accommodation)
        {
            if (a_accommodation != Accommodation::kMettle && a_accommodation != Accommodation::kMettleCombat) {
                return false;
            }
            if (Racials::MettleStacks() < Racials::METTLE_SHAKE_OFF) {
                return false;
            }
            return a_accommodation == Accommodation::kMettle || a_actor->IsInCombat();
        }

        [[nodiscard]] const ExitSet& SelectExits(const DrawbackSpec& a_spec, bool a_poePatchActive,
                                                 bool a_adamantPatchActive, bool a_handToHandPatchActive)
        {
            if (a_poePatchActive) {
                return a_spec.poe;
            }
            if (a_handToHandPatchActive && a_spec.handToHand.has_value()) {
                return *a_spec.handToHand;
            }
            if (a_adamantPatchActive) {
                return a_spec.adamant;
            }
            return a_spec.standalone;
        }

        [[nodiscard]] CardLine BuildLine(RE::Actor* a_player, const DrawbackSpec& a_spec, bool a_drawbacksOn,
                                         bool a_masteryOn, bool a_poePatchActive, bool a_adamantPatchActive,
                                         bool a_handToHandPatchActive, bool a_versatileActive)
        {
            CardLine line;
            line.text = a_spec.text;

            if (a_spec.greenPact) {
                line.note = "Set from the Bosmer Green Pact option on the Gameplay & Balance page.";
                if (a_versatileActive) {
                    line.status = "OFF (VERSATILE)";
                    line.color = SUPPRESSED;
                    return line;
                }
                if (!a_drawbacksOn) {
                    line.status = "OFF";
                    line.color = GOOD;
                    return line;
                }
                switch (GreenPact::CurrentMode()) {
                case GreenPact::Mode::kOff:
                    line.status = "OFF";
                    line.color = GOOD;
                    break;
                case GreenPact::Mode::kPenaltyOnly:
                    line.status = "PENALTY ONLY";
                    line.color = WARN;
                    break;
                default:
                    line.status = "HARVESTING BLOCKED";
                    line.color = BAD;
                    break;
                }
                return line;
            }

            const ExitSet& exits =
                SelectExits(a_spec, a_poePatchActive, a_adamantPatchActive, a_handToHandPatchActive);

            line.halve = DescribeExit(exits.halve);
            if (exits.materialPerk) {
                AppendPart(line.halve, PerkName(exits.materialPerk) + " with a segmented or lined heavy cuirass");
            }
            if (exits.materialSkill) {
                AppendPart(line.halve, std::format("{} {:.0f} with a segmented or lined heavy cuirass",
                                                   SkillName(exits.materialSkill->skill), exits.materialSkill->level));
            }
            if (a_spec.accommodation == Accommodation::kSiphon) {
                AppendPart(line.halve, "an active Alteration armour spell or Ward");
            }
            line.overcome = DescribeExit(exits.overcome);
            if (a_spec.accommodation == Accommodation::kBoundWeapon) {
                line.note = "No penalty while you hold a bound weapon.";
            } else if (a_spec.note) {
                line.note = a_spec.note;
            }

            // The toggle switches off every exit that needs a skill or a perk, a Siphon or a bound weapon still counts without it
            const bool materialPerkMet = exits.materialPerk && ExitPerk(exits.materialPerk) &&
                                         a_player->HasPerk(ExitPerk(exits.materialPerk));
            auto* owner = a_player->AsActorValueOwner();
            const bool materialSkillMet =
                exits.materialSkill && owner && owner->GetBaseActorValue(exits.materialSkill->skill) >= exits.materialSkill->level;
            const bool materialHalves =
                a_masteryOn && (materialPerkMet || materialSkillMet) && WearsSegmentedCuirass(a_player);
            const bool siphonHalves = a_spec.accommodation == Accommodation::kSiphon && SiphonHolds(a_player);
            const bool hasHalveExit = !exits.halve.skills.empty() || !exits.halve.perks.empty() ||
                                      exits.materialPerk != nullptr || exits.materialSkill.has_value();
            const bool hasOvercomeExit = !exits.overcome.skills.empty() || !exits.overcome.perks.empty();

            if (a_versatileActive) {
                line.status = "OFF (VERSATILE)";
                line.color = SUPPRESSED;
                line.showProgress = true;
                line.progress = 1.0f;
                line.progressLabel = "Versatile";
            } else if (!a_drawbacksOn) {
                line.status = "OFF";
                line.color = GOOD;
                line.showProgress = true;
                line.progress = 1.0f;
                line.progressLabel = "Off";
            } else if (a_masteryOn && MeetsExit(a_player, exits.overcome)) {
                const auto metPerk = FirstMetPerkName(a_player, exits.overcome);
                line.status = metPerk.empty() ? "OVERCOME" : std::format("OVERCOME ({})", UpperAscii(metPerk));
                line.color = GOOD;
                line.showProgress = true;
                line.progress = 1.0f;
                line.progressLabel = metPerk.empty() ? "Skill Met" : "Perk Held";
            } else if (a_spec.accommodation == Accommodation::kBoundWeapon && HoldsBoundWeapon(a_player)) {
                line.status = "SUPPRESSED (BOUND WEAPON)";
                line.color = SUPPRESSED;
                if (a_masteryOn && hasOvercomeExit) {
                    FillExitProgress(a_player, exits.overcome, line);
                }
            } else if (MettleLifts(a_player, a_spec.accommodation)) {
                line.status = "SUPPRESSED (3 METTLE)";
                line.color = SUPPRESSED;
                if (a_masteryOn && hasOvercomeExit) {
                    FillExitProgress(a_player, exits.overcome, line);
                }
            } else if ((a_masteryOn && MeetsExit(a_player, exits.halve)) || materialHalves || siphonHalves) {
                line.status = siphonHalves ? "HALVED (SIPHON)" : "HALVED";
                line.color = WARN;
                if (a_masteryOn && hasOvercomeExit) {
                    FillExitProgress(a_player, exits.overcome, line);
                }
            } else {
                line.status = "UNCONDITIONED";
                line.color = BAD;
                if (a_masteryOn && hasHalveExit) {
                    FillExitProgress(a_player, exits.halve, line, exits.materialPerk, exits.materialSkill);
                } else if (a_masteryOn && hasOvercomeExit) {
                    FillExitProgress(a_player, exits.overcome, line);
                }
            }
            return line;
        }

        void FillLivePill(std::string_view a_baseRace, Card& a_card, const Hud::RaceVisual* a_visual)
        {
            if (a_card.versatileActive) {
                a_card.livePillText = "VERSATILE (+50 H/M/S)";
                a_card.livePillColor = SUPPRESSED;
                return;
            }
            const auto& snap = a_card.snap;
            if (a_baseRace == "NordRace") {
                if (snap.crisisActive) {
                    a_card.livePillText = "CRISIS SURGE";
                    a_card.livePillColor = a_visual ? VisualColor(a_visual->crisis) : BAD;
                } else if (snap.mettleReady) {
                    a_card.livePillText = std::format("METTLE {} / 5", snap.mettleStacks);
                    const bool peak = snap.mettleStacks >= 5;
                    a_card.livePillColor = a_visual ? VisualColor(peak ? a_visual->peak : a_visual->base) : WARN;
                }
            } else if (a_baseRace == "ArgonianRace") {
                if (snap.histSapCrisisActive) {
                    a_card.livePillText = "HIST AWAKENED";
                    a_card.livePillColor = a_visual ? VisualColor(a_visual->crisis) : SUPPRESSED;
                } else if (snap.histSapReady) {
                    a_card.livePillText = std::format("HIST-SAP {} / 4", snap.histSapStacks);
                    const bool peak = snap.histSapStacks >= 4;
                    a_card.livePillColor = a_visual ? VisualColor(peak ? a_visual->peak : a_visual->base) : GOOD;
                }
            } else if (a_baseRace == "HighElfRace") {
                if (snap.convergenceActive) {
                    a_card.livePillText = "RESONANCE PEAK";
                    a_card.livePillColor = a_visual ? VisualColor(a_visual->crisis) : SUPPRESSED;
                } else if (snap.resonanceReady) {
                    a_card.livePillText = std::format("RESONANCE {} / 5", snap.resonanceStacks);
                    const bool peak = snap.resonanceStacks >= 5;
                    a_card.livePillColor = a_visual ? VisualColor(peak ? a_visual->peak : a_visual->base) : SUPPRESSED;
                }
            } else if (a_baseRace == "OrcRace") {
                if (snap.pariahActive) {
                    a_card.livePillText = "UNBROKEN PARIAH";
                    a_card.livePillColor = a_visual ? VisualColor(a_visual->crisis) : SUPPRESSED;
                } else if (snap.oathForgedReady) {
                    a_card.livePillText = std::format("OATH-FORGED {} / 6", snap.orcStacks);
                    const bool peak = snap.orcStacks >= 6;
                    a_card.livePillColor = a_visual ? VisualColor(peak ? a_visual->peak : a_visual->base) : WARN;
                }
            } else if (a_baseRace == "WoodElfRace") {
                if (a_card.drawbacksOn && snap.oathBrokenActive) {
                    a_card.livePillText = "GREEN PACT BROKEN";
                    a_card.livePillColor = BAD;
                } else if (snap.markActive) {
                    a_card.livePillText = std::format("MARK OF THE HORN  |  {} / 4", snap.bosmerStacks);
                    a_card.livePillColor = a_visual ? VisualColor(a_visual->crisis) : WARN;
                } else if (snap.greenPactReady) {
                    a_card.livePillText = std::format("GREEN PACT {} / 4", snap.bosmerStacks);
                    const bool peak = snap.bosmerStacks >= 4;
                    a_card.livePillColor = a_visual ? VisualColor(peak ? a_visual->peak : a_visual->base) : WARN;
                }
            } else if (a_baseRace == "RedguardRace") {
                if (a_card.shehaiActive) {
                    a_card.livePillText = "SHEHAI ACTIVE";
                    a_card.livePillColor = a_visual ? VisualColor(a_visual->crisis) : SUPPRESSED;
                } else {
                    a_card.livePillText = std::format("SHEHAI {} / {}", snap.shehaiCount, Racials::Shehai().hits.load());
                    a_card.livePillColor = a_visual ? VisualColor(a_visual->base) : WARN;
                }
            } else if (a_baseRace == "DarkElfRace") {
                if (snap.pyreActive) {
                    a_card.livePillText = std::format("VELOTH'S PYRE T{}", snap.pyreTier);
                    a_card.livePillColor = a_visual ? VisualColor(a_visual->crisis) : BAD;
                } else if (snap.ashBrandActive) {
                    a_card.livePillText = std::format("ASH-BRAND T{}", snap.ashBrandTier);
                    a_card.livePillColor = a_visual ? VisualColor(a_visual->peak) : WARN;
                } else if (snap.cinderEdgeReady) {
                    a_card.livePillText = std::format("CINDER-EDGE {} / 3", snap.cinderEdgeStacks);
                    const bool peak = snap.cinderEdgeStacks >= 3;
                    a_card.livePillColor = a_visual ? VisualColor(peak ? a_visual->peak : a_visual->base) : WARN;
                }
            } else if (a_baseRace == "ImperialRace") {
                if (snap.riposteRallyActive && snap.legionStacks == 0) {
                    a_card.livePillText = "IMPERIAL FORMATION";
                    a_card.livePillColor = a_visual ? VisualColor(a_visual->crisis) : SUPPRESSED;
                } else if (snap.legionReady) {
                    a_card.livePillText = std::format("LEGION DISCIPLINE {} / 5", snap.legionStacks);
                    const bool peak = snap.legionStacks >= 5;
                    a_card.livePillColor = a_visual ? VisualColor(peak ? a_visual->peak : a_visual->base) : WARN;
                }
            } else if (a_baseRace == "KhajiitRace") {
                if (snap.pounceActive) {
                    a_card.livePillText = std::format("JONE'S POUNCE  |  {} / 5", snap.lunarRhythmStacks);
                    a_card.livePillColor = a_visual ? VisualColor(a_visual->crisis) : WARN;
                } else if (snap.lunarRhythmReady) {
                    a_card.livePillText = std::format("LUNAR RHYTHM {} / 5", snap.lunarRhythmStacks);
                    const bool peak = snap.lunarRhythmStacks >= 5;
                    a_card.livePillColor = a_visual ? VisualColor(peak ? a_visual->peak : a_visual->base) : WARN;
                }
            } else if (a_baseRace == "BretonRace") {
                if (snap.riposteReady) {
                    const bool peak = snap.riposteStacks >= 3;
                    a_card.livePillText = peak ? std::string("COUNTER-SEAL READY")
                                               : std::format("DIRENNI RIPOSTE {} / 3", snap.riposteStacks);
                    a_card.livePillColor = a_visual ? VisualColor(peak ? a_visual->peak : a_visual->base) : SUPPRESSED;
                }
            }
        }

        // Runs as a game task, which SKSE runs on the main thread (alandtse/devbench/src/MainThread.cpp:15-18,60)
        [[nodiscard]] Card BuildCard()
        {
            Card card;
            card.drawbacksOn = Menu::RacialNegativesEnabled();
            card.masteryOn = Menu::DrawbackMasteryEnabled();
            card.precisionDriving = Racials::PrecisionDriving();
            card.bloodthirstDamageShare = Racials::BloodthirstDamageShare();
            card.snap = Racials::GetSnapshot();

            if (auto* data = RE::TESDataHandler::GetSingleton()) {
                card.poeActive = IsPluginLoaded(data, POE_PLUGIN);
                card.poePatchActive = IsPluginLoaded(data, POE_PATCH_PLUGIN);
                card.adamantActive = IsPluginLoaded(data, ADAMANT_PLUGIN);
                card.adamantPatchActive = !card.poePatchActive && IsPluginLoaded(data, ADAMANT_PATCH_PLUGIN);
                card.handToHandActive = IsPluginLoaded(data, HANDTOHAND_PLUGIN);
                card.handToHandPatchActive = !card.poePatchActive && IsPluginLoaded(data, HANDTOHAND_PATCH_PLUGIN);
                card.apprenticePatchActive = IsPluginLoaded(data, APPRENTICE_PATCH_PLUGIN);
            }

            // Keep the smart pointer alive across DescribeTarget so a transient crosshair ref cannot unload underneath it
            RE::TESObjectREFRPtr target;
            if (auto* pick = RE::CrosshairPickData::GetSingleton()) {
                target = pick->GetActiveTarget().get();
            }
            card.crosshair = GreenPact::DescribeTarget(target.get());

            auto* player = RE::PlayerCharacter::GetSingleton();
            if (!player) {
                return card;
            }
            card.hasPlayer = true;

            std::string_view baseRace;
            if (auto* race = player->GetRace()) {
                const char* name = race->GetName();
                const char* edid = race->GetFormEditorID();
                const std::string_view rawId = edid ? edid : "";
                baseRace = StripVampireSuffix(rawId);
                card.raceName = (name && *name) ? name : "Unknown";
                card.baseRaceId = std::string(baseRace);
                card.isVampire = baseRace.size() != rawId.size();
                card.race = std::format("{} ({}){}", card.raceName, rawId.empty() ? "no editor ID" : rawId,
                                        card.isVampire ? " [Vampire Variant]" : "");

                const auto* playerBase = player->GetActorBase();
                const float acbsH = playerBase ? static_cast<float>(playerBase->actorData.healthOffset) : 0.0f;
                const float acbsM = playerBase ? static_cast<float>(playerBase->actorData.magickaOffset) : 0.0f;
                const float acbsS = playerBase ? static_cast<float>(playerBase->actorData.staminaOffset) : 0.0f;
                const auto raceOff = RacialOffsetFor(baseRace);
                const float startH = race->data.startingHealth + acbsH + raceOff.health;
                const float startM = race->data.startingMagicka + acbsM + raceOff.magicka;
                const float startS = race->data.startingStamina + acbsS + raceOff.stamina;

                const auto gains = Settings::GetForRace(race);
                card.statsSummary = std::format(
                    "Base {:.0f} / {:.0f} / {:.0f}  |  Carry {:.0f}  |  Level-Up +{} / +{} / +{}", startH, startM,
                    startS, race->data.baseCarryWeight, gains.health, gains.magicka, gains.stamina);
            }

            for (std::size_t i = 0; i < std::size(PERK_ROWS); ++i) {
                if (!g_racialPerks[i]) {
                    card.missingPerks.emplace_back(PERK_ROWS[i].editorID);
                } else if (player->HasPerk(g_racialPerks[i])) {
                    card.activePerks.push_back(std::format("{} ({})", PERK_ROWS[i].power, PERK_ROWS[i].race));
                }
            }

            if (g_cardForms.versatileTrait) {
                if (auto* magicTarget = player->AsMagicTarget()) {
                    const bool hasVersatileKw =
                        magicTarget->HasMagicEffectWithKeyword(g_cardForms.versatileTrait, nullptr);
                    if (hasVersatileKw) {
                        if (card.apprenticePatchActive && card.activePerks.empty()) {
                            card.versatileActive = true;
                        } else {
                            card.versatileUnpatched = true;
                        }
                    }
                }
            }

            card.shehaiActive = Racials::ShehaiActive();

            const auto* visual = Hud::VisualForRace(baseRace);
            FillLivePill(baseRace, card, visual);

            const auto& specs = RaceSpecs();
            const auto spec = std::ranges::find(specs, baseRace, &RaceSpec::raceEditorID);
            if (spec != specs.end()) {
                card.knownRace = true;
                for (const auto& drawback : spec->drawbacks) {
                    card.lines.push_back(BuildLine(player, drawback, card.drawbacksOn, card.masteryOn,
                                                   card.poePatchActive, card.adamantPatchActive,
                                                   card.handToHandPatchActive, card.versatileActive));
                }
            }
            return card;
        }

        // At most one task in flight, and no more than four a second while the page is open
        void RequestCard()
        {
            static std::chrono::steady_clock::time_point lastRequest{};
            const auto now = std::chrono::steady_clock::now();
            if (g_cardQueued.load() || now - lastRequest < CARD_REFRESH) {
                return;
            }

            const auto* tasks = SKSE::GetTaskInterface();
            if (!tasks) {
                return;
            }

            g_drawThread.store(REX::W32::GetCurrentThreadId());
            g_cardQueued.store(true);
            lastRequest = now;
            tasks->AddTask([]() {
                RefreshSwitches();
                auto card = std::make_shared<const Card>(BuildCard());
                {
                    std::scoped_lock lock(g_cardLock);
                    g_card = std::move(card);
                }
                if (!g_threadsLogged) {
                    g_threadsLogged = true;
                    logger::info("Menu: FLICK draws on thread {}, the card is built on thread {}.", g_drawThread.load(),
                                 REX::W32::GetCurrentThreadId());
                }
                g_cardQueued.store(false);
            });
        }
    }

    void LoadCardForms()
    {
        for (std::size_t i = 0; i < std::size(PERK_ROWS); ++i) {
            g_racialPerks[i] = RE::TESForm::LookupByEditorID<RE::BGSPerk>(PERK_ROWS[i].editorID);
        }

        g_cardForms = {};
        std::vector<std::string_view> missing;

        auto* data = RE::TESDataHandler::GetSingleton();
        const bool poePatchLoaded = IsPluginLoaded(data, POE_PATCH_PLUGIN);
        const bool adamantPatchLoaded = !poePatchLoaded && IsPluginLoaded(data, ADAMANT_PATCH_PLUGIN);
        const bool handToHandPatchLoaded = !poePatchLoaded && IsPluginLoaded(data, HANDTOHAND_PATCH_PLUGIN);

        const auto resolve = [&missing](const char* a_editorID) {
            if (!a_editorID || g_cardForms.perks.contains(a_editorID)) {
                return;
            }
            auto* perk = RE::TESForm::LookupByEditorID<RE::BGSPerk>(a_editorID);
            g_cardForms.perks.emplace(a_editorID, perk);
            if (!perk) {
                missing.emplace_back(a_editorID);
            }
        };

        const auto resolveSet = [&resolve](const ExitSet& a_set) {
            for (const auto* perk : a_set.halve.perks) {
                resolve(perk);
            }
            for (const auto* perk : a_set.overcome.perks) {
                resolve(perk);
            }
            resolve(a_set.materialPerk);
        };

        for (const auto& race : RaceSpecs()) {
            for (const auto& drawback : race.drawbacks) {
                const ExitSet& active =
                    SelectExits(drawback, poePatchLoaded, adamantPatchLoaded, handToHandPatchLoaded);
                resolveSet(active);
            }
        }

        for (const auto* editorID : SEGMENTED_MATERIALS) {
            auto* keyword = RE::TESForm::LookupByEditorID<RE::BGSKeyword>(editorID);
            g_cardForms.segmented.push_back(keyword);
            if (!keyword) {
                missing.emplace_back(editorID);
            }
        }

        g_cardForms.magicArmorSpell = RE::TESForm::LookupByEditorID<RE::BGSKeyword>("MagicArmorSpell");
        g_cardForms.magicWard = RE::TESForm::LookupByEditorID<RE::BGSKeyword>("MagicWard");
        g_cardForms.versatileTrait = RE::TESForm::LookupByEditorID<RE::BGSKeyword>("MAG_TraitVersatileKeyword");
        if (!g_cardForms.magicArmorSpell) {
            missing.emplace_back("MagicArmorSpell");
        }
        if (!g_cardForms.magicWard) {
            missing.emplace_back("MagicWard");
        }

        if (missing.empty()) {
            const char* mode = poePatchLoaded                                  ? "PoE patch"
                               : (adamantPatchLoaded && handToHandPatchLoaded) ? "Adamant + Hand to Hand patches"
                               : handToHandPatchLoaded                         ? "Hand to Hand patch (Adamant patch missing)"
                               : adamantPatchLoaded                            ? "Adamant patch"
                                                                               : "standalone";
            logger::info("Menu: all {} drawback exit perks and {} keywords found ({}).", g_cardForms.perks.size(),
                         g_cardForms.segmented.size() + 2, mode);
        } else {
            for (const auto name : missing) {
                logger::warn("Menu: drawback card form {} not found, that exit will never show as met.", name);
            }
        }
    }

    std::shared_ptr<const Card> LatestCard()
    {
        RequestCard();
        std::scoped_lock lock(g_cardLock);
        return g_card;
    }

    bool EnsureSwitchSync()
    {
        static std::chrono::steady_clock::time_point lastSync{};
        const auto now = std::chrono::steady_clock::now();
        if (!g_switchesQueued.load(std::memory_order_acquire) &&
            (!g_switchesSynced.load(std::memory_order_acquire) || now - lastSync >= SWITCH_REFRESH)) {
            if (const auto* tasks = SKSE::GetTaskInterface()) {
                g_switchesQueued.store(true, std::memory_order_release);
                lastSync = now;
                tasks->AddTask([]() {
                    RefreshSwitches();
                    g_switchesQueued.store(false, std::memory_order_release);
                });
            }
        }
        return g_switchesSynced.load(std::memory_order_acquire);
    }
}
