#pragma once

#include <atomic>
#include <cstdint>
#include <string>

// Racial combat loops, AVG stacking counters, hit and equip dispatch, and HUD state publishing.

namespace Racials
{
    // Mettle stacks a Nord needs to shake off the opening drawbacks.
    inline constexpr std::int32_t METTLE_SHAKE_OFF = 3;

    // Resolves every form the module needs on the main thread at kDataLoaded.
    void LoadForms();

    // Resolves the Actor Value Generator extra values that hold racial stacks.
    // Extra-value IDs are assigned per save, so call this on every load and new game rather than once.
    void ResolveExtraValues();

    // Clears per-session state and re-attaches the dodge sink on kPostLoadGame and kNewGame.
    // Pass true on kNewGame so fresh characters sync base attributes if a late plugin overrode NPC_ Player.
    void OnGameLoaded(bool a_newGame = false);

    // Pauses tick work and clears the HUD while a save is loading or failing to load.
    void OnPreLoadGame();

    // Registers the combat, hit, equip, death, magic, menu, and dodge event sinks plus the main update hook.
    void Register();

    // Marks the HUD reading dirty so the next main-update tick publishes fresh state.
    void RequestHudRefresh();

    // Current runtime state for the My Bloodline and Diagnostics pages.
    struct Snapshot
    {
        bool ready{ false };
        bool avgReady{ false };
        std::int32_t hitLogRemaining{ 0 };
        std::int32_t animTagLogRemaining{ 0 };

        bool oathForgedReady{ false };
        std::int32_t orcStacks{ 0 };
        bool pariahActive{ false };
        bool greenPactReady{ false };
        std::int32_t bosmerStacks{ 0 };
        bool markActive{ false };
        bool oathBrokenActive{ false };
        std::int32_t shehaiCount{ 0 };
        bool redguardStance{ false };
        bool dodgeCostReady{ false };
        std::int32_t pyreStokedStacks{ 0 };
        bool pyreUsedThisFight{ false };
        bool thuumCutThisRecovery{ false };
        bool mettleReady{ false };
        std::int32_t mettleStacks{ 0 };
        bool crisisUsedThisFight{ false };
        bool crisisActive{ false };
        bool histSapReady{ false };
        std::int32_t histSapStacks{ 0 };
        bool histSapCrisisUsedThisFight{ false };
        bool histSapCrisisActive{ false };
        bool resonanceReady{ false };
        std::int32_t resonanceStacks{ 0 };
        bool convergenceActive{ false };
        bool bloodRitualActive{ false };
        bool cinderEdgeReady{ false };
        std::int32_t cinderEdgeStacks{ 0 };
        bool ashBrandActive{ false };
        std::int32_t ashBrandTier{ 0 };
        bool pyreActive{ false };
        bool legionReady{ false };
        std::int32_t legionStacks{ 0 };
        bool counterWindowActive{ false };
        bool riposteRallyActive{ false };
        std::int32_t riposteRalliedCount{ 0 };
        bool lunarRhythmReady{ false };
        std::int32_t lunarRhythmStacks{ 0 };
        bool pounceActive{ false };
        bool rollStrikeWindowActive{ false };
        bool riposteReady{ false };
        std::int32_t riposteStacks{ 0 };
        float riposteRemaining{ 0.0f };
        std::int32_t silencedCount{ 0 };

        bool voiceBlockFound{ false };
        std::int32_t voiceState{ 0 };
        std::int32_t shoutWord{ -1 };
        float voiceElapsed{ 0.0f };
        float voiceRecovery{ 0.0f };
        float shoutWordRecovery{ 0.0f };
        std::string shoutName;
    };

    [[nodiscard]] Snapshot GetSnapshot();

    // Walks the player's active effects to check whether Shehai is lit right now; call on the main thread.
    [[nodiscard]] bool ShehaiActive();

    // Returns true when Precision drives Bloodthirst's trickle as a share of blow damage rather than max Health.
    [[nodiscard]] bool PrecisionDriving();

    // Returns the share of blow damage returned at six stacks in [0.0, 1.0] while PrecisionDriving() is true.
    [[nodiscard]] float BloodthirstDamageShare();

    // Shehai timing owned by the DLL and stored in Provenance.ini because no record condition reads it.
    // Fields are atomic because FLICK sliders write them off-thread while combat hits read them on the game thread.
    struct ShehaiTuning
    {
        std::atomic<std::int32_t> hits{ 3 };
        std::atomic<float> window{ 4.0f };
        std::atomic<float> gap{ 0.25f };
    };

    // Returns the mutable live Shehai tuning struct loaded from Provenance.ini.
    [[nodiscard]] ShehaiTuning& Shehai();

    // Re-reads Shehai tuning from Provenance.ini after Settings::Load completes.
    void LoadShehaiTuning();

    // Clears an active Green Pact broken-oath penalty when the player switches Green Pact mode to Off.
    void ClearBosmerOathPenalty();

    // Re-applies loadout-driven state after the Momentum Mode changes; call on the game thread after the global is written.
    void OnMomentumModeChanged();

    // Debug helpers that force a racial counter to test perk tiers without farming combat.
    void DebugSetOrcStacks(std::int32_t a_value);
    void DebugSetBosmerStacks(std::int32_t a_value);
    void DebugSetMettleStacks(std::int32_t a_value);
    void DebugSetHistSapStacks(std::int32_t a_value);
    void DebugSetResonanceStacks(std::int32_t a_value);
    void DebugSetCinderEdgeStacks(std::int32_t a_value);
    void DebugSetLegionStacks(std::int32_t a_value);
    void DebugSetLunarRhythmStacks(std::int32_t a_value);
    void DebugSetRiposteStacks(std::int32_t a_value);

    // Reads the player's Sovngarde's Mettle actor value on the main thread, returning 0 when the counter is missing.
    [[nodiscard]] std::int32_t MettleStacks();

    // Logs the next a_hits hits the player lands for diagnostics.
    void StartHitLog(std::int32_t a_hits);

    // Logs the next a_tags animation graph tags containing "dodge" from any attached graph.
    void StartAnimTagLog(std::int32_t a_tags);
}
