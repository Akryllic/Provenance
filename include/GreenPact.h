#pragma once

#include <string>
#include <string_view>

#include "GreenPactLedger.h"

// Green Pact harvest ban hooked on TESBoundObject::Activate (vfunc 0x37) and ActivateRef so it sits beneath every activation path.

namespace GreenPact
{
    // Reads the [GreenPact] INI section; safe to call before forms exist.
    void LoadSettings();

    // Resolves the form lists, perk, message, penalty spell, reference book, and intro global on the main thread at kDataLoaded.
    void LoadForms();

    // Installs the Activate vtable hooks, ActivateRef event hook, and crosshair HUD prompt hook.
    void Install();

    // Clears per-session ledger history, intro arming, and dedup state before a save loads or fails to load.
    void OnPreLoadGame();

    // Clears the crosshair verdict memo cache and recent-activate dedup state on load or new game.
    void OnGameLoaded();

    // Grants the reference book silently on existing Bosmer saves whose intro global is still zero without showing a modal popup.
    void OnPostLoadExistingSave();

    [[nodiscard]] Mode CurrentMode();
    void SetMode(Mode a_mode);

    // Controls whether Block Harvesting mode casts the 90-minute penalty spell on refused harvest attempts.
    [[nodiscard]] bool CastPenaltySpell() noexcept;
    void SetCastPenaltySpell(bool a_enabled, bool a_persist = true);

    // Returns true when a_item is a food item on the Green Pact forbidden plant food FormList.
    [[nodiscard]] bool IsForbiddenFood(const RE::AlchemyItem* a_item);

    // Shows the oath-broken message using the shared refusal cooldown so food and harvest warnings cannot overlap.
    void NotifyOathBroken();

    // Records a player Green Pact violation, plays the Bosmer audio cue when enabled, and shows a culprit-named alert.
    void RecordViolation(RE::Actor* a_actor, RE::FormID a_formID, std::string_view a_sourceName, bool a_consumed);

    // Records an allowed food eaten by an oath-bound Bosmer and fires a throttled reminder when the oath is currently broken.
    void RecordAllowedFood(RE::Actor* a_player, const RE::AlchemyItem* a_food);

    // Records a safely refused harvest attempt in Block Harvesting mode, deduplicating consecutive repeats.
    void RecordBlockedHarvest(RE::FormID a_formID, std::string_view a_sourceName);

    // Clears tracked violation state before manually dispelling the penalty spell so toggle-off never fires the expiry toast.
    void OnOathPenaltyCleared() noexcept;

    // Checks for natural expiry or post-load presence of the penalty effect when the player's active effects change.
    void OnPlayerActiveEffectsChanged(RE::Actor* a_player);

    // Arms the post-chargen MessageBox and book grant when RaceSex Menu closes on a Bosmer whose intro global is still zero.
    void OnRaceSexMenuClosed();

    // Single relaxed atomic check so Main::Update skips TickIntro with zero work once disarmed.
    [[nodiscard]] bool HasPendingIntro() noexcept;

    // Advances the post-chargen clear-menu timer on the main thread and fires the one-time MessageBox and book grant.
    void TickIntro(float a_delta, RE::Actor* a_player);

    // Builds an immutable Bosmer Green Pact Ledger snapshot on the main thread for FLICK My Bloodline.
    [[nodiscard]] LedgerSnapshot BuildLedgerSnapshot(RE::Actor* a_player);

    // Returns a diagnostic breakdown of which Green Pact lists match a_ref and the resulting verdict.
    [[nodiscard]] std::string DescribeTarget(RE::TESObjectREFR* a_ref);
}

// Cross-DLL query for external prompt and HUD mods via GetProcAddress on Provenance.dll.
// Borrows a_ref only for the duration of the call and returns false when a_ref is null or before kDataLoaded.
// Stateless and safe to call on the game thread; returns true when Green Pact is in Block mode, RacialDrawbacks is enabled, the player is oath-bound, and a_ref is forbidden to harvest or is a forbidden plant food.
extern "C" __declspec(dllexport) bool __cdecl Provenance_IsGreenPactForbidden(RE::TESObjectREFR* a_ref) noexcept;
