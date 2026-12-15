#pragma once

#include <string>

// Green Pact harvest ban hooked on TESBoundObject::Activate (vfunc 0x37) and ActivateRef so it sits beneath every activation path.

namespace GreenPact
{
    enum class Mode : int
    {
        kBlock = 0,
        kPenaltyOnly = 1,
        kOff = 2,
    };

    // Reads the [GreenPact] INI section; safe to call before forms exist.
    void LoadSettings();

    // Resolves the form lists, perk, message, and penalty spell on the main thread at kDataLoaded.
    void LoadForms();

    // Installs the Activate vtable hooks, ActivateRef event hook, and crosshair HUD prompt hook.
    void Install();

    // Clears the crosshair verdict memo cache and recent-activate dedup state on load or new game.
    void OnGameLoaded();

    [[nodiscard]] Mode CurrentMode();
    void SetMode(Mode a_mode);

    // Shows the oath-broken message using the shared refusal cooldown so food and harvest warnings cannot overlap.
    void NotifyOathBroken();

    // Returns a diagnostic breakdown of which Green Pact lists match a_ref and the resulting verdict.
    [[nodiscard]] std::string DescribeTarget(RE::TESObjectREFR* a_ref);
}

// Cross-DLL query for external prompt and HUD mods via GetProcAddress on Provenance.dll.
// Borrows a_ref only for the duration of the call and returns false when a_ref is null or before kDataLoaded.
// Stateless and safe to call on the game thread; returns true when Green Pact is in Block mode, RacialDrawbacks is enabled, the player is oath-bound, and a_ref is forbidden to harvest or is a forbidden plant food.
extern "C" __declspec(dllexport) bool __cdecl Provenance_IsGreenPactForbidden(RE::TESObjectREFR* a_ref) noexcept;
