#pragma once

#include <cstdint>
#include <format>
#include <string>
#include <string_view>

#include "Hud.h"
#include "Racials.h"

namespace Racials::Internal
{
    inline constexpr std::string_view AB_PLUGIN = "Provenance.esp";
    inline constexpr std::string_view SKYRIM_ESM = "Skyrim.esm";

    // Stacks drain away after a fight instead of all dropping at once
    inline constexpr float DECAY_DELAY = 3.0f;     // seconds out of combat before the fall starts
    inline constexpr float DECAY_INTERVAL = 1.5f;  // seconds per stack lost after that

    // Has to be longer than any alt-death mod's calm down, or a StopCombat mid fight re-arms once-per-fight powers on the same bandits
    inline constexpr float FIGHT_REARM_DELAY = 30.0f;

    struct HitContext
    {
        RE::Actor* aggressor{ nullptr };
        RE::Actor* victim{ nullptr };
        RE::TESForm* source{ nullptr };
        RE::BGSProjectile* projectile{ nullptr };
        RE::TESObjectWEAP* weapon{ nullptr };
        bool byPlayer{ false };
        bool liveVictim{ false };
        bool blocked{ false };
        bool bashed{ false };
        bool powerAttack{ false };
        bool sneakAttack{ false };
        bool meleeWeaponHit{ false };
        bool bowHit{ false };
        bool spellPollutedWeapon{ false };
    };

    struct PhysicalHitInfo
    {
        RE::TESForm* source{ nullptr };
        RE::BGSProjectile* projectile{ nullptr };
        RE::TESObjectWEAP* weapon{ nullptr };
        bool meleeWeaponHit{ false };
        bool bowHit{ false };
        bool spellPollutedWeapon{ false };
    };

    struct IncomingHitContext
    {
        RE::Actor* victim{ nullptr };
        RE::TESObjectREFR* cause{ nullptr };
        RE::TESForm* source{ nullptr };
        RE::TESObjectWEAP* weapon{ nullptr };
        bool isPlayer{ false };
        bool blocked{ false };
        bool meleeWeaponHit{ false };
    };

    struct EquipContext
    {
        RE::Actor* actor{ nullptr };
        RE::TESForm* base{ nullptr };
        bool isPlayer{ false };
        bool equipped{ false };
    };

    struct SpellCastContext
    {
        RE::Actor* caster{ nullptr };
        RE::MagicItem* magic{ nullptr };
        RE::SpellItem* spell{ nullptr };
        bool isPlayer{ false };
    };

    struct MagicEffectApplyContext
    {
        RE::Actor* caster{ nullptr };
        RE::Actor* target{ nullptr };
        RE::EffectSetting* effect{ nullptr };
        bool casterIsPlayer{ false };
        bool liveVictim{ false };
    };

    // One player hit or hostile effect landing on a live enemy, offered to every race under Momentum Mode 2 (Any Source).
    // Each race's normal handler has already run for the same event, so a race only adds what its own triggers did not.
    struct AnySourceContext
    {
        RE::Actor* player{ nullptr };
        RE::Actor* victim{ nullptr };
        RE::TESObjectWEAP* weapon{ nullptr };
        const RE::MagicItem* magicItem{ nullptr };
        const RE::EffectSetting* effect{ nullptr };
        bool magic{ false };
        bool bashed{ false };
        bool bowHit{ false };
        bool meleeWeaponHit{ false };
        bool powerAttack{ false };
    };

    // Shortest gap between two Any Source gains, shared by every race and both hit and effect events
    inline constexpr float ANY_SOURCE_GAP = 0.25f;

    void RecordFormLookup(bool a_found);

    // Editor ID first, load-order fallback
    template <class T>
    [[nodiscard]] T* Resolve(std::string_view a_editorID, RE::FormID a_localID, std::string_view a_plugin)
    {
        T* out = RE::TESForm::LookupByEditorID<T>(a_editorID);
        std::string how;

        if (out) {
            how = std::format("{:08X} (editor ID)", out->GetFormID());
        } else if (auto* dataHandler = RE::TESDataHandler::GetSingleton()) {
            if (auto* form = dataHandler->LookupForm(a_localID, a_plugin)) {
                out = form->As<T>();
                how = out ? std::format("{:08X} ({}|{:06X})", out->GetFormID(), a_plugin, a_localID)
                          : std::string("WRONG FORM TYPE");
            }
        }

        RecordFormLookup(out != nullptr);
        if (!out) {
            if (how.empty()) {
                how = "MISSING";
            }
            logger::warn("Racials: could not resolve {} ({}|{:06X})", a_editorID, a_plugin, a_localID);
        }

        logger::debug("form: {} -> {}", a_editorID, how);
        return out;
    }

    [[nodiscard]] bool IsReady();
    [[nodiscard]] bool IsAvgInstalled();
    [[nodiscard]] bool IsAvgReady();
    void SetAvgState(bool a_installed, bool a_ready) noexcept;
    [[nodiscard]] bool IsTkDodgeInstalled();

    [[nodiscard]] RE::Actor* Player();
    [[nodiscard]] bool HasPerk(RE::Actor* a_actor, RE::BGSPerk* a_perk);
    [[nodiscard]] const char* Who(RE::Actor* a_actor);
    [[nodiscard]] float GetActorValuePercentage(RE::Actor* a_actor, RE::ActorValue a_av);
    void CastOn(RE::SpellItem* a_spell, RE::Actor* a_caster, RE::TESObjectREFR* a_target);
    void CastOnWithMagnitude(RE::SpellItem* a_spell, RE::Actor* a_caster, RE::TESObjectREFR* a_target,
                             float a_magnitude);
    void CastOnWithOverrides(RE::SpellItem* a_spell, RE::Actor* a_caster, RE::TESObjectREFR* a_target,
                             float a_magnitude, float a_duration);
    void TriggerOnryoDread(RE::Actor* a_source, bool a_suppressPlayerWave = false, bool a_deferVfx = false);

    void ReconcileSurvivalCarryWeight();
    void ReconcilePlayerBaseOffsets(RE::SpellItem* a_playerStatsAb, bool a_syncCachedPlayerBase);
    void SyncNewGamePlayerBasePools(RE::Actor* a_player);

    struct EffectTiming
    {
        float fraction{ -1.0f };
        float remaining{ 0.0f };
    };

    [[nodiscard]] RE::HighProcessData* VoiceBlock(RE::Actor* a_actor);
    [[nodiscard]] bool HasActiveEffectFrom(RE::Actor* a_actor, RE::MagicItem* a_spell);
    [[nodiscard]] bool HasAnyEffectNodeFrom(RE::Actor* a_actor, const RE::MagicItem* a_spell);
    [[nodiscard]] bool HasStalePermanentAbilityMagnitude(RE::Actor* a_player, RE::SpellItem* a_ability);
    [[nodiscard]] EffectTiming ActiveEffectTiming(RE::Actor* a_actor, RE::MagicItem* a_spell);
    [[nodiscard]] float ActiveEffectRemainingFraction(RE::Actor* a_actor, RE::MagicItem* a_spell);
    void DispelEffectsFrom(RE::Actor* a_actor, RE::MagicItem* a_spell);
    [[nodiscard]] bool ActorMatchesList(RE::Actor* a_actor, RE::BGSListForm* a_list);
    [[nodiscard]] bool MagicProducesEffect(const RE::MagicItem* a_magic, const RE::EffectSetting* a_effect);
    [[nodiscard]] bool MagicMatchesHitSource(const RE::MagicItem* a_magic, const RE::TESForm* a_source);

    [[nodiscard]] RE::BGSKeyword* WeapTypeBow();
    [[nodiscard]] RE::BGSKeyword* WeapTypeSword();

    void LoadCombatGuardForms();
    [[nodiscard]] PhysicalHitInfo ClassifyPhysicalHit(const RE::TESHitEvent& a_event, RE::Actor* a_aggressor);
    [[nodiscard]] bool IsBrawlActive(RE::Actor* a_actor, RE::Actor* a_other);
    [[nodiscard]] bool IsPlayerAllyOrSummon(RE::Actor* a_actor);

    // Momentum Mode in [0, 2] from the save-stored global; AnyWeaponMode is Mode 1 or 2, AnySourceMode is Mode 2.
    [[nodiscard]] std::int32_t MomentumMode();
    [[nodiscard]] bool AnyWeaponMode();
    [[nodiscard]] bool AnySourceMode();

    // Caches Provenance.esp's file at kDataLoaded so IsOwnForm is a pointer compare.
    void ResolveOwnFile();

    // True when a_form was first defined in Provenance.esp, so our own procs never feed Any Source stacks.
    [[nodiscard]] bool IsOwnForm(const RE::TESForm* a_form);

    // Any change to the player's counter starts the shared Any Source gap, so a spend or a normal gain on an event blocks a second gain.
    void NoteMomentumChange() noexcept;
    [[nodiscard]] bool AnySourceGainReady() noexcept;
    void ResetMomentumGate() noexcept;
    void DispatchAnySource(const AnySourceContext& a_ctx);
    void OfferHitToAnySource(const HitContext& a_hit);
    [[nodiscard]] const char* SourceKind(RE::TESForm* a_form);

    // Resolves one AVG extra value by name and turns kTotal into kNone
    [[nodiscard]] RE::ActorValue ResolveExtraValue(const char* a_name);
    [[nodiscard]] std::int32_t GetStacks(RE::Actor* a_actor, RE::ActorValue a_av);
    void SetStacks(RE::Actor* a_actor, RE::ActorValue a_av, std::int32_t a_value, std::int32_t a_max,
                   const char* a_counter, const char* a_why, bool a_noteMomentum = true);
    void BumpStacks(RE::Actor* a_actor, RE::ActorValue a_av, std::int32_t a_max, const char* a_counter,
                    const char* a_why);
    void WakeOutOfCombat();
    void MarkHudDirty();
    void MarkPlayerEffectsChanged();
    void OnPlayerStateMenuClosed();
    void SetMainMenuOpen(bool a_open);
    [[nodiscard]] Hud::Reading ReadHud(RE::Actor* a_player);

    void SetMainThreadId(std::uint32_t a_id) noexcept;
    void StoreCachedMomentumRatio(float a_ratio) noexcept;
    void ResetDecayPauseFrame() noexcept;
    void ResetApiState(bool a_resetDecayMultiplier) noexcept;
    void RecordWindUpCounter() noexcept;
    void RecordCrisisSurge() noexcept;
    [[nodiscard]] std::uint64_t LastWindUpCounterMs() noexcept;
    [[nodiscard]] std::uint64_t LastCrisisSurgeMs() noexcept;
    void PauseDecay(float a_seconds) noexcept;
    void SetDecayMultiplier(float a_mult) noexcept;
    [[nodiscard]] float ConsumeDecayDelta(float a_delta) noexcept;
    [[nodiscard]] float GetMomentumRatio() noexcept;
    [[nodiscard]] bool AddMomentum(std::int32_t a_stacks) noexcept;
    [[nodiscard]] bool OnMainThread() noexcept;
    [[nodiscard]] bool InActiveGame() noexcept;
}

namespace Racials::Nord
{
    void LoadForms();
    bool ResolveExtraValues(bool a_avgPresent);
    void OnGameLoaded();
    [[nodiscard]] bool HasRacialPerk(RE::Actor* a_actor);
    void OnCombatTick(RE::Actor* a_player);
    void OnOutOfCombatTick(RE::Actor* a_player, float a_peaceFor);
    [[nodiscard]] bool HasDecayingStacks(RE::Actor* a_player);
    void DecayStep(RE::Actor* a_player);
    void OnLeaveCombat(RE::Actor* a_actor);
    void OnHitDealt(const Internal::HitContext& a_hit);
    void OnHitTaken(const Internal::IncomingHitContext& a_hit);
    void OnPlayerKill(RE::Actor* a_player);
    void OnSpellCast(const Internal::SpellCastContext& a_cast);
    [[nodiscard]] bool ReadHud(RE::Actor* a_player, Hud::Reading& a_out);
    void FillSnapshot(RE::Actor* a_player, Snapshot& a_out);
    void DebugSetStacks(std::int32_t a_value);
    [[nodiscard]] std::int32_t Stacks(RE::Actor* a_player);
    [[nodiscard]] bool AddMomentum(RE::Actor* a_player, std::int32_t a_stacks);
    [[nodiscard]] bool OnAnySource(const Internal::AnySourceContext& a_ctx);
}

namespace Racials::Argonian
{
    void LoadForms();
    bool ResolveExtraValues(bool a_avgPresent);
    void OnGameLoaded();
    [[nodiscard]] bool HasRacialPerk(RE::Actor* a_actor);
    void OnCombatTick(RE::Actor* a_player);
    void OnOutOfCombatTick(RE::Actor* a_player, float a_peaceFor);
    [[nodiscard]] bool HasDecayingStacks(RE::Actor* a_player);
    void DecayStep(RE::Actor* a_player);
    void OnLeaveCombat(RE::Actor* a_actor);
    void OnHitDealt(const Internal::HitContext& a_hit);
    void OnHitTaken(const Internal::IncomingHitContext& a_hit);
    void OnEquip(const Internal::EquipContext& a_equip);
    void OnSpellCast(const Internal::SpellCastContext& a_cast);
    void OnMagicEffectApply(const Internal::MagicEffectApplyContext& a_apply);
    [[nodiscard]] bool ReadHud(RE::Actor* a_player, Hud::Reading& a_out);
    void FillSnapshot(RE::Actor* a_player, Snapshot& a_out);
    void DebugSetStacks(std::int32_t a_value);
    [[nodiscard]] bool AddMomentum(RE::Actor* a_player, std::int32_t a_stacks);
    [[nodiscard]] bool OnAnySource(const Internal::AnySourceContext& a_ctx);
}

namespace Racials::Altmer
{
    void LoadForms();
    bool ResolveExtraValues(bool a_avgPresent);
    void OnGameLoaded();
    void OnTick(RE::Actor* a_player, float a_delta);
    void OnCheckCast(RE::ActorMagicCaster* a_caster, RE::MagicItem* a_spell, bool a_dualCast, bool a_ok,
                     bool a_useBaseValueForCost);
    [[nodiscard]] bool HasDecayingStacks(RE::Actor* a_player);
    void DecayStep(RE::Actor* a_player);
    void OnLeaveCombat(RE::Actor* a_actor);
    void OnHitDealt(const Internal::HitContext& a_hit);
    void OnSpellCast(const Internal::SpellCastContext& a_cast);
    void OnMagicEffectApply(const Internal::MagicEffectApplyContext& a_apply);
    [[nodiscard]] bool ReadHud(RE::Actor* a_player, Hud::Reading& a_out);
    void FillSnapshot(RE::Actor* a_player, Snapshot& a_out);
    void DebugSetStacks(std::int32_t a_value);
    [[nodiscard]] bool AddMomentum(RE::Actor* a_player, std::int32_t a_stacks);
    [[nodiscard]] bool OnAnySource(const Internal::AnySourceContext& a_ctx);
}

namespace Racials::Dunmer
{
    void LoadForms();
    bool ResolveExtraValues(bool a_avgPresent);
    void OnPreLoadGame();
    void OnGameLoaded();
    [[nodiscard]] bool HasRacialPerk(RE::Actor* a_actor);
    void OnTick(RE::Actor* a_player, float a_delta);
    void OnCombatTick(RE::Actor* a_player, float a_delta);
    void OnOutOfCombatTick(RE::Actor* a_player, float a_delta);
    [[nodiscard]] bool NeedsOutOfCombatTick();
    [[nodiscard]] bool HasDecayingStacks(RE::Actor* a_player);
    void DecayStep(RE::Actor* a_player);
    void OnLeaveCombat(RE::Actor* a_actor);
    void OnHitDealt(const Internal::HitContext& a_hit);
    void OnHitTaken(const Internal::IncomingHitContext& a_hit);
    void OnSpellCast(const Internal::SpellCastContext& a_cast);
    void OnMagicEffectApply(const Internal::MagicEffectApplyContext& a_apply);
    [[nodiscard]] bool ReadHud(RE::Actor* a_player, Hud::Reading& a_out);
    void FillSnapshot(RE::Actor* a_player, Snapshot& a_out);
    void DebugSetStacks(std::int32_t a_value);
    [[nodiscard]] bool AddMomentum(RE::Actor* a_player, std::int32_t a_stacks);
    [[nodiscard]] bool OnAnySource(const Internal::AnySourceContext& a_ctx);
    void TryAnySourceAshBrandSear(const Internal::AnySourceContext& a_ctx);
}

namespace Racials::Imperial
{
    void LoadForms();
    bool ResolveExtraValues(bool a_avgPresent);
    void OnGameLoaded();
    [[nodiscard]] bool HasDecayingStacks(RE::Actor* a_player);
    void DecayStep(RE::Actor* a_player);
    void OnLeaveCombat(RE::Actor* a_actor);
    void OnHitDealt(const Internal::HitContext& a_hit);
    void OnHitTaken(const Internal::IncomingHitContext& a_hit);
    [[nodiscard]] bool ReadHud(RE::Actor* a_player, Hud::Reading& a_out);
    void FillSnapshot(RE::Actor* a_player, Snapshot& a_out);
    void DebugSetStacks(std::int32_t a_value);
    [[nodiscard]] bool AddMomentum(RE::Actor* a_player, std::int32_t a_stacks);
    [[nodiscard]] bool OnAnySource(const Internal::AnySourceContext& a_ctx);
}

namespace Racials::Khajiit
{
    void LoadForms();
    bool ResolveExtraValues(bool a_avgPresent);
    void OnGameLoaded();
    [[nodiscard]] bool HasDecayingStacks(RE::Actor* a_player);
    void DecayStep(RE::Actor* a_player);
    void OnLeaveCombat(RE::Actor* a_actor);
    void OnHitDealt(const Internal::HitContext& a_hit);
    void OnMagicEffectApply(const Internal::MagicEffectApplyContext& a_apply);
    void OnPlayerDodge(RE::Actor* a_player);
    void OnPlayerDying(RE::Actor* a_player, RE::Actor* a_victim);
    void DispelBleed(RE::Actor* a_victim);
    [[nodiscard]] Internal::EffectTiming BleedTiming(RE::Actor* a_victim);
    [[nodiscard]] bool ReadHud(RE::Actor* a_player, Hud::Reading& a_out);
    void FillSnapshot(RE::Actor* a_player, Snapshot& a_out);
    void DebugSetStacks(std::int32_t a_value);
    [[nodiscard]] bool AddMomentum(RE::Actor* a_player, std::int32_t a_stacks);
    [[nodiscard]] bool OnAnySource(const Internal::AnySourceContext& a_ctx);
}

namespace Racials::Breton
{
    void LoadForms();
    bool ResolveExtraValues(bool a_avgPresent);
    void Register();
    void OnGameLoaded();
    [[nodiscard]] bool ShouldRefuseCast(RE::ActorMagicCaster* a_caster, RE::MagicItem* a_spell,
                                        RE::MagicSystem::CannotCastReason* a_reason);
    void OnTick(RE::Actor* a_player, float a_delta);
    void OnLeaveCombat(RE::Actor* a_actor);
    void OnHitDealt(const Internal::HitContext& a_hit);
    void OnHitTaken(const Internal::IncomingHitContext& a_hit);
    void OnMagicEffectApply(const Internal::MagicEffectApplyContext& a_apply);
    [[nodiscard]] bool ReadHud(RE::Actor* a_player, Hud::Reading& a_out);
    void FillSnapshot(RE::Actor* a_player, Snapshot& a_out);
    void DebugSetStacks(std::int32_t a_value);
    [[nodiscard]] bool AddMomentum(RE::Actor* a_player, std::int32_t a_stacks);
    [[nodiscard]] bool OnAnySource(const Internal::AnySourceContext& a_ctx);
}

namespace Racials::Orsimer
{
    void LoadForms();
    bool ResolveExtraValues(bool a_avgPresent);
    void Register();
    void OnGameLoaded();
    [[nodiscard]] bool HasRacialPerk(RE::Actor* a_actor);
    void OnOutOfCombatTick(RE::Actor* a_player, bool a_firstPeaceFrame);
    [[nodiscard]] bool HasDecayingStacks(RE::Actor* a_player);
    void DecayStep(RE::Actor* a_player);
    void OnLeaveCombat(RE::Actor* a_actor);
    void OnHitDealt(const Internal::HitContext& a_hit);
    void OnHitTaken(const Internal::IncomingHitContext& a_hit);
    [[nodiscard]] bool ReadHud(RE::Actor* a_player, Hud::Reading& a_out);
    void FillSnapshot(RE::Actor* a_player, Snapshot& a_out);
    [[nodiscard]] bool PrecisionDriving();
    [[nodiscard]] float BloodthirstDamageShare();
    void DebugSetStacks(std::int32_t a_value);
    [[nodiscard]] bool AddMomentum(RE::Actor* a_player, std::int32_t a_stacks);
    [[nodiscard]] bool OnAnySource(const Internal::AnySourceContext& a_ctx);
}

namespace Racials::Redguard
{
    void LoadForms();
    void ResolveExtraValues(bool a_avgPresent);
    void OnGameLoaded();
    void TryInitialLoadSync(RE::Actor* a_player);
    void RefreshOnStateChange(RE::Actor* a_player);
    void OnHitDealt(const Internal::HitContext& a_hit);
    void OnHitTaken(const Internal::IncomingHitContext& a_hit);
    void OnPlayerDodge(RE::Actor* a_player);
    void OnEquip(const Internal::EquipContext& a_equip);
    [[nodiscard]] bool ReadHud(RE::Actor* a_player, Hud::Reading& a_out);
    void FillSnapshot(RE::Actor* a_player, Snapshot& a_out);
    [[nodiscard]] bool ShehaiActive();
    [[nodiscard]] ShehaiTuning& Shehai();
    void LoadShehaiTuning();
    [[nodiscard]] bool AddMomentum(RE::Actor* a_player, std::int32_t a_stacks);
    [[nodiscard]] bool OnAnySource(const Internal::AnySourceContext& a_ctx);
}

namespace Racials::Bosmer
{
    void LoadForms();
    bool ResolveExtraValues(bool a_avgPresent);
    void OnGameLoaded();
    [[nodiscard]] bool HasDecayingStacks(RE::Actor* a_player);
    void DecayStep(RE::Actor* a_player);
    void OnLeaveCombat(RE::Actor* a_actor);
    void OnHitDealt(const Internal::HitContext& a_hit);
    void OnEquip(const Internal::EquipContext& a_equip);
    void ClearOathPenalty();
    [[nodiscard]] bool ReadHud(RE::Actor* a_player, Hud::Reading& a_out);
    void FillSnapshot(RE::Actor* a_player, Snapshot& a_out);
    void DebugSetStacks(std::int32_t a_value);
    [[nodiscard]] bool AddMomentum(RE::Actor* a_player, std::int32_t a_stacks);
    [[nodiscard]] bool OnAnySource(const Internal::AnySourceContext& a_ctx);
}
