#include "PCH.h"
#include "RacialsInternal.h"

#include <algorithm>
#include <chrono>
#include <cmath>

#include "Menu.h"
#include "Notify.h"
#include "Vfx.h"

namespace
{
    namespace Hub = Racials::Internal;

    constexpr std::int32_t NORD_MAX_STACKS = 5;
    constexpr float NORD_CRISIS_HEALTH = 0.30f;
    constexpr float CRISIS_STAMINA_PCT = 0.60f;
    constexpr float CRISIS_STAMINA_MIN = 100.0f;
    constexpr float CRISIS_STAMINA_MAX = 240.0f;

    // A swing that strikes several actors sends a hit for each, and it is still one attack
    constexpr float METTLE_SWING_GAP = 0.25f;

    constexpr const char* THUUM_MESSAGE = "Kyne returns your breath.";
    constexpr const char* CRISIS_MESSAGE = "The ancestral heroes of Sovngarde revitalise you!";

    struct Forms
    {
        RE::BGSPerk* perk{ nullptr };
        RE::SpellItem* crisis{ nullptr };
        RE::SpellItem* crisisStamina{ nullptr };
        RE::SpellItem* thuumRekindled{ nullptr };
    };

    Forms g_forms;

    // Resolved on its own, so a TOML without the Mettle entry leaves the other counters working
    RE::ActorValue g_mettleAV{ RE::ActorValue::kNone };

    // Thu'um Rekindled, tracked across kills so one shout's recovery is only ever cut once
    float g_voiceLastSeen{ 0.0f };
    bool g_thuumCutThisRecovery{ false };

    // The Nord's crisis and shout dedup timer
    bool g_crisisUsedThisFight{ false };

    std::chrono::steady_clock::time_point g_mettleLastSwing{};
    std::chrono::steady_clock::time_point g_mettleLastShout{};

    // The last shout already earned its stack at cast, so its landing must not add a second one under Any Source
    const RE::MagicItem* g_lastShoutSpell{ nullptr };

    // Only once per recovery, the cuts stack and enough kills would take the cooldown down to nothing
    void TryThuumRekindled(RE::Actor* a_player)
    {
        if (!g_forms.thuumRekindled) return;
        if (!Hub::HasPerk(a_player, g_forms.perk)) return;

        const float fraction = Menu::ThuumCutFraction();
        if (fraction <= 0.0f) return;  // slider at 0 turns it off

        auto* high = Hub::VoiceBlock(a_player);
        if (!high) return;

        const float recovery = high->voiceRecoveryTime;
        if (recovery <= 0.0f) {
            g_voiceLastSeen = 0.0f;
            g_thuumCutThisRecovery = false;
            return;
        }

        // Recovery only ever rises when a shout fires, so a rise is a new cooldown to spend a cut on
        if (recovery > g_voiceLastSeen) {
            g_thuumCutThisRecovery = false;
        }

        if (!g_thuumCutThisRecovery) {
            high->voiceRecoveryTime = recovery * (1.0f - fraction);
            g_thuumCutThisRecovery = true;
            logger::debug("power: Thu'um Rekindled, recovery {:.2f} -> {:.2f}", recovery,
                          high->voiceRecoveryTime);

            // The only feedback this gets, and it can't spam since the cut only happens once per recovery
            Notify::Show(THUUM_MESSAGE);
            Vfx::PlayThuumRekindled(a_player, true);
        }
        g_voiceLastSeen = high->voiceRecoveryTime;

        Hub::CastOn(g_forms.thuumRekindled, a_player, a_player);
    }

    // Once a fight, checked from the tick and from hits taken
    void TryNordCrisis(RE::Actor* a_player)
    {
        if (g_crisisUsedThisFight || !g_forms.crisis) return;
        if (Hub::GetActorValuePercentage(a_player, RE::ActorValue::kHealth) >= NORD_CRISIS_HEALTH) return;

        // Perk check last, this runs every frame of a fight
        if (!Hub::HasPerk(a_player, g_forms.perk)) return;

        g_crisisUsedThisFight = true;
        Hub::RecordCrisisSurge();
        Hub::WakeOutOfCombat();
        const float rawMax = a_player->GetActorValueMax(RE::ActorValue::kStamina);
        const float maxStam = std::isfinite(rawMax) ? std::max(0.0f, rawMax) : 0.0f;
        const float stamRestore = std::clamp(maxStam * CRISIS_STAMINA_PCT, CRISIS_STAMINA_MIN, CRISIS_STAMINA_MAX);
        Hub::CastOn(g_forms.crisis, a_player, a_player);
        if (g_forms.crisisStamina) {
            Hub::CastOnWithMagnitude(g_forms.crisisStamina, a_player, a_player, stamRestore);
        }
        Vfx::PlayNordCrisis(a_player);
        Notify::Show(CRISIS_MESSAGE);
        logger::debug("power: Nord crisis answered (+{:.1f} Stamina), health below {:.0f}%", stamRestore,
                      NORD_CRISIS_HEALTH * 100.0f);
    }

    // Read before the bump, so the attack that only reaches five stacks does not count as a five stack attack
    void BuildMettle(RE::Actor* a_nord, RE::Actor* a_victim, bool a_powerAttack, const char* a_why)
    {
        const auto now = std::chrono::steady_clock::now();
        const float since = std::chrono::duration<float>(now - g_mettleLastSwing).count();
        if (since < METTLE_SWING_GAP) {
            logger::debug("stack: Sovngarde's Mettle ignored, {:.3f}s after the last swing", since);
            return;
        }
        g_mettleLastSwing = now;

        const bool atMax = Hub::GetStacks(a_nord, g_mettleAV) >= NORD_MAX_STACKS;
        Hub::BumpStacks(a_nord, g_mettleAV, NORD_MAX_STACKS, "Sovngarde's Mettle", a_why);
        if (a_powerAttack && atMax && !Hub::IsBrawlActive(a_nord, a_victim)) {
            Hub::TriggerOnryoDread(a_nord);
        }
    }
}

namespace Racials::Nord
{
    void LoadForms()
    {
        g_forms = {};
        g_forms.perk = Hub::Resolve<RE::BGSPerk>("Apo_Prov_Nord_MettlePerk", 0x882, Hub::AB_PLUGIN);
        g_forms.crisis = Hub::Resolve<RE::SpellItem>("Apo_Prov_Nord_CrisisSpell", 0x885, Hub::AB_PLUGIN);
        g_forms.crisisStamina =
            Hub::Resolve<RE::SpellItem>("Apo_Prov_Nord_CrisisStaminaSpell", 0x88E, Hub::AB_PLUGIN);
        g_forms.thuumRekindled =
            Hub::Resolve<RE::SpellItem>("Apo_Prov_Nord_ThuumRekindledSpell", 0x888, Hub::AB_PLUGIN);
    }

    bool ResolveExtraValues(bool a_avgPresent)
    {
        g_mettleAV = RE::ActorValue::kNone;
        if (!a_avgPresent) return false;

        g_mettleAV = Hub::ResolveExtraValue("Apo_SovngardeMettleStacks");
        if (g_mettleAV == RE::ActorValue::kNone) {
            logger::error("Racials: AVG did not know Apo_SovngardeMettleStacks, Sovngarde's Mettle is inert.");
            return false;
        }

        logger::info("Racials: Sovngarde's Mettle resolved, av {}.", static_cast<int>(g_mettleAV));
        return true;
    }

    void OnGameLoaded()
    {
        g_thuumCutThisRecovery = false;
        g_voiceLastSeen = 0.0f;
        g_crisisUsedThisFight = false;
        g_mettleLastSwing = {};
        g_mettleLastShout = {};
        g_lastShoutSpell = nullptr;
    }

    bool HasRacialPerk(RE::Actor* a_actor)
    {
        return Hub::HasPerk(a_actor, g_forms.perk);
    }

    void OnCombatTick(RE::Actor* a_player)
    {
        TryNordCrisis(a_player);
    }

    void OnOutOfCombatTick(RE::Actor*, float a_peaceFor)
    {
        if (a_peaceFor >= Hub::FIGHT_REARM_DELAY && g_crisisUsedThisFight) {
            g_crisisUsedThisFight = false;
            logger::debug("power: Nord crisis re-armed after {:.0f}s out of combat", a_peaceFor);
        }
    }

    bool HasDecayingStacks(RE::Actor* a_player)
    {
        return Hub::GetStacks(a_player, g_mettleAV) > 0;
    }

    void DecayStep(RE::Actor* a_player)
    {
        const auto mettle = Hub::GetStacks(a_player, g_mettleAV);
        if (mettle > 0) {
            Hub::SetStacks(a_player, g_mettleAV, mettle - 1, NORD_MAX_STACKS, "Sovngarde's Mettle",
                           "cooling out of combat", false);
        }
    }

    void OnLeaveCombat(RE::Actor* a_actor)
    {
        Hub::SetStacks(a_actor, g_mettleAV, 0, NORD_MAX_STACKS, "Sovngarde's Mettle", "left combat", false);
    }

    void OnHitDealt(const Internal::HitContext& a_hit)
    {
        // A blocked blow still counts here, only a miss builds nothing
        if ((a_hit.powerAttack || a_hit.bashed) && (a_hit.meleeWeaponHit || a_hit.bashed) && a_hit.liveVictim &&
            Hub::HasPerk(a_hit.aggressor, g_forms.perk)) {
            BuildMettle(a_hit.aggressor, a_hit.victim, a_hit.powerAttack,
                        a_hit.powerAttack ? (a_hit.bashed ? "power bash landed" : "power attack landed")
                                          : "bash landed");
        }
    }

    void OnHitTaken(const Internal::IncomingHitContext& a_hit)
    {
        if (a_hit.meleeWeaponHit && a_hit.isPlayer) {
            TryNordCrisis(a_hit.victim);
        }
    }

    void OnPlayerKill(RE::Actor* a_player)
    {
        TryThuumRekindled(a_player);
    }

    void OnSpellCast(const Internal::SpellCastContext& a_cast)
    {
        if (!a_cast.isPlayer || !a_cast.magic) return;
        if (a_cast.magic->GetSpellType() != RE::MagicSystem::SpellType::kVoicePower) return;

        // VoiceSpellFireHandler assigns voiceRecoveryTime after SpellCast returns, so clear the per-shout cut latch here
        g_thuumCutThisRecovery = false;
        g_voiceLastSeen = 0.0f;
        g_lastShoutSpell = a_cast.magic;

        if (g_mettleAV == RE::ActorValue::kNone || !Hub::HasPerk(a_cast.caster, g_forms.perk)) return;

        const auto now = std::chrono::steady_clock::now();
        if (g_mettleLastShout != std::chrono::steady_clock::time_point{} &&
            std::chrono::duration<float>(now - g_mettleLastShout).count() < METTLE_SWING_GAP) {
            return;
        }
        g_mettleLastShout = now;

        Hub::BumpStacks(a_cast.caster, g_mettleAV, NORD_MAX_STACKS, "Sovngarde's Mettle", "shout");
    }

    bool ReadHud(RE::Actor* a_player, Hud::Reading& a_out)
    {
        if (g_mettleAV == RE::ActorValue::kNone || !Hub::HasPerk(a_player, g_forms.perk)) {
            return false;
        }
        a_out.counter = Hud::Counter::kMettle;
        a_out.value = Hub::GetStacks(a_player, g_mettleAV);
        a_out.max = NORD_MAX_STACKS;
        a_out.notch = Racials::METTLE_SHAKE_OFF;
        a_out.lit = a_out.value >= a_out.max;

        const auto crisis = Hub::ActiveEffectTiming(a_player, g_forms.crisis);
        if (crisis.fraction >= 0.0f) {
            a_out.crisis = true;
            a_out.ticking = true;
            a_out.timerFrac = crisis.fraction;
            a_out.timerSeconds = crisis.remaining;
        }
        return true;
    }

    void FillSnapshot(RE::Actor* a_player, Snapshot& a_out)
    {
        a_out.thuumCutThisRecovery = g_thuumCutThisRecovery;
        a_out.mettleReady = Hub::IsAvgInstalled() && g_mettleAV != RE::ActorValue::kNone;
        a_out.mettleStacks = Hub::GetStacks(a_player, g_mettleAV);
        a_out.crisisUsedThisFight = g_crisisUsedThisFight;
        a_out.crisisActive = Hub::HasActiveEffectFrom(a_player, g_forms.crisis);
    }

    void DebugSetStacks(std::int32_t a_value)
    {
        Hub::SetStacks(Hub::Player(), g_mettleAV, a_value, NORD_MAX_STACKS, "Sovngarde's Mettle",
                       "set from the Debug page");
    }

    std::int32_t Stacks(RE::Actor* a_player)
    {
        return Hub::GetStacks(a_player, g_mettleAV);
    }

    bool AddMomentum(RE::Actor* a_player, std::int32_t a_stacks)
    {
        if (g_mettleAV == RE::ActorValue::kNone || !Hub::HasPerk(a_player, g_forms.perk)) return false;
        const auto cur = Hub::GetStacks(a_player, g_mettleAV);
        Hub::SetStacks(a_player, g_mettleAV, cur + a_stacks, NORD_MAX_STACKS, "Sovngarde's Mettle", "external API");
        return true;
    }

    // Light attacks, ranged hits and offensive magic add the stack that power attacks, bashes and shouts already earn
    bool OnAnySource(const Internal::AnySourceContext& a_ctx)
    {
        if (g_mettleAV == RE::ActorValue::kNone || !Hub::HasPerk(a_ctx.player, g_forms.perk)) return false;
        if (a_ctx.magic) {
            if (a_ctx.magicItem && a_ctx.magicItem->GetSpellType() == RE::MagicSystem::SpellType::kVoicePower) {
                return false;
            }
            if (g_lastShoutSpell && a_ctx.effect && Hub::MagicProducesEffect(g_lastShoutSpell, a_ctx.effect)) {
                return false;
            }
        }
        if (Hub::GetStacks(a_ctx.player, g_mettleAV) >= NORD_MAX_STACKS) return false;
        Hub::BumpStacks(a_ctx.player, g_mettleAV, NORD_MAX_STACKS, "Sovngarde's Mettle",
                        a_ctx.magic ? "any-source offensive magic" : "any-source hit");
        return true;
    }
}
