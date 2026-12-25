#include "PCH.h"
#include "RacialsInternal.h"

#include <algorithm>
#include <chrono>
#include <unordered_map>

#include "Notify.h"
#include "TargetOverlay.h"
#include "Vfx.h"

namespace
{
    namespace Hub = Racials::Internal;

    constexpr std::int32_t KHAJIIT_MAX_STACKS = 5;
    constexpr std::int32_t POUNCE_STACK_GAIN = 3;

    // Stop one swing from counting twice or spending the fifth stack on the hit that earned it
    constexpr float KHAJIIT_SWING_GAP = 0.25f;
    constexpr float KHAJIIT_DODGE_GAP = 0.25f;

    // How long after a dodge a strike still counts as a roll-strike
    constexpr float ROLL_STRIKE_WINDOW = 2.0f;

    // Cooldown for the non-TK-Dodge bash or sprint-attack evade fallback so sprint tapping cannot farm stacks
    constexpr float FALLBACK_EVADE_COOLDOWN = 1.5f;

    // How close a hit and a dying event have to be to count as the same killing blow
    constexpr float BLOW_PAIR_WINDOW = 0.25f;
    constexpr std::size_t MAX_TRACKED_VICTIMS = 16;

    constexpr float ARTERY_REND_STAMINA_SHARE = 0.25f;

    constexpr const char* POUNCE_MESSAGE = "Jone's Pounce!";
    constexpr const char* ARTERY_REND_MESSAGE = "Artery Rend!";
    constexpr const char* STANCES_PLUGIN = "The Art of Stances.esp";

    struct Forms
    {
        RE::BGSPerk* perk{ nullptr };
        RE::SpellItem* pounceSpell{ nullptr };
        RE::SpellItem* bleedSpell{ nullptr };
        RE::SpellItem* arterySelfSpell{ nullptr };
        RE::SpellItem* arteryDamageSpell{ nullptr };
        RE::SpellItem* arteryStaggerSpell{ nullptr };
        RE::BGSKeyword* poeWeapBleed{ nullptr };
        RE::BGSKeyword* simonrimBleed{ nullptr };
        RE::SpellItem* stancesBleedSpell{ nullptr };
        RE::EffectSetting* stancesBleedEffect{ nullptr };
    };

    Forms g_forms;

    RE::ActorValue g_lunarAV{ RE::ActorValue::kNone };

    bool g_castingOwnSpell{ false };
    RE::FormID g_inArteryRendVictim{ 0 };
    bool g_arteryRendKilled{ false };
    std::chrono::steady_clock::time_point g_lastDodgeAt{};
    std::chrono::steady_clock::time_point g_lastDodgeGain{};
    std::chrono::steady_clock::time_point g_lastFallbackEvadeAt{};
    std::chrono::steady_clock::time_point g_lastSwingGain{};
    std::chrono::steady_clock::time_point g_lastPounceAt{};
    std::chrono::steady_clock::time_point g_reachedMaxAt{};

    // Tracks recent targets so multi-target swings work whichever order TESHitEvent and TESDeathEvent arrive in
    std::unordered_map<RE::FormID, std::chrono::steady_clock::time_point> g_stealthHits;
    std::unordered_map<RE::FormID, std::chrono::steady_clock::time_point> g_arteryHits;
    std::unordered_map<RE::FormID, std::chrono::steady_clock::time_point> g_recentKills;

    struct OwnCastGuard
    {
        bool prev{ false };
        OwnCastGuard() : prev(g_castingOwnSpell) { g_castingOwnSpell = true; }
        ~OwnCastGuard() { g_castingOwnSpell = prev; }
    };

    struct ArteryRendScope
    {
        RE::FormID prev{ 0 };
        explicit ArteryRendScope(RE::FormID a_victim) : prev(g_inArteryRendVictim) { g_inArteryRendVictim = a_victim; }
        ~ArteryRendScope() { g_inArteryRendVictim = prev; }
    };

    void PruneOld(std::unordered_map<RE::FormID, std::chrono::steady_clock::time_point>& a_map,
                  std::chrono::steady_clock::time_point a_now)
    {
        for (auto it = a_map.begin(); it != a_map.end();) {
            it = (std::chrono::duration<float>(a_now - it->second).count() > BLOW_PAIR_WINDOW) ? a_map.erase(it)
                                                                                               : std::next(it);
        }
        if (a_map.size() >= MAX_TRACKED_VICTIMS) a_map.clear();
    }

    [[nodiscard]] bool ConsumeIfRecent(std::unordered_map<RE::FormID, std::chrono::steady_clock::time_point>& a_map,
                                       RE::FormID a_id, std::chrono::steady_clock::time_point a_now)
    {
        const auto it = a_map.find(a_id);
        if (it == a_map.end()) return false;
        const bool fresh = std::chrono::duration<float>(a_now - it->second).count() <= BLOW_PAIR_WINDOW;
        a_map.erase(it);
        return fresh;
    }

    // Mode 0 builds on unarmed, daggers and one-handed weapons; Any Weapon and Any Source on every weapon except a staff
    [[nodiscard]] bool IsKhajiitWeapon(const RE::TESObjectWEAP* a_weapon)
    {
        if (!a_weapon) return false;
        if (Hub::AnyWeaponMode()) return !a_weapon->IsStaff();
        return a_weapon->IsHandToHandMelee() || a_weapon->IsOneHandedDagger() || a_weapon->IsOneHandedSword() ||
               a_weapon->IsOneHandedAxe() || a_weapon->IsOneHandedMace();
    }

    // Mode 0 bleeds from claws and daggers; Any Weapon and Any Source from every weapon except a staff
    [[nodiscard]] bool IsClawOrDagger(const RE::TESObjectWEAP* a_weapon)
    {
        if (!a_weapon) return false;
        if (Hub::AnyWeaponMode()) return !a_weapon->IsStaff();
        return a_weapon->IsHandToHandMelee() || a_weapon->IsOneHandedDagger();
    }

    [[nodiscard]] bool IsSprintStrike(RE::Actor* a_actor)
    {
        if (!a_actor) return false;
        if (const auto* actorState = a_actor->AsActorState(); actorState && actorState->IsSprinting()) return true;
        // Havok clears IsSprinting before TESHitEvent fires on sprint lunges, so read attackData directly (ersh1/OpenAnimationReplacer/src/Conditions.cpp:3908)
        if (auto* high = Hub::VoiceBlock(a_actor); high && high->attackData) {
            if (high->attackData->data.flags.any(RE::AttackData::AttackFlag::kChargeAttack)) return true;
            const std::string_view eventName{ high->attackData->event.c_str() };
            return eventName.find("Sprint") != std::string_view::npos ||
                   eventName.find("sprint") != std::string_view::npos;
        }
        return false;
    }

    [[nodiscard]] bool RollStrikeWindowOpen(std::chrono::steady_clock::time_point a_now)
    {
        return g_lastDodgeAt != std::chrono::steady_clock::time_point{} &&
               std::chrono::duration<float>(a_now - g_lastDodgeAt).count() <= ROLL_STRIKE_WINDOW;
    }

    [[nodiscard]] bool IsTargetBleeding(RE::Actor* a_victim)
    {
        if (!a_victim) return false;
        if (g_forms.bleedSpell && Hub::HasActiveEffectFrom(a_victim, g_forms.bleedSpell)) return true;
        if (g_forms.stancesBleedSpell && Hub::HasActiveEffectFrom(a_victim, g_forms.stancesBleedSpell)) return true;
        if (g_forms.poeWeapBleed || g_forms.simonrimBleed) {
            if (auto* magicTarget = a_victim->AsMagicTarget()) {
                RE::MagicItem* ignored{ nullptr };
                if (g_forms.poeWeapBleed && magicTarget->HasMagicEffectWithKeyword(g_forms.poeWeapBleed, &ignored)) return true;
                if (g_forms.simonrimBleed && magicTarget->HasMagicEffectWithKeyword(g_forms.simonrimBleed, &ignored)) return true;
            }
        }
        return false;
    }

    void AddStacks(RE::Actor* a_khajiit, std::int32_t a_delta, const char* a_why)
    {
        if (g_lunarAV == RE::ActorValue::kNone || a_delta <= 0) return;
        const auto current = Hub::GetStacks(a_khajiit, g_lunarAV);
        Hub::SetStacks(a_khajiit, g_lunarAV, current + a_delta, KHAJIIT_MAX_STACKS, "Lunar Rhythm", a_why);
    }

    // Dispel the old bleed first so only one Khajiit bleed ticks per target
    void ApplyBleed(RE::Actor* a_khajiit, RE::Actor* a_victim)
    {
        if (!g_forms.bleedSpell) return;
        if (Hub::IsBrawlActive(a_khajiit, a_victim)) {
            Racials::Khajiit::DispelBleed(a_victim);
            return;
        }
        Hub::DispelEffectsFrom(a_victim, g_forms.bleedSpell);
        {
            OwnCastGuard guard;
            Hub::CastOn(g_forms.bleedSpell, a_khajiit, a_victim);
        }
        TargetOverlay::Track(a_victim, TargetOverlay::Kind::kKhajiitBleed, nullptr, 5.0f);
        Vfx::PlayKhajiitBleed(a_victim);
        logger::debug("power: Khajiit Bleed applied to {}", Hub::Who(a_victim));
    }

    bool TriggerPounce(RE::Actor* a_khajiit, RE::Actor* a_victim, std::chrono::steady_clock::time_point a_now)
    {
        const float sincePounce = std::chrono::duration<float>(a_now - g_lastPounceAt).count();
        if (sincePounce < KHAJIIT_SWING_GAP) return false;

        g_lastPounceAt = a_now;
        g_lastSwingGain = a_now;

        if (g_forms.pounceSpell) {
            OwnCastGuard guard;
            Hub::CastOn(g_forms.pounceSpell, a_khajiit, a_khajiit);
        }

        const auto before = Hub::GetStacks(a_khajiit, g_lunarAV);
        if (before < KHAJIIT_MAX_STACKS && before + POUNCE_STACK_GAIN >= KHAJIIT_MAX_STACKS) {
            g_reachedMaxAt = a_now;
        }
        AddStacks(a_khajiit, POUNCE_STACK_GAIN, "stealth strike Pounce");
        Hub::MarkHudDirty();
        Vfx::PlayJonesPounce(a_khajiit);
        Notify::Show(POUNCE_MESSAGE);
        logger::debug("power: Jone's Pounce triggered on stealth strike against {}", Hub::Who(a_victim));
        return true;
    }

    void UnleashArteryRend(RE::Actor* a_khajiit, RE::Actor* a_victim, const char* a_trigger, bool a_alreadyDead)
    {
        if (Hub::IsBrawlActive(a_khajiit, a_victim)) {
            Racials::Khajiit::DispelBleed(a_victim);
            return;
        }
        const auto now = std::chrono::steady_clock::now();
        const auto victimId = a_victim->GetFormID();
        const float currentStamina =
            std::max(0.0f, a_khajiit->AsActorValueOwner()->GetActorValue(RE::ActorValue::kStamina));
        const float burst = currentStamina * ARTERY_REND_STAMINA_SHARE;

        Hub::SetStacks(a_khajiit, g_lunarAV, 0, KHAJIIT_MAX_STACKS, "Lunar Rhythm", "spent on Artery Rend");
        g_lastDodgeAt = {};
        g_reachedMaxAt = {};
        g_lastSwingGain = now;
        g_arteryRendKilled = false;

        {
            OwnCastGuard guard;
            if (burst > 0.0f && g_forms.arteryDamageSpell && !a_alreadyDead && !a_victim->IsDead()) {
                ArteryRendScope rendScope(victimId);
                Hub::CastOnWithMagnitude(g_forms.arteryDamageSpell, a_khajiit, a_victim, burst);
            }
            if (g_forms.arterySelfSpell) {
                Hub::CastOn(g_forms.arterySelfSpell, a_khajiit, a_khajiit);
            }
            if (g_forms.arteryStaggerSpell && !a_alreadyDead && !a_victim->IsDead()) {
                Hub::CastOn(g_forms.arteryStaggerSpell, a_khajiit, a_victim);
            }
        }

        Vfx::PlayArteryRend(a_victim);
        Notify::Show(ARTERY_REND_MESSAGE);
        logger::debug("power: Artery Rend ({}) on {}, burst {:.1f} from {:.1f} Stamina", a_trigger,
                      Hub::Who(a_victim), burst, currentStamina);

        // Wait until the instant casts finish before firing Onryo Dread, or MagicCaster gets re-entered mid-cast
        if (g_arteryRendKilled || a_alreadyDead) {
            g_arteryRendKilled = false;
            g_stealthHits.erase(victimId);
            g_arteryHits.erase(victimId);
            logger::debug("power: Khajiit Onryo Dread triggered by Artery Rend kill on {}", Hub::Who(a_victim));
            Hub::TriggerOnryoDread(a_khajiit);
        } else {
            // Remember this target in case the swing's own damage kills them right after
            PruneOld(g_arteryHits, now);
            g_arteryHits[victimId] = now;
        }
    }
}

namespace Racials::Khajiit
{
    void LoadForms()
    {
        g_forms = {};
        g_forms.perk = Hub::Resolve<RE::BGSPerk>("Apo_Prov_Khajiit_RhythmPerk", 0xB02, Hub::AB_PLUGIN);
        g_forms.pounceSpell = Hub::Resolve<RE::SpellItem>("Apo_Prov_Khajiit_PounceSpell", 0xB07, Hub::AB_PLUGIN);
        g_forms.bleedSpell = Hub::Resolve<RE::SpellItem>("Apo_Prov_Khajiit_BleedSpell", 0xB09, Hub::AB_PLUGIN);
        g_forms.arterySelfSpell = Hub::Resolve<RE::SpellItem>("Apo_Prov_Khajiit_ArteryRendSelfSpell", 0xB0B, Hub::AB_PLUGIN);
        g_forms.arteryDamageSpell = Hub::Resolve<RE::SpellItem>("Apo_Prov_Khajiit_ArteryRendDamageSpell", 0xB0D, Hub::AB_PLUGIN);
        g_forms.arteryStaggerSpell = Hub::Resolve<RE::SpellItem>("Apo_Prov_Khajiit_ArteryRendStaggerSpell", 0xB0F, Hub::AB_PLUGIN);

        // Optional keywords so Paths of Empyrean and Adamant weapon bleeds count for Artery Rend too
        g_forms.poeWeapBleed = RE::TESForm::LookupByEditorID<RE::BGSKeyword>("PoE_K_WeapBleed");
        g_forms.simonrimBleed = RE::TESForm::LookupByEditorID<RE::BGSKeyword>("MAG_MagicDamageBleed");

        // Optional interop for The Art of Stances Claws of Hawk bleed, whose MGEF carries no bleed keywords
        if (auto* data = RE::TESDataHandler::GetSingleton();
            data && (data->LookupLoadedModByName(STANCES_PLUGIN) || data->LookupLoadedLightModByName(STANCES_PLUGIN))) {
            g_forms.stancesBleedSpell = data->LookupForm<RE::SpellItem>(0x936, STANCES_PLUGIN);
            g_forms.stancesBleedEffect = data->LookupForm<RE::EffectSetting>(0x937, STANCES_PLUGIN);
            if (g_forms.stancesBleedSpell) {
                logger::info("Racials: The Art of Stances detected, Claws of Hawk bleed feeds Artery Rend.");
            }
        }
    }

    bool ResolveExtraValues(bool a_avgPresent)
    {
        g_lunarAV = RE::ActorValue::kNone;
        if (!a_avgPresent) return false;
        g_lunarAV = Hub::ResolveExtraValue("Apo_LunarRhythmStacks");
        if (g_lunarAV == RE::ActorValue::kNone) {
            logger::error("Racials: AVG did not know Apo_LunarRhythmStacks, Lunar Rhythm is inert.");
            return false;
        }
        logger::info("Racials: Lunar Rhythm resolved, av {}.", static_cast<int>(g_lunarAV));
        return true;
    }

    void OnGameLoaded()
    {
        g_castingOwnSpell = false;
        g_inArteryRendVictim = 0;
        g_arteryRendKilled = false;
        g_lastDodgeAt = g_lastDodgeGain = g_lastFallbackEvadeAt = g_lastSwingGain = g_lastPounceAt = g_reachedMaxAt = {};
        g_stealthHits.clear();
        g_arteryHits.clear();
        g_recentKills.clear();
    }

    bool HasDecayingStacks(RE::Actor* a_player)
    {
        return Hub::GetStacks(a_player, g_lunarAV) > 0;
    }

    void DecayStep(RE::Actor* a_player)
    {
        if (const auto stacks = Hub::GetStacks(a_player, g_lunarAV); stacks > 0) {
            Hub::SetStacks(a_player, g_lunarAV, stacks - 1, KHAJIIT_MAX_STACKS, "Lunar Rhythm", "cooling out of combat",
                           false);
        }
    }

    void OnLeaveCombat(RE::Actor* a_actor)
    {
        if (a_actor == Hub::Player()) g_lastDodgeAt = g_reachedMaxAt = {};
        Hub::SetStacks(a_actor, g_lunarAV, 0, KHAJIIT_MAX_STACKS, "Lunar Rhythm", "left combat", false);
    }

    void OnPlayerDodge(RE::Actor* a_player)
    {
        if (!a_player || g_lunarAV == RE::ActorValue::kNone) return;
        if (!Hub::HasPerk(a_player, g_forms.perk)) return;

        const auto now = std::chrono::steady_clock::now();
        g_lastDodgeAt = now;

        if (!a_player->IsInCombat()) return;

        const float since = std::chrono::duration<float>(now - g_lastDodgeGain).count();
        if (since < KHAJIIT_DODGE_GAP) {
            logger::debug("stack: Lunar Rhythm dodge ignored, {:.3f}s after the last dodge", since);
            return;
        }
        g_lastDodgeGain = now;

        AddStacks(a_player, 1, "combat dodge");
    }

    void OnHitDealt(const Internal::HitContext& a_hit)
    {
        if (g_castingOwnSpell || !a_hit.byPlayer || !a_hit.victim || a_hit.victim == a_hit.aggressor) return;
        if (!Hub::HasPerk(a_hit.aggressor, g_forms.perk)) return;

        const auto now = std::chrono::steady_clock::now();
        if (a_hit.bashed) {
            if (!Hub::IsTkDodgeInstalled() && a_hit.liveVictim && a_hit.aggressor->IsInCombat() &&
                g_lunarAV != RE::ActorValue::kNone) {
                g_lastDodgeAt = now;
                const bool ready = g_lastFallbackEvadeAt == std::chrono::steady_clock::time_point{} ||
                                   std::chrono::duration<float>(now - g_lastFallbackEvadeAt).count() >=
                                       FALLBACK_EVADE_COOLDOWN;
                if (ready) {
                    g_lastFallbackEvadeAt = now;
                    AddStacks(a_hit.aggressor, 1, "fallback bash evade");
                }
            }
            return;
        }
        if (!a_hit.weapon) return;

        const bool inBrawl = Hub::IsBrawlActive(a_hit.aggressor, a_hit.victim);
        if (inBrawl) {
            DispelBleed(a_hit.victim);
        }

        const bool sprintStrike = !Hub::IsTkDodgeInstalled() && IsSprintStrike(a_hit.aggressor);
        const auto victimId = a_hit.victim->GetFormID();
        // Any Weapon and Any Source let a ranged shot finish a bleeding target the way a power attack does
        const bool rangedFinisher =
            (a_hit.bowHit || a_hit.weapon->IsBow() || a_hit.weapon->IsCrossbow()) && Hub::AnyWeaponMode();

        // One-shot kills can fire TESDeathEvent before TESHitEvent, so catch fresh kills here without counting corpses
        if (!a_hit.liveVictim) {
            if (!ConsumeIfRecent(g_recentKills, victimId, now)) return;
            if (a_hit.sneakAttack) {
                TriggerPounce(a_hit.aggressor, a_hit.victim, now);
                if (!inBrawl) {
                    logger::debug("power: Khajiit Onryo Dread triggered by one-shot stealth kill on {}",
                                  Hub::Who(a_hit.victim));
                    Hub::TriggerOnryoDread(a_hit.aggressor);
                }
                return;
            }
            if (!inBrawl && IsKhajiitWeapon(a_hit.weapon) && g_lunarAV != RE::ActorValue::kNone &&
                (a_hit.powerAttack || RollStrikeWindowOpen(now) || sprintStrike || rangedFinisher) &&
                Hub::GetStacks(a_hit.aggressor, g_lunarAV) >= KHAJIIT_MAX_STACKS && IsTargetBleeding(a_hit.victim)) {
                const bool afterMax = g_reachedMaxAt == std::chrono::steady_clock::time_point{} ||
                                      std::chrono::duration<float>(now - g_reachedMaxAt).count() >= KHAJIIT_SWING_GAP;
                if (afterMax) {
                    UnleashArteryRend(a_hit.aggressor, a_hit.victim,
                                      a_hit.powerAttack ? "lethal power attack"
                                                        : (sprintStrike ? "lethal sprint-strike"
                                                                        : (rangedFinisher ? "lethal ranged shot" : "lethal roll-strike")),
                                      true);
                }
            }
            return;
        }

        bool triggeredPounce = false;
        if (a_hit.sneakAttack) {
            PruneOld(g_stealthHits, now);
            g_stealthHits[victimId] = now;
            triggeredPounce = TriggerPounce(a_hit.aggressor, a_hit.victim, now);
        } else {
            // A normal follow-up hit wipes the stealth tag so a later kill doesn't fire Onryo Dread
            g_stealthHits.erase(victimId);
        }
        g_arteryHits.erase(victimId);

        const bool khajiitWeapon = IsKhajiitWeapon(a_hit.weapon);
        const bool clawOrDagger = IsClawOrDagger(a_hit.weapon);

        if (!inBrawl && khajiitWeapon && g_lunarAV != RE::ActorValue::kNone) {
            const auto stacks = Hub::GetStacks(a_hit.aggressor, g_lunarAV);
            const bool isRollStrike = RollStrikeWindowOpen(now) || sprintStrike;
            if ((a_hit.powerAttack || isRollStrike || rangedFinisher) && stacks >= KHAJIIT_MAX_STACKS &&
                IsTargetBleeding(a_hit.victim)) {
                const bool deferred = g_reachedMaxAt != std::chrono::steady_clock::time_point{} &&
                                      std::chrono::duration<float>(now - g_reachedMaxAt).count() < KHAJIIT_SWING_GAP;
                if (!deferred) {
                    UnleashArteryRend(a_hit.aggressor, a_hit.victim,
                                      a_hit.powerAttack ? "power attack"
                                                        : (sprintStrike ? "sprint-strike"
                                                                        : (rangedFinisher ? "ranged shot" : "roll-strike")),
                                      false);
                    return;
                }
            }
        }

        if (!inBrawl && clawOrDagger && !a_hit.blocked) {
            ApplyBleed(a_hit.aggressor, a_hit.victim);
            // Stamp the shared debounce so an enchantment or poison on this same light swing cannot trigger Artery Rend as a spell hit
            Hub::NoteMomentumChange();
        }

        if (!triggeredPounce && khajiitWeapon && g_lunarAV != RE::ActorValue::kNone) {
            const float since = std::chrono::duration<float>(now - g_lastSwingGain).count();
            if (since < KHAJIIT_SWING_GAP) {
                logger::debug("stack: Lunar Rhythm ignored, {:.3f}s after the last hit gain", since);
                return;
            }
            g_lastSwingGain = now;

            std::int32_t gain = 1;
            const char* reason = "strike landed";
            if (sprintStrike) {
                g_lastDodgeAt = now;
                const bool ready = g_lastFallbackEvadeAt == std::chrono::steady_clock::time_point{} ||
                                   std::chrono::duration<float>(now - g_lastFallbackEvadeAt).count() >=
                                       FALLBACK_EVADE_COOLDOWN;
                if (ready) {
                    g_lastFallbackEvadeAt = now;
                    gain = 2;
                    reason = "fallback sprint-strike";
                }
            }

            const auto before = Hub::GetStacks(a_hit.aggressor, g_lunarAV);
            if (before < KHAJIIT_MAX_STACKS && before + gain >= KHAJIIT_MAX_STACKS) g_reachedMaxAt = now;
            AddStacks(a_hit.aggressor, gain, reason);
        }
    }

    void OnMagicEffectApply(const Internal::MagicEffectApplyContext& a_apply)
    {
        if (g_castingOwnSpell || !a_apply.casterIsPlayer || !a_apply.liveVictim || !a_apply.effect) return;
        // Track external bleeds recognized by Artery Rend so Khajiit see bleeding targets even without claws or daggers
        float duration = 0.0f;
        if (g_forms.stancesBleedSpell && g_forms.stancesBleedEffect && a_apply.effect == g_forms.stancesBleedEffect) {
            duration = 10.0f;
        } else if (g_forms.poeWeapBleed && a_apply.effect->HasKeyword(g_forms.poeWeapBleed)) {
            duration = 7.0f;
        } else if (g_forms.simonrimBleed && a_apply.effect->HasKeyword(g_forms.simonrimBleed)) {
            duration = 5.0f;
        }
        if (duration > 0.0f && Hub::HasPerk(a_apply.caster, g_forms.perk)) {
            TargetOverlay::Track(a_apply.target, TargetOverlay::Kind::kKhajiitBleed, nullptr, duration);
        }
    }

    Hub::EffectTiming BleedTiming(RE::Actor* a_victim)
    {
        Hub::EffectTiming best;
        auto* magicTarget = a_victim ? a_victim->AsMagicTarget() : nullptr;
        auto* effects = magicTarget ? magicTarget->GetActiveEffectList() : nullptr;
        if (!effects) return best;

        for (const auto* effect : *effects) {
            if (!effect || effect->flags.any(RE::ActiveEffect::Flag::kInactive, RE::ActiveEffect::Flag::kDispelled) ||
                effect->duration <= 0.0f || effect->elapsedSeconds >= effect->duration) {
                continue;
            }
            bool matched = (g_forms.bleedSpell && effect->spell == g_forms.bleedSpell) ||
                           (g_forms.stancesBleedSpell && effect->spell == g_forms.stancesBleedSpell);
            if (!matched && (g_forms.poeWeapBleed || g_forms.simonrimBleed)) {
                if (const auto* base = effect->GetBaseObject()) {
                    matched = (g_forms.poeWeapBleed && base->HasKeyword(g_forms.poeWeapBleed)) ||
                              (g_forms.simonrimBleed && base->HasKeyword(g_forms.simonrimBleed));
                }
            }
            if (!matched) continue;
            const float remaining = std::max(0.0f, effect->duration - effect->elapsedSeconds);
            if (best.fraction < 0.0f || remaining > best.remaining) {
                best.fraction = std::clamp(remaining / effect->duration, 0.0f, 1.0f);
                best.remaining = remaining;
            }
        }
        return best;
    }

    void OnPlayerDying(RE::Actor* a_player, RE::Actor* a_victim)
    {
        if (!a_player || !a_victim) return;
        if (!Hub::HasPerk(a_player, g_forms.perk)) return;

        const auto now = std::chrono::steady_clock::now();
        const auto victimId = a_victim->GetFormID();

        if (victimId == g_inArteryRendVictim) {
            // Flag it here and fire Onryo Dread once Artery Rend's casts finish, so MagicCaster isn't re-entered
            g_arteryRendKilled = true;
            return;
        }

        if (ConsumeIfRecent(g_arteryHits, victimId, now)) {
            g_stealthHits.erase(victimId);
            if (!Hub::IsBrawlActive(a_player, a_victim)) {
                logger::debug("power: Khajiit Onryo Dread triggered by Artery Rend kill on {}", Hub::Who(a_victim));
                Hub::TriggerOnryoDread(a_player, false, true);
            }
            return;
        }

        if (ConsumeIfRecent(g_stealthHits, victimId, now)) {
            if (!Hub::IsBrawlActive(a_player, a_victim)) {
                logger::debug("power: Khajiit Onryo Dread triggered by stealth kill on {}", Hub::Who(a_victim));
                Hub::TriggerOnryoDread(a_player, false, true);
            }
            return;
        }

        // Hold onto fresh kills briefly in case the killing blow's TESHitEvent arrives after TESDeathEvent
        PruneOld(g_recentKills, now);
        g_recentKills[victimId] = now;
    }

    void DispelBleed(RE::Actor* a_victim)
    {
        if (!a_victim || !g_forms.bleedSpell || !Hub::HasActiveEffectFrom(a_victim, g_forms.bleedSpell)) return;
        Hub::DispelEffectsFrom(a_victim, g_forms.bleedSpell);
        TargetOverlay::Untrack(a_victim);
        logger::debug("brawl: dispelled active Khajiit Bleed from {}", Hub::Who(a_victim));
    }

    bool ReadHud(RE::Actor* a_player, Hud::Reading& a_out)
    {
        if (g_lunarAV == RE::ActorValue::kNone || !Hub::HasPerk(a_player, g_forms.perk)) {
            return false;
        }

        a_out.counter = Hud::Counter::kLunarRhythm;
        a_out.value = Hub::GetStacks(a_player, g_lunarAV);
        a_out.max = KHAJIIT_MAX_STACKS;
        a_out.notch = 0;
        a_out.lit = a_out.value >= a_out.max;

        if (g_forms.pounceSpell) {
            const auto pounce = Hub::ActiveEffectTiming(a_player, g_forms.pounceSpell);
            if (pounce.fraction >= 0.0f) {
                a_out.crisis = a_out.ticking = true;
                a_out.timerFrac = pounce.fraction;
                a_out.timerSeconds = pounce.remaining;
            }
        }
        return true;
    }

    void FillSnapshot(RE::Actor* a_player, Snapshot& a_out)
    {
        a_out.lunarRhythmReady = Hub::IsAvgInstalled() && g_lunarAV != RE::ActorValue::kNone;
        a_out.lunarRhythmStacks = Hub::GetStacks(a_player, g_lunarAV);
        a_out.pounceActive = g_forms.pounceSpell && Hub::HasActiveEffectFrom(a_player, g_forms.pounceSpell);
        a_out.rollStrikeWindowActive = RollStrikeWindowOpen(std::chrono::steady_clock::now());
    }

    void DebugSetStacks(std::int32_t a_value)
    {
        if (auto* player = Hub::Player()) {
            g_reachedMaxAt = {};
            Hub::SetStacks(player, g_lunarAV, a_value, KHAJIIT_MAX_STACKS, "Lunar Rhythm", "set from the Debug page");
        }
    }

    bool AddMomentum(RE::Actor* a_player, std::int32_t a_stacks)
    {
        if (g_lunarAV == RE::ActorValue::kNone || !Hub::HasPerk(a_player, g_forms.perk)) return false;
        const auto cur = Hub::GetStacks(a_player, g_lunarAV);
        Hub::SetStacks(a_player, g_lunarAV, cur + a_stacks, KHAJIIT_MAX_STACKS, "Lunar Rhythm", "external API");
        return true;
    }

    // Weapon hits go through OnHitDealt; offensive magic builds Lunar Rhythm or spends Artery Rend on an already-bleeding target, and never applies Khajiit Bleed
    bool OnAnySource(const Internal::AnySourceContext& a_ctx)
    {
        if (g_castingOwnSpell || g_lunarAV == RE::ActorValue::kNone || !Hub::HasPerk(a_ctx.player, g_forms.perk)) {
            return false;
        }
        if (!a_ctx.magic && !a_ctx.bashed) return false;

        const auto now = std::chrono::steady_clock::now();
        const auto stacks = Hub::GetStacks(a_ctx.player, g_lunarAV);
        const bool inBrawl = Hub::IsBrawlActive(a_ctx.player, a_ctx.victim);
        if (inBrawl) {
            DispelBleed(a_ctx.victim);
        }
        if (a_ctx.magic && !inBrawl) {
            const bool afterMax = g_reachedMaxAt == std::chrono::steady_clock::time_point{} ||
                                  std::chrono::duration<float>(now - g_reachedMaxAt).count() >= KHAJIIT_SWING_GAP;
            if (stacks >= KHAJIIT_MAX_STACKS && afterMax && IsTargetBleeding(a_ctx.victim)) {
                g_arteryHits.erase(a_ctx.victim->GetFormID());
                UnleashArteryRend(a_ctx.player, a_ctx.victim, "offensive spell", false);
                return true;
            }
        }

        if (stacks >= KHAJIIT_MAX_STACKS) return false;
        if (stacks + 1 >= KHAJIIT_MAX_STACKS) {
            g_reachedMaxAt = now;
        }
        AddStacks(a_ctx.player, 1, a_ctx.magic ? "any-source offensive magic" : "any-source bash");
        return true;
    }
}
