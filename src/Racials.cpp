#include "PCH.h"
#include "Racials.h"
#include "RacialSinks.h"
#include "RacialsInternal.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <string>
#include <vector>

// The AVG API reaches for GetModuleHandle and GetProcAddress, which CommonLibSSE-NG does not pull in
#include <Windows.h>

#pragma warning(push)
#pragma warning(disable : 4100)  // unreferenced parameter, third-party header at /W4
#include "AVG/API_ActorValueGenerator.h"
#pragma warning(pop)

#include "CallSite.h"
#include "Hud.h"
#include "Settings.h"
#include "TargetOverlay.h"

namespace
{
    namespace Hub = Racials::Internal;

    // 15 ft, at the 0.046875 ft per unit Simple Spells' LuDetectMoneySCRIPT divides by to turn feet into units
    constexpr float ONRYO_RADIUS = 320.0f;

    // The HUD only needs a fresh reading ten times a second, and each one costs a perk check
    constexpr float HUD_INTERVAL = 0.1f;

    bool g_ready{ false };
    bool g_avgInstalled{ false };
    bool g_avgReady{ false };
    bool g_tkDodgeInstalled{ false };

    std::size_t g_resolved{ 0 };
    std::size_t g_missing{ 0 };

    struct SharedForms
    {
        RE::BGSKeyword* weapTypeBow{ nullptr };
        RE::BGSKeyword* weapTypeSword{ nullptr };
        RE::SpellItem* onryoDread{ nullptr };
        RE::SpellItem* playerStatsAb{ nullptr };
    };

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

    SharedForms g_sharedForms;

    constexpr std::int16_t PLAYER_HEALTH_OFFSET = 40;
    constexpr std::int16_t PLAYER_MAGICKA_OFFSET = 10;
    constexpr std::int16_t PLAYER_STAMINA_OFFSET = 40;

    // Mods such as Apprentice and Quick Start override NPC_ Player back to 50/50/50 and drop Provenance's ability
    // Syncs TESNPC::actorData directly without AddChange, and only adjusts PlayerCharacter baseValues before save data exists
    void ReconcilePlayerBaseOffsets(bool a_syncCachedPlayerBase)
    {
        if (!g_sharedForms.playerStatsAb) return;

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

        if (!player->HasSpell(g_sharedForms.playerStatsAb)) {
            player->AddSpell(g_sharedForms.playerStatsAb);
        }
    }

    float g_outOfCombatFor{ 0.0f };
    float g_decayAccum{ 0.0f };
    float g_hudAccum{ 0.0f };

    // Separate from g_outOfCombatFor, which bails on empty stacks and so never runs for a race without stacks
    float g_peaceFor{ 0.0f };
    bool g_peaceSettled{ true };

    // Latched false once all eight house-decay counters hit zero so idle frames skip eight actor value reads
    bool g_hasDecayingStacks{ false };
    bool g_postLoadStackSync{ false };
    bool g_decayCheckNeeded{ false };
    bool g_wasInCombat{ false };
    bool g_inMainMenu{ false };
    bool g_loading{ false };
    bool g_hudActive{ false };
    std::atomic<bool> g_hudDirty{ true };
    std::size_t g_lastHudRace{ 0 };

    struct PlayerRaceFlags
    {
        bool nord{ false };
        bool argonian{ false };
        bool dunmer{ false };
    };

    RE::TESRace* g_lastPlayerRace{ nullptr };
    PlayerRaceFlags g_playerFlags{};
    bool g_playerFlagsDirty{ true };

    // Set by the active effect sink and consumed once per main update tick
    std::atomic<bool> g_playerEffectsChanged{ false };

    [[nodiscard]] bool AnyDecayingStacks(RE::Actor* a_player)
    {
        return Racials::Nord::HasDecayingStacks(a_player) || Racials::Argonian::HasDecayingStacks(a_player) ||
               Racials::Altmer::HasDecayingStacks(a_player) || Racials::Dunmer::HasDecayingStacks(a_player) ||
               Racials::Imperial::HasDecayingStacks(a_player) || Racials::Khajiit::HasDecayingStacks(a_player) ||
               Racials::Orsimer::HasDecayingStacks(a_player) || Racials::Bosmer::HasDecayingStacks(a_player);
    }

    void RefreshPlayerRaceState(RE::Actor* a_player)
    {
        g_lastPlayerRace = a_player->GetRace();
        g_playerFlags.nord = Racials::Nord::HasRacialPerk(a_player);
        g_playerFlags.argonian = Racials::Argonian::HasRacialPerk(a_player);
        g_playerFlags.dunmer = Racials::Dunmer::HasRacialPerk(a_player);
        g_playerFlagsDirty = false;
    }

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

    // Stacks fall on a tick, because the player almost never fires a combat event
    void TickDecay(float a_delta, RE::Actor* a_player)
    {
        Racials::Sinks::TryAttachDodgeSink();
        Racials::Redguard::TryInitialLoadSync(a_player);

        // One-shot re-check once 3D settles so saved AVG stacks loaded after kPostLoadGame still decay
        if (g_postLoadStackSync && a_player->Is3DLoaded()) {
            g_postLoadStackSync = false;
            g_hasDecayingStacks = true;
            g_decayCheckNeeded = true;
            g_playerFlagsDirty = true;
            Hub::MarkHudDirty();
        }

        // A race's perk leaves with its ability's effect, which can be a frame or more after the race itself changed
        if (g_playerEffectsChanged.load(std::memory_order_relaxed) &&
            g_playerEffectsChanged.exchange(false, std::memory_order_acq_rel)) {
            g_playerFlagsDirty = true;
        }

        if (auto* curRace = a_player->GetRace(); g_playerFlagsDirty || curRace != g_lastPlayerRace) {
            RefreshPlayerRaceState(a_player);
            Racials::Redguard::RefreshOnStateChange(a_player);
            Hub::MarkHudDirty();
        }

        Racials::Altmer::OnTick(a_player, a_delta);
        Racials::Dunmer::OnTick(a_player, a_delta);
        Racials::Breton::OnTick(a_player, a_delta);

        const bool inCombat = a_player->IsInCombat();
        if (inCombat != g_wasInCombat) {
            g_wasInCombat = inCombat;
            Hub::MarkHudDirty();
            if (!inCombat && g_hasDecayingStacks) {
                g_decayCheckNeeded = true;
            }
        }

        if (inCombat) {
            g_outOfCombatFor = 0.0f;
            g_decayAccum = 0.0f;
            g_peaceFor = 0.0f;
            g_peaceSettled = false;
            if (g_playerFlags.nord) Racials::Nord::OnCombatTick(a_player);
            if (g_playerFlags.argonian) Racials::Argonian::OnCombatTick(a_player);
            if (g_playerFlags.dunmer) Racials::Dunmer::OnCombatTick(a_player);
            return;
        }

        if (!g_peaceSettled) {
            const bool firstPeaceFrame = g_peaceFor == 0.0f;
            g_peaceFor += a_delta;
            Racials::Nord::OnOutOfCombatTick(a_player, g_peaceFor);
            Racials::Argonian::OnOutOfCombatTick(a_player, g_peaceFor);
            Racials::Dunmer::OnOutOfCombatTick(a_player, g_peaceFor);
            Racials::Orsimer::OnOutOfCombatTick(a_player, firstPeaceFrame);
            if (g_peaceFor >= Hub::FIGHT_REARM_DELAY) {
                g_peaceSettled = true;
            }
        }

        if (!g_hasDecayingStacks) {
            if (g_outOfCombatFor != 0.0f || g_decayAccum != 0.0f) {
                g_outOfCombatFor = 0.0f;
                g_decayAccum = 0.0f;
            }
            return;
        }

        if (g_decayCheckNeeded) {
            g_decayCheckNeeded = false;
            if (!AnyDecayingStacks(a_player)) {
                g_hasDecayingStacks = false;
                g_outOfCombatFor = 0.0f;
                g_decayAccum = 0.0f;
                return;
            }
        }

        g_outOfCombatFor += a_delta;
        if (g_outOfCombatFor < Hub::DECAY_DELAY) return;

        g_decayAccum += a_delta;
        if (g_decayAccum < Hub::DECAY_INTERVAL) return;
        g_decayAccum = 0.0f;

        Racials::Nord::DecayStep(a_player);
        Racials::Argonian::DecayStep(a_player);
        Racials::Altmer::DecayStep(a_player);
        Racials::Dunmer::DecayStep(a_player);
        Racials::Imperial::DecayStep(a_player);
        Racials::Khajiit::DecayStep(a_player);
        Racials::Orsimer::DecayStep(a_player);
        Racials::Bosmer::DecayStep(a_player);

        if (!AnyDecayingStacks(a_player)) {
            g_hasDecayingStacks = false;
            g_outOfCombatFor = 0.0f;
            g_decayAccum = 0.0f;
        }
    }

    // The player only ever holds one race's counter, so try the last matched race first before scanning the rest
    [[nodiscard]] Hud::Reading ReadHud(RE::Actor* a_player)
    {
        using ReadFn = bool (*)(RE::Actor*, Hud::Reading&);
        constexpr std::array<ReadFn, 10> READERS = {
            &Racials::Nord::ReadHud,     &Racials::Argonian::ReadHud, &Racials::Altmer::ReadHud,
            &Racials::Dunmer::ReadHud,   &Racials::Imperial::ReadHud, &Racials::Khajiit::ReadHud,
            &Racials::Breton::ReadHud,   &Racials::Orsimer::ReadHud,  &Racials::Redguard::ReadHud,
            &Racials::Bosmer::ReadHud,
        };

        Hud::Reading r;
        r.inCombat = a_player->IsInCombat();

        bool found = READERS[g_lastHudRace](a_player, r);
        if (!found) {
            for (std::size_t i = 0; i < READERS.size(); ++i) {
                if (i == g_lastHudRace) continue;
                if (READERS[i](a_player, r)) {
                    g_lastHudRace = i;
                    found = true;
                    break;
                }
            }
        }
        if (!found) return r;

        if (!r.ticking && r.value > 0) {
            if (!r.inCombat) {
                if (g_outOfCombatFor < Hub::DECAY_DELAY) {
                    r.timerFrac = std::clamp(1.0f - g_outOfCombatFor / Hub::DECAY_DELAY, 0.0f, 1.0f);
                } else {
                    r.timerFrac = std::clamp(1.0f - g_decayAccum / Hub::DECAY_INTERVAL, 0.0f, 1.0f);
                }
                r.ticking = true;
            } else {
                r.timerFrac = 1.0f;
            }
        }
        return r;
    }

    void TickHud(float a_delta, RE::Actor* a_player)
    {
        if (!Hud::Enabled()) {
            g_hudAccum = 0.0f;
            g_hudActive = false;
            return;
        }

        const bool dirty = g_hudDirty.exchange(false, std::memory_order_acq_rel);
        if (!dirty && !g_hudActive) {
            g_hudAccum = 0.0f;
            return;
        }

        if (!dirty) {
            g_hudAccum += a_delta;
            if (g_hudAccum < HUD_INTERVAL) return;
        }
        g_hudAccum = 0.0f;

        const auto reading = ReadHud(a_player);
        Hud::Publish(reading);
        g_hudActive = reading.inCombat || reading.value > 0 || reading.lit || reading.crisis || reading.ticking;
    }

    // Main update call site (NoahBoddie/poison-aid/src/Hooks.h:545-548, Styyx1/STweaks-Rewrite/src/hooks.h:81)
    struct MainUpdateHook
    {
        static void thunk()
        {
            func();
            if (!g_ready || g_inMainMenu || g_loading) return;
            auto* player = Hub::Player();
            if (!player) return;

            const float delta = RE::GetSecondsSinceLastFrame();
            TickDecay(delta, player);
            TickHud(delta, player);
            TargetOverlay::Tick(delta, player);
        }

        static inline REL::Relocation<decltype(thunk)> func;
    };
}

namespace Racials::Internal
{
    void RecordFormLookup(bool a_found)
    {
        if (a_found) {
            ++g_resolved;
        } else {
            ++g_missing;
        }
    }

    bool IsReady()
    {
        return g_ready;
    }

    bool IsAvgInstalled()
    {
        return g_avgInstalled;
    }

    bool IsAvgReady()
    {
        return g_avgReady;
    }

    bool IsTkDodgeInstalled()
    {
        return g_tkDodgeInstalled;
    }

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

        // DoCombatSpellApply has no CommonLibSSE-NG equivalent afaik, CastSpellImmediate replaces it
        if (auto* caster = a_caster->GetMagicCaster(RE::MagicSystem::CastingSource::kInstant)) {
            caster->CastSpellImmediate(a_spell, false, a_target ? a_target : a_caster, 1.0f, false, a_magnitude,
                                       a_caster);
            if (a_magnitude != 0.0f) {
                caster->magnitudeOverride = 0.0f;
            }
        }
    }

    // Collect every hostile in reach first so no cast runs while walking the process list
    void TriggerOnryoDread(RE::Actor* a_source)
    {
        if (!g_sharedForms.onryoDread || !a_source) return;

        auto* lists = RE::ProcessLists::GetSingleton();
        if (!lists) return;

        const auto origin = a_source->GetPosition();
        std::vector<RE::NiPointer<RE::Actor>> struck;

        // The high process actors, the same set Ivy's alt death calms (ItzIvy05/IvysAltDeathMod/src/CalmSystem.cpp:54-61)
        for (auto& handle : lists->highActorHandles) {
            auto actor = handle.get();
            if (!actor || actor.get() == a_source || actor->IsDead()) continue;
            if (!actor->IsHostileToActor(a_source)) continue;
            if (actor->GetPosition().GetDistance(origin) > ONRYO_RADIUS) continue;
            struck.push_back(std::move(actor));
        }

        for (const auto& actor : struck) {
            CastOn(g_sharedForms.onryoDread, a_source, actor.get());
        }
        logger::debug("power: Onryo Dread, {} enemies within 15 ft", struck.size());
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

    float ActiveEffectRemainingFraction(RE::Actor* a_actor, RE::MagicItem* a_spell)
    {
        float best = -1.0f;
        ForEachEffectFrom(a_actor, a_spell, [&best](RE::ActiveEffect* a_effect) {
            if (a_effect->flags.any(RE::ActiveEffect::Flag::kInactive, RE::ActiveEffect::Flag::kDispelled) ||
                a_effect->duration <= 0.0f || a_effect->elapsedSeconds >= a_effect->duration) {
                return false;
            }
            const float rem = std::clamp(1.0f - a_effect->elapsedSeconds / a_effect->duration, 0.0f, 1.0f);
            best = std::max(best, rem);
            return false;
        });
        return best;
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
            return matched ? RE::BSContainer::ForEachResult::kStop
                           : RE::BSContainer::ForEachResult::kContinue;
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
            const auto* spawned = a_exp->data.spawnProjectile ? a_exp->data.spawnProjectile->data.explosionType : nullptr;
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
            const auto* spawned = a_exp->data.spawnProjectile ? a_exp->data.spawnProjectile->data.explosionType : nullptr;
            return spawned && a_source == spawned;
        };

        for (const auto* item : a_magic->effects) {
            const auto* base = item ? item->baseEffect : nullptr;
            if (!base) continue;
            if (matchesExplosion(base->data.explosion)) return true;
            if (base->data.projectileBase && matchesExplosion(base->data.projectileBase->data.explosionType)) return true;
            if (const auto* dc = base->data.dualCastData) {
                if (matchesExplosion(dc->data.pExplosion)) return true;
                if (dc->data.pProjectile && matchesExplosion(dc->data.pProjectile->data.explosionType)) return true;
            }
        }
        return false;
    }

    RE::BGSKeyword* WeapTypeBow()
    {
        return g_sharedForms.weapTypeBow;
    }

    RE::BGSKeyword* WeapTypeSword()
    {
        return g_sharedForms.weapTypeSword;
    }

    // Resolve by name
    // ExtraValue::Resolve only remaps an id we already have and passes anything <= kTotal straight through (API_ActorValueGenerator.cpp:18), so an ExtraValue built from a name never resolves
    RE::ActorValue ResolveExtraValue(const char* a_name)
    {
        if (!g_avgInstalled || !a_name) return RE::ActorValue::kNone;
        const auto av = RE::GetActorValueIDFromName(a_name);
        return (av == RE::ActorValue::kNone || av == RE::ActorValue::kTotal) ? RE::ActorValue::kNone : av;
    }

    std::int32_t GetStacks(RE::Actor* a_actor, RE::ActorValue a_av)
    {
        if (!g_avgInstalled || !a_actor || a_av == RE::ActorValue::kNone) return 0;
        return static_cast<std::int32_t>(a_actor->AsActorValueOwner()->GetActorValue(a_av));
    }

    // Every stack change goes through here, so the log always shows who, which counter, and why
    void SetStacks(RE::Actor* a_actor, RE::ActorValue a_av, std::int32_t a_value, std::int32_t a_max,
                   const char* a_counter, const char* a_why)
    {
        if (!a_actor) return;
        if (!g_avgInstalled || a_av == RE::ActorValue::kNone) {
            logger::debug("stack: {} {} ignored, AVG not ready", Who(a_actor), a_counter);
            return;
        }

        const auto before = GetStacks(a_actor, a_av);
        const auto after = std::clamp(a_value, 0, a_max);
        if (before == after) {
            if (a_actor == Player() && after > 0 && a_value >= before) {
                g_outOfCombatFor = 0.0f;
                g_decayAccum = 0.0f;
                MarkHudDirty();
            }
            logger::debug("stack: {} {} already {}, {}", Who(a_actor), a_counter, after, a_why);
            return;
        }

        a_actor->AsActorValueOwner()->SetActorValue(a_av, static_cast<float>(after));

        const auto readback = GetStacks(a_actor, a_av);
        if (readback != after) {
            logger::error("stack: {} {} write failed, asked {} got {} ({})", Who(a_actor), a_counter, after, readback,
                          a_why);
            return;
        }
        if (a_actor == Player()) {
            MarkHudDirty();
            if (after > before) {
                g_outOfCombatFor = 0.0f;
                g_decayAccum = 0.0f;
            }
            if (after > 0) {
                g_hasDecayingStacks = true;
                g_decayCheckNeeded = false;
            } else {
                g_decayCheckNeeded = true;
            }
        }
        logger::debug("stack: {} {} {} -> {}, {}", Who(a_actor), a_counter, before, after, a_why);
    }

    void BumpStacks(RE::Actor* a_actor, RE::ActorValue a_av, std::int32_t a_max, const char* a_counter,
                    const char* a_why)
    {
        SetStacks(a_actor, a_av, GetStacks(a_actor, a_av) + 1, a_max, a_counter, a_why);
    }

    // Re-opens the out-of-combat re-arm timer if a fight-scoped crisis triggers outside combat or on load
    void WakeOutOfCombat()
    {
        g_peaceFor = 0.0f;
        g_peaceSettled = false;
        MarkHudDirty();
    }

    void MarkHudDirty()
    {
        g_hudDirty.store(true, std::memory_order_release);
    }

    void MarkPlayerEffectsChanged()
    {
        g_playerEffectsChanged.store(true, std::memory_order_release);
    }

    void OnPlayerStateMenuClosed()
    {
        g_playerFlagsDirty = true;
        MarkHudDirty();
        if (auto* player = Player()) {
            Racials::Redguard::RefreshOnStateChange(player);
        }
    }

    void SetMainMenuOpen(bool a_open)
    {
        g_inMainMenu = a_open;
        if (a_open) {
            g_hudActive = false;
            Hud::Clear();
            TargetOverlay::Clear();
        }
    }
}

namespace Racials
{
    void LoadForms()
    {
        g_ready = false;
        g_sharedForms = {};
        g_resolved = 0;
        g_missing = 0;

        g_sharedForms.weapTypeSword = Hub::Resolve<RE::BGSKeyword>("WeapTypeSword", 0x1E711, Hub::SKYRIM_ESM);
        g_sharedForms.weapTypeBow = Hub::Resolve<RE::BGSKeyword>("WeapTypeBow", 0x1E715, Hub::SKYRIM_ESM);
        g_sharedForms.onryoDread = Hub::Resolve<RE::SpellItem>("Apo_Prov_Core_OnryoDreadSpell", 0x805, Hub::AB_PLUGIN);
        g_sharedForms.playerStatsAb =
            Hub::Resolve<RE::SpellItem>("Apo_Prov_Core_PlayerStatsAb", 0x809, Hub::AB_PLUGIN);
        g_tkDodgeInstalled = GetModuleHandleA("TK_Dodge_RE.dll") != nullptr;
        logger::info("Racials: TK Dodge RE {}.", g_tkDodgeInstalled ? "detected" : "not found, native fallback active");
        ReconcileSurvivalCarryWeight();
        ReconcilePlayerBaseOffsets(true);

        Nord::LoadForms();
        Argonian::LoadForms();
        Altmer::LoadForms();
        Dunmer::LoadForms();
        Imperial::LoadForms();
        Khajiit::LoadForms();
        Breton::LoadForms();
        Orsimer::LoadForms();
        Redguard::LoadForms();
        Bosmer::LoadForms();

        g_ready = true;
        logger::info("Racials: {} forms resolved, {} missing.", g_resolved, g_missing);
    }

    void ResolveExtraValues()
    {
        g_avgInstalled = false;
        g_avgReady = false;

        // Try the newest interface first and fall back to V1, the result only confirms AVG is there and logs its version
        // Asking for a newer version than the installed one returns null without saying why (API_ActorValueGenerator.cpp:89)
        auto* avg =
            static_cast<AVG::API::InterfaceVersion1*>(AVG::API::RequestInterface<AVG::API::InterfaceVersion3>(false));
        if (!avg) avg = AVG::API::RequestInterface<AVG::API::InterfaceVersion2>(false);
        if (!avg) avg = AVG::API::RequestInterface<AVG::API::InterfaceVersion1>(false);

        if (!avg) {
            logger::warn("Racials: Actor Value Generator did not hand out an interface, counters are inert.");
            Nord::ResolveExtraValues(false);
            Argonian::ResolveExtraValues(false);
            Altmer::ResolveExtraValues(false);
            Dunmer::ResolveExtraValues(false);
            Imperial::ResolveExtraValues(false);
            Khajiit::ResolveExtraValues(false);
            Breton::ResolveExtraValues(false);
            Orsimer::ResolveExtraValues(false);
            Redguard::ResolveExtraValues(false);
            Bosmer::ResolveExtraValues(false);
            return;
        }

        g_avgInstalled = true;
        logger::info("Racials: AVG interface version {}.", static_cast<int>(avg->GetVersion()));

        const bool mettleOk = Nord::ResolveExtraValues(true);
        const bool histSapOk = Argonian::ResolveExtraValues(true);
        const bool resonanceOk = Altmer::ResolveExtraValues(true);
        const bool cinderEdgeOk = Dunmer::ResolveExtraValues(true);
        const bool legionOk = Imperial::ResolveExtraValues(true);
        const bool lunarOk = Khajiit::ResolveExtraValues(true);
        const bool riposteOk = Breton::ResolveExtraValues(true);
        const bool oathForgedOk = Orsimer::ResolveExtraValues(true);
        Redguard::ResolveExtraValues(true);
        const bool greenPactOk = Bosmer::ResolveExtraValues(true);
        g_avgReady = mettleOk || histSapOk || resonanceOk || cinderEdgeOk || legionOk || lunarOk || riposteOk ||
                     oathForgedOk || greenPactOk;
    }

    void OnPreLoadGame()
    {
        g_loading = true;
        g_hudActive = false;
        g_lastPlayerRace = nullptr;
        g_playerFlagsDirty = true;
        g_playerEffectsChanged.store(false, std::memory_order_release);
        Hud::Clear();
        TargetOverlay::Clear();
    }

    void OnGameLoaded(bool a_newGame)
    {
        g_loading = false;
        g_inMainMenu = false;
        g_outOfCombatFor = 0.0f;
        g_decayAccum = 0.0f;
        g_peaceFor = 0.0f;
        g_peaceSettled = true;
        g_hasDecayingStacks = true;
        g_postLoadStackSync = true;
        g_decayCheckNeeded = true;
        g_wasInCombat = false;
        g_hudAccum = 0.0f;
        g_hudActive = false;
        g_hudDirty.store(true, std::memory_order_release);
        g_lastHudRace = 0;
        g_lastPlayerRace = nullptr;
        g_playerFlagsDirty = true;
        g_playerEffectsChanged.store(false, std::memory_order_release);
        Hud::Clear();
        TargetOverlay::Clear();

        Sinks::OnGameLoaded();
        ReconcilePlayerBaseOffsets(false);

        if (auto* player = Hub::Player(); player && g_sharedForms.playerStatsAb) {
            if (a_newGame) {
                if (const auto* race = player->GetRace(); race && player->AsActorValueOwner()) {
                    auto* owner = player->AsActorValueOwner();
                    const float expH = race->data.startingHealth + static_cast<float>(PLAYER_HEALTH_OFFSET);
                    const float expM = race->data.startingMagicka + static_cast<float>(PLAYER_MAGICKA_OFFSET);
                    const float expS = race->data.startingStamina + static_cast<float>(PLAYER_STAMINA_OFFSET);
                    if (owner->GetBaseActorValue(RE::ActorValue::kHealth) != expH ||
                        owner->GetBaseActorValue(RE::ActorValue::kMagicka) != expM ||
                        owner->GetBaseActorValue(RE::ActorValue::kStamina) != expS) {
                        owner->SetBaseActorValue(RE::ActorValue::kHealth, expH);
                        owner->SetBaseActorValue(RE::ActorValue::kMagicka, expM);
                        owner->SetBaseActorValue(RE::ActorValue::kStamina, expS);
                        logger::info("Racials: synced New Game player base pools to {:.0f}/{:.0f}/{:.0f}.", expH, expM,
                                     expS);
                    }
                }
            }
            // Upgraded saves and load orders where a late plugin replaced NPC_ Player receive the racial offset ability here
            if (!player->HasSpell(g_sharedForms.playerStatsAb)) {
                player->AddSpell(g_sharedForms.playerStatsAb);
                logger::info("Racials: granted Apo_Prov_Core_PlayerStatsAb to player.");
            }
        }

        Nord::OnGameLoaded();
        Argonian::OnGameLoaded();
        Altmer::OnGameLoaded();
        Dunmer::OnGameLoaded();
        Imperial::OnGameLoaded();
        Khajiit::OnGameLoaded();
        Breton::OnGameLoaded();
        Orsimer::OnGameLoaded();
        Redguard::OnGameLoaded();
        Bosmer::OnGameLoaded();

        logger::info("Racials: per-session state cleared for the loaded game.");
    }

    void Register()
    {
        Sinks::Register();
        Breton::Register();
        Orsimer::Register();

        // 1.7.104 moved this call to +0xC38 and REL::Relocate cannot tell 1.6 from 1.7 (ersh1/OpenAnimationReplacer/src/Hooks.h:20)
        // Verified across all three runtimes, patchsite 36564+0xC26/5, 1.7.104:36564+0xC38/5, 1.5.97:35565+0x743/5
        const bool ae1799 = REL::Module::IsAtLeast(SKSE::RUNTIME_SSE_1_7_99);
        REL::Relocation<std::uintptr_t> target{ RELOCATION_ID(35565, 36564),
                                                REL::Relocate(0x743, ae1799 ? 0xC38 : 0xC26) };

        const auto site = target.address();
        const auto dest = CallSite::Destination(site);
        const auto prevCallee = REL::Relocation<std::uintptr_t>{ RELOCATION_ID(21438, 21923) }.address();
        const auto nextCallee = REL::Relocation<std::uintptr_t>{ RELOCATION_ID(76765, 78641) }.address();
        const auto expectedCallee = REL::Relocation<std::uintptr_t>{ RELOCATION_ID(21400, 21873) }.address();
        // Other plugins hook this call too (ersh1/Precision/src/Hooks.h:18), so the untouched calls either side vouch for the site
        const bool anchored = CallSite::Destination(site - 5) == prevCallee ||
                              CallSite::Destination(site + 5) == nextCallee;
        if (!CallSite::Hookable(dest, expectedCallee, anchored)) {
            logger::error("Racials: stack decay, the Veloth's Pyre and Nord crisis re-arms, "
                          "the dodge sink attach and the counter HUD are off, "
                          "SkyrimSE.exe+{:X} is not a verified main update call.",
                          site - REL::Module::get().base());
            return;
        }

        const bool chained = !CallSite::InExe(dest);
        MainUpdateHook::func = SKSE::GetTrampoline().write_call<5>(site, MainUpdateHook::thunk);
        logger::info("Racials: stack decay hooked onto the main update{}.",
                     chained ? ", behind another plugin's hook" : "");
    }
}
