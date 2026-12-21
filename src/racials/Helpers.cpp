#include "PCH.h"
#include "RacialsInternal.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <vector>

#include "Menu.h"
#include "Settings.h"

namespace
{
    constexpr std::int16_t PLAYER_HEALTH_OFFSET = 40;
    constexpr std::int16_t PLAYER_MAGICKA_OFFSET = 10;
    constexpr std::int16_t PLAYER_STAMINA_OFFSET = 40;

    const RE::TESFile* g_ownFile{ nullptr };
    std::chrono::steady_clock::time_point g_lastMomentumChange{};

    // Stops at the first effect a_fn returns true for
    template <class Fn>
    void ForEachEffectFrom(RE::Actor* a_actor, RE::MagicItem* a_spell, Fn&& a_fn)
    {
        if (!a_actor || !a_spell) return;

        auto* magicTarget = a_actor->AsMagicTarget();
        if (!magicTarget) return;

        auto* effects = magicTarget->GetActiveEffectList();
        if (!effects) return;

        for (auto* effect : *effects) {
            if (effect && effect->spell == a_spell && a_fn(effect)) return;
        }
    }
}

namespace Racials::Internal
{
    RE::Actor* Player()
    {
        return RE::PlayerCharacter::GetSingleton();
    }

    bool HasPerk(RE::Actor* a_actor, RE::BGSPerk* a_perk)
    {
        if (!a_actor || !a_perk) return false;
        return a_actor->HasPerk(a_perk);
    }

    const char* Who(RE::Actor* a_actor)
    {
        if (!a_actor) return "<none>";
        const auto* name = a_actor->GetName();
        return (name && *name) ? name : "<unnamed>";
    }

    // The engine's own actor value percentage function, same relocation as Styyx1/StyyxUtils/include/st-actor.h:701
    float GetActorValuePercentage(RE::Actor* a_actor, RE::ActorValue a_av)
    {
        using func_t = float (*)(RE::Actor*, RE::ActorValue);
        static REL::Relocation<func_t> func{ RELOCATION_ID(36347, 37337) };
        return func(a_actor, a_av);
    }

    void CastOn(RE::SpellItem* a_spell, RE::Actor* a_caster, RE::TESObjectREFR* a_target)
    {
        CastOnWithMagnitude(a_spell, a_caster, a_target, 0.0f);
    }

    // Magnitude override lets instant spells scale at cast time while still crediting the caster (vinymayan/PayloadInterpreter/src/payloadHandlers/spellCastHandler.cpp:63)
    void CastOnWithMagnitude(RE::SpellItem* a_spell, RE::Actor* a_caster, RE::TESObjectREFR* a_target,
                             float a_magnitude)
    {
        if (!a_spell || !a_caster) return;

        // DoCombatSpellApply has no CommonLibSSE-NG equivalent, so CastSpellImmediate replaces it
        if (auto* caster = a_caster->GetMagicCaster(RE::MagicSystem::CastingSource::kInstant)) {
            caster->CastSpellImmediate(a_spell, false, a_target ? a_target : a_caster, 1.0f, false, a_magnitude,
                                       a_caster);
            if (a_magnitude != 0.0f) {
                caster->magnitudeOverride = 0.0f;
            }
        }
    }

    // CastSpellImmediate inserts FireAndForget active effects synchronously before returning, so newly added entries have elapsedSeconds == 0 (InTheBottle/Empyrean/src/hooks/LocationalDamage.cpp:407-417)
    void CastOnWithOverrides(RE::SpellItem* a_spell, RE::Actor* a_caster, RE::TESObjectREFR* a_target,
                             float a_magnitude, float a_duration)
    {
        if (!a_spell || !a_caster) return;
        CastOnWithMagnitude(a_spell, a_caster, a_target, a_magnitude);
        if (a_duration <= 0.0f) return;

        auto* targetActor = a_target ? a_target->As<RE::Actor>() : a_caster;
        if (!targetActor) return;

        ForEachEffectFrom(targetActor, a_spell, [a_duration](RE::ActiveEffect* a_effect) {
            if (!a_effect->flags.any(RE::ActiveEffect::Flag::kDispelled) && a_effect->elapsedSeconds == 0.0f) {
                a_effect->duration = a_duration;
            }
            return false;
        });
    }

    void ReconcileSurvivalCarryWeight()
    {
        if (Settings::GetSetting("ReconcileSurvivalCarryWeight", 1.0f) == 0.0f) {
            logger::info("Racials: ReconcileSurvivalCarryWeight is off, leaving Survival carry weight untouched.");
            return;
        }

        auto* data = RE::TESDataHandler::GetSingleton();
        if (!data) return;

        auto* cwPenalty = data->LookupForm<RE::SpellItem>(0x887, "ccQDRSSE001-SurvivalMode.esl");
        if (!cwPenalty) return;

        bool changed = false;
        for (auto* effect : cwPenalty->effects) {
            if (!effect || !effect->baseEffect) continue;
            if (effect->baseEffect->data.primaryAV != RE::ActorValue::kCarryWeight) continue;
            if (effect->effectItem.magnitude != 0.0f) {
                const float prev = effect->effectItem.magnitude;
                effect->effectItem.magnitude = 0.0f;
                changed = true;
                logger::info("Racials: ReconcileSurvivalCarryWeight neutralized {:08X} ({:.0f} -> 0).",
                             cwPenalty->GetFormID(), prev);
            }
        }
        if (!changed) {
            logger::info("Racials: ReconcileSurvivalCarryWeight saw {:08X} already at 0.", cwPenalty->GetFormID());
        }
    }

    // Mods such as Apprentice and Quick Start override NPC_ Player back to 50/50/50 and drop Provenance's ability
    // Syncs TESNPC::actorData directly without AddChange, and only adjusts PlayerCharacter baseValues before save data exists
    void ReconcilePlayerBaseOffsets(RE::SpellItem* a_playerStatsAb, bool a_syncCachedPlayerBase)
    {
        if (!a_playerStatsAb) return;

        auto* playerBase = RE::TESForm::LookupByID<RE::TESNPC>(0x00000007);
        if (!playerBase) return;

        const auto oldH = playerBase->actorData.healthOffset;
        const auto oldM = playerBase->actorData.magickaOffset;
        const auto oldS = playerBase->actorData.staminaOffset;

        playerBase->actorData.actorBaseFlags.reset(RE::ACTOR_BASE_DATA::Flag::kAutoCalcStats);
        if (oldH != PLAYER_HEALTH_OFFSET || oldM != PLAYER_MAGICKA_OFFSET || oldS != PLAYER_STAMINA_OFFSET) {
            playerBase->actorData.healthOffset = PLAYER_HEALTH_OFFSET;
            playerBase->actorData.magickaOffset = PLAYER_MAGICKA_OFFSET;
            playerBase->actorData.staminaOffset = PLAYER_STAMINA_OFFSET;
            logger::info("Racials: reconciled NPC_ Player ACBS offsets ({}/{}/{} -> {}/{}/{}).", oldH, oldM, oldS,
                         PLAYER_HEALTH_OFFSET, PLAYER_MAGICKA_OFFSET, PLAYER_STAMINA_OFFSET);
        }

        if (!a_syncCachedPlayerBase) return;

        auto* player = RE::PlayerCharacter::GetSingleton();
        if (!player) return;

        if (auto* owner = player->AsActorValueOwner()) {
            auto& baseMap = player->GetActorRuntimeData().avStorage.baseValues;
            const auto syncCached = [&](RE::ActorValue a_av, std::int16_t a_old, std::int16_t a_target) {
                if (a_old == a_target) return;
                if (const float* cached = baseMap[a_av]) {
                    owner->SetBaseActorValue(a_av, *cached + static_cast<float>(a_target - a_old));
                }
            };
            syncCached(RE::ActorValue::kHealth, oldH, PLAYER_HEALTH_OFFSET);
            syncCached(RE::ActorValue::kMagicka, oldM, PLAYER_MAGICKA_OFFSET);
            syncCached(RE::ActorValue::kStamina, oldS, PLAYER_STAMINA_OFFSET);
        }

        if (!player->HasSpell(a_playerStatsAb)) {
            player->AddSpell(a_playerStatsAb);
        }
    }

    void SyncNewGamePlayerBasePools(RE::Actor* a_player)
    {
        if (!a_player) return;
        const auto* race = a_player->GetRace();
        auto* owner = a_player->AsActorValueOwner();
        if (!race || !owner) return;

        const float expH = race->data.startingHealth + static_cast<float>(PLAYER_HEALTH_OFFSET);
        const float expM = race->data.startingMagicka + static_cast<float>(PLAYER_MAGICKA_OFFSET);
        const float expS = race->data.startingStamina + static_cast<float>(PLAYER_STAMINA_OFFSET);
        if (owner->GetBaseActorValue(RE::ActorValue::kHealth) != expH ||
            owner->GetBaseActorValue(RE::ActorValue::kMagicka) != expM ||
            owner->GetBaseActorValue(RE::ActorValue::kStamina) != expS) {
            owner->SetBaseActorValue(RE::ActorValue::kHealth, expH);
            owner->SetBaseActorValue(RE::ActorValue::kMagicka, expM);
            owner->SetBaseActorValue(RE::ActorValue::kStamina, expS);
            logger::info("Racials: synced New Game player base pools to {:.0f}/{:.0f}/{:.0f}.", expH, expM, expS);
        }
    }

    RE::HighProcessData* VoiceBlock(RE::Actor* a_actor)
    {
        if (!a_actor) return nullptr;

        // currentProcess moved between 1.5 and 1.6, so it is only reachable through the accessor
        auto* process = a_actor->GetActorRuntimeData().currentProcess;
        return process ? process->high : nullptr;
    }

    // Matches on the effect's spell, so the record stays in charge of how long it lasts
    bool HasActiveEffectFrom(RE::Actor* a_actor, RE::MagicItem* a_spell)
    {
        bool found = false;
        ForEachEffectFrom(a_actor, a_spell, [&found](RE::ActiveEffect* a_effect) {
            found = !a_effect->flags.any(RE::ActiveEffect::Flag::kInactive, RE::ActiveEffect::Flag::kDispelled);
            return found;
        });
        return found;
    }

    EffectTiming ActiveEffectTiming(RE::Actor* a_actor, RE::MagicItem* a_spell)
    {
        EffectTiming best;
        ForEachEffectFrom(a_actor, a_spell, [&best](RE::ActiveEffect* a_effect) {
            if (a_effect->flags.any(RE::ActiveEffect::Flag::kInactive, RE::ActiveEffect::Flag::kDispelled) ||
                a_effect->duration <= 0.0f || a_effect->elapsedSeconds >= a_effect->duration) {
                return false;
            }
            const float remaining = std::max(0.0f, a_effect->duration - a_effect->elapsedSeconds);
            const float frac = std::clamp(remaining / a_effect->duration, 0.0f, 1.0f);
            if (frac > best.fraction) {
                best.fraction = frac;
                best.remaining = remaining;
            }
            return false;
        });
        return best;
    }

    float ActiveEffectRemainingFraction(RE::Actor* a_actor, RE::MagicItem* a_spell)
    {
        return ActiveEffectTiming(a_actor, a_spell).fraction;
    }

    // Collects them first and dispels after the walk is done
    void DispelEffectsFrom(RE::Actor* a_actor, RE::MagicItem* a_spell)
    {
        std::vector<RE::ActiveEffect*> doomed;
        ForEachEffectFrom(a_actor, a_spell, [&doomed](RE::ActiveEffect* a_effect) {
            doomed.push_back(a_effect);
            return false;
        });
        for (auto* effect : doomed) {
            effect->Dispel(true);
        }
    }

    // Direct entries first since those are plain pointer compares, keywords and factions in the list need a HasKeyword or IsInFaction call each
    bool ActorMatchesList(RE::Actor* a_actor, RE::BGSListForm* a_list)
    {
        if (!a_actor || !a_list) return false;

        if (auto* race = a_actor->GetRace(); race && a_list->HasForm(race)) return true;
        if (auto* base = a_actor->GetActorBase(); base && a_list->HasForm(base)) return true;
        if (a_list->HasForm(a_actor)) return true;

        bool matched = false;
        a_list->ForEachForm([&](RE::TESForm* a_form) {
            if (auto* keyword = a_form ? a_form->As<RE::BGSKeyword>() : nullptr) {
                // Actor overrides HasKeywordHelper, so this sees keywords a runtime race swap added
                if (a_actor->HasKeyword(keyword)) matched = true;
            } else if (auto* faction = a_form ? a_form->As<RE::TESFaction>() : nullptr) {
                if (a_actor->IsInFaction(faction)) matched = true;
            }
            return matched ? RE::BSContainer::ForEachResult::kStop : RE::BSContainer::ForEachResult::kContinue;
        });
        return matched;
    }

    bool MagicProducesEffect(const RE::MagicItem* a_magic, const RE::EffectSetting* a_effect)
    {
        if (!a_magic || !a_effect) return false;

        const auto enchantmentHas = [a_effect](const RE::BGSExplosion* a_exp) {
            if (!a_exp || !a_exp->formEnchanting) return false;
            for (const auto* sub : a_exp->formEnchanting->effects) {
                if (sub && sub->baseEffect == a_effect) return true;
            }
            return false;
        };

        const auto checkExplosion = [&enchantmentHas](const RE::BGSExplosion* a_exp) {
            if (!a_exp) return false;
            if (enchantmentHas(a_exp)) return true;
            const auto* spawned =
                a_exp->data.spawnProjectile ? a_exp->data.spawnProjectile->data.explosionType : nullptr;
            return enchantmentHas(spawned);
        };

        for (const auto* item : a_magic->effects) {
            const auto* base = item ? item->baseEffect : nullptr;
            if (!base) continue;
            if (base == a_effect) return true;
            // Aimed AoE spells such as Fireball apply a secondary enchantment from their explosion rather than their carrier effect
            if (checkExplosion(base->data.explosion)) return true;
            if (base->data.projectileBase && checkExplosion(base->data.projectileBase->data.explosionType)) return true;
            if (const auto* dc = base->data.dualCastData) {
                if (checkExplosion(dc->data.pExplosion)) return true;
                if (dc->data.pProjectile && checkExplosion(dc->data.pProjectile->data.explosionType)) return true;
            }
        }
        return false;
    }

    std::int32_t MomentumMode()
    {
        return Menu::MomentumMode();
    }

    bool AnyWeaponMode()
    {
        return MomentumMode() >= 1;
    }

    bool AnySourceMode()
    {
        return MomentumMode() >= 2;
    }

    void ResolveOwnFile()
    {
        g_ownFile = nullptr;
        if (auto* data = RE::TESDataHandler::GetSingleton()) {
            g_ownFile = data->LookupLoadedModByName(AB_PLUGIN);
            if (!g_ownFile) {
                g_ownFile = data->LookupLoadedLightModByName(AB_PLUGIN);
            }
        }
        if (!g_ownFile) {
            logger::warn("Racials: {} file not found, Any Source cannot tell our own procs apart.", AB_PLUGIN);
        }
    }

    // GetFile(0) is the file that first defined the form, so a patch overriding our spell still counts as ours
    bool IsOwnForm(const RE::TESForm* a_form)
    {
        return a_form && g_ownFile && a_form->GetFile(0) == g_ownFile;
    }

    void NoteMomentumChange() noexcept
    {
        g_lastMomentumChange = std::chrono::steady_clock::now();
    }

    bool AnySourceGainReady() noexcept
    {
        if (g_lastMomentumChange == std::chrono::steady_clock::time_point{}) return true;
        const float since = std::chrono::duration<float>(std::chrono::steady_clock::now() - g_lastMomentumChange).count();
        return since < 0.0f || since >= ANY_SOURCE_GAP;
    }

    void ResetMomentumGate() noexcept
    {
        g_lastMomentumChange = {};
    }

    bool MagicMatchesHitSource(const RE::MagicItem* a_magic, const RE::TESForm* a_source)
    {
        if (!a_magic || !a_source) return false;
        if (a_source == a_magic) return true;
        if (const auto* weap = a_source->As<RE::TESObjectWEAP>(); weap && weap->formEnchanting == a_magic) {
            return true;
        }

        const auto matchesExplosion = [a_source](const RE::BGSExplosion* a_exp) {
            if (!a_exp) return false;
            if (a_source == a_exp) return true;
            const auto* spawned =
                a_exp->data.spawnProjectile ? a_exp->data.spawnProjectile->data.explosionType : nullptr;
            return spawned && a_source == spawned;
        };

        for (const auto* item : a_magic->effects) {
            const auto* base = item ? item->baseEffect : nullptr;
            if (!base) continue;
            if (matchesExplosion(base->data.explosion)) return true;
            if (base->data.projectileBase && matchesExplosion(base->data.projectileBase->data.explosionType)) {
                return true;
            }
            if (const auto* dc = base->data.dualCastData) {
                if (matchesExplosion(dc->data.pExplosion)) return true;
                if (dc->data.pProjectile && matchesExplosion(dc->data.pProjectile->data.explosionType)) return true;
            }
        }
        return false;
    }
}
