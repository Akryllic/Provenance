#include "PCH.h"
#include "RacialsInternal.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <vector>

#include "Notify.h"
#include "TargetOverlay.h"
#include "Vfx.h"

namespace
{
    namespace Hub = Racials::Internal;

    constexpr std::int32_t IMPERIAL_MAX_STACKS = 5;

    // One wide swing or rapid block shouldn't count twice
    constexpr float LEGION_SWING_GAP = 0.25f;
    constexpr float LEGION_BLOCK_GAP = 0.25f;

    // How long a block keeps the counter-strike window open
    constexpr float COUNTER_WINDOW = 2.5f;

    // 30 ft, using the same 0.046875 ft per unit scale as Onryo Dread
    constexpr float RALLY_RADIUS = 640.0f;
    constexpr float RALLY_DURATION = 10.0f;

    constexpr float RIPOSTE_STAMINA_PCT = 0.25f;
    constexpr float RIPOSTE_STAMINA_MIN = 40.0f;
    constexpr float RIPOSTE_STAMINA_MAX = 110.0f;
    constexpr float RIPOSTE_SHATTER_PCT = 0.35f;
    constexpr float RIPOSTE_SHATTER_FLOOR = 35.0f;
    constexpr float RIPOSTE_SHATTER_MIN_POST_AR = -60.0f;
    constexpr float RIPOSTE_RALLY_AR_PCT = 0.20f;
    constexpr float RIPOSTE_RALLY_AR_MIN = 45.0f;
    constexpr float RIPOSTE_RALLY_AR_MAX = 150.0f;

    constexpr const char* RIPOSTE_MESSAGE = "Commanding Riposte!";

    struct Forms
    {
        RE::BGSPerk* perk{ nullptr };
        RE::SpellItem* riposteSelfSpell{ nullptr };
        RE::SpellItem* riposteShatterSpell{ nullptr };
        RE::SpellItem* riposteRallySpell{ nullptr };
        RE::SpellItem* riposteRallyArmorSpell{ nullptr };
    };

    Forms g_forms;

    RE::ActorValue g_legionAV{ RE::ActorValue::kNone };

    bool g_castingOwnSpell{ false };
    std::chrono::steady_clock::time_point g_lastBlockAt{};
    std::chrono::steady_clock::time_point g_lastSwingGain{};
    std::chrono::steady_clock::time_point g_lastBlockGain{};
    std::chrono::steady_clock::time_point g_reachedMaxAt{};
    std::chrono::steady_clock::time_point g_lastRiposteAt{};
    std::int32_t g_lastRalliedCount{ 0 };

    struct OwnCastGuard
    {
        bool prev{ false };
        OwnCastGuard() : prev(g_castingOwnSpell) { g_castingOwnSpell = true; }
        ~OwnCastGuard() { g_castingOwnSpell = prev; }
    };

    // Mode 0 leaves fists out, Any Weapon and Any Source count every weapon except a staff
    [[nodiscard]] bool IsImperialWeapon(const RE::TESObjectWEAP* a_weapon)
    {
        if (!a_weapon) return false;
        if (Hub::AnyWeaponMode()) {
            return !a_weapon->IsStaff();
        }
        return (a_weapon->IsMelee() && !a_weapon->IsHandToHandMelee()) || a_weapon->IsBow() ||
               a_weapon->IsCrossbow();
    }

    // Passing nullptr matches any active currentSpell across the actor's magicCasters in RELOCATION_ID(37810, 38759) (CommonLibSSE-NG/src/RE/A/Actor.cpp:954-959)
    [[nodiscard]] bool IsWindingUp(RE::Actor* a_actor)
    {
        if (!a_actor) return false;
        return a_actor->IsPowerAttacking() || a_actor->IsCasting(nullptr);
    }

    // Teammates, their summons (ersh1/Precision/src/Utils.cpp:550-566), and any non-hostile ally fighting beside you
    [[nodiscard]] bool IsRallyAlly(RE::Actor* a_actor, RE::Actor* a_player)
    {
        if (!a_actor || !a_player || a_actor == a_player || a_actor->IsDead()) return false;
        if (a_actor->IsHostileToActor(a_player) || a_player->IsHostileToActor(a_actor)) return false;
        if (a_actor->IsPlayerTeammate()) return true;

        if (a_actor->IsCommandedActor()) {
            if (auto commander = a_actor->GetCommandingActor()) {
                if (commander.get() == a_player || commander->IsPlayerTeammate()) return true;
            }
        }

        return a_actor->IsInCombat();
    }

    [[nodiscard]] bool CounterWindowOpen(std::chrono::steady_clock::time_point a_now)
    {
        if (g_lastBlockAt == std::chrono::steady_clock::time_point{}) return false;
        return std::chrono::duration<float>(a_now - g_lastBlockAt).count() <= COUNTER_WINDOW;
    }

    [[nodiscard]] float RiposteRemainingFraction(std::chrono::steady_clock::time_point a_now)
    {
        if (g_lastRiposteAt == std::chrono::steady_clock::time_point{}) return -1.0f;
        const float elapsed = std::chrono::duration<float>(a_now - g_lastRiposteAt).count();
        if (elapsed < 0.0f || elapsed >= RALLY_DURATION) return -1.0f;
        return std::clamp(1.0f - elapsed / RALLY_DURATION, 0.0f, 1.0f);
    }

    void AddStacks(RE::Actor* a_imperial, std::int32_t a_delta, const char* a_why)
    {
        if (g_legionAV == RE::ActorValue::kNone || a_delta <= 0) return;
        const auto current = Hub::GetStacks(a_imperial, g_legionAV);
        Hub::SetStacks(a_imperial, g_legionAV, current + a_delta, IMPERIAL_MAX_STACKS, "Legion Discipline", a_why);
    }

    [[nodiscard]] float SafeMaxPool(RE::Actor* a_actor, RE::ActorValue a_av)
    {
        const float raw = a_actor ? a_actor->GetActorValueMax(a_av) : 0.0f;
        return std::isfinite(raw) ? std::max(0.0f, raw) : 0.0f;
    }

    // Reads the live peak magnitude of our own timed effect before dispelling it so refreshes do not compound
    [[nodiscard]] float ActiveOwnPeakMagnitude(RE::Actor* a_actor, RE::SpellItem* a_spell)
    {
        if (!a_actor || !a_spell) return 0.0f;
        auto* magicTarget = a_actor->AsMagicTarget();
        auto* effects = magicTarget ? magicTarget->GetActiveEffectList() : nullptr;
        if (!effects) return 0.0f;
        float peak = 0.0f;
        for (const auto* effect : *effects) {
            if (!effect || effect->spell != a_spell) continue;
            if (effect->flags.any(RE::ActiveEffect::Flag::kInactive, RE::ActiveEffect::Flag::kDispelled)) continue;
            if (effect->elapsedSeconds <= 0.0f || !std::isfinite(effect->magnitude)) continue;
            peak = std::max(peak, std::abs(effect->magnitude));
        }
        return peak;
    }

    void UnleashRiposte(RE::Actor* a_imperial, RE::Actor* a_victim)
    {
        const auto now = std::chrono::steady_clock::now();
        Hub::SetStacks(a_imperial, g_legionAV, 0, IMPERIAL_MAX_STACKS, "Legion Discipline",
                       "spent on Commanding Riposte");
        g_lastBlockAt = {};
        g_lastSwingGain = now;
        g_reachedMaxAt = {};
        g_lastRiposteAt = now;

        std::vector<RE::NiPointer<RE::Actor>> allies;
        if (g_forms.riposteRallySpell || g_forms.riposteRallyArmorSpell) {
            if (auto* lists = RE::ProcessLists::GetSingleton()) {
                const auto origin = a_imperial->GetPosition();
                // Collect targets first so no cast runs while walking the process list (ItzIvy05/IvysAltDeathMod/src/CalmSystem.cpp:54-61)
                for (auto& handle : lists->highActorHandles) {
                    auto actor = handle.get();
                    if (!actor || !IsRallyAlly(actor.get(), a_imperial)) continue;
                    if (actor->GetPosition().GetDistance(origin) > RALLY_RADIUS) continue;
                    allies.push_back(std::move(actor));
                }
            }
        }

        const float stamRestore = std::clamp(SafeMaxPool(a_imperial, RE::ActorValue::kStamina) * RIPOSTE_STAMINA_PCT,
                                             RIPOSTE_STAMINA_MIN, RIPOSTE_STAMINA_MAX);
        float shred = 0.0f;
        {
            OwnCastGuard guard;
            if (g_forms.riposteSelfSpell) {
                Hub::CastOnWithMagnitude(g_forms.riposteSelfSpell, a_imperial, a_imperial, stamRestore);
            }
            if (a_victim && g_forms.riposteShatterSpell && !Hub::IsBrawlActive(a_imperial, a_victim)) {
                auto* victimOwner = a_victim->AsActorValueOwner();
                const float rawAR = victimOwner ? victimOwner->GetActorValue(RE::ActorValue::kDamageResist) : 0.0f;
                const float curAR = std::isfinite(rawAR) ? rawAR : 0.0f;
                const float targetAR = curAR + ActiveOwnPeakMagnitude(a_victim, g_forms.riposteShatterSpell);
                Hub::DispelEffectsFrom(a_victim, g_forms.riposteShatterSpell);
                if (targetAR > 0.0f) {
                    const float rawShred = std::max(RIPOSTE_SHATTER_FLOOR, targetAR * RIPOSTE_SHATTER_PCT);
                    shred = std::min(rawShred, std::max(0.0f, targetAR - RIPOSTE_SHATTER_MIN_POST_AR));
                }
                if (shred > 0.0f) {
                    Hub::CastOnWithMagnitude(g_forms.riposteShatterSpell, a_imperial, a_victim, shred);
                    TargetOverlay::Track(a_victim, TargetOverlay::Kind::kImperialShatter, g_forms.riposteShatterSpell,
                                         6.0f);
                }
                Vfx::PlayImperialShatter(a_victim);
            }
            Vfx::PlayImperialRallyWave(a_imperial);
            for (const auto& ally : allies) {
                auto* allyOwner = ally->AsActorValueOwner();
                const float rawAllyAR = allyOwner ? allyOwner->GetActorValue(RE::ActorValue::kDamageResist) : 0.0f;
                const float curAllyAR = std::isfinite(rawAllyAR) ? rawAllyAR : 0.0f;
                const float allyAR = curAllyAR - ActiveOwnPeakMagnitude(ally.get(), g_forms.riposteRallyArmorSpell);
                Hub::DispelEffectsFrom(ally.get(), g_forms.riposteRallySpell);
                Hub::DispelEffectsFrom(ally.get(), g_forms.riposteRallyArmorSpell);
                if (g_forms.riposteRallySpell) {
                    Hub::CastOn(g_forms.riposteRallySpell, a_imperial, ally.get());
                }
                if (g_forms.riposteRallyArmorSpell) {
                    const float bonusAR = std::clamp(std::max(0.0f, allyAR) * RIPOSTE_RALLY_AR_PCT,
                                                     RIPOSTE_RALLY_AR_MIN, RIPOSTE_RALLY_AR_MAX);
                    Hub::CastOnWithMagnitude(g_forms.riposteRallyArmorSpell, a_imperial, ally.get(), bonusAR);
                }
                Vfx::PlayImperialRallyAlly(ally.get());
            }
        }

        g_lastRalliedCount = static_cast<std::int32_t>(allies.size());
        Notify::Show(RIPOSTE_MESSAGE);
        logger::debug("power: Commanding Riposte (+{:.1f} SP, -{:.1f} AR on {}), rallied {} allies within 30 ft",
                      stamRestore, shred, Hub::Who(a_victim), allies.size());
    }
}

namespace Racials::Imperial
{
    void LoadForms()
    {
        g_forms = {};
        g_forms.perk = Hub::Resolve<RE::BGSPerk>("Apo_Prov_Imperial_LegionPerk", 0xA82, Hub::AB_PLUGIN);
        g_forms.riposteSelfSpell =
            Hub::Resolve<RE::SpellItem>("Apo_Prov_Imperial_RiposteSelfSpell", 0xA85, Hub::AB_PLUGIN);
        g_forms.riposteShatterSpell =
            Hub::Resolve<RE::SpellItem>("Apo_Prov_Imperial_RiposteShatterSpell", 0xA87, Hub::AB_PLUGIN);
        g_forms.riposteRallySpell =
            Hub::Resolve<RE::SpellItem>("Apo_Prov_Imperial_RiposteRallySpell", 0xA89, Hub::AB_PLUGIN);
        g_forms.riposteRallyArmorSpell =
            Hub::Resolve<RE::SpellItem>("Apo_Prov_Imperial_RiposteRallyArmorSpell", 0xA8C, Hub::AB_PLUGIN);
    }

    bool ResolveExtraValues(bool a_avgPresent)
    {
        g_legionAV = RE::ActorValue::kNone;
        if (!a_avgPresent) return false;

        g_legionAV = Hub::ResolveExtraValue("Apo_LegionDisciplineStacks");
        if (g_legionAV == RE::ActorValue::kNone) {
            logger::error("Racials: AVG did not know Apo_LegionDisciplineStacks, Legion Discipline is inert.");
            return false;
        }

        logger::info("Racials: Legion Discipline resolved, av {}.", static_cast<int>(g_legionAV));
        return true;
    }

    void OnGameLoaded()
    {
        g_castingOwnSpell = false;
        g_lastBlockAt = {};
        g_lastSwingGain = {};
        g_lastBlockGain = {};
        g_reachedMaxAt = {};
        g_lastRiposteAt = {};
        g_lastRalliedCount = 0;
    }

    bool HasDecayingStacks(RE::Actor* a_player)
    {
        return Hub::GetStacks(a_player, g_legionAV) > 0;
    }

    void DecayStep(RE::Actor* a_player)
    {
        const auto stacks = Hub::GetStacks(a_player, g_legionAV);
        if (stacks > 0) {
            Hub::SetStacks(a_player, g_legionAV, stacks - 1, IMPERIAL_MAX_STACKS, "Legion Discipline",
                           "cooling out of combat", false);
        }
    }

    void OnLeaveCombat(RE::Actor* a_actor)
    {
        if (a_actor == Hub::Player()) {
            g_lastBlockAt = {};
            g_reachedMaxAt = {};
        }
        Hub::SetStacks(a_actor, g_legionAV, 0, IMPERIAL_MAX_STACKS, "Legion Discipline", "left combat", false);
    }

    void OnHitDealt(const Internal::HitContext& a_hit)
    {
        if (g_castingOwnSpell || !a_hit.byPlayer || !a_hit.liveVictim) return;
        if (g_legionAV == RE::ActorValue::kNone) return;

        const bool isBash = a_hit.bashed;
        const bool isWeaponHit = IsImperialWeapon(a_hit.weapon);
        const bool isMeleePower = a_hit.powerAttack && a_hit.meleeWeaponHit && a_hit.weapon &&
                                  (Hub::AnyWeaponMode() || !a_hit.weapon->IsHandToHandMelee());
        if (!isBash && !isWeaponHit) return;

        if (!Hub::HasPerk(a_hit.aggressor, g_forms.perk)) return;

        const auto now = std::chrono::steady_clock::now();
        const auto stacks = Hub::GetStacks(a_hit.aggressor, g_legionAV);

        // Skip hits from the same swing that just hit five stacks, otherwise the fifth stack spends itself
        if ((isBash || isMeleePower) && stacks >= IMPERIAL_MAX_STACKS && !Hub::IsBrawlActive(a_hit.aggressor, a_hit.victim)) {
            if (g_reachedMaxAt != std::chrono::steady_clock::time_point{}) {
                const float sinceMax = std::chrono::duration<float>(now - g_reachedMaxAt).count();
                if (sinceMax < LEGION_SWING_GAP) {
                    logger::debug("power: Commanding Riposte deferred, {:.3f}s after reaching max stacks", sinceMax);
                    return;
                }
            }
            UnleashRiposte(a_hit.aggressor, a_hit.victim);
            return;
        }

        const bool windingUp = IsWindingUp(a_hit.victim);
        const bool counterStrike = isWeaponHit && CounterWindowOpen(now);

        if (!windingUp && !isBash && !counterStrike) return;

        const float since = std::chrono::duration<float>(now - g_lastSwingGain).count();
        if (since < LEGION_SWING_GAP) {
            logger::debug("stack: Legion Discipline ignored, {:.3f}s after the last hit gain", since);
            return;
        }
        g_lastSwingGain = now;

        const std::int32_t delta = windingUp ? 2 : 1;
        if (stacks < IMPERIAL_MAX_STACKS && stacks + delta >= IMPERIAL_MAX_STACKS) {
            g_reachedMaxAt = now;
        }

        if (windingUp) {
            Hub::RecordWindUpCounter();
            g_lastBlockAt = {};
            AddStacks(a_hit.aggressor, 2, isBash ? "wind-up bash landed" : "wind-up counter landed");
        } else if (isBash) {
            AddStacks(a_hit.aggressor, 1, "bash landed");
        } else {
            g_lastBlockAt = {};
            AddStacks(a_hit.aggressor, 1, "counter-strike landed");
        }
    }

    void OnHitTaken(const Internal::IncomingHitContext& a_hit)
    {
        if (!a_hit.isPlayer || !a_hit.victim || !a_hit.blocked) return;
        if (g_legionAV == RE::ActorValue::kNone) return;
        if (!Hub::HasPerk(a_hit.victim, g_forms.perk)) return;

        const auto now = std::chrono::steady_clock::now();
        g_lastBlockAt = now;

        const float since = std::chrono::duration<float>(now - g_lastBlockGain).count();
        if (since < LEGION_BLOCK_GAP) {
            logger::debug("stack: Legion Discipline block ignored, {:.3f}s after the last block", since);
            return;
        }
        g_lastBlockGain = now;

        AddStacks(a_hit.victim, 1, "attack blocked");
    }

    bool ReadHud(RE::Actor* a_player, Hud::Reading& a_out)
    {
        if (g_legionAV == RE::ActorValue::kNone || !Hub::HasPerk(a_player, g_forms.perk)) {
            return false;
        }

        a_out.counter = Hud::Counter::kLegion;
        a_out.value = Hub::GetStacks(a_player, g_legionAV);
        a_out.max = IMPERIAL_MAX_STACKS;
        a_out.notch = 0;

        const float rallyRem = RiposteRemainingFraction(std::chrono::steady_clock::now());
        if (rallyRem >= 0.0f && a_out.value == 0) {
            a_out.crisis = true;
            a_out.lit = true;
            a_out.ticking = true;
            a_out.timerFrac = rallyRem;
            a_out.timerSeconds = rallyRem * RALLY_DURATION;
            return true;
        }

        a_out.lit = a_out.value >= a_out.max;
        return true;
    }

    void FillSnapshot(RE::Actor* a_player, Snapshot& a_out)
    {
        const auto now = std::chrono::steady_clock::now();
        const float rallyRem = RiposteRemainingFraction(now);
        a_out.legionReady = Hub::IsAvgInstalled() && g_legionAV != RE::ActorValue::kNone;
        a_out.legionStacks = Hub::GetStacks(a_player, g_legionAV);
        a_out.counterWindowActive = CounterWindowOpen(now);
        a_out.riposteRallyActive = rallyRem >= 0.0f;
        a_out.riposteRalliedCount = rallyRem >= 0.0f ? g_lastRalliedCount : 0;
    }

    void DebugSetStacks(std::int32_t a_value)
    {
        if (auto* player = Hub::Player()) {
            g_reachedMaxAt = {};
            Hub::SetStacks(player, g_legionAV, a_value, IMPERIAL_MAX_STACKS, "Legion Discipline",
                           "set from the Debug page");
        }
    }

    bool AddMomentum(RE::Actor* a_player, std::int32_t a_stacks)
    {
        if (g_legionAV == RE::ActorValue::kNone || !Hub::HasPerk(a_player, g_forms.perk)) return false;
        const auto cur = Hub::GetStacks(a_player, g_legionAV);
        Hub::SetStacks(a_player, g_legionAV, cur + a_stacks, IMPERIAL_MAX_STACKS, "Legion Discipline", "external API");
        return true;
    }

    // Blocks, bashes and counters keep their own gains and the Riposte spend runs first in OnHitDealt; any other attack or offensive spell adds one
    bool OnAnySource(const Internal::AnySourceContext& a_ctx)
    {
        if (g_castingOwnSpell || g_legionAV == RE::ActorValue::kNone || !Hub::HasPerk(a_ctx.player, g_forms.perk)) {
            return false;
        }
        const auto stacks = Hub::GetStacks(a_ctx.player, g_legionAV);
        if (stacks >= IMPERIAL_MAX_STACKS) return false;
        const auto now = std::chrono::steady_clock::now();
        if (!a_ctx.magic) {
            // Keep a wide light cleave from granting a second wind-up counter stack on another enemy struck by the same swing
            g_lastSwingGain = now;
        }
        if (stacks + 1 >= IMPERIAL_MAX_STACKS) {
            g_reachedMaxAt = now;
        }
        AddStacks(a_ctx.player, 1, a_ctx.magic ? "any-source offensive magic" : "any-source hit");
        return true;
    }
}
