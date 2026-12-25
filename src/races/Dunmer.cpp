#include "PCH.h"
#include "DunmerInternal.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>

#include "Notify.h"
#include "TargetOverlay.h"
#include "Vfx.h"

namespace
{
    namespace Hub = Racials::Internal;
    namespace Pyre = Racials::Dunmer::Detail::Pyre;
    using OwnCastGuard = Racials::Dunmer::Detail::ScopedOwnCast;

    constexpr std::int32_t DUNMER_MAX_STACKS = 3;
    constexpr float CINDER_DEDUP_GAP = 0.25f;
    constexpr float CARRY_HIT_LINGER = 0.15f;
    constexpr float CARRY_PROJECTILE_TIMEOUT = 3.0f;
    constexpr float ASH_BRAND_FIRE_BASE = 5.0f;
    constexpr float ASH_BRAND_FIRE_HP_PCT = 0.005f;
    constexpr float ASH_BRAND_FIRE_CAP = 10.0f;
    constexpr const char* ASH_BRAND_MESSAGE = "Ash-Brand ignited.";

    struct Forms
    {
        RE::BGSPerk* perk{ nullptr };
        RE::BGSKeyword* magicDamageFire{ nullptr };
        RE::SpellItem* ashBrandBuffSpell{ nullptr };
        RE::SpellItem* ashBrandFireSpell{ nullptr };
        std::array<RE::SpellItem*, DUNMER_MAX_STACKS> ashBrandHitSpells{};
        std::array<RE::SpellItem*, DUNMER_MAX_STACKS> carrySpells{};
    };

    Forms g_forms;
    RE::ActorValue g_cinderEdgeAV{ RE::ActorValue::kNone };
    bool g_castingOwnSpell{ false };
    bool g_checkOrphanedBuffs{ false };
    std::chrono::steady_clock::time_point g_lastGain{};
    std::chrono::steady_clock::time_point g_reachedMaxFromCastAt{};
    std::chrono::steady_clock::time_point g_lastMagicSearAt{};
    std::chrono::steady_clock::time_point g_ashBrandIgnitedAt{};
    std::int32_t g_ashBrandTier{ 0 };
    RE::MagicItem* g_carryMagic{ nullptr };
    float g_carryElapsed{ 0.0f };
    bool g_carryHitReceived{ false };
    float g_carryHitElapsed{ 0.0f };

    [[nodiscard]] bool IsOwnMagic(const RE::MagicItem* a_magic)
    {
        if (!a_magic) return false;
        if (a_magic == g_forms.ashBrandBuffSpell || a_magic == g_forms.ashBrandFireSpell || Pyre::IsOwnMagic(a_magic)) {
            return true;
        }
        for (const auto* s : g_forms.ashBrandHitSpells) {
            if (a_magic == s) return true;
        }
        for (const auto* s : g_forms.carrySpells) {
            if (a_magic == s) return true;
        }
        return false;
    }

    // Playable spells, scrolls and staves (CommonLibSSE-NG/include/RE/M/MagicSystem.h:65-85, CommonLibSSE-NG/include/RE/M/MagicItem.h:84,103), filtered to Destruction Fire or Illusion
    [[nodiscard]] bool IsFireOrIllusionCast(const RE::MagicItem* a_magic)
    {
        if (!a_magic) return false;
        const auto type = a_magic->GetSpellType();
        if (type != RE::MagicSystem::SpellType::kSpell && type != RE::MagicSystem::SpellType::kScroll &&
            type != RE::MagicSystem::SpellType::kStaffEnchantment) {
            return false;
        }

        const auto spellSkill = a_magic->GetAssociatedSkill();
        if (spellSkill == RE::ActorValue::kIllusion) {
            return true;
        }

        bool isDestruction = spellSkill == RE::ActorValue::kDestruction;
        bool hasFire = false;
        for (const auto* effect : a_magic->effects) {
            const auto* base = effect ? effect->baseEffect : nullptr;
            if (!base) continue;
            if (base->data.associatedSkill == RE::ActorValue::kIllusion) {
                return true;
            }
            if (base->data.associatedSkill == RE::ActorValue::kDestruction) {
                isDestruction = true;
            }
            if (g_forms.magicDamageFire && base->HasKeyword(g_forms.magicDamageFire)) {
                hasFire = true;
            }
        }
        if (isDestruction && !hasFire && g_forms.magicDamageFire) {
            const auto explosionHasFire = [](const RE::BGSExplosion* a_exp, RE::BGSKeyword* a_fireKw) {
                if (!a_exp || !a_exp->formEnchanting) return false;
                for (const auto* sub : a_exp->formEnchanting->effects) {
                    if (sub && sub->baseEffect && sub->baseEffect->HasKeyword(a_fireKw)) return true;
                }
                return false;
            };
            for (const auto* effect : a_magic->effects) {
                const auto* base = effect ? effect->baseEffect : nullptr;
                if (!base) continue;
                if (explosionHasFire(base->data.explosion, g_forms.magicDamageFire) ||
                    (base->data.projectileBase &&
                     explosionHasFire(base->data.projectileBase->data.explosionType, g_forms.magicDamageFire))) {
                    hasFire = true;
                    break;
                }
            }
        }
        return isDestruction && hasFire;
    }

    [[nodiscard]] bool IsRightHandBlade(RE::Actor* a_actor, const RE::TESObjectWEAP* a_hitWeapon)
    {
        if (!a_actor || !a_hitWeapon) return false;
        // Any Weapon and Any Source take any weapon in either hand, including bows and hostile staves (Fire or Illusion staves in Any Source already count at cast)
        if (Racials::Internal::AnyWeaponMode()) {
            if (a_hitWeapon->IsStaff()) {
                const auto* ench = a_hitWeapon->formEnchanting;
                if (!ench || !ench->IsHostile()) return false;
                if (Racials::Internal::AnySourceMode() && IsFireOrIllusionCast(ench)) return false;
            }
            return true;
        }
        if (!a_hitWeapon->IsOneHandedSword() && !a_hitWeapon->IsOneHandedDagger()) {
            return false;
        }
        // Two copies of the same sword share one base weapon pointer, so check the attack side to skip left-hand swings (ersh1/Precision/src/PrecisionHandler.cpp:924-928)
        if (auto* high = Hub::VoiceBlock(a_actor); high && high->attackData && high->attackData->IsLeftAttack()) {
            return false;
        }
        auto* right = a_actor->GetEquippedObject(false);
        auto* rightWeap = right ? right->As<RE::TESObjectWEAP>() : nullptr;
        if (!rightWeap) return false;
        if (!rightWeap->IsOneHandedSword() && !rightWeap->IsOneHandedDagger()) {
            return false;
        }
        return rightWeap == a_hitWeapon;
    }

    // A landed Destruction Fire or Illusion effect whose cast already built or spent Cinder-Edge in OnSpellCast
    [[nodiscard]] bool IsFireOrIllusionEffect(const RE::EffectSetting* a_effect)
    {
        if (!a_effect) return false;
        return a_effect->data.associatedSkill == RE::ActorValue::kIllusion ||
               (a_effect->data.associatedSkill == RE::ActorValue::kDestruction && g_forms.magicDamageFire &&
                a_effect->HasKeyword(g_forms.magicDamageFire));
    }

    void ClearCarry(RE::Actor* a_player, const char* a_why)
    {
        const bool hadState = g_carryMagic != nullptr || g_carryElapsed > 0.0f || g_carryHitReceived;
        g_carryMagic = nullptr;
        g_carryElapsed = 0.0f;
        g_carryHitReceived = false;
        g_carryHitElapsed = 0.0f;

        bool dispelled = false;
        if (a_player) {
            for (auto* spell : g_forms.carrySpells) {
                if (spell && Hub::HasActiveEffectFrom(a_player, spell)) {
                    Hub::DispelEffectsFrom(a_player, spell);
                    dispelled = true;
                }
            }
        }

        if (dispelled) {
            logger::debug("power: Cinder-Edge carry-over dispelled ({})", a_why);
        } else if (hadState) {
            logger::debug("power: Cinder-Edge carry-over cleared ({})", a_why);
        }
    }

    void ClearAshBrand(RE::Actor* a_player, const char* a_why)
    {
        const bool hadTier = g_ashBrandTier > 0;
        g_ashBrandTier = 0;
        if (a_player && g_forms.ashBrandBuffSpell && Hub::HasActiveEffectFrom(a_player, g_forms.ashBrandBuffSpell)) {
            Hub::DispelEffectsFrom(a_player, g_forms.ashBrandBuffSpell);
            logger::debug("power: Ash-Brand buff dispelled ({})", a_why);
            Hub::MarkHudDirty();
        } else if (hadTier) {
            Hub::MarkHudDirty();
        }
    }

    void BuildCinderEdge(RE::Actor* a_dunmer, const char* a_why)
    {
        if (g_cinderEdgeAV == RE::ActorValue::kNone) return;

        const auto now = std::chrono::steady_clock::now();
        const float since = std::chrono::duration<float>(now - g_lastGain).count();
        if (since < CINDER_DEDUP_GAP) {
            logger::debug("stack: Cinder-Edge ignored ({}), {:.3f}s after the last gain", a_why, since);
            return;
        }
        g_lastGain = now;

        Hub::BumpStacks(a_dunmer, g_cinderEdgeAV, DUNMER_MAX_STACKS, "Cinder-Edge", a_why);
    }

    void IgniteAshBrand(RE::Actor* a_dunmer, std::int32_t a_stacks, RE::MagicItem* a_magic)
    {
        const std::int32_t tier = std::clamp(a_stacks, 1, DUNMER_MAX_STACKS);

        Hub::SetStacks(a_dunmer, g_cinderEdgeAV, 0, DUNMER_MAX_STACKS, "Cinder-Edge",
                       "consumed by Fire or Illusion cast");

        // Aimed spells roll their magnitude when they hit, so carry the spent tier on a marker until the projectile lands
        if (a_magic && a_magic->GetDelivery() == RE::MagicSystem::Delivery::kAimed) {
            ClearCarry(a_dunmer, "new aimed Fire or Illusion cast");
            if (auto* carrySpell = g_forms.carrySpells[static_cast<std::size_t>(tier - 1)]) {
                OwnCastGuard guard;
                Hub::CastOn(carrySpell, a_dunmer, a_dunmer);
                g_carryMagic = a_magic;
                g_carryElapsed = 0.0f;
                g_carryHitReceived = false;
                g_carryHitElapsed = 0.0f;
            }
        } else {
            ClearCarry(a_dunmer, "applied synchronously");
        }

        if (g_forms.ashBrandBuffSpell) {
            if (Hub::HasActiveEffectFrom(a_dunmer, g_forms.ashBrandBuffSpell)) {
                Hub::DispelEffectsFrom(a_dunmer, g_forms.ashBrandBuffSpell);
            }
            g_ashBrandTier = tier;
            g_ashBrandIgnitedAt = std::chrono::steady_clock::now();
            OwnCastGuard guard;
            Hub::CastOn(g_forms.ashBrandBuffSpell, a_dunmer, a_dunmer);
            Hub::MarkHudDirty();
        }

        Vfx::PlayAshBrandIgnition(a_dunmer);
        Notify::Show(ASH_BRAND_MESSAGE);
        logger::debug("power: Ash-Brand tier {} ignited for 5s from {} Cinder-Edge stack(s)", tier, a_stacks);
    }

    void TryAshBrandHit(RE::Actor* a_dunmer, RE::Actor* a_victim)
    {
        if (g_ashBrandTier <= 0 || !g_forms.ashBrandBuffSpell || Hub::IsBrawlActive(a_dunmer, a_victim)) return;
        if (!Hub::HasActiveEffectFrom(a_dunmer, g_forms.ashBrandBuffSpell)) {
            g_ashBrandTier = 0;
            return;
        }

        const auto tier = std::clamp(g_ashBrandTier, 1, DUNMER_MAX_STACKS);
        const std::size_t idx = static_cast<std::size_t>(tier - 1);
        auto* hitSpell = g_forms.ashBrandHitSpells[idx];
        if (!hitSpell) return;

        // Strip any other Ash-Brand tier off the target first, or two tiers stack their resistance debuffs
        for (std::size_t i = 0; i < g_forms.ashBrandHitSpells.size(); ++i) {
            if (i != idx && g_forms.ashBrandHitSpells[i] &&
                Hub::HasActiveEffectFrom(a_victim, g_forms.ashBrandHitSpells[i])) {
                Hub::DispelEffectsFrom(a_victim, g_forms.ashBrandHitSpells[i]);
            }
        }

        const float tierF = static_cast<float>(tier);
        const float rawMaxHP = a_victim->GetActorValueMax(RE::ActorValue::kHealth);
        const float maxHP = std::isfinite(rawMaxHP) ? std::max(0.0f, rawMaxHP) : 0.0f;
        const float fireDmg =
            std::min(ASH_BRAND_FIRE_CAP * tierF, (ASH_BRAND_FIRE_BASE + ASH_BRAND_FIRE_HP_PCT * maxHP) * tierF);

        // Stamp the magic-sear gap so a trailing enchantment or poison task from this same weapon swing cannot sear a second time
        g_lastMagicSearAt = std::chrono::steady_clock::now();
        {
            OwnCastGuard guard;
            Hub::CastOn(hitSpell, a_dunmer, a_victim);
            if (g_forms.ashBrandFireSpell) {
                Hub::CastOnWithMagnitude(g_forms.ashBrandFireSpell, a_dunmer, a_victim, fireDmg);
            }
        }
        TargetOverlay::Track(a_victim, TargetOverlay::Kind::kDunmerAshBrand, hitSpell, 5.0f,
                             static_cast<std::uint8_t>(tier));
        Vfx::PlayAshBrandSear(a_victim);
        logger::debug("power: Ash-Brand tier {} seared {} ({:.1f} Fire)", tier, Hub::Who(a_victim), fireDmg);
    }
}

namespace Racials::Dunmer::Detail
{
    bool IsCastingOwnSpell()
    {
        return g_castingOwnSpell;
    }
    void SetCastingOwnSpell(bool a_casting)
    {
        g_castingOwnSpell = a_casting;
    }
    bool HasDunmerPerk(RE::Actor* a_actor)
    {
        return Hub::HasPerk(a_actor, g_forms.perk);
    }
    std::int32_t ConsumeCinderEdge(RE::Actor* a_dunmer, const char* a_why)
    {
        if (!a_dunmer || g_cinderEdgeAV == RE::ActorValue::kNone) return 0;
        const auto stacks = std::clamp(Hub::GetStacks(a_dunmer, g_cinderEdgeAV), 0, DUNMER_MAX_STACKS);
        if (stacks > 0) Hub::SetStacks(a_dunmer, g_cinderEdgeAV, 0, DUNMER_MAX_STACKS, "Cinder-Edge", a_why);
        return stacks;
    }
    bool HasRightHandBladeEquipped(RE::Actor* a_actor)
    {
        if (!a_actor) return false;
        auto* right = a_actor->GetEquippedObject(false);
        auto* rightWeap = right ? right->As<RE::TESObjectWEAP>() : nullptr;
        return rightWeap && (rightWeap->IsOneHandedSword() || rightWeap->IsOneHandedDagger());
    }

    bool GrantAshBrandFromPyre(RE::Actor* a_dunmer, std::int32_t a_tier)
    {
        if (!a_dunmer || a_tier <= 0 || !g_forms.ashBrandBuffSpell) return false;
        if (!Hub::AnyWeaponMode() && !HasRightHandBladeEquipped(a_dunmer)) return false;

        const std::int32_t tier = std::clamp(a_tier, 1, DUNMER_MAX_STACKS);
        if (Hub::HasActiveEffectFrom(a_dunmer, g_forms.ashBrandBuffSpell)) {
            Hub::DispelEffectsFrom(a_dunmer, g_forms.ashBrandBuffSpell);
        }
        g_ashBrandTier = tier;
        g_ashBrandIgnitedAt = {};
        {
            OwnCastGuard guard;
            Hub::CastOn(g_forms.ashBrandBuffSpell, a_dunmer, a_dunmer);
        }
        Hub::MarkHudDirty();
        Vfx::PlayAshBrandIgnition(a_dunmer);
        logger::debug("power: Veloth's Pyre ignited Ash-Brand tier {} for 5s", tier);
        return true;
    }
}

namespace Racials::Dunmer
{
    void LoadForms()
    {
        g_forms = {};
        g_forms.perk = Hub::Resolve<RE::BGSPerk>("Apo_Prov_Dunmer_FlamePerk", 0xA02, Hub::AB_PLUGIN);
        g_forms.magicDamageFire = Hub::Resolve<RE::BGSKeyword>("MagicDamageFire", 0x1CEAD, Hub::SKYRIM_ESM);
        g_forms.ashBrandBuffSpell = Hub::Resolve<RE::SpellItem>("Apo_Prov_Dunmer_AshBrandBuffSpell", 0xA04, Hub::AB_PLUGIN);
        g_forms.ashBrandFireSpell = Hub::Resolve<RE::SpellItem>("Apo_Prov_Dunmer_AshBrandFireSpell", 0xA1F, Hub::AB_PLUGIN);
        g_forms.ashBrandHitSpells[0] = Hub::Resolve<RE::SpellItem>("Apo_Prov_Dunmer_AshBrandHitSpell1", 0xA06, Hub::AB_PLUGIN);
        g_forms.ashBrandHitSpells[1] = Hub::Resolve<RE::SpellItem>("Apo_Prov_Dunmer_AshBrandHitSpell2", 0xA07, Hub::AB_PLUGIN);
        g_forms.ashBrandHitSpells[2] = Hub::Resolve<RE::SpellItem>("Apo_Prov_Dunmer_AshBrandHitSpell3", 0xA08, Hub::AB_PLUGIN);
        g_forms.carrySpells[0] = Hub::Resolve<RE::SpellItem>("Apo_Prov_Dunmer_CinderCarrySpell1", 0xA17, Hub::AB_PLUGIN);
        g_forms.carrySpells[1] = Hub::Resolve<RE::SpellItem>("Apo_Prov_Dunmer_CinderCarrySpell2", 0xA19, Hub::AB_PLUGIN);
        g_forms.carrySpells[2] = Hub::Resolve<RE::SpellItem>("Apo_Prov_Dunmer_CinderCarrySpell3", 0xA1B, Hub::AB_PLUGIN);
        Pyre::LoadForms();
    }

    bool ResolveExtraValues(bool a_avgPresent)
    {
        g_cinderEdgeAV = RE::ActorValue::kNone;
        if (!a_avgPresent) return false;
        g_cinderEdgeAV = Hub::ResolveExtraValue("Apo_CinderEdgeStacks");
        if (g_cinderEdgeAV == RE::ActorValue::kNone) {
            logger::error("Racials: AVG did not know Apo_CinderEdgeStacks, Cinder-Edge is inert.");
            return false;
        }
        logger::info("Racials: Cinder-Edge resolved, av {}.", static_cast<int>(g_cinderEdgeAV));
        return true;
    }

    void OnPreLoadGame()
    {
        Pyre::OnPreLoadGame();
    }
    void OnGameLoaded()
    {
        g_castingOwnSpell = false;
        g_checkOrphanedBuffs = true;
        g_lastGain = g_reachedMaxFromCastAt = g_lastMagicSearAt = g_ashBrandIgnitedAt = {};
        g_ashBrandTier = 0;
        g_carryMagic = nullptr;
        g_carryElapsed = g_carryHitElapsed = 0.0f;
        g_carryHitReceived = false;
        if (auto* player = Hub::Player()) {
            ClearAshBrand(player, "loaded game");
            ClearCarry(player, "loaded game");
        }
        Pyre::OnGameLoaded();
    }
    bool HasRacialPerk(RE::Actor* a_actor)
    {
        return Hub::HasPerk(a_actor, g_forms.perk);
    }

    void OnTick(RE::Actor* a_player, float a_delta)
    {
        if (!a_player || (!g_checkOrphanedBuffs && !g_carryMagic)) return;

        if (g_checkOrphanedBuffs) {
            g_checkOrphanedBuffs = false;
            if (g_ashBrandTier == 0) {
                ClearAshBrand(a_player, "first tick after load");
            }
            if (!g_carryMagic) {
                ClearCarry(a_player, "first tick after load");
            }
            Pyre::SyncLoadedState(a_player);
        }

        if (!g_carryMagic) return;
        if (auto* ui = RE::UI::GetSingleton(); ui && ui->GameIsPaused()) return;

        g_carryElapsed += a_delta;
        if (g_carryHitReceived) {
            g_carryHitElapsed += a_delta;
            if (g_carryHitElapsed >= CARRY_HIT_LINGER) {
                ClearCarry(a_player, "projectile landed");
            }
            return;
        }

        if (g_carryElapsed >= CARRY_PROJECTILE_TIMEOUT) {
            ClearCarry(a_player, "projectile carry-over timed out");
        }
    }

    void OnCombatTick(RE::Actor* a_player, float a_delta)
    {
        Pyre::OnCombatTick(a_player, a_delta);
    }
    void OnOutOfCombatTick(RE::Actor* a_player, float a_delta)
    {
        Pyre::OnOutOfCombatTick(a_player, a_delta);
    }
    bool NeedsOutOfCombatTick()
    {
        return Pyre::NeedsOutOfCombatTick();
    }
    bool HasDecayingStacks(RE::Actor* a_player)
    {
        return Hub::GetStacks(a_player, g_cinderEdgeAV) > 0;
    }
    void DecayStep(RE::Actor* a_player)
    {
        const auto stacks = Hub::GetStacks(a_player, g_cinderEdgeAV);
        if (stacks > 0) {
            Hub::SetStacks(a_player, g_cinderEdgeAV, stacks - 1, DUNMER_MAX_STACKS, "Cinder-Edge",
                           "cooling out of combat", false);
        }
    }
    void OnLeaveCombat(RE::Actor* a_actor)
    {
        Hub::SetStacks(a_actor, g_cinderEdgeAV, 0, DUNMER_MAX_STACKS, "Cinder-Edge", "left combat", false);
    }

    void OnHitDealt(const Internal::HitContext& a_hit)
    {
        if (g_castingOwnSpell || !a_hit.byPlayer || !a_hit.liveVictim) return;
        const bool isCarryImpact = g_carryMagic && Hub::MagicMatchesHitSource(g_carryMagic, a_hit.source);
        if (isCarryImpact && !g_carryHitReceived) {
            g_carryHitReceived = true;
            g_carryHitElapsed = 0.0f;
        }
        if (a_hit.bashed || isCarryImpact || !IsRightHandBlade(a_hit.aggressor, a_hit.weapon)) return;
        if (!Hub::HasPerk(a_hit.aggressor, g_forms.perk)) return;

        TryAshBrandHit(a_hit.aggressor, a_hit.victim);
        BuildCinderEdge(a_hit.aggressor, Hub::AnyWeaponMode() ? "weapon hit" : "right-hand blade hit");
    }

    void OnHitTaken(const Internal::IncomingHitContext& a_hit)
    {
        Pyre::OnHitTaken(a_hit);
    }
    void OnSpellCast(const Internal::SpellCastContext& a_cast)
    {
        if (g_castingOwnSpell || !a_cast.isPlayer || !a_cast.magic) return;
        if (IsOwnMagic(a_cast.magic) || !IsFireOrIllusionCast(a_cast.magic)) return;
        if (!Hub::HasPerk(a_cast.caster, g_forms.perk)) return;

        if (g_carryMagic && (g_carryHitReceived || g_carryMagic != a_cast.magic || g_carryElapsed >= CINDER_DEDUP_GAP)) {
            ClearCarry(a_cast.caster, "superseded by next Fire or Illusion cast");
        }

        const auto stacks = Hub::GetStacks(a_cast.caster, g_cinderEdgeAV);

        // Any Source lets a pure caster fill Cinder-Edge with Fire and Illusion casts, then ignite at three stacks
        if (Hub::AnySourceMode()) {
            const auto now = std::chrono::steady_clock::now();
            if (stacks < DUNMER_MAX_STACKS) {
                BuildCinderEdge(a_cast.caster, "Fire or Illusion cast");
                if (Hub::GetStacks(a_cast.caster, g_cinderEdgeAV) >= DUNMER_MAX_STACKS) {
                    g_reachedMaxFromCastAt = now;
                }
                return;
            }
            // A dual cast fires both hands on one release, so do not ignite on the same cast that just reached three stacks
            if (g_reachedMaxFromCastAt != std::chrono::steady_clock::time_point{}) {
                const float sinceMax = std::chrono::duration<float>(now - g_reachedMaxFromCastAt).count();
                if (sinceMax >= 0.0f && sinceMax < CINDER_DEDUP_GAP) {
                    return;
                }
            }
            IgniteAshBrand(a_cast.caster, stacks, a_cast.magic);
            return;
        }

        if (stacks <= 0) return;

        IgniteAshBrand(a_cast.caster, stacks, a_cast.magic);
    }

    void OnMagicEffectApply(const Internal::MagicEffectApplyContext& a_apply)
    {
        if (!a_apply.effect) return;
        if (!a_apply.casterIsPlayer) {
            Pyre::OnMagicEffectApply(a_apply);
            return;
        }
        if (g_castingOwnSpell) return;
        if (a_apply.target == a_apply.caster || !g_carryMagic || g_carryHitReceived) return;
        if (!Hub::HasPerk(a_apply.caster, g_forms.perk)) return;

        if (Hub::MagicProducesEffect(g_carryMagic, a_apply.effect)) {
            g_carryHitReceived = true;
            g_carryHitElapsed = 0.0f;
        }
    }

    bool ReadHud(RE::Actor* a_player, Hud::Reading& a_out)
    {
        if (g_cinderEdgeAV == RE::ActorValue::kNone || !Hub::HasPerk(a_player, g_forms.perk)) {
            return false;
        }

        a_out.counter = Hud::Counter::kCinderEdge;
        a_out.value = Hub::GetStacks(a_player, g_cinderEdgeAV);
        a_out.max = DUNMER_MAX_STACKS;
        a_out.notch = 0;

        const auto pyre = Pyre::ActiveTiming(a_player);
        if (pyre.fraction >= 0.0f) {
            a_out.crisis = true;
            a_out.crisisPower = Pyre::StokedStacks();
            a_out.lit = true;
            a_out.ticking = true;
            a_out.timerFrac = pyre.fraction;
            a_out.timerSeconds = pyre.remaining;
            return true;
        }

        const auto ash = Hub::ActiveEffectTiming(a_player, g_forms.ashBrandBuffSpell);
        if (ash.fraction >= 0.0f && g_ashBrandTier > 0) {
            a_out.lit = true;
            a_out.ticking = true;
            a_out.timerFrac = ash.fraction;
            a_out.timerSeconds = ash.remaining;
            return true;
        }

        a_out.lit = a_out.value >= a_out.max;
        return true;
    }

    void FillSnapshot(RE::Actor* a_player, Snapshot& a_out)
    {
        const bool ashActive = g_ashBrandTier > 0 && Hub::HasActiveEffectFrom(a_player, g_forms.ashBrandBuffSpell);
        a_out.cinderEdgeReady = Hub::IsAvgInstalled() && g_cinderEdgeAV != RE::ActorValue::kNone;
        a_out.cinderEdgeStacks = Hub::GetStacks(a_player, g_cinderEdgeAV);
        a_out.ashBrandActive = ashActive;
        a_out.ashBrandTier = ashActive ? g_ashBrandTier : 0;
        Pyre::FillSnapshot(a_player, a_out);
    }

    void DebugSetStacks(std::int32_t a_value)
    {
        if (auto* player = Hub::Player()) {
            ClearCarry(player, "debug stack override");
            Hub::SetStacks(player, g_cinderEdgeAV, a_value, DUNMER_MAX_STACKS, "Cinder-Edge",
                           "set from the Debug page");
        }
    }
    bool AddMomentum(RE::Actor* a_player, std::int32_t a_stacks)
    {
        if (g_cinderEdgeAV == RE::ActorValue::kNone || !Hub::HasPerk(a_player, g_forms.perk)) return false;
        const auto cur = Hub::GetStacks(a_player, g_cinderEdgeAV);
        Hub::SetStacks(a_player, g_cinderEdgeAV, cur + a_stacks, DUNMER_MAX_STACKS, "Cinder-Edge", "external API");
        return true;
    }

    // Subsequent offensive magic and bashes sear Ash-Brand independently of the stack-gain debounce, skipping the igniting cast itself
    void TryAnySourceAshBrandSear(const Internal::AnySourceContext& a_ctx)
    {
        if (g_castingOwnSpell || g_ashBrandTier <= 0 || !Hub::HasPerk(a_ctx.player, g_forms.perk)) return;
        if (!a_ctx.magic && !a_ctx.bashed) return;

        if (a_ctx.magic) {
            if (g_carryMagic && ((a_ctx.magicItem && Hub::MagicMatchesHitSource(g_carryMagic, a_ctx.magicItem)) ||
                                 (a_ctx.effect && Hub::MagicProducesEffect(g_carryMagic, a_ctx.effect)))) {
                return;
            }
            // Skip synchronous touch or self-area impacts from the exact cast that just ignited Ash-Brand
            if (g_ashBrandIgnitedAt != std::chrono::steady_clock::time_point{}) {
                const float sinceIgnite =
                    std::chrono::duration<float>(std::chrono::steady_clock::now() - g_ashBrandIgnitedAt).count();
                if (sinceIgnite >= 0.0f && sinceIgnite < 0.05f) {
                    return;
                }
            }
        }

        const auto now = std::chrono::steady_clock::now();
        if (g_lastMagicSearAt != std::chrono::steady_clock::time_point{}) {
            const float sinceSear = std::chrono::duration<float>(now - g_lastMagicSearAt).count();
            if (sinceSear >= 0.0f && sinceSear < CINDER_DEDUP_GAP) {
                return;
            }
        }
        g_lastMagicSearAt = now;
        TryAshBrandHit(a_ctx.player, a_ctx.victim);
    }

    // Weapon hits sear and build through OnHitDealt; offensive magic and bashes add a stack here unless a Fire or Illusion cast already counted
    bool OnAnySource(const Internal::AnySourceContext& a_ctx)
    {
        if (g_castingOwnSpell || !Hub::HasPerk(a_ctx.player, g_forms.perk)) return false;
        if (!a_ctx.magic && !a_ctx.bashed) return false;

        if (a_ctx.magic) {
            if (a_ctx.magicItem && IsFireOrIllusionCast(a_ctx.magicItem)) return false;
            if (IsFireOrIllusionEffect(a_ctx.effect)) return false;
        }
        const auto before = Hub::GetStacks(a_ctx.player, g_cinderEdgeAV);
        if (before >= DUNMER_MAX_STACKS) return false;
        BuildCinderEdge(a_ctx.player, a_ctx.magic ? "any-source offensive magic" : "any-source bash");
        return Hub::GetStacks(a_ctx.player, g_cinderEdgeAV) > before;
    }
}
