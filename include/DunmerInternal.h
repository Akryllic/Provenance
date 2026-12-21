#pragma once

#include <cstdint>

#include "RacialsInternal.h"

namespace Racials::Dunmer::Detail
{
    [[nodiscard]] bool IsCastingOwnSpell();
    void SetCastingOwnSpell(bool a_casting);

    class ScopedOwnCast
    {
    public:
        ScopedOwnCast() : m_prev(IsCastingOwnSpell()) { SetCastingOwnSpell(true); }
        ~ScopedOwnCast() { SetCastingOwnSpell(m_prev); }

        ScopedOwnCast(const ScopedOwnCast&) = delete;
        ScopedOwnCast& operator=(const ScopedOwnCast&) = delete;

    private:
        bool m_prev{ false };
    };

    [[nodiscard]] bool HasDunmerPerk(RE::Actor* a_actor);
    [[nodiscard]] std::int32_t ConsumeCinderEdge(RE::Actor* a_dunmer, const char* a_why);
    [[nodiscard]] bool HasRightHandBladeEquipped(RE::Actor* a_actor);
    bool GrantAshBrandFromPyre(RE::Actor* a_dunmer, std::int32_t a_tier);

    namespace Pyre
    {
        void LoadForms();
        void OnPreLoadGame();
        void OnGameLoaded();
        void SyncLoadedState(RE::Actor* a_player);
        void OnCombatTick(RE::Actor* a_player, float a_delta);
        void OnOutOfCombatTick(RE::Actor* a_player, float a_delta);
        [[nodiscard]] bool NeedsOutOfCombatTick();
        void OnHitTaken(const Internal::IncomingHitContext& a_hit);
        void OnMagicEffectApply(const Internal::MagicEffectApplyContext& a_apply);
        [[nodiscard]] bool IsOwnMagic(const RE::MagicItem* a_magic);
        [[nodiscard]] RE::SpellItem* ActiveSpell(RE::Actor* a_player);
        [[nodiscard]] Internal::EffectTiming ActiveTiming(RE::Actor* a_player);
        [[nodiscard]] std::int32_t StokedStacks();
        void FillSnapshot(RE::Actor* a_player, Snapshot& a_out);
    }
}
