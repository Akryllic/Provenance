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

    constexpr std::int32_t ARGONIAN_MAX_STACKS = 4;
    constexpr float ARGONIAN_CRISIS_HEALTH = 0.30f;

    // 90 degrees or more off the target's front counts as a flank, so either side and behind work
    constexpr float FLANK_ANGLE_DEG = 90.0f;

    // One hit or multi-effect poison shouldn't give two stacks or spend itself the instant it hits four
    constexpr float SURGE_DEDUP_GAP = 0.25f;

    constexpr float POTION_HEAL_PCT = 0.10f;
    constexpr float POTION_HEAL_MIN = 15.0f;
    constexpr float POTION_HEAL_MAX = 45.0f;
    constexpr float VENOM_SHRED_PCT = 0.30f;
    constexpr float VENOM_SHRED_FLOOR = 30.0f;
    constexpr float VENOM_SHRED_MIN_POST_AR = -50.0f;

    constexpr const char* CRISIS_MESSAGE = "The Hist purges your blood!";
    constexpr const char* CORROSIVE_MESSAGE = "Corrosive Venom coats your foe!";

    struct Forms
    {
        RE::BGSPerk* perk{ nullptr };
        RE::SpellItem* potionHeal{ nullptr };
        RE::SpellItem* corrosiveVenom{ nullptr };
        RE::SpellItem* corrosiveVenomArmor{ nullptr };
        RE::SpellItem* crisisPurge{ nullptr };
        RE::BGSKeyword* vendorItemPotion{ nullptr };
        RE::BGSKeyword* magicAlchHarmful{ nullptr };
    };

    Forms g_forms;

    RE::ActorValue g_histSapAV{ RE::ActorValue::kNone };

    bool g_crisisUsedThisFight{ false };
    RE::SpellItem* g_armedSpell{ nullptr };
    bool g_castingOwnSpell{ false };
    std::chrono::steady_clock::time_point g_lastSurgeGain{};
    std::chrono::steady_clock::time_point g_reachedMaxAt{};

    struct OwnCastGuard
    {
        OwnCastGuard() { g_castingOwnSpell = true; }
        ~OwnCastGuard() { g_castingOwnSpell = false; }
    };

    [[nodiscard]] bool IsOwnSpell(const RE::SpellItem* a_spell)
    {
        return a_spell && (a_spell == g_forms.potionHeal || a_spell == g_forms.corrosiveVenom ||
                           a_spell == g_forms.corrosiveVenomArmor || a_spell == g_forms.crisisPurge);
    }

    [[nodiscard]] float SafeMaxPool(RE::Actor* a_actor, RE::ActorValue a_av)
    {
        const float raw = a_actor ? a_actor->GetActorValueMax(a_av) : 0.0f;
        return std::isfinite(raw) ? std::max(0.0f, raw) : 0.0f;
    }

    // Reads the live peak magnitude of our own timed shred before dispelling it so refreshes do not compound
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

    [[nodiscard]] bool SpellHasEffect(const RE::SpellItem* a_spell, const RE::EffectSetting* a_effect)
    {
        if (!a_spell || !a_effect) return false;
        for (const auto* item : a_spell->effects) {
            if (item && item->baseEffect == a_effect) {
                return true;
            }
        }
        return false;
    }

    [[nodiscard]] bool IsHistSapSpell(const RE::SpellItem* a_spell)
    {
        if (!a_spell || a_spell->GetSpellType() != RE::MagicSystem::SpellType::kSpell) {
            return false;
        }
        if (a_spell->GetAssociatedSkill() == RE::ActorValue::kRestoration) {
            return true;
        }
        for (const auto* effect : a_spell->effects) {
            const auto* base = effect ? effect->baseEffect : nullptr;
            if (!base) continue;
            if (base->data.associatedSkill == RE::ActorValue::kRestoration ||
                base->data.resistVariable == RE::ActorValue::kPoisonResist ||
                base->data.resistVariable == RE::ActorValue::kResistDisease) {
                return true;
            }
        }
        return false;
    }

    [[nodiscard]] bool IsWeaponPoisoned(RE::Actor* a_actor, RE::TESObjectWEAP* a_weapon)
    {
        if (!a_actor || !a_weapon) return false;
        for (const bool leftHand : { false, true }) {
            const auto* entry = a_actor->GetEquippedEntryData(leftHand);
            if (entry && entry->object == a_weapon && entry->IsPoisoned()) {
                return true;
            }
        }
        return false;
    }

    void BuildHistSap(RE::Actor* a_argonian, const char* a_why)
    {
        if (g_histSapAV == RE::ActorValue::kNone) return;

        const auto now = std::chrono::steady_clock::now();
        const float since = std::chrono::duration<float>(now - g_lastSurgeGain).count();
        if (since < SURGE_DEDUP_GAP) {
            logger::debug("stack: Hist-Sap Surge ignored ({}), {:.3f}s after the last gain", a_why, since);
            return;
        }
        g_lastSurgeGain = now;

        const auto before = Hub::GetStacks(a_argonian, g_histSapAV);
        Hub::BumpStacks(a_argonian, g_histSapAV, ARGONIAN_MAX_STACKS, "Hist-Sap Surge", a_why);
        if (before < ARGONIAN_MAX_STACKS && Hub::GetStacks(a_argonian, g_histSapAV) >= ARGONIAN_MAX_STACKS) {
            g_reachedMaxAt = now;
        }
    }

    void SpendCorrosiveVenom(RE::Actor* a_argonian, RE::Actor* a_victim, const char* a_why)
    {
        if (!g_forms.corrosiveVenom || !a_argonian || !a_victim || Hub::IsBrawlActive(a_argonian, a_victim)) return;

        g_armedSpell = nullptr;
        // Reset the gain timer here, or the poison effect from this same swing bounces stacks straight back to 1
        g_lastSurgeGain = std::chrono::steady_clock::now();
        Hub::SetStacks(a_argonian, g_histSapAV, 0, ARGONIAN_MAX_STACKS, "Hist-Sap Surge", a_why);
        float shred = 0.0f;
        {
            OwnCastGuard guard;
            auto* victimOwner = a_victim->AsActorValueOwner();
            const float rawAR = victimOwner ? victimOwner->GetActorValue(RE::ActorValue::kDamageResist) : 0.0f;
            const float curAR = std::isfinite(rawAR) ? rawAR : 0.0f;
            const float targetAR = curAR + ActiveOwnPeakMagnitude(a_victim, g_forms.corrosiveVenomArmor);
            Hub::DispelEffectsFrom(a_victim, g_forms.corrosiveVenom);
            Hub::DispelEffectsFrom(a_victim, g_forms.corrosiveVenomArmor);
            Hub::CastOn(g_forms.corrosiveVenom, a_argonian, a_victim);
            if (targetAR > 0.0f && g_forms.corrosiveVenomArmor) {
                const float rawShred = std::max(VENOM_SHRED_FLOOR, targetAR * VENOM_SHRED_PCT);
                shred = std::min(rawShred, std::max(0.0f, targetAR - VENOM_SHRED_MIN_POST_AR));
                if (shred > 0.0f) {
                    Hub::CastOnWithMagnitude(g_forms.corrosiveVenomArmor, a_argonian, a_victim, shred);
                }
            }
        }
        TargetOverlay::Track(a_victim, TargetOverlay::Kind::kArgonianVenom, g_forms.corrosiveVenom, 6.0f);
        Vfx::PlayCorrosiveVenom(a_victim);
        Notify::Show(CORROSIVE_MESSAGE);
        logger::debug("power: Corrosive Venom (-{:.1f} AR) applied to \"{}\" via {}", shred, Hub::Who(a_victim), a_why);
    }

    // Dispel active poisons and diseases, and strip any contracted disease spells so they don't come back on reload
    std::size_t DispelPoisonsAndDiseases(RE::Actor* a_actor)
    {
        if (!a_actor) return 0;

        std::vector<RE::ActiveEffect*> doomed;
        std::vector<RE::SpellItem*> diseases;
        const auto addDisease = [&diseases](RE::MagicItem* a_magic) {
            auto* spell = a_magic ? a_magic->As<RE::SpellItem>() : nullptr;
            if (!spell || spell == g_forms.crisisPurge) return;
            if (spell->GetSpellType() != RE::MagicSystem::SpellType::kDisease) return;
            if (std::find(diseases.begin(), diseases.end(), spell) == diseases.end()) {
                diseases.push_back(spell);
            }
        };

        auto* magicTarget = a_actor->AsMagicTarget();
        if (auto* effects = magicTarget ? magicTarget->GetActiveEffectList() : nullptr) {
            for (auto* effect : *effects) {
                if (!effect || !effect->spell) continue;
                if (effect->spell == g_forms.crisisPurge) continue;
                if (effect->flags.any(RE::ActiveEffect::Flag::kDispelled)) continue;

                const auto type = effect->spell->GetSpellType();
                const bool isDisease = type == RE::MagicSystem::SpellType::kDisease;
                const bool isPoison = type == RE::MagicSystem::SpellType::kPoison || effect->spell->IsPoison();
                if (isDisease || isPoison) {
                    doomed.push_back(effect);
                    if (isDisease) {
                        addDisease(effect->spell);
                    }
                }
            }
        }

        // Contracted diseases also live in addedSpells, so clear them there too
        for (auto* spell : a_actor->GetActorRuntimeData().addedSpells) {
            addDisease(spell);
        }

        for (auto* effect : doomed) {
            effect->Dispel(true);
        }
        for (auto* spell : diseases) {
            a_actor->RemoveSpell(spell);
        }
        return doomed.size() + diseases.size();
    }

    // Once a fight below 30% health, checked from the tick and from hits taken
    void TryArgonianCrisis(RE::Actor* a_player)
    {
        if (g_crisisUsedThisFight || !g_forms.crisisPurge) return;
        if (Hub::GetActorValuePercentage(a_player, RE::ActorValue::kHealth) >= ARGONIAN_CRISIS_HEALTH) return;

        // Perk check last, this runs every frame of a fight
        if (!Hub::HasPerk(a_player, g_forms.perk)) return;

        g_crisisUsedThisFight = true;
        Hub::RecordCrisisSurge();
        Hub::WakeOutOfCombat();
        {
            OwnCastGuard guard;
            Hub::CastOn(g_forms.crisisPurge, a_player, a_player);
        }
        const auto dispelled = DispelPoisonsAndDiseases(a_player);
        Vfx::PlayHistCrisisPurge(a_player);
        Notify::Show(CRISIS_MESSAGE);
        logger::debug("power: Argonian crisis purge fired below {:.0f}% Health ({} extra effects dispelled)",
                      ARGONIAN_CRISIS_HEALTH * 100.0f, dispelled);
    }
}

namespace Racials::Argonian
{
    void LoadForms()
    {
        g_forms = {};
        g_forms.perk = Hub::Resolve<RE::BGSPerk>("Apo_Prov_Argonian_HistSapPerk", 0x902, Hub::AB_PLUGIN);
        g_forms.potionHeal = Hub::Resolve<RE::SpellItem>("Apo_Prov_Argonian_PotionHealSpell", 0x90A, Hub::AB_PLUGIN);
        g_forms.corrosiveVenom =
            Hub::Resolve<RE::SpellItem>("Apo_Prov_Argonian_CorrosiveVenomSpell", 0x90C, Hub::AB_PLUGIN);
        g_forms.corrosiveVenomArmor =
            Hub::Resolve<RE::SpellItem>("Apo_Prov_Argonian_CorrosiveVenomArmorSpell", 0x914, Hub::AB_PLUGIN);
        g_forms.crisisPurge = Hub::Resolve<RE::SpellItem>("Apo_Prov_Argonian_CrisisPurgeSpell", 0x910, Hub::AB_PLUGIN);
        g_forms.vendorItemPotion = Hub::Resolve<RE::BGSKeyword>("VendorItemPotion", 0x8CDEC, Hub::SKYRIM_ESM);
        g_forms.magicAlchHarmful = Hub::Resolve<RE::BGSKeyword>("MagicAlchHarmful", 0x42509, Hub::SKYRIM_ESM);
    }

    bool ResolveExtraValues(bool a_avgPresent)
    {
        g_histSapAV = RE::ActorValue::kNone;
        if (!a_avgPresent) return false;

        g_histSapAV = Hub::ResolveExtraValue("Apo_HistSapStacks");
        if (g_histSapAV == RE::ActorValue::kNone) {
            logger::error("Racials: AVG did not know Apo_HistSapStacks, Hist-Sap Surge is inert.");
            return false;
        }

        logger::info("Racials: Hist-Sap Surge resolved, av {}.", static_cast<int>(g_histSapAV));
        return true;
    }

    void OnGameLoaded()
    {
        g_crisisUsedThisFight = false;
        g_armedSpell = nullptr;
        g_castingOwnSpell = false;
        g_lastSurgeGain = {};
        g_reachedMaxAt = {};
    }

    bool HasRacialPerk(RE::Actor* a_actor)
    {
        return Hub::HasPerk(a_actor, g_forms.perk);
    }

    void OnCombatTick(RE::Actor* a_player)
    {
        TryArgonianCrisis(a_player);
    }

    void OnOutOfCombatTick(RE::Actor*, float a_peaceFor)
    {
        if (a_peaceFor >= Hub::FIGHT_REARM_DELAY && g_crisisUsedThisFight) {
            g_crisisUsedThisFight = false;
            logger::debug("power: Argonian crisis purge re-armed after {:.0f}s out of combat", a_peaceFor);
        }
    }

    bool HasDecayingStacks(RE::Actor* a_player)
    {
        return Hub::GetStacks(a_player, g_histSapAV) > 0;
    }

    void DecayStep(RE::Actor* a_player)
    {
        const auto stacks = Hub::GetStacks(a_player, g_histSapAV);
        if (stacks > 0) {
            Hub::SetStacks(a_player, g_histSapAV, stacks - 1, ARGONIAN_MAX_STACKS, "Hist-Sap Surge",
                           "cooling out of combat", false);
            if (stacks - 1 < ARGONIAN_MAX_STACKS) {
                g_armedSpell = nullptr;
            }
        }
    }

    void OnLeaveCombat(RE::Actor* a_actor)
    {
        if (a_actor == Hub::Player()) {
            g_armedSpell = nullptr;
        }
        Hub::SetStacks(a_actor, g_histSapAV, 0, ARGONIAN_MAX_STACKS, "Hist-Sap Surge", "left combat", false);
    }

    void OnHitDealt(const Internal::HitContext& a_hit)
    {
        if (g_castingOwnSpell || !a_hit.byPlayer || !a_hit.liveVictim) return;
        if (!Hub::HasPerk(a_hit.aggressor, g_forms.perk)) return;

        // Read before the bump, so the hit that reaches four stacks doesn't spend itself
        const auto stacksBefore = Hub::GetStacks(a_hit.aggressor, g_histSapAV);

        if (auto* spell = a_hit.source ? a_hit.source->As<RE::SpellItem>() : nullptr) {
            if (IsOwnSpell(spell) || !spell->IsHostile()) return;
            if (g_armedSpell == spell && stacksBefore >= ARGONIAN_MAX_STACKS) {
                SpendCorrosiveVenom(a_hit.aggressor, a_hit.victim, "spell hit at 4 stacks");
            }
            return;
        }

        const float sinceReachedMax =
            std::chrono::duration<float>(std::chrono::steady_clock::now() - g_reachedMaxAt).count();
        if ((a_hit.powerAttack || a_hit.bashed) && (a_hit.meleeWeaponHit || a_hit.bashed) &&
            stacksBefore >= ARGONIAN_MAX_STACKS && sinceReachedMax >= SURGE_DEDUP_GAP) {
            SpendCorrosiveVenom(a_hit.aggressor, a_hit.victim,
                                a_hit.powerAttack ? (a_hit.bashed ? "power bash at 4 stacks" : "power attack at 4 stacks")
                                                  : "bash at 4 stacks");
            return;
        }

        if (IsWeaponPoisoned(a_hit.aggressor, a_hit.weapon)) {
            BuildHistSap(a_hit.aggressor, "poisoned weapon hit");
            return;
        }

        if (a_hit.meleeWeaponHit || a_hit.bashed || a_hit.bowHit) {
            // Heading angle from the target's facing direction (CommonLibSSE-NG/include/RE/T/TESObjectREFR.h:403, CommonLibSSE-NG/src/RE/T/TESObjectREFR.cpp:398-412)
            const float angle = a_hit.victim->GetHeadingAngle(a_hit.aggressor->GetPosition(), true);
            if (angle >= FLANK_ANGLE_DEG) {
                BuildHistSap(a_hit.aggressor, "flanking hit");
            }
        }
    }

    void OnHitTaken(const Internal::IncomingHitContext& a_hit)
    {
        if (a_hit.isPlayer && a_hit.victim && a_hit.victim->IsInCombat()) {
            TryArgonianCrisis(a_hit.victim);
        }
    }

    void OnEquip(const Internal::EquipContext& a_equip)
    {
        if (!a_equip.isPlayer || !a_equip.equipped || !a_equip.base) return;

        auto* potion = a_equip.base->As<RE::AlchemyItem>();
        if (!potion || potion->IsFood() || potion->IsPoison()) return;
        if (!g_forms.vendorItemPotion || !potion->HasKeyword(g_forms.vendorItemPotion)) return;
        if (!g_forms.potionHeal || !Hub::HasPerk(a_equip.actor, g_forms.perk)) return;

        const float heal =
            std::clamp(SafeMaxPool(a_equip.actor, RE::ActorValue::kHealth) * POTION_HEAL_PCT, POTION_HEAL_MIN,
                       POTION_HEAL_MAX);
        {
            OwnCastGuard guard;
            Hub::CastOnWithMagnitude(g_forms.potionHeal, a_equip.actor, a_equip.actor, heal);
        }
        logger::debug("power: Hist potion heal (+{:.1f} Health) on \"{}\"", heal, potion->GetName());
    }

    void OnSpellCast(const Internal::SpellCastContext& a_cast)
    {
        if (g_castingOwnSpell || !a_cast.isPlayer || !a_cast.spell) return;
        if (IsOwnSpell(a_cast.spell)) return;
        if (!Hub::HasPerk(a_cast.caster, g_forms.perk)) return;

        // Only arm a hostile spell if you're already at four stacks when you cast it
        const auto stacksBefore = Hub::GetStacks(a_cast.caster, g_histSapAV);
        if (a_cast.spell->GetSpellType() == RE::MagicSystem::SpellType::kSpell) {
            g_armedSpell = (stacksBefore >= ARGONIAN_MAX_STACKS && a_cast.spell->IsHostile()) ? a_cast.spell : nullptr;
        }

        if (IsHistSapSpell(a_cast.spell)) {
            BuildHistSap(a_cast.caster, "Restoration, Poison, or Disease cast");
        }
    }

    void OnMagicEffectApply(const Internal::MagicEffectApplyContext& a_apply)
    {
        if (g_castingOwnSpell || !a_apply.casterIsPlayer || !a_apply.liveVictim || !a_apply.effect) return;
        if (!Hub::HasPerk(a_apply.caster, g_forms.perk)) return;

        const auto stacks = Hub::GetStacks(a_apply.caster, g_histSapAV);
        if (g_armedSpell && stacks >= ARGONIAN_MAX_STACKS && a_apply.effect->IsHostile() &&
            SpellHasEffect(g_armedSpell, a_apply.effect)) {
            SpendCorrosiveVenom(a_apply.caster, a_apply.target, "hostile spell effect at 4 stacks");
            return;
        }

        // Single-dose weapon poisons can clear ExtraPoison before TESHitEvent fires, so catch the poison effect landing here too
        if (g_forms.magicAlchHarmful && a_apply.effect->HasKeyword(g_forms.magicAlchHarmful)) {
            BuildHistSap(a_apply.caster, "poison effect landed");
        }
    }

    bool ReadHud(RE::Actor* a_player, Hud::Reading& a_out)
    {
        if (g_histSapAV == RE::ActorValue::kNone || !Hub::HasPerk(a_player, g_forms.perk)) {
            return false;
        }
        a_out.counter = Hud::Counter::kHistSap;
        a_out.value = Hub::GetStacks(a_player, g_histSapAV);
        a_out.max = ARGONIAN_MAX_STACKS;
        a_out.notch = 0;
        a_out.lit = a_out.value >= a_out.max;

        const auto crisis = Hub::ActiveEffectTiming(a_player, g_forms.crisisPurge);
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
        a_out.histSapReady = Hub::IsAvgInstalled() && g_histSapAV != RE::ActorValue::kNone;
        a_out.histSapStacks = Hub::GetStacks(a_player, g_histSapAV);
        a_out.histSapCrisisUsedThisFight = g_crisisUsedThisFight;
        a_out.histSapCrisisActive = Hub::HasActiveEffectFrom(a_player, g_forms.crisisPurge);
    }

    void DebugSetStacks(std::int32_t a_value)
    {
        g_armedSpell = nullptr;
        Hub::SetStacks(Hub::Player(), g_histSapAV, a_value, ARGONIAN_MAX_STACKS, "Hist-Sap Surge",
                       "set from the Debug page");
    }

    bool AddMomentum(RE::Actor* a_player, std::int32_t a_stacks)
    {
        if (g_histSapAV == RE::ActorValue::kNone || !Hub::HasPerk(a_player, g_forms.perk)) return false;
        const auto cur = Hub::GetStacks(a_player, g_histSapAV);
        Hub::SetStacks(a_player, g_histSapAV, cur + a_stacks, ARGONIAN_MAX_STACKS, "Hist-Sap Surge", "external API");
        return true;
    }

    // Corrosive Venom spends first in OnHitDealt and OnMagicEffectApply, so at four stacks this adds nothing
    bool OnAnySource(const Internal::AnySourceContext& a_ctx)
    {
        if (g_castingOwnSpell || g_histSapAV == RE::ActorValue::kNone || !Hub::HasPerk(a_ctx.player, g_forms.perk)) {
            return false;
        }
        if (a_ctx.magic) {
            // Restoration, Poison and Disease casts already built their stack when cast
            const auto* spell = a_ctx.magicItem ? a_ctx.magicItem->As<RE::SpellItem>() : nullptr;
            if (spell && IsHistSapSpell(spell)) return false;
            if (a_ctx.effect && (a_ctx.effect->data.associatedSkill == RE::ActorValue::kRestoration ||
                                 a_ctx.effect->data.resistVariable == RE::ActorValue::kPoisonResist ||
                                 a_ctx.effect->data.resistVariable == RE::ActorValue::kResistDisease)) {
                return false;
            }
        }
        const auto before = Hub::GetStacks(a_ctx.player, g_histSapAV);
        if (before >= ARGONIAN_MAX_STACKS) return false;
        BuildHistSap(a_ctx.player, a_ctx.magic ? "any-source offensive magic" : "any-source hit");
        return Hub::GetStacks(a_ctx.player, g_histSapAV) > before;
    }
}
