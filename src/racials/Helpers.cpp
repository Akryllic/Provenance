#include "PCH.h"
#include "RacialsInternal.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <vector>

#include "Menu.h"
#include "Settings.h"
#include "TargetOverlay.h"
#include "Vfx.h"

namespace
{
    constexpr std::int16_t PLAYER_HEALTH_OFFSET = 40;
    constexpr std::int16_t PLAYER_MAGICKA_OFFSET = 10;
    constexpr std::int16_t PLAYER_STAMINA_OFFSET = 40;

    // 15 ft, at the 0.046875 ft per unit ratio turning feet into engine units
    constexpr float ONRYO_RADIUS = 320.0f;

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

    // Calls SkyrimSE.exe Actor::GetActorValuePercent directly across 1.5.97, 1.6.1170, and 1.7.104 (RELOCATION_ID(36347, 37337))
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

    // Magnitude override lets instant spells scale at cast time while still crediting the caster (CommonLibSSE-NG/include/RE/M/MagicCaster.h:63,118)
    void CastOnWithMagnitude(RE::SpellItem* a_spell, RE::Actor* a_caster, RE::TESObjectREFR* a_target,
                             float a_magnitude)
    {
        if (!a_spell || !a_caster) return;

        if (a_target && a_target != a_caster && a_spell->IsHostile()) {
            if (auto* targetActor = a_target->As<RE::Actor>(); IsBrawlActive(a_caster, targetActor)) {
                logger::debug("brawl: suppressed hostile spell {:08X} on {}", a_spell->GetFormID(), Who(targetActor));
                return;
            }
        }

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

    // Includes dispelled or inactive nodes still waiting for MagicTarget::Update to unlink them
    bool HasAnyEffectNodeFrom(RE::Actor* a_actor, const RE::MagicItem* a_spell)
    {
        if (!a_actor || !a_spell) return false;
        auto* magicTarget = a_actor->AsMagicTarget();
        auto* effects = magicTarget ? magicTarget->GetActiveEffectList() : nullptr;
        if (!effects) return false;
        for (const auto* effect : *effects) {
            if (effect && effect->spell == a_spell) return true;
        }
        return false;
    }

    // Compares serialized ability magnitudes against both raw EFIT values and perk-adjusted values so perks like Necromage do not re-trigger on every load
    bool HasStalePermanentAbilityMagnitude(RE::Actor* a_player, RE::SpellItem* a_ability)
    {
        if (!a_player || !a_ability) return false;
        auto* magicTarget = a_player->AsMagicTarget();
        auto* effects = magicTarget ? magicTarget->GetActiveEffectList() : nullptr;
        if (!effects) return false;

        constexpr float TOLERANCE = 0.05f;
        for (const auto* eff : *effects) {
            if (!eff || eff->spell != a_ability || !eff->effect) continue;
            if (eff->flags.any(RE::ActiveEffect::Flag::kDispelled)) continue;

            const auto* base = eff->GetBaseObject();
            if (!base || base->data.flags.any(RE::EffectSetting::EffectSettingData::Flag::kNoMagnitude)) continue;
            if (!std::isfinite(eff->magnitude)) continue;

            const float actual = std::abs(eff->magnitude);
            const float rawExpected = std::abs(eff->effect->effectItem.magnitude);
            if (std::abs(actual - rawExpected) <= TOLERANCE) continue;

            float perkExpected = eff->effect->effectItem.magnitude;
            auto casterPtr = eff->GetCasterActor();
            RE::Actor* caster = casterPtr ? casterPtr.get() : a_player;
            RE::BGSEntryPoint::HandleEntryPoint(RE::BGSEntryPoint::ENTRY_POINT::kModSpellMagnitude, caster,
                                                a_ability, a_player, std::addressof(perkExpected));
            RE::BGSEntryPoint::HandleEntryPoint(RE::BGSEntryPoint::ENTRY_POINT::kModIncomingSpellMagnitude, a_player,
                                                a_ability, std::addressof(perkExpected));
            if (std::isfinite(perkExpected) && std::abs(actual - std::abs(perkExpected)) <= TOLERANCE) continue;

            return true;
        }
        return false;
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

    // Any Source gains reach every race after its own handler has run, behind one shared quarter-second gap.
    // A normal gain or spend on the same event already started that gap, which is what keeps a discharge from re-adding a stack.
    void DispatchAnySource(const AnySourceContext& a_ctx)
    {
        // Dunmer Ash-Brand sears on subsequent casts run outside the stack-gain gap so a close-range Fire cast that just built a stack still sears
        Racials::Dunmer::TryAnySourceAshBrandSear(a_ctx);

        if (!AnySourceGainReady()) {
            return;
        }
        bool acted = false;
        acted = Racials::Nord::OnAnySource(a_ctx) || acted;
        acted = Racials::Argonian::OnAnySource(a_ctx) || acted;
        acted = Racials::Altmer::OnAnySource(a_ctx) || acted;
        acted = Racials::Dunmer::OnAnySource(a_ctx) || acted;
        acted = Racials::Imperial::OnAnySource(a_ctx) || acted;
        acted = Racials::Khajiit::OnAnySource(a_ctx) || acted;
        acted = Racials::Breton::OnAnySource(a_ctx) || acted;
        acted = Racials::Orsimer::OnAnySource(a_ctx) || acted;
        acted = Racials::Redguard::OnAnySource(a_ctx) || acted;
        acted = Racials::Bosmer::OnAnySource(a_ctx) || acted;
        if (acted) {
            NoteMomentumChange();
        }
    }

    // Weapon swings and bashes count as attacks, staves and hostile spells count as magic, and our own procs never count
    void OfferHitToAnySource(const HitContext& a_hit)
    {
        AnySourceContext any;
        any.player = a_hit.aggressor;
        any.victim = a_hit.victim;
        any.bashed = a_hit.bashed;
        any.bowHit = a_hit.bowHit;
        any.meleeWeaponHit = a_hit.meleeWeaponHit;
        any.powerAttack = a_hit.powerAttack;

        if (a_hit.weapon && a_hit.weapon->IsStaff() && !a_hit.bashed) {
            // A healing or buff staff on an ally is not an attack
            auto* enchantment = a_hit.weapon->formEnchanting;
            if (!enchantment || !enchantment->IsHostile()) {
                return;
            }
            any.magic = true;
            any.magicItem = enchantment;
        } else if (a_hit.weapon || a_hit.bashed) {
            any.weapon = a_hit.weapon;
        } else {
            auto* magic = a_hit.source ? a_hit.source->As<RE::MagicItem>() : nullptr;
            if (!magic || !magic->IsHostile() || IsOwnForm(magic)) {
                return;
            }
            any.magic = true;
            any.magicItem = magic;
        }
        DispatchAnySource(any);
    }

    // Only the hit log uses this, to show what kind of form a hit's source is
    const char* SourceKind(RE::TESForm* a_form)
    {
        if (!a_form) return "none";
        if (a_form->As<RE::TESObjectWEAP>()) return "weapon";
        if (a_form->As<RE::TESAmmo>()) return "ammo";
        if (a_form->As<RE::SpellItem>()) return "spell";
        if (a_form->As<RE::EnchantmentItem>()) return "enchantment";
        if (a_form->As<RE::BGSExplosion>()) return "explosion";
        return "other";
    }

    // Collect every hostile in reach first so no cast runs while walking the process list
    void TriggerOnryoDreadWithSpell(RE::SpellItem* a_spell, RE::Actor* a_source, bool a_suppressPlayerWave,
                                    bool a_deferVfx)
    {
        if (!a_spell || !a_source) return;

        auto* lists = RE::ProcessLists::GetSingleton();
        if (!lists) return;

        const auto origin = a_source->GetPosition();
        std::vector<RE::NiPointer<RE::Actor>> struck;

        // The high process actors, the same set Ivy's alt death calms (ItzIvy05/IvysAltDeathMod/src/CalmSystem.cpp:54-61)
        for (auto& handle : lists->highActorHandles) {
            auto actor = handle.get();
            if (!actor || actor.get() == a_source || actor->IsDead()) continue;
            if (!actor->IsHostileToActor(a_source) || IsBrawlActive(a_source, actor.get())) continue;
            if (actor->GetPosition().GetDistance(origin) > ONRYO_RADIUS) continue;
            struck.push_back(std::move(actor));
        }

        if (!a_suppressPlayerWave && !struck.empty()) {
            Vfx::PlayOnryoDreadWave(a_source, a_deferVfx);
        }

        for (const auto& actor : struck) {
            CastOn(a_spell, a_source, actor.get());
            TargetOverlay::Track(actor.get(), TargetOverlay::Kind::kOnryoDread, a_spell, 4.0f, 0);
            Vfx::PlayOnryoDreadVictim(actor.get(), a_deferVfx);
        }
        logger::debug("power: Onryo Dread, {} enemies within 15 ft", struck.size());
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
