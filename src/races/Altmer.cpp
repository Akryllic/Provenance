#include "PCH.h"
#include "RacialsInternal.h"

#include <algorithm>
#include <chrono>
#include <cmath>

#include "Notify.h"
#include "Vfx.h"

namespace
{
    namespace Hub = Racials::Internal;

    constexpr std::int32_t ALTMER_MAX_STACKS = 5;
    constexpr float RESONANCE_REFUND_MIN_MAGICKA = 0.25f;
    constexpr float REFUND_MAGICKA_PCT = 0.15f;
    constexpr float REFUND_MAGICKA_MIN = 35.0f;
    constexpr float REFUND_MAGICKA_MAX = 90.0f;

    // Dual casting can fire both hands at once, and the fifth cast shouldn't spend itself
    constexpr float RESONANCE_DEDUP_GAP = 0.25f;

    // Wait a split second after the first hit lands so AoE spells buff everyone in the blast before the marker drops
    constexpr float CONVERGENCE_HIT_LINGER = 0.15f;
    constexpr float CONVERGENCE_PROJECTILE_TIMEOUT = 3.0f;
    constexpr float ARMED_CHECK_INTERVAL = 0.5f;

    // How recent an effect apply has to be to count as landing during the cast itself
    constexpr float SYNC_APPLY_WINDOW = 0.05f;

    constexpr const char* CONVERGENCE_MESSAGE = "Aetherial Convergence!";

    struct Forms
    {
        RE::BGSPerk* perk{ nullptr };
        RE::SpellItem* altmerAb{ nullptr };
        RE::SpellItem* convergenceSpell{ nullptr };
        RE::SpellItem* refundSpell{ nullptr };
        RE::TESGlobal* poeBloodRitual{ nullptr };
    };

    Forms g_forms;

    RE::ActorValue g_resonanceAV{ RE::ActorValue::kNone };

    bool g_castingOwnSpell{ false };
    bool g_checkOrphanedConvergence{ false };
    bool g_pendingRaceAbilityRefresh{ false };
    std::chrono::steady_clock::time_point g_lastGain{};
    std::chrono::steady_clock::time_point g_reachedMaxAt{};

    RE::MagicItem* g_convergedMagic{ nullptr };
    bool g_armedForNextCast{ false };
    float g_convergenceElapsed{ 0.0f };
    bool g_convergenceHitReceived{ false };
    float g_convergenceHitElapsed{ 0.0f };
    float g_armedCheckAccum{ 0.0f };

    const RE::EffectSetting* g_lastAppliedEffect{ nullptr };
    std::chrono::steady_clock::time_point g_lastAppliedAt{};

    // FinishCastImpl clears dual-cast state before SpellCast fires, so CheckCast latches the active player dual-cast spell
    RE::MagicItem* g_latchedDualCastSpell{ nullptr };

    struct OwnCastGuard
    {
        OwnCastGuard() { g_castingOwnSpell = true; }
        ~OwnCastGuard() { g_castingOwnSpell = false; }
    };

    [[nodiscard]] bool IsOwnMagic(const RE::MagicItem* a_magic)
    {
        return a_magic &&
               (a_magic == g_forms.altmerAb || a_magic == g_forms.convergenceSpell || a_magic == g_forms.refundSpell);
    }

    [[nodiscard]] bool IsMagicSchool(RE::ActorValue a_av)
    {
        return a_av == RE::ActorValue::kAlteration || a_av == RE::ActorValue::kConjuration ||
               a_av == RE::ActorValue::kDestruction || a_av == RE::ActorValue::kIllusion ||
               a_av == RE::ActorValue::kRestoration;
    }

    // Playable spells, scrolls and staves in the five magic schools (CommonLibSSE-NG/include/RE/M/MagicSystem.h:65-85, CommonLibSSE-NG/include/RE/M/MagicItem.h:84,103,133)
    [[nodiscard]] bool IsResonanceCast(const RE::MagicItem* a_magic)
    {
        if (!a_magic) return false;
        const auto type = a_magic->GetSpellType();
        if (type != RE::MagicSystem::SpellType::kSpell && type != RE::MagicSystem::SpellType::kScroll &&
            type != RE::MagicSystem::SpellType::kStaffEnchantment) {
            return false;
        }
        if (IsMagicSchool(a_magic->GetAssociatedSkill())) {
            return true;
        }
        for (const auto* effect : a_magic->effects) {
            const auto* base = effect ? effect->baseEffect : nullptr;
            if (base && IsMagicSchool(base->data.associatedSkill)) {
                return true;
            }
        }
        return false;
    }

    // Check the hand casters' kDualCasting flag directly rather than HighProcessData::isDualCasting, which DualCastingFix leaves set across single-hand casts (ersh1/OpenAnimationReplacer/src/Conditions.cpp:4868-4869)
    [[nodiscard]] bool HasLiveDualCast(RE::Actor* a_actor, const RE::MagicItem* a_magic)
    {
        if (!a_actor || !a_magic) return false;
        for (const auto src : { RE::MagicSystem::CastingSource::kLeftHand, RE::MagicSystem::CastingSource::kRightHand }) {
            if (auto* caster = a_actor->GetMagicCaster(src);
                caster && caster->GetIsDualCasting() && caster->currentSpell == a_magic) {
                return true;
            }
        }
        return false;
    }

    [[nodiscard]] bool ConsumeDualCast(RE::Actor* a_caster, const RE::MagicItem* a_magic)
    {
        if (!a_magic || a_magic->GetSpellType() != RE::MagicSystem::SpellType::kSpell) {
            return false;
        }
        const bool live = HasLiveDualCast(a_caster, a_magic);
        const bool latched = g_latchedDualCastSpell == a_magic;
        if (latched) {
            g_latchedDualCastSpell = nullptr;
        }
        return live || latched;
    }

    void ClearConvergence(RE::Actor* a_player, const char* a_why)
    {
        const bool hadState =
            g_convergedMagic != nullptr || g_armedForNextCast || g_convergenceElapsed > 0.0f || g_convergenceHitReceived;
        g_convergedMagic = nullptr;
        g_armedForNextCast = false;
        g_convergenceElapsed = 0.0f;
        g_convergenceHitReceived = false;
        g_convergenceHitElapsed = 0.0f;
        g_armedCheckAccum = 0.0f;
        g_latchedDualCastSpell = nullptr;

        bool dispelled = false;
        if (a_player && g_forms.convergenceSpell && Hub::HasActiveEffectFrom(a_player, g_forms.convergenceSpell)) {
            Hub::DispelEffectsFrom(a_player, g_forms.convergenceSpell);
            dispelled = true;
            logger::debug("power: Aetherial Convergence marker dispelled ({})", a_why);
        } else if (hadState) {
            logger::debug("power: Aetherial Convergence state cleared ({})", a_why);
        }
        if (dispelled || hadState) {
            Hub::MarkHudDirty();
        }
    }

    void BuildResonance(RE::Actor* a_altmer, const char* a_why)
    {
        if (g_resonanceAV == RE::ActorValue::kNone) return;

        const auto now = std::chrono::steady_clock::now();
        const float since = std::chrono::duration<float>(now - g_lastGain).count();
        if (since < RESONANCE_DEDUP_GAP) {
            logger::debug("stack: Aetherial Resonance ignored ({}), {:.3f}s after the last gain", a_why, since);
            return;
        }
        g_lastGain = now;

        const auto before = Hub::GetStacks(a_altmer, g_resonanceAV);
        Hub::BumpStacks(a_altmer, g_resonanceAV, ALTMER_MAX_STACKS, "Aetherial Resonance", a_why);
        const auto after = Hub::GetStacks(a_altmer, g_resonanceAV);
        if (before < ALTMER_MAX_STACKS && after >= ALTMER_MAX_STACKS) {
            g_reachedMaxAt = now;
        }
    }

    void RefundMagickaIfAboveFloor(RE::Actor* a_altmer)
    {
        const float magickaPct = Hub::GetActorValuePercentage(a_altmer, RE::ActorValue::kMagicka);
        if (magickaPct > RESONANCE_REFUND_MIN_MAGICKA && g_forms.refundSpell) {
            const float rawMax = a_altmer->GetActorValueMax(RE::ActorValue::kMagicka);
            const float maxMag = std::isfinite(rawMax) ? std::max(0.0f, rawMax) : 0.0f;
            const float refund = std::clamp(maxMag * REFUND_MAGICKA_PCT, REFUND_MAGICKA_MIN, REFUND_MAGICKA_MAX);
            OwnCastGuard guard;
            Hub::CastOnWithMagnitude(g_forms.refundSpell, a_altmer, a_altmer, refund);
            logger::debug("power: Aetherial Convergence refunded {:.1f} Magicka at {:.0f}% Magicka", refund,
                          magickaPct * 100.0f);
        } else {
            logger::debug("power: Aetherial Convergence skipped Magicka refund at {:.0f}% Magicka", magickaPct * 100.0f);
        }
    }

    // Projectiles land after SpellCast, so self and touch spells finish right away while aimed casts hold the marker until impact
    void TriggerConvergence(RE::Actor* a_altmer, RE::MagicItem* a_magic, bool a_needCarryOver, bool a_armNextCast,
                            const char* a_why)
    {
        const auto now = std::chrono::steady_clock::now();
        g_lastGain = now;
        g_latchedDualCastSpell = nullptr;
        Hub::SetStacks(a_altmer, g_resonanceAV, 0, ALTMER_MAX_STACKS, "Aetherial Resonance", a_why);
        RefundMagickaIfAboveFloor(a_altmer);

        if (a_needCarryOver && g_forms.convergenceSpell) {
            {
                OwnCastGuard guard;
                Hub::CastOn(g_forms.convergenceSpell, a_altmer, a_altmer);
            }
            g_convergedMagic = a_magic;
            g_armedForNextCast = a_armNextCast;
            g_convergenceElapsed = 0.0f;
            g_convergenceHitReceived = false;
            g_convergenceHitElapsed = 0.0f;
            g_armedCheckAccum = 0.0f;
        } else {
            ClearConvergence(a_altmer, "applied synchronously");
        }

        Vfx::PlayAetherialConvergence(a_altmer);
        Notify::Show(CONVERGENCE_MESSAGE);
        logger::debug("power: Aetherial Convergence triggered via {} (carryOver={}, armNext={})", a_why, a_needCarryOver,
                      a_armNextCast);
    }

    [[nodiscard]] bool AppliedSynchronously(const RE::MagicItem* a_magic)
    {
        if (!a_magic) return false;
        const auto delivery = a_magic->GetDelivery();
        if (delivery == RE::MagicSystem::Delivery::kSelf || delivery == RE::MagicSystem::Delivery::kTouch) {
            return true;
        }
        // Aimed spells are still in the air when SpellCast runs, so an older hit from the same spell can't cancel the marker
        if (delivery == RE::MagicSystem::Delivery::kAimed) {
            return false;
        }
        if (!g_lastAppliedEffect) return false;
        const float since =
            std::chrono::duration<float>(std::chrono::steady_clock::now() - g_lastAppliedAt).count();
        return since <= SYNC_APPLY_WINDOW && Hub::MagicProducesEffect(a_magic, g_lastAppliedEffect);
    }
}

namespace Racials::Altmer
{
    void LoadForms()
    {
        g_forms = {};
        g_forms.perk = Hub::Resolve<RE::BGSPerk>("Apo_Prov_Altmer_ResonancePerk", 0x982, Hub::AB_PLUGIN);
        g_forms.altmerAb = Hub::Resolve<RE::SpellItem>("Apo_Prov_Altmer_Ab", 0x980, Hub::AB_PLUGIN);
        g_forms.convergenceSpell =
            Hub::Resolve<RE::SpellItem>("Apo_Prov_Altmer_ConvergenceSpell", 0x985, Hub::AB_PLUGIN);
        g_forms.refundSpell = Hub::Resolve<RE::SpellItem>("Apo_Prov_Altmer_RefundSpell", 0x987, Hub::AB_PLUGIN);

        // Optional, only present when Paths of Empyrean is installed (InTheBottle/Empyrean/src/hooks/Alteration.cpp:97)
        g_forms.poeBloodRitual = RE::TESForm::LookupByEditorID<RE::TESGlobal>("PoE_GLO_ALT_BloodRitualActive");
    }

    bool ResolveExtraValues(bool a_avgPresent)
    {
        g_resonanceAV = RE::ActorValue::kNone;
        if (!a_avgPresent) return false;

        g_resonanceAV = Hub::ResolveExtraValue("Apo_ResonanceStacks");
        if (g_resonanceAV == RE::ActorValue::kNone) {
            logger::error("Racials: AVG did not know Apo_ResonanceStacks, Aetherial Resonance is inert.");
            return false;
        }

        logger::info("Racials: Aetherial Resonance resolved, av {}.", static_cast<int>(g_resonanceAV));
        return true;
    }

    void OnGameLoaded()
    {
        g_castingOwnSpell = false;
        g_checkOrphanedConvergence = true;
        g_pendingRaceAbilityRefresh = false;
        g_lastGain = {};
        g_reachedMaxAt = {};
        g_convergedMagic = nullptr;
        g_armedForNextCast = false;
        g_convergenceElapsed = 0.0f;
        g_convergenceHitReceived = false;
        g_convergenceHitElapsed = 0.0f;
        g_armedCheckAccum = 0.0f;
        g_lastAppliedEffect = nullptr;
        g_lastAppliedAt = {};
        g_latchedDualCastSpell = nullptr;
        if (auto* player = Hub::Player()) {
            if (g_forms.convergenceSpell && Hub::HasActiveEffectFrom(player, g_forms.convergenceSpell)) {
                Hub::DispelEffectsFrom(player, g_forms.convergenceSpell);
                logger::debug("power: cleared saved Aetherial Convergence marker on load");
            }
            // Dispel stale serialized Vessel Magicka on upgraded Altmer saves and wait for node unlink before re-casting the racial ability
            if (g_forms.altmerAb && Hub::HasStalePermanentAbilityMagnitude(player, g_forms.altmerAb)) {
                Hub::DispelEffectsFrom(player, g_forms.altmerAb);
                g_pendingRaceAbilityRefresh = true;
                logger::info("Racials: dispelled stale Apo_Prov_Altmer_Ab, queued racial ability refresh.");
            }
        }
    }

    void OnTick(RE::Actor* a_player, float a_delta)
    {
        if (!a_player ||
            (!g_pendingRaceAbilityRefresh && !g_checkOrphanedConvergence && !g_convergedMagic && !g_armedForNextCast)) {
            return;
        }
        if (g_pendingRaceAbilityRefresh) {
            if (!g_forms.altmerAb) {
                g_pendingRaceAbilityRefresh = false;
            } else if (!Hub::HasAnyEffectNodeFrom(a_player, g_forms.altmerAb)) {
                g_pendingRaceAbilityRefresh = false;
                OwnCastGuard guard;
                a_player->CastPermanentMagic(false, false, true, false);
                logger::info("Racials: re-applied Apo_Prov_Altmer_Ab permanent racial ability.");
            }
        }
        if (!g_forms.convergenceSpell) return;
        if (g_checkOrphanedConvergence) {
            g_checkOrphanedConvergence = false;
            if (!g_convergedMagic && !g_armedForNextCast &&
                Hub::HasActiveEffectFrom(a_player, g_forms.convergenceSpell)) {
                Hub::DispelEffectsFrom(a_player, g_forms.convergenceSpell);
                logger::debug("power: cleared saved Aetherial Convergence marker on first tick");
            }
        }
        if (!g_convergedMagic && !g_armedForNextCast) return;
        if (auto* ui = RE::UI::GetSingleton(); ui && ui->GameIsPaused()) return;

        if (g_armedForNextCast) {
            g_armedCheckAccum += a_delta;
            if (g_armedCheckAccum >= ARMED_CHECK_INTERVAL) {
                g_armedCheckAccum = 0.0f;
                if (!Hub::HasActiveEffectFrom(a_player, g_forms.convergenceSpell)) {
                    ClearConvergence(a_player, "armed window expired");
                }
            }
            return;
        }

        if (g_convergenceHitReceived) {
            g_convergenceHitElapsed += a_delta;
            if (g_convergenceHitElapsed >= CONVERGENCE_HIT_LINGER) {
                ClearConvergence(a_player, "projectile landed");
            }
            return;
        }

        g_convergenceElapsed += a_delta;
        if (g_convergenceElapsed >= CONVERGENCE_PROJECTILE_TIMEOUT) {
            ClearConvergence(a_player, "projectile carry-over timed out");
        }
    }

    void OnCheckCast(RE::ActorMagicCaster* a_caster, RE::MagicItem* a_spell, bool a_dualCast, bool a_ok,
                     bool a_useBaseValueForCost)
    {
        if (a_useBaseValueForCost || !a_caster || !a_caster->actor || a_caster->actor != Hub::Player()) return;
        if (a_caster->castingSource != RE::MagicSystem::CastingSource::kLeftHand &&
            a_caster->castingSource != RE::MagicSystem::CastingSource::kRightHand) {
            return;
        }
        if (a_caster->flags.any(RE::ActorMagicCaster::Flags::kSkipCheckCast)) return;
        // Idle cost queries run at State::kNone or while menus pause the game, so ignore them to preserve an in-flight latch
        if (a_caster->state == RE::MagicCaster::State::kNone || !a_caster->currentSpell) return;
        if (a_spell && a_spell != a_caster->currentSpell) return;
        if (auto* ui = RE::UI::GetSingleton(); ui && ui->GameIsPaused()) return;

        // UpdateImpl passes a_spell == nullptr and lets CheckCast read GetIsDualCasting itself
        const bool dual = (a_spell ? a_dualCast : true) && a_caster->GetIsDualCasting();
        if (a_ok && dual) {
            g_latchedDualCastSpell = a_caster->currentSpell;
        } else if (!dual) {
            g_latchedDualCastSpell = nullptr;
        }
    }

    bool HasDecayingStacks(RE::Actor* a_player)
    {
        return Hub::GetStacks(a_player, g_resonanceAV) > 0;
    }

    void DecayStep(RE::Actor* a_player)
    {
        const auto stacks = Hub::GetStacks(a_player, g_resonanceAV);
        if (stacks > 0) {
            Hub::SetStacks(a_player, g_resonanceAV, stacks - 1, ALTMER_MAX_STACKS, "Aetherial Resonance",
                           "cooling out of combat", false);
        }
    }

    void OnLeaveCombat(RE::Actor* a_actor)
    {
        if (a_actor == Hub::Player()) {
            g_latchedDualCastSpell = nullptr;
        }
        Hub::SetStacks(a_actor, g_resonanceAV, 0, ALTMER_MAX_STACKS, "Aetherial Resonance", "left combat", false);
    }

    void OnHitDealt(const Internal::HitContext& a_hit)
    {
        if (g_castingOwnSpell || !a_hit.byPlayer || !a_hit.liveVictim) return;
        if (g_convergedMagic && !g_convergenceHitReceived && Hub::MagicMatchesHitSource(g_convergedMagic, a_hit.source)) {
            g_convergenceHitReceived = true;
            g_convergenceHitElapsed = 0.0f;
        }
        if (!a_hit.powerAttack || !a_hit.weapon || !a_hit.weapon->IsBound()) return;
        if (!Hub::HasPerk(a_hit.aggressor, g_forms.perk)) return;

        const auto stacksBefore = Hub::GetStacks(a_hit.aggressor, g_resonanceAV);
        const float sinceReachedMax =
            std::chrono::duration<float>(std::chrono::steady_clock::now() - g_reachedMaxAt).count();
        if (stacksBefore >= ALTMER_MAX_STACKS && sinceReachedMax >= RESONANCE_DEDUP_GAP) {
            TriggerConvergence(a_hit.aggressor, nullptr, true, true, "bound-weapon power attack at 5 stacks");
        }
    }

    void OnSpellCast(const Internal::SpellCastContext& a_cast)
    {
        if (g_castingOwnSpell || !a_cast.isPlayer || !a_cast.magic) return;
        if (IsOwnMagic(a_cast.magic) || !IsResonanceCast(a_cast.magic)) return;
        if (!Hub::HasPerk(a_cast.caster, g_forms.perk)) return;

        const bool wasDualCast = ConsumeDualCast(a_cast.caster, a_cast.magic);

        // A bound-weapon power attack already armed Convergence, so hand that window off to whatever gets cast next
        if (g_armedForNextCast) {
            g_armedForNextCast = false;
            if (AppliedSynchronously(a_cast.magic)) {
                ClearConvergence(a_cast.caster, "consumed by armed synchronous cast");
            } else {
                g_convergedMagic = a_cast.magic;
                g_convergenceElapsed = 0.0f;
                g_convergenceHitReceived = false;
                g_convergenceHitElapsed = 0.0f;
                g_armedCheckAccum = 0.0f;
            }
            BuildResonance(a_cast.caster, "spell cast after armed Convergence");
            return;
        }

        // Drop an old projectile marker once you cast something else, unless it's just the same cast echoing within the gap
        if (g_convergedMagic &&
            (g_convergenceHitReceived || g_convergedMagic != a_cast.magic || g_convergenceElapsed >= RESONANCE_DEDUP_GAP)) {
            ClearConvergence(a_cast.caster, "superseded by next cast");
        }

        const auto stacksBefore = Hub::GetStacks(a_cast.caster, g_resonanceAV);
        const float sinceReachedMax =
            std::chrono::duration<float>(std::chrono::steady_clock::now() - g_reachedMaxAt).count();
        const bool isStaff = a_cast.magic->GetSpellType() == RE::MagicSystem::SpellType::kStaffEnchantment;
        const bool isDualSpell = a_cast.magic->GetSpellType() == RE::MagicSystem::SpellType::kSpell && wasDualCast;

        if (stacksBefore >= ALTMER_MAX_STACKS && sinceReachedMax >= RESONANCE_DEDUP_GAP && (isDualSpell || isStaff)) {
            const bool needCarryOver = !AppliedSynchronously(a_cast.magic);
            TriggerConvergence(a_cast.caster, a_cast.magic, needCarryOver, false,
                               isDualSpell ? "dual cast at 5 stacks" : "staff cast at 5 stacks");
            return;
        }

        const char* why = isStaff ? "staff cast"
                                  : (a_cast.magic->GetSpellType() == RE::MagicSystem::SpellType::kScroll
                                         ? "scroll cast"
                                         : "spell cast");
        BuildResonance(a_cast.caster, why);
    }

    void OnMagicEffectApply(const Internal::MagicEffectApplyContext& a_apply)
    {
        if (g_castingOwnSpell || !a_apply.casterIsPlayer || !a_apply.effect) return;
        if (!Hub::HasPerk(a_apply.caster, g_forms.perk)) return;

        const auto now = std::chrono::steady_clock::now();
        if (a_apply.target != a_apply.caster) {
            g_lastAppliedEffect = a_apply.effect;
            g_lastAppliedAt = now;
            if (g_convergedMagic && !g_convergenceHitReceived &&
                Hub::MagicProducesEffect(g_convergedMagic, a_apply.effect)) {
                g_convergenceHitReceived = true;
                g_convergenceHitElapsed = 0.0f;
            }
        }
    }

    bool ReadHud(RE::Actor* a_player, Hud::Reading& a_out)
    {
        if (g_resonanceAV == RE::ActorValue::kNone || !Hub::HasPerk(a_player, g_forms.perk)) {
            return false;
        }
        a_out.counter = Hud::Counter::kResonance;
        a_out.value = Hub::GetStacks(a_player, g_resonanceAV);
        a_out.max = ALTMER_MAX_STACKS;
        a_out.notch = 0;
        a_out.lit = a_out.value >= a_out.max;

        const auto conv = Hub::ActiveEffectTiming(a_player, g_forms.convergenceSpell);
        if (conv.fraction >= 0.0f) {
            a_out.crisis = true;
            a_out.ticking = true;
            a_out.timerFrac = conv.fraction;
            a_out.timerSeconds = conv.remaining;
        }
        return true;
    }

    void FillSnapshot(RE::Actor* a_player, Snapshot& a_out)
    {
        a_out.resonanceReady = Hub::IsAvgInstalled() && g_resonanceAV != RE::ActorValue::kNone;
        a_out.resonanceStacks = Hub::GetStacks(a_player, g_resonanceAV);
        a_out.convergenceActive = Hub::HasActiveEffectFrom(a_player, g_forms.convergenceSpell);
        a_out.bloodRitualActive = g_forms.poeBloodRitual && g_forms.poeBloodRitual->value != 0.0f;
    }

    void DebugSetStacks(std::int32_t a_value)
    {
        if (auto* player = Hub::Player()) {
            ClearConvergence(player, "debug stack override");
            if (a_value >= ALTMER_MAX_STACKS) {
                g_reachedMaxAt = {};
            }
            Hub::SetStacks(player, g_resonanceAV, a_value, ALTMER_MAX_STACKS, "Aetherial Resonance",
                           "set from the Debug page");
        }
    }

    bool AddMomentum(RE::Actor* a_player, std::int32_t a_stacks)
    {
        if (g_resonanceAV == RE::ActorValue::kNone || !Hub::HasPerk(a_player, g_forms.perk)) return false;
        const auto cur = Hub::GetStacks(a_player, g_resonanceAV);
        Hub::SetStacks(a_player, g_resonanceAV, cur + a_stacks, ALTMER_MAX_STACKS, "Aetherial Resonance",
                       "external API");
        return true;
    }

    // Weapon hits, bashes and school-less magic such as shouts add a stack; school spells, scrolls and staves already built theirs when cast
    bool OnAnySource(const Internal::AnySourceContext& a_ctx)
    {
        if (g_castingOwnSpell || g_resonanceAV == RE::ActorValue::kNone || !Hub::HasPerk(a_ctx.player, g_forms.perk)) {
            return false;
        }
        if (a_ctx.magic) {
            if (g_convergedMagic && ((a_ctx.magicItem && Hub::MagicMatchesHitSource(g_convergedMagic, a_ctx.magicItem)) ||
                                     (a_ctx.effect && Hub::MagicProducesEffect(g_convergedMagic, a_ctx.effect)))) {
                return false;
            }
            if (a_ctx.magicItem && IsResonanceCast(a_ctx.magicItem)) return false;
            if (a_ctx.effect && IsMagicSchool(a_ctx.effect->data.associatedSkill)) return false;
        }
        const auto before = Hub::GetStacks(a_ctx.player, g_resonanceAV);
        if (before >= ALTMER_MAX_STACKS) return false;
        BuildResonance(a_ctx.player, a_ctx.magic ? "any-source offensive magic" : "any-source hit");
        return Hub::GetStacks(a_ctx.player, g_resonanceAV) > before;
    }
}
