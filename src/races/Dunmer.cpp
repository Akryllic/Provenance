#include "PCH.h"
#include "RacialsInternal.h"

#include <algorithm>
#include <array>
#include <chrono>

#include "Menu.h"
#include "Notify.h"
#include "TargetOverlay.h"

namespace
{
    namespace Hub = Racials::Internal;

    constexpr std::int32_t DUNMER_MAX_STACKS = 3;
    constexpr std::int32_t PYRE_MAX_TIER = 3;

    // A wide swing hitting two enemies is still one swing
    constexpr float CINDER_DEDUP_GAP = 0.25f;

    // Leave the carry marker up for a moment after the first hit so AoE fire spells boost every target they catch
    constexpr float CARRY_HIT_LINGER = 0.15f;
    constexpr float CARRY_PROJECTILE_TIMEOUT = 3.0f;

    constexpr const char* ASH_BRAND_MESSAGE = "Ash-Brand ignited.";
    constexpr const char* PYRE_IGNITED_MESSAGE = "Veloth's Pyre answers.";
    constexpr const char* PYRE_RENEWED_MESSAGE = "The Prophet's flame rises.";

    struct Forms
    {
        RE::BGSPerk* perk{ nullptr };
        RE::BGSKeyword* magicDamageFire{ nullptr };

        RE::SpellItem* ashBrandBuffSpell{ nullptr };
        std::array<RE::SpellItem*, DUNMER_MAX_STACKS> ashBrandHitSpells{};
        std::array<RE::SpellItem*, PYRE_MAX_TIER> pyreSpells{};
        std::array<RE::SpellItem*, DUNMER_MAX_STACKS> carrySpells{};
    };

    Forms g_forms;

    RE::ActorValue g_cinderEdgeAV{ RE::ActorValue::kNone };

    bool g_castingOwnSpell{ false };
    bool g_checkOrphanedBuffs{ false };
    std::chrono::steady_clock::time_point g_lastGain{};

    std::int32_t g_ashBrandTier{ 0 };
    bool g_pyreUsedThisFight{ false };
    std::int32_t g_pyreTier{ 0 };

    RE::MagicItem* g_carryMagic{ nullptr };
    float g_carryElapsed{ 0.0f };
    bool g_carryHitReceived{ false };
    float g_carryHitElapsed{ 0.0f };

    struct OwnCastGuard
    {
        bool prev{ false };
        OwnCastGuard() : prev(g_castingOwnSpell) { g_castingOwnSpell = true; }
        ~OwnCastGuard() { g_castingOwnSpell = prev; }
    };

    [[nodiscard]] bool IsOwnMagic(const RE::MagicItem* a_magic)
    {
        if (!a_magic) return false;
        if (a_magic == g_forms.ashBrandBuffSpell) return true;
        for (const auto* s : g_forms.ashBrandHitSpells) {
            if (a_magic == s) return true;
        }
        for (const auto* s : g_forms.pyreSpells) {
            if (a_magic == s) return true;
        }
        for (const auto* s : g_forms.carrySpells) {
            if (a_magic == s) return true;
        }
        return false;
    }

    // Playable spells, scrolls and staves (Styyx1/StyyxUtils/include/st-magic.h:25-52), filtered to Destruction Fire or Illusion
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

    [[nodiscard]] RE::SpellItem* PyreSpellForTier(std::int32_t a_tier)
    {
        if (a_tier < 1 || a_tier > PYRE_MAX_TIER) return nullptr;
        return g_forms.pyreSpells[static_cast<std::size_t>(a_tier - 1)];
    }

    [[nodiscard]] std::int32_t ActivePyreTier(RE::Actor* a_player)
    {
        if (!a_player) return 0;
        for (std::int32_t tier = PYRE_MAX_TIER; tier >= 1; --tier) {
            if (auto* spell = PyreSpellForTier(tier); spell && Hub::HasActiveEffectFrom(a_player, spell)) {
                return tier;
            }
        }
        return 0;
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
            OwnCastGuard guard;
            Hub::CastOn(g_forms.ashBrandBuffSpell, a_dunmer, a_dunmer);
            Hub::MarkHudDirty();
        }

        Notify::Show(ASH_BRAND_MESSAGE);
        logger::debug("power: Ash-Brand tier {} ignited for 5s from {} Cinder-Edge stack(s)", tier, a_stacks);
    }

    void TryAshBrandHit(RE::Actor* a_dunmer, RE::Actor* a_victim)
    {
        if (g_ashBrandTier <= 0 || !g_forms.ashBrandBuffSpell) return;
        if (!Hub::HasActiveEffectFrom(a_dunmer, g_forms.ashBrandBuffSpell)) {
            g_ashBrandTier = 0;
            return;
        }

        const std::size_t idx =
            static_cast<std::size_t>(std::clamp(g_ashBrandTier, 1, DUNMER_MAX_STACKS) - 1);
        auto* hitSpell = g_forms.ashBrandHitSpells[idx];
        if (!hitSpell) return;

        // Strip any other Ash-Brand tier off the target first, or two tiers stack their resistance debuffs
        for (std::size_t i = 0; i < g_forms.ashBrandHitSpells.size(); ++i) {
            if (i != idx && g_forms.ashBrandHitSpells[i] &&
                Hub::HasActiveEffectFrom(a_victim, g_forms.ashBrandHitSpells[i])) {
                Hub::DispelEffectsFrom(a_victim, g_forms.ashBrandHitSpells[i]);
            }
        }

        OwnCastGuard guard;
        Hub::CastOn(hitSpell, a_dunmer, a_victim);
        TargetOverlay::Track(a_victim, TargetOverlay::Kind::kDunmerAshBrand, hitSpell, 5.0f,
                             static_cast<std::uint8_t>(std::clamp(g_ashBrandTier, 1, DUNMER_MAX_STACKS)));
        logger::debug("power: Ash-Brand tier {} seared {}", g_ashBrandTier, Hub::Who(a_victim));
    }

    // Fires on its own once per fight when the Dunmer drops below PyreHealth%
    void TryVelothsPyre(RE::Actor* a_player)
    {
        if (g_pyreUsedThisFight || !g_forms.pyreSpells[0]) return;
        const float threshold = Menu::PyreHealthThreshold();
        if (threshold <= 0.0f) return;
        if (Hub::GetActorValuePercentage(a_player, RE::ActorValue::kHealth) >= threshold) return;

        // Perk check last, this runs every frame of a fight
        if (!Hub::HasPerk(a_player, g_forms.perk)) return;

        g_pyreUsedThisFight = true;
        Hub::WakeOutOfCombat();
        g_pyreTier = 1;
        {
            OwnCastGuard guard;
            Hub::CastOn(g_forms.pyreSpells[0], a_player, a_player);
        }
        Notify::Show(PYRE_IGNITED_MESSAGE);
        logger::debug("power: Veloth's Pyre answered, health below {:.0f}%", threshold * 100.0f);
    }
}

namespace Racials::Dunmer
{
    void LoadForms()
    {
        g_forms = {};
        g_forms.perk = Hub::Resolve<RE::BGSPerk>("Apo_Prov_Dunmer_FlamePerk", 0xA02, Hub::AB_PLUGIN);
        g_forms.magicDamageFire = Hub::Resolve<RE::BGSKeyword>("MagicDamageFire", 0x1CEAD, Hub::SKYRIM_ESM);

        g_forms.ashBrandBuffSpell =
            Hub::Resolve<RE::SpellItem>("Apo_Prov_Dunmer_AshBrandBuffSpell", 0xA04, Hub::AB_PLUGIN);
        g_forms.ashBrandHitSpells[0] =
            Hub::Resolve<RE::SpellItem>("Apo_Prov_Dunmer_AshBrandHitSpell1", 0xA06, Hub::AB_PLUGIN);
        g_forms.ashBrandHitSpells[1] =
            Hub::Resolve<RE::SpellItem>("Apo_Prov_Dunmer_AshBrandHitSpell2", 0xA07, Hub::AB_PLUGIN);
        g_forms.ashBrandHitSpells[2] =
            Hub::Resolve<RE::SpellItem>("Apo_Prov_Dunmer_AshBrandHitSpell3", 0xA08, Hub::AB_PLUGIN);

        g_forms.pyreSpells[0] = Hub::Resolve<RE::SpellItem>("Apo_Prov_Dunmer_PyreSpell1", 0xA0C, Hub::AB_PLUGIN);
        g_forms.pyreSpells[1] = Hub::Resolve<RE::SpellItem>("Apo_Prov_Dunmer_PyreSpell2", 0xA0D, Hub::AB_PLUGIN);
        g_forms.pyreSpells[2] = Hub::Resolve<RE::SpellItem>("Apo_Prov_Dunmer_PyreSpell3", 0xA0E, Hub::AB_PLUGIN);

        g_forms.carrySpells[0] =
            Hub::Resolve<RE::SpellItem>("Apo_Prov_Dunmer_CinderCarrySpell1", 0xA17, Hub::AB_PLUGIN);
        g_forms.carrySpells[1] =
            Hub::Resolve<RE::SpellItem>("Apo_Prov_Dunmer_CinderCarrySpell2", 0xA19, Hub::AB_PLUGIN);
        g_forms.carrySpells[2] =
            Hub::Resolve<RE::SpellItem>("Apo_Prov_Dunmer_CinderCarrySpell3", 0xA1B, Hub::AB_PLUGIN);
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

    void OnGameLoaded()
    {
        g_castingOwnSpell = false;
        g_checkOrphanedBuffs = true;
        g_lastGain = {};
        g_ashBrandTier = 0;
        g_pyreUsedThisFight = false;
        g_pyreTier = 0;
        g_carryMagic = nullptr;
        g_carryElapsed = 0.0f;
        g_carryHitReceived = false;
        g_carryHitElapsed = 0.0f;

        if (auto* player = Hub::Player()) {
            ClearAshBrand(player, "loaded game");
            ClearCarry(player, "loaded game");
            g_pyreTier = ActivePyreTier(player);
            if (g_pyreTier > 0) {
                g_pyreUsedThisFight = true;
                Hub::WakeOutOfCombat();
            }
        }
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
            const auto livePyre = ActivePyreTier(a_player);
            if (livePyre > 0) {
                g_pyreTier = livePyre;
                g_pyreUsedThisFight = true;
                Hub::WakeOutOfCombat();
            }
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

    void OnCombatTick(RE::Actor* a_player)
    {
        TryVelothsPyre(a_player);
    }

    void OnOutOfCombatTick(RE::Actor*, float a_peaceFor)
    {
        if (a_peaceFor >= Hub::FIGHT_REARM_DELAY && g_pyreUsedThisFight) {
            g_pyreUsedThisFight = false;
            g_pyreTier = 0;
            logger::debug("power: Veloth's Pyre re-armed after {:.0f}s out of combat", a_peaceFor);
        }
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
                           "cooling out of combat");
        }
    }

    void OnLeaveCombat(RE::Actor* a_actor)
    {
        Hub::SetStacks(a_actor, g_cinderEdgeAV, 0, DUNMER_MAX_STACKS, "Cinder-Edge", "left combat");
    }

    void OnHitDealt(const Internal::HitContext& a_hit)
    {
        if (g_castingOwnSpell || !a_hit.byPlayer || !a_hit.liveVictim) return;
        if (g_carryMagic && !g_carryHitReceived && Hub::MagicMatchesHitSource(g_carryMagic, a_hit.source)) {
            g_carryHitReceived = true;
            g_carryHitElapsed = 0.0f;
        }
        if (a_hit.bashed || !IsRightHandBlade(a_hit.aggressor, a_hit.weapon)) return;
        if (!Hub::HasPerk(a_hit.aggressor, g_forms.perk)) return;

        TryAshBrandHit(a_hit.aggressor, a_hit.victim);
        BuildCinderEdge(a_hit.aggressor, "right-hand blade hit");
    }

    void OnHitTaken(const Internal::IncomingHitContext& a_hit)
    {
        if (a_hit.isPlayer && a_hit.victim && a_hit.victim->IsInCombat()) {
            TryVelothsPyre(a_hit.victim);
        }
    }

    void OnPlayerKill(RE::Actor* a_player)
    {
        if (!a_player || !Hub::HasPerk(a_player, g_forms.perk)) return;

        const std::int32_t currentTier = ActivePyreTier(a_player);
        if (currentTier <= 0) return;

        Hub::TriggerOnryoDread(a_player);

        auto* current = PyreSpellForTier(currentTier);
        const std::int32_t nextTier = std::min(currentTier + 1, PYRE_MAX_TIER);
        auto* next = PyreSpellForTier(nextTier);
        if (!current || !next) return;

        // The running tier goes first so its cloak cannot burn alongside the new one
        Hub::DispelEffectsFrom(a_player, current);
        g_pyreTier = nextTier;
        {
            OwnCastGuard guard;
            Hub::CastOn(next, a_player, a_player);
        }
        Hub::MarkHudDirty();
        Notify::Show(PYRE_RENEWED_MESSAGE);
        logger::debug("power: Veloth's Pyre fed by a kill, now tier {} of {}", g_pyreTier, PYRE_MAX_TIER);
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
        if (stacks <= 0) return;

        IgniteAshBrand(a_cast.caster, stacks, a_cast.magic);
    }

    void OnMagicEffectApply(const Internal::MagicEffectApplyContext& a_apply)
    {
        if (g_castingOwnSpell || !a_apply.casterIsPlayer || !a_apply.effect) return;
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

        const std::int32_t pyreTier = ActivePyreTier(a_player);
        if (pyreTier > 0) {
            const float pyreRem = Hub::ActiveEffectRemainingFraction(a_player, PyreSpellForTier(pyreTier));
            a_out.crisis = true;
            a_out.lit = true;
            a_out.ticking = pyreRem >= 0.0f;
            a_out.timerFrac = pyreRem >= 0.0f ? pyreRem : 1.0f;
            return true;
        }

        const float ashRem = Hub::ActiveEffectRemainingFraction(a_player, g_forms.ashBrandBuffSpell);
        if (ashRem >= 0.0f && g_ashBrandTier > 0) {
            a_out.lit = true;
            a_out.ticking = true;
            a_out.timerFrac = ashRem;
            return true;
        }

        a_out.lit = a_out.value >= a_out.max;
        return true;
    }

    void FillSnapshot(RE::Actor* a_player, Snapshot& a_out)
    {
        const std::int32_t livePyre = ActivePyreTier(a_player);
        const bool ashActive = g_ashBrandTier > 0 && Hub::HasActiveEffectFrom(a_player, g_forms.ashBrandBuffSpell);
        a_out.cinderEdgeReady = Hub::IsAvgInstalled() && g_cinderEdgeAV != RE::ActorValue::kNone;
        a_out.cinderEdgeStacks = Hub::GetStacks(a_player, g_cinderEdgeAV);
        a_out.ashBrandActive = ashActive;
        a_out.ashBrandTier = ashActive ? g_ashBrandTier : 0;
        a_out.pyreActive = livePyre > 0;
        a_out.pyreTier = livePyre > 0 ? livePyre : g_pyreTier;
        a_out.pyreUsedThisFight = g_pyreUsedThisFight;
    }

    void DebugSetStacks(std::int32_t a_value)
    {
        if (auto* player = Hub::Player()) {
            ClearCarry(player, "debug stack override");
            Hub::SetStacks(player, g_cinderEdgeAV, a_value, DUNMER_MAX_STACKS, "Cinder-Edge",
                           "set from the Debug page");
        }
    }
}
