#pragma once

#include <cstdint>
#include <string>

#include "GreenPact.h"

namespace GreenPact::Internal
{
    [[nodiscard]] bool IsReady() noexcept;
    [[nodiscard]] bool UseChoppableTreeList() noexcept;
    [[nodiscard]] bool CastPenaltySpell() noexcept;
    [[nodiscard]] float NotifyCooldown() noexcept;
    [[nodiscard]] RE::SpellItem* PenaltySpell() noexcept;
    [[nodiscard]] RE::TESObjectBOOK* IntroBook() noexcept;
    [[nodiscard]] RE::TESGlobal* IntroShownGlobal() noexcept;
    [[nodiscard]] const std::string& MessageText() noexcept;
    [[nodiscard]] std::uint64_t FormListSignature() noexcept;

    [[nodiscard]] bool IsBosmerRace(RE::Actor* a_actor);
    [[nodiscard]] const RE::TESBoundObject* GetProduce(const RE::TESBoundObject* a_base);
    [[nodiscard]] bool IsForbidden(const RE::TESBoundObject* a_base, const RE::TESBoundObject* a_produce);
    [[nodiscard]] bool IsForbiddenTree(const RE::TESBoundObject* a_base, const RE::TESBoundObject* a_produce);
    [[nodiscard]] RE::Actor* GetOathBoundActor(RE::TESObjectREFR* a_activatorRef);
    [[nodiscard]] bool WouldRefuseRef(RE::TESObjectREFR* a_ref);

    void ClearCrosshairCache() noexcept;
}
