#include "PCH.h"
#include "MenuInternal.h"

#include <algorithm>
#include <format>
#include <optional>
#include <string>
#include <string_view>

#include "GreenPact.h"
#include "Racials.h"

namespace MenuDetail
{
    namespace
    {
        [[nodiscard]] RE::BGSPerk* ExitPerk(const CardForms& a_forms, const char* a_editorID)
        {
            const auto it = a_forms.perks.find(a_editorID);
            return it != a_forms.perks.end() ? it->second : nullptr;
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

        [[nodiscard]] std::string PerkName(const CardForms& a_forms, const char* a_editorID)
        {
            if (auto* perk = ExitPerk(a_forms, a_editorID)) {
                if (const char* name = perk->GetName(); name && *name) {
                    return name;
                }
            }
            return a_editorID;
        }

        [[nodiscard]] std::string DescribeExit(const CardForms& a_forms, const Exit& a_exit)
        {
            std::string out;
            for (const auto& gate : a_exit.skills) {
                AppendPart(out, std::format("{} {:.0f}", SkillName(gate.skill), gate.level));
            }
            for (const auto* perk : a_exit.perks) {
                AppendPart(out, PerkName(a_forms, perk));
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
        [[nodiscard]] bool MeetsExit(RE::Actor* a_actor, const CardForms& a_forms, const Exit& a_exit)
        {
            auto* owner = a_actor->AsActorValueOwner();
            for (const auto& gate : a_exit.skills) {
                if (owner && owner->GetBaseActorValue(gate.skill) >= gate.level) {
                    return true;
                }
            }
            for (const auto* editorID : a_exit.perks) {
                if (auto* perk = ExitPerk(a_forms, editorID); perk && a_actor->HasPerk(perk)) {
                    return true;
                }
            }
            return false;
        }

        [[nodiscard]] std::string FirstMetPerkName(RE::Actor* a_actor, const CardForms& a_forms, const Exit& a_exit)
        {
            for (const auto* editorID : a_exit.perks) {
                if (auto* perk = ExitPerk(a_forms, editorID); perk && a_actor->HasPerk(perk)) {
                    return PerkName(a_forms, editorID);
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

        void FillExitProgress(RE::Actor* a_actor, const CardForms& a_forms, const Exit& a_exit, CardLine& a_line,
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
                if (PerkSkillRequirement(ExitPerk(a_forms, editorID), gate)) {
                    consider(gate);
                }
            }
            if (a_extraPerk) {
                SkillGate gate{};
                if (PerkSkillRequirement(ExitPerk(a_forms, a_extraPerk), gate)) {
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

        [[nodiscard]] bool WearsSegmentedCuirass(RE::Actor* a_actor, const CardForms& a_forms)
        {
            auto* cuirass = a_actor->GetWornArmor(RE::BGSBipedObjectForm::BipedObjectSlot::kBody);
            if (!cuirass) {
                return false;
            }
            return std::ranges::any_of(a_forms.segmented, [cuirass](RE::BGSKeyword* a_keyword) {
                return a_keyword && cuirass->HasKeyword(a_keyword);
            });
        }

        [[nodiscard]] bool SiphonHolds(RE::Actor* a_actor, const CardForms& a_forms)
        {
            auto* target = a_actor->AsMagicTarget();
            if (!target) {
                return false;
            }
            return (a_forms.magicArmorSpell &&
                    target->HasMagicEffectWithKeyword(a_forms.magicArmorSpell, nullptr)) ||
                   (a_forms.magicWard && target->HasMagicEffectWithKeyword(a_forms.magicWard, nullptr));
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
    }

    const ExitSet& SelectExits(const DrawbackSpec& a_spec, bool a_poePatchActive, bool a_adamantPatchActive,
                               bool a_handToHandPatchActive)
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

    CardLine BuildDrawbackLine(RE::Actor* a_player, const DrawbackSpec& a_spec, const CardForms& a_forms,
                               bool a_drawbacksOn, bool a_masteryOn, bool a_poePatchActive, bool a_adamantPatchActive,
                               bool a_handToHandPatchActive, bool a_versatileActive)
    {
        CardLine line;
        line.text = a_spec.text;

        if (a_spec.greenPact) {
            line.note = "Set from the Bosmer Green Pact option on the Gameplay & Balance page.";
            if (a_versatileActive) {
                line.status = "OFF (VERSATILE)";
                line.tone = Theme::StatusTone::kSuppressed;
                return line;
            }
            if (!a_drawbacksOn) {
                line.status = "OFF";
                line.tone = Theme::StatusTone::kGood;
                return line;
            }
            switch (GreenPact::CurrentMode()) {
            case GreenPact::Mode::kOff:
                line.status = "OFF";
                line.tone = Theme::StatusTone::kGood;
                break;
            case GreenPact::Mode::kPenaltyOnly:
                line.status = "PENALTY ONLY";
                line.tone = Theme::StatusTone::kWarn;
                break;
            default:
                line.status = "HARVESTING BLOCKED";
                line.tone = Theme::StatusTone::kBad;
                break;
            }
            return line;
        }

        const ExitSet& exits = SelectExits(a_spec, a_poePatchActive, a_adamantPatchActive, a_handToHandPatchActive);

        line.halve = DescribeExit(a_forms, exits.halve);
        if (exits.materialPerk) {
            AppendPart(line.halve, PerkName(a_forms, exits.materialPerk) + " with a segmented or lined heavy cuirass");
        }
        if (exits.materialSkill) {
            AppendPart(line.halve, std::format("{} {:.0f} with a segmented or lined heavy cuirass",
                                               SkillName(exits.materialSkill->skill), exits.materialSkill->level));
        }
        if (a_spec.accommodation == Accommodation::kSiphon) {
            AppendPart(line.halve, "an active Alteration armour spell or Ward");
        }
        line.overcome = DescribeExit(a_forms, exits.overcome);
        if (a_spec.accommodation == Accommodation::kBoundWeapon) {
            line.note = "No penalty while you hold a bound weapon.";
        } else if (a_spec.note) {
            line.note = a_spec.note;
        }

        // The toggle switches off every exit that needs a skill or a perk, a Siphon or a bound weapon still counts without it
        const bool materialPerkMet = exits.materialPerk && ExitPerk(a_forms, exits.materialPerk) &&
                                     a_player->HasPerk(ExitPerk(a_forms, exits.materialPerk));
        auto* owner = a_player->AsActorValueOwner();
        const bool materialSkillMet = exits.materialSkill && owner &&
                                      owner->GetBaseActorValue(exits.materialSkill->skill) >= exits.materialSkill->level;
        const bool materialHalves =
            a_masteryOn && (materialPerkMet || materialSkillMet) && WearsSegmentedCuirass(a_player, a_forms);
        const bool siphonHalves = a_spec.accommodation == Accommodation::kSiphon && SiphonHolds(a_player, a_forms);
        const bool hasHalveExit = !exits.halve.skills.empty() || !exits.halve.perks.empty() ||
                                  exits.materialPerk != nullptr || exits.materialSkill.has_value();
        const bool hasOvercomeExit = !exits.overcome.skills.empty() || !exits.overcome.perks.empty();

        if (a_versatileActive) {
            line.status = "OFF (VERSATILE)";
            line.tone = Theme::StatusTone::kSuppressed;
            line.showProgress = true;
            line.progress = 1.0f;
            line.progressLabel = "Versatile";
        } else if (!a_drawbacksOn) {
            line.status = "OFF";
            line.tone = Theme::StatusTone::kGood;
            line.showProgress = true;
            line.progress = 1.0f;
            line.progressLabel = "Off";
        } else if (a_masteryOn && MeetsExit(a_player, a_forms, exits.overcome)) {
            const auto metPerk = FirstMetPerkName(a_player, a_forms, exits.overcome);
            line.status = metPerk.empty() ? "OVERCOME" : std::format("OVERCOME ({})", UpperAscii(metPerk));
            line.tone = Theme::StatusTone::kGood;
            line.showProgress = true;
            line.progress = 1.0f;
            line.progressLabel = metPerk.empty() ? "Skill Met" : "Perk Held";
        } else if (a_spec.accommodation == Accommodation::kBoundWeapon && HoldsBoundWeapon(a_player)) {
            line.status = "SUPPRESSED (BOUND WEAPON)";
            line.tone = Theme::StatusTone::kSuppressed;
            if (a_masteryOn && hasOvercomeExit) {
                FillExitProgress(a_player, a_forms, exits.overcome, line);
            }
        } else if (MettleLifts(a_player, a_spec.accommodation)) {
            line.status = "SUPPRESSED (3 METTLE)";
            line.tone = Theme::StatusTone::kSuppressed;
            if (a_masteryOn && hasOvercomeExit) {
                FillExitProgress(a_player, a_forms, exits.overcome, line);
            }
        } else if ((a_masteryOn && MeetsExit(a_player, a_forms, exits.halve)) || materialHalves || siphonHalves) {
            line.status = siphonHalves ? "HALVED (SIPHON)" : "HALVED";
            line.tone = Theme::StatusTone::kWarn;
            if (a_masteryOn && hasOvercomeExit) {
                FillExitProgress(a_player, a_forms, exits.overcome, line);
            }
        } else {
            line.status = "UNCONDITIONED";
            line.tone = Theme::StatusTone::kBad;
            if (a_masteryOn && hasHalveExit) {
                FillExitProgress(a_player, a_forms, exits.halve, line, exits.materialPerk, exits.materialSkill);
            } else if (a_masteryOn && hasOvercomeExit) {
                FillExitProgress(a_player, a_forms, exits.overcome, line);
            }
        }
        return line;
    }

    std::int32_t ComputeRawDrawbackTier(RE::Actor* a_player, const DrawbackSpec& a_spec, const CardForms& a_forms,
                                        bool a_drawbacksOn, bool a_masteryOn, bool a_poePatchActive,
                                        bool a_adamantPatchActive, bool a_handToHandPatchActive,
                                        bool a_versatileActive)
    {
        if (!a_player || a_spec.greenPact || a_versatileActive || !a_drawbacksOn) {
            return 2;
        }

        const ExitSet& exits = SelectExits(a_spec, a_poePatchActive, a_adamantPatchActive, a_handToHandPatchActive);
        if (a_masteryOn && MeetsExit(a_player, a_forms, exits.overcome)) {
            return 2;
        }

        const bool materialPerkMet = exits.materialPerk && ExitPerk(a_forms, exits.materialPerk) &&
                                     a_player->HasPerk(ExitPerk(a_forms, exits.materialPerk));
        auto* owner = a_player->AsActorValueOwner();
        const bool materialSkillMet = exits.materialSkill && owner &&
                                      owner->GetBaseActorValue(exits.materialSkill->skill) >= exits.materialSkill->level;
        const bool materialHalves =
            a_masteryOn && (materialPerkMet || materialSkillMet) && WearsSegmentedCuirass(a_player, a_forms);

        if ((a_masteryOn && MeetsExit(a_player, a_forms, exits.halve)) || materialHalves) {
            return 1;
        }
        return 0;
    }
}
