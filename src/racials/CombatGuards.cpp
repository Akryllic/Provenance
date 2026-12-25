#include "PCH.h"
#include "RacialsInternal.h"

namespace
{
    namespace Hub = Racials::Internal;

    struct GuardForms
    {
        RE::TESObjectWEAP* unarmedWeapon{ nullptr };
        RE::TESQuest* dgIntimidateQuest{ nullptr };
        RE::TESFaction* dgIntimidateFaction{ nullptr };
        RE::TESQuest* companionsSingleCombatQuest{ nullptr };
        RE::TESFaction* companionsSingleCombatFaction{ nullptr };
        RE::TESFaction* companionsTrainingHateFaction{ nullptr };
        RE::TESFaction* bladesSparringFaction{ nullptr };
    };

    GuardForms g_forms;

    [[nodiscard]] bool IsNonPhysicalSource(const RE::TESForm* a_form)
    {
        if (!a_form) return false;
        switch (a_form->GetFormType()) {
        case RE::FormType::Spell:
        case RE::FormType::Enchantment:
        case RE::FormType::Scroll:
        case RE::FormType::Ingredient:
        case RE::FormType::AlchemyItem:
        case RE::FormType::Activator:
        case RE::FormType::Explosion:
        case RE::FormType::Hazard:
            return true;
        default:
            return false;
        }
    }

    [[nodiscard]] bool IsBowWeapon(RE::TESObjectWEAP* a_weapon)
    {
        if (!a_weapon) return false;
        if (a_weapon->IsBow() || a_weapon->IsCrossbow()) return true;
        auto* kw = Hub::WeapTypeBow();
        return kw && a_weapon->HasKeyword(kw);
    }

    // Only trust ActorState melee attack states or killmoves; HighProcessData::attackData can stay stale if a swing cancels without attackStop
    [[nodiscard]] bool HasActiveMeleeSwing(RE::Actor* a_actor)
    {
        if (!a_actor) return false;
        if (a_actor->IsInKillMove()) return true;
        if (const auto* state = a_actor->AsActorState()) {
            const auto atk = state->GetAttackState();
            return atk >= RE::ATTACK_STATE_ENUM::kDraw && atk <= RE::ATTACK_STATE_ENUM::kBash;
        }
        return false;
    }

    [[nodiscard]] bool AttackingHandIsUnarmed(RE::Actor* a_actor)
    {
        if (!a_actor) return false;
        const auto* high = Hub::VoiceBlock(a_actor);
        const bool leftAttack = high && high->attackData && high->attackData->IsLeftAttack();
        auto* equipped = a_actor->GetEquippedObject(leftAttack);
        if (!equipped) return true;
        auto* weap = equipped->As<RE::TESObjectWEAP>();
        return weap && weap->IsHandToHandMelee();
    }

    // TESQuest::IsRunning skips kEnabled and returns true on stopped quests, so require IsEnabled too
    [[nodiscard]] bool QuestIsRunning(const RE::TESQuest* a_quest)
    {
        return a_quest && a_quest->IsEnabled() && a_quest->IsRunning();
    }

    [[nodiscard]] bool InSparringFaction(RE::Actor* a_actor)
    {
        if (!a_actor) return false;
        if (g_forms.companionsTrainingHateFaction && a_actor->IsInFaction(g_forms.companionsTrainingHateFaction)) {
            return true;
        }
        if (g_forms.bladesSparringFaction && a_actor->IsInFaction(g_forms.bladesSparringFaction)) {
            return true;
        }
        return false;
    }

    [[nodiscard]] bool InBrawlFaction(RE::Actor* a_actor, bool a_dgBrawlLive, bool a_companionsBrawlLive)
    {
        if (!a_actor) return false;
        if (a_dgBrawlLive && g_forms.dgIntimidateFaction && a_actor->IsInFaction(g_forms.dgIntimidateFaction)) {
            return true;
        }
        if (a_companionsBrawlLive && g_forms.companionsSingleCombatFaction &&
            a_actor->IsInFaction(g_forms.companionsSingleCombatFaction)) {
            return true;
        }
        return false;
    }
}

namespace Racials::Internal
{
    void LoadCombatGuardForms()
    {
        g_forms = {};
        g_forms.unarmedWeapon = Resolve<RE::TESObjectWEAP>("Unarmed", 0x000001F4, SKYRIM_ESM);
        g_forms.dgIntimidateQuest = Resolve<RE::TESQuest>("DGIntimidateQuest", 0x00047AE6, SKYRIM_ESM);
        g_forms.dgIntimidateFaction = Resolve<RE::TESFaction>("DGIntimidateFaction", 0x0004CFA6, SKYRIM_ESM);
        g_forms.companionsSingleCombatQuest =
            Resolve<RE::TESQuest>("CompanionsSingleCombatQuest", 0x000880EB, SKYRIM_ESM);
        g_forms.companionsSingleCombatFaction =
            Resolve<RE::TESFaction>("CompanionsSingleCombatFaction", 0x000880EC, SKYRIM_ESM);
        g_forms.companionsTrainingHateFaction =
            Resolve<RE::TESFaction>("CompanionsTrainingSpecialCombatHateFaction", 0x0010F5A0, SKYRIM_ESM);
        g_forms.bladesSparringFaction = Resolve<RE::TESFaction>("MQBladesSparringFaction", 0x001092DD, SKYRIM_ESM);
    }

    // ActorMagicTarget::AddTarget copies AddTargetData::source into TESHitEvent::source whenever it is a weapon and writes the spell's projectile FormID, while Actor::DoCombatHit always writes projectile 0
    PhysicalHitInfo ClassifyPhysicalHit(const RE::TESHitEvent& a_event, RE::Actor* a_aggressor)
    {
        PhysicalHitInfo info;
        info.source = a_event.source ? RE::TESForm::LookupByID(a_event.source) : nullptr;
        info.projectile =
            a_event.projectile ? RE::TESForm::LookupByID<RE::BGSProjectile>(a_event.projectile) : nullptr;

        if (IsNonPhysicalSource(info.source)) {
            return info;
        }

        const bool bashed = a_event.flags.all(RE::TESHitEvent::Flag::kBashAttack);
        const bool hasCombatFlag =
            a_event.flags.any(RE::TESHitEvent::Flag::kPowerAttack, RE::TESHitEvent::Flag::kSneakAttack,
                              RE::TESHitEvent::Flag::kBashAttack, RE::TESHitEvent::Flag::kHitBlocked);

        auto* rawWeapon = info.source ? info.source->As<RE::TESObjectWEAP>() : nullptr;
        if (!rawWeapon) {
            if (a_event.source == 0 && a_event.projectile == 0 && !bashed && HasActiveMeleeSwing(a_aggressor) &&
                AttackingHandIsUnarmed(a_aggressor)) {
                info.weapon = g_forms.unarmedWeapon;
                info.meleeWeaponHit = info.weapon != nullptr;
            }
            return info;
        }

        if (rawWeapon->IsStaff()) {
            info.weapon = rawWeapon;
            return info;
        }

        if (IsBowWeapon(rawWeapon)) {
            if (bashed) {
                if (a_event.projectile == 0) {
                    info.weapon = rawWeapon;
                } else {
                    info.spellPollutedWeapon = true;
                }
                return info;
            }
            if (a_event.projectile == 0 || (info.projectile && info.projectile->IsArrow())) {
                info.weapon = rawWeapon;
                info.bowHit = true;
            } else {
                info.spellPollutedWeapon = true;
            }
            return info;
        }

        if (rawWeapon->IsMelee()) {
            if (a_event.projectile != 0) {
                info.spellPollutedWeapon = true;
                return info;
            }
            if (!hasCombatFlag && !HasActiveMeleeSwing(a_aggressor)) {
                info.spellPollutedWeapon = true;
                return info;
            }
            info.weapon = rawWeapon;
            info.meleeWeaponHit = true;
            return info;
        }

        return info;
    }

    // Detects tavern, stronghold, Cidhna Mine, Companions, and Blades non-lethal brawls so hostile racial spell procs never disqualify the fight or trigger an assault bounty
    bool IsBrawlActive(RE::Actor* a_actor, RE::Actor* a_other)
    {
        RE::NiPointer<RE::Actor> combatTarget;
        RE::Actor* peer = a_other;
        if (!peer && a_actor) {
            combatTarget = a_actor->GetActorRuntimeData().currentCombatTarget.get();
            peer = combatTarget.get();
        }

        if (InSparringFaction(a_actor) || InSparringFaction(peer)) {
            return true;
        }

        // Stages 150+ mean the brawl ended in cheating, loss, or shutdown, even while quest aliases still hold the faction
        const bool dgBrawlLive =
            QuestIsRunning(g_forms.dgIntimidateQuest) && g_forms.dgIntimidateQuest->GetCurrentStageID() < 150;
        const bool companionsBrawlLive = QuestIsRunning(g_forms.companionsSingleCombatQuest) &&
                                         g_forms.companionsSingleCombatQuest->GetCurrentStageID() < 150;
        if (!dgBrawlLive && !companionsBrawlLive) {
            return false;
        }

        auto* player = Player();
        if (a_actor && peer) {
            // When the player fights a known peer, check only the peer so unrelated third-party hostiles are never suppressed
            if (player && a_actor == player) {
                return InBrawlFaction(peer, dgBrawlLive, companionsBrawlLive);
            }
            if (player && peer == player) {
                return InBrawlFaction(a_actor, dgBrawlLive, companionsBrawlLive);
            }
            return InBrawlFaction(a_actor, dgBrawlLive, companionsBrawlLive) ||
                   InBrawlFaction(peer, dgBrawlLive, companionsBrawlLive);
        }

        return InBrawlFaction(a_actor, dgBrawlLive, companionsBrawlLive) ||
               InBrawlFaction(peer, dgBrawlLive, companionsBrawlLive);
    }

    // Mirrors TrueHUD teammate and commanded-summon filtering so followers and conjurations are never blasted (ersh1/TrueHUD/src/Utils.cpp:69-85)
    bool IsPlayerAllyOrSummon(RE::Actor* a_actor)
    {
        if (!a_actor) return false;
        if (a_actor->IsPlayerTeammate()) return true;
        if (a_actor->IsCommandedActor()) {
            const auto commander = a_actor->GetCommandingActor();
            if (commander && (commander->IsPlayerRef() || commander->IsPlayerTeammate())) return true;
        }
        return false;
    }
}
