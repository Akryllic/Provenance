#include "PCH.h"
#include "RacialsInternal.h"

#include <algorithm>
#include <chrono>
#include <cmath>

#include "Notify.h"
#include "Settings.h"
#include "Vfx.h"

namespace
{
    namespace Hub = Racials::Internal;

    // TK Dodge Addon ships DodgeCostModifier defaulting to 1.0, so 0.75 is a straight quarter off
    constexpr float REDGUARD_DODGE_COST = 0.75f;
    constexpr float DODGE_COST_NEUTRAL = 1.0f;

    // Stop one dodge animation from firing twice while still allowing strike into immediate dodge-cancel
    constexpr float REDGUARD_DODGE_GAP = 0.25f;

    constexpr const char* SHEHAI_MESSAGE = "The Shehai takes shape.";

    Racials::ShehaiTuning g_shehai;

    struct Forms
    {
        RE::BGSPerk* perk{ nullptr };
        RE::SpellItem* shehaiSpell{ nullptr };
        RE::SpellItem* heavyCuirassSpell{ nullptr };
    };

    Forms g_forms;

    // TK Dodge Addon's own extra value, kNone when it isn't installed, so the addon stays optional
    RE::ActorValue g_dodgeCostAV{ RE::ActorValue::kNone };
    bool g_dodgeDiscountApplied{ false };
    bool g_heavyCuirassActive{ false };
    bool g_heavyCuirassSynced{ false };
    bool g_pendingLoadSync{ false };

    bool g_castingOwnSpell{ false };
    std::int32_t g_shehaiCount{ 0 };
    std::chrono::steady_clock::time_point g_shehaiLast{};
    std::chrono::steady_clock::time_point g_lastHitAt{};
    std::chrono::steady_clock::time_point g_lastDodgeAt{};

    struct OwnCastGuard
    {
        bool prev{ false };
        OwnCastGuard() : prev(g_castingOwnSpell) { g_castingOwnSpell = true; }
        ~OwnCastGuard() { g_castingOwnSpell = prev; }
    };

    // Mode 0: right hand holds a one-handed sword, paired with another sword, a dagger, or an empty off-hand.
    // Any Weapon and Any Source keep every loadout in stance, including two-handers, shields, bows, spells and bare fists.
    [[nodiscard]] bool IsRedguardStance(RE::Actor* a_actor)
    {
        if (!a_actor) return false;
        if (Hub::AnyWeaponMode()) return true;

        auto* right = a_actor->GetEquippedObject(false);
        auto* rightWeap = right ? right->As<RE::TESObjectWEAP>() : nullptr;
        if (!rightWeap || !rightWeap->IsOneHandedSword()) return false;

        auto* left = a_actor->GetEquippedObject(true);
        if (!left) return true;

        auto* leftWeap = left->As<RE::TESObjectWEAP>();
        return leftWeap &&
               (leftWeap->IsOneHandedSword() || leftWeap->IsOneHandedDagger() || leftWeap->IsHandToHandMelee());
    }

    // Mode 0 steps on swords and daggers, Any Weapon and Any Source on every weapon except a staff
    [[nodiscard]] bool IsBladeWeapon(const RE::TESObjectWEAP* a_weapon)
    {
        if (!a_weapon) return false;
        if (Hub::AnyWeaponMode()) return !a_weapon->IsStaff();
        return a_weapon->IsOneHandedSword() || a_weapon->IsOneHandedDagger();
    }

    // Passing nullptr matches any active currentSpell across the actor's magicCasters in RELOCATION_ID(37810, 38759) (CommonLibSSE-NG/src/RE/A/Actor.cpp:954-959)
    [[nodiscard]] bool IsWindingUp(RE::Actor* a_actor)
    {
        if (!a_actor) return false;
        return a_actor->IsPowerAttacking() || a_actor->IsCasting(nullptr);
    }

    [[nodiscard]] std::int32_t LiveShehaiCount(std::chrono::steady_clock::time_point a_now)
    {
        if (g_shehaiCount <= 0 || g_shehaiLast == std::chrono::steady_clock::time_point{}) return 0;
        const float since = std::chrono::duration<float>(a_now - g_shehaiLast).count();
        return (since >= 0.0f && since <= g_shehai.window.load()) ? g_shehaiCount : 0;
    }

    void RefreshDodgeCost(RE::Actor* a_actor)
    {
        if (!a_actor || g_dodgeCostAV == RE::ActorValue::kNone) return;

        const bool hasPerk = Hub::HasPerk(a_actor, g_forms.perk);

        // Leave non-Redguard saves alone unless we previously wrote the discount during this session
        if (!hasPerk && !g_dodgeDiscountApplied) return;

        const bool wantDiscount = hasPerk && IsRedguardStance(a_actor);
        const float wanted = wantDiscount ? REDGUARD_DODGE_COST : DODGE_COST_NEUTRAL;

        // Read and write the base value so external temporary modifiers on DodgeCostModifier never confuse cleanup
        auto* owner = a_actor->AsActorValueOwner();
        if (std::abs(owner->GetBaseActorValue(g_dodgeCostAV) - wanted) < 0.001f) {
            g_dodgeDiscountApplied = wantDiscount;
            return;
        }

        owner->SetBaseActorValue(g_dodgeCostAV, wanted);

        const float readback = owner->GetBaseActorValue(g_dodgeCostAV);
        if (std::abs(readback - wanted) > 0.001f) {
            logger::error("dodge: cost modifier write failed, asked {} got {}", wanted, readback);
            return;
        }
        g_dodgeDiscountApplied = wantDiscount;
        logger::debug("dodge: cost modifier now {}", wanted);
    }

    void RefreshHeavyCuirassMarker(RE::Actor* a_actor)
    {
        if (!a_actor || !g_forms.heavyCuirassSpell) return;

        const bool hasPerk = Hub::HasPerk(a_actor, g_forms.perk);
        if (!hasPerk && !g_heavyCuirassActive && g_heavyCuirassSynced) return;

        bool wantActive = false;
        if (hasPerk) {
            auto* body = a_actor->GetWornArmor(RE::BGSBipedObjectForm::BipedObjectSlot::kBody);
            wantActive = body && body->IsHeavyArmor();
        }

        if (g_heavyCuirassSynced && wantActive == g_heavyCuirassActive) return;

        const bool hasSpell = a_actor->HasSpell(g_forms.heavyCuirassSpell);
        if (wantActive && !hasSpell) {
            a_actor->AddSpell(g_forms.heavyCuirassSpell);
            logger::debug("redguard: heavy cuirass marker applied");
        } else if (!wantActive && hasSpell) {
            a_actor->RemoveSpell(g_forms.heavyCuirassSpell);
            logger::debug("redguard: heavy cuirass marker removed");
        }

        g_heavyCuirassActive = wantActive;
        g_heavyCuirassSynced = true;
    }

    void AdvanceShehai(RE::Actor* a_actor, std::int32_t a_steps, std::chrono::steady_clock::time_point a_now,
                       const char* a_why, bool a_deferVfx = false)
    {
        const std::int32_t prior = LiveShehaiCount(a_now);
        const std::int32_t target = std::max(1, g_shehai.hits.load());
        g_shehaiCount = prior + a_steps;
        g_shehaiLast = a_now;
        if (a_actor == Hub::Player()) {
            Hub::NoteMomentumChange();
        }

        logger::debug("shehai: {} -> {} of {}, {}", prior, g_shehaiCount, target, a_why);

        if (g_shehaiCount < target) {
            if (a_actor == Hub::Player()) {
                Hub::MarkHudDirty();
            }
            return;
        }

        g_shehaiCount = 0;
        {
            OwnCastGuard guard;
            Hub::CastOn(g_forms.shehaiSpell, a_actor, a_actor);
        }
        Vfx::PlayRedguardShehai(a_actor, a_deferVfx);
        if (a_actor == Hub::Player()) {
            Hub::MarkHudDirty();
            Notify::Show(SHEHAI_MESSAGE);
        }
        logger::debug("power: Shehai answered");
    }

    void TryFallbackShehaiStep(RE::Actor* a_actor, const char* a_why)
    {
        if (g_castingOwnSpell || Hub::IsTkDodgeInstalled() || !a_actor || !g_forms.shehaiSpell ||
            !a_actor->IsInCombat()) {
            return;
        }
        if (!Hub::HasPerk(a_actor, g_forms.perk) || !IsRedguardStance(a_actor)) return;
        if (Hub::HasActiveEffectFrom(a_actor, g_forms.shehaiSpell)) return;

        const auto now = std::chrono::steady_clock::now();
        if (g_lastDodgeAt != std::chrono::steady_clock::time_point{}) {
            const float since = std::chrono::duration<float>(now - g_lastDodgeAt).count();
            if (since >= 0.0f && since < REDGUARD_DODGE_GAP) {
                return;
            }
        }
        g_lastDodgeAt = now;

        AdvanceShehai(a_actor, 1, now, a_why);
    }
}

namespace Racials::Redguard
{
    void LoadForms()
    {
        g_forms = {};
        g_forms.perk = Hub::Resolve<RE::BGSPerk>("Apo_Prov_Redguard_GambitPerk", 0xC82, Hub::AB_PLUGIN);
        g_forms.shehaiSpell = Hub::Resolve<RE::SpellItem>("Apo_Prov_Redguard_ShehaiSpell", 0xC83, Hub::AB_PLUGIN);
        g_forms.heavyCuirassSpell =
            Hub::Resolve<RE::SpellItem>("Apo_Prov_Redguard_HeavyCuirassSpell", 0xC85, Hub::AB_PLUGIN);
    }

    void ResolveExtraValues(bool a_avgPresent)
    {
        g_dodgeCostAV = RE::ActorValue::kNone;
        if (!a_avgPresent) return;

        g_dodgeCostAV = Hub::ResolveExtraValue("DodgeCostModifier");
        if (g_dodgeCostAV == RE::ActorValue::kNone) {
            logger::info("Racials: no DodgeCostModifier value, Redguard dodges cost the usual.");
            return;
        }

        logger::info("Racials: dodge cost value resolved, av {}.", static_cast<int>(g_dodgeCostAV));
    }

    void OnGameLoaded()
    {
        g_castingOwnSpell = false;
        g_dodgeDiscountApplied = false;
        g_heavyCuirassActive = false;
        g_heavyCuirassSynced = false;
        g_pendingLoadSync = true;
        g_shehaiCount = 0;
        g_shehaiLast = {};
        g_lastHitAt = {};
        g_lastDodgeAt = {};

        auto* player = Hub::Player();
        RefreshDodgeCost(player);
        RefreshHeavyCuirassMarker(player);
    }

    void TryInitialLoadSync(RE::Actor* a_player)
    {
        // Re-apply once 3D settles so initial save load overwrites AVG's restored 1.0 without waiting for an equip
        if (!g_pendingLoadSync || !a_player || !a_player->Is3DLoaded()) return;
        g_pendingLoadSync = false;
        RefreshDodgeCost(a_player);
        RefreshHeavyCuirassMarker(a_player);
    }

    void RefreshOnStateChange(RE::Actor* a_player)
    {
        RefreshDodgeCost(a_player);
        RefreshHeavyCuirassMarker(a_player);
    }

    void OnHitDealt(const Internal::HitContext& a_hit)
    {
        if (g_castingOwnSpell || !a_hit.byPlayer || !a_hit.liveVictim || !g_forms.shehaiSpell) return;
        if (a_hit.bashed) {
            TryFallbackShehaiStep(a_hit.aggressor, "fallback weapon bash");
            return;
        }
        if (!IsBladeWeapon(a_hit.weapon)) return;
        if (!Hub::HasPerk(a_hit.aggressor, g_forms.perk) || !IsRedguardStance(a_hit.aggressor)) return;

        // Pause combo gains while the 5 s Shehai buff is already burning
        if (Hub::HasActiveEffectFrom(a_hit.aggressor, g_forms.shehaiSpell)) return;

        const auto now = std::chrono::steady_clock::now();
        if (g_lastHitAt != std::chrono::steady_clock::time_point{}) {
            const float since = std::chrono::duration<float>(now - g_lastHitAt).count();
            // The off hand landing on the same dual-wield swing is not a second blow
            if (since >= 0.0f && since < g_shehai.gap.load()) {
                logger::debug("shehai: blade strike ignored, {:.3f}s after the last hit", since);
                return;
            }
        }
        g_lastHitAt = now;

        const bool windingUp = IsWindingUp(a_hit.victim);
        if (windingUp) {
            Hub::RecordWindUpCounter();
        }
        AdvanceShehai(a_hit.aggressor, windingUp ? 2 : 1, now,
                      windingUp ? "wind-up blade strike" : "blade strike");
    }

    void OnHitTaken(const Internal::IncomingHitContext& a_hit)
    {
        if (!a_hit.isPlayer || !a_hit.blocked || !a_hit.meleeWeaponHit) return;
        TryFallbackShehaiStep(a_hit.victim, "fallback melee block");
    }

    void OnPlayerDodge(RE::Actor* a_player)
    {
        if (g_castingOwnSpell || !a_player || !g_forms.shehaiSpell || !a_player->IsInCombat()) return;
        if (!Hub::HasPerk(a_player, g_forms.perk) || !IsRedguardStance(a_player)) return;
        if (Hub::HasActiveEffectFrom(a_player, g_forms.shehaiSpell)) return;

        const auto now = std::chrono::steady_clock::now();
        if (g_lastDodgeAt != std::chrono::steady_clock::time_point{}) {
            const float since = std::chrono::duration<float>(now - g_lastDodgeAt).count();
            if (since >= 0.0f && since < REDGUARD_DODGE_GAP) {
                logger::debug("shehai: combat dodge ignored, {:.3f}s after the last dodge", since);
                return;
            }
        }
        g_lastDodgeAt = now;

        AdvanceShehai(a_player, 1, now, "combat dodge", true);
    }

    void OnEquip(const Internal::EquipContext& a_equip)
    {
        if (!a_equip.isPlayer) return;
        RefreshDodgeCost(a_equip.actor);
        if (a_equip.base && a_equip.base->GetFormType() == RE::FormType::Armor) {
            RefreshHeavyCuirassMarker(a_equip.actor);
        }
    }

    bool ReadHud(RE::Actor* a_player, Hud::Reading& a_out)
    {
        if (!g_forms.shehaiSpell || !Hub::HasPerk(a_player, g_forms.perk)) {
            return false;
        }

        a_out.counter = Hud::Counter::kShehai;
        a_out.max = std::max(1, g_shehai.hits.load());
        // The count clears as soon as Shehai wakes, so while it burns the row stays full
        const auto shehai = Hub::ActiveEffectTiming(a_player, g_forms.shehaiSpell);
        a_out.lit = shehai.fraction >= 0.0f;

        const auto now = std::chrono::steady_clock::now();
        const float window = g_shehai.window.load();
        const std::int32_t live = LiveShehaiCount(now);
        a_out.value = a_out.lit ? a_out.max : std::min(live, a_out.max);

        if (a_out.lit) {
            a_out.crisis = true;
            a_out.ticking = true;
            a_out.timerFrac = shehai.fraction;
            a_out.timerSeconds = shehai.remaining;
        } else if (live > 0 && window > 0.0f) {
            const float since = std::chrono::duration<float>(now - g_shehaiLast).count();
            a_out.ticking = true;
            a_out.timerSeconds = std::max(0.0f, window - since);
            a_out.timerFrac = std::clamp(a_out.timerSeconds / window, 0.0f, 1.0f);
        }
        return true;
    }

    void FillSnapshot(RE::Actor* a_player, Snapshot& a_out)
    {
        a_out.shehaiCount = LiveShehaiCount(std::chrono::steady_clock::now());
        a_out.redguardStance = IsRedguardStance(a_player);
        a_out.dodgeCostReady = g_dodgeCostAV != RE::ActorValue::kNone;
    }

    bool ShehaiActive()
    {
        return g_forms.shehaiSpell && Hub::HasActiveEffectFrom(Hub::Player(), g_forms.shehaiSpell);
    }

    ShehaiTuning& Shehai()
    {
        return g_shehai;
    }

    void LoadShehaiTuning()
    {
        g_shehai.hits = static_cast<std::int32_t>(Settings::GetSetting("ShehaiHits", 3.0f));
        g_shehai.window = Settings::GetSetting("ShehaiWindow", 4.0f);
        g_shehai.gap = Settings::GetSetting("ShehaiGap", 0.25f);
        logger::info("Racials: Shehai tuning, {} steps in {:.1f}s, {:.2f}s gap.", g_shehai.hits.load(),
                     g_shehai.window.load(), g_shehai.gap.load());
    }

    bool AddMomentum(RE::Actor* a_player, std::int32_t a_stacks)
    {
        if (!a_player || !g_forms.shehaiSpell || !Hub::HasPerk(a_player, g_forms.perk)) return false;
        if (Hub::HasActiveEffectFrom(a_player, g_forms.shehaiSpell)) {
            Hub::MarkHudDirty();
            return true;
        }
        AdvanceShehai(a_player, a_stacks, std::chrono::steady_clock::now(), "external API");
        return true;
    }

    // Weapon hits step through OnHitDealt; this adds a step for offensive magic, bashes and anything else that landed
    bool OnAnySource(const Internal::AnySourceContext& a_ctx)
    {
        if (g_castingOwnSpell || !g_forms.shehaiSpell || !Hub::HasPerk(a_ctx.player, g_forms.perk)) return false;
        if (Hub::HasActiveEffectFrom(a_ctx.player, g_forms.shehaiSpell)) return false;
        const auto now = std::chrono::steady_clock::now();
        // The off hand of a dual-wield swing was already dropped by OnHitDealt's strike gap, so it must not step here either
        if (!a_ctx.magic && g_lastHitAt != std::chrono::steady_clock::time_point{}) {
            const float since = std::chrono::duration<float>(now - g_lastHitAt).count();
            if (since >= 0.0f && since < g_shehai.gap.load()) return false;
        }
        AdvanceShehai(a_ctx.player, 1, now, a_ctx.magic ? "any-source offensive magic" : "any-source hit");
        return true;
    }
}
