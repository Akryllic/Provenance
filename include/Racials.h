#pragma once

#include <atomic>

/// Racial behaviour: the Orsimer and Bosmer stacking counters, the hit-driven racials, the equip-driven ones.
/// The counters are mirrored into their GlobalVariables because the perk entry-point conditions read those globals

namespace Racials
{
    /// @brief Mettle stacks a Nord needs to shake off the opening drawbacks.
    inline constexpr std::int32_t METTLE_SHAKE_OFF = 3;

    /// @brief Resolve every form the module needs. Call on kDataLoaded.
    void LoadForms();

    /// @brief Resolve the Actor Value Generator extra values that hold the stacks.
    /// @note Their ids are per save, so call this on every load and new game, not just once.
    void ResolveExtraValues();

    /// @brief Clear the per-session state and re-attach the dodge sink. Call on kPostLoadGame and kNewGame.
    /// @note Pass true on kNewGame so fresh characters sync base attributes if a late plugin overrode NPC_ Player.
    void OnGameLoaded(bool a_newGame = false);

    /// @brief Pause tick work and clear the HUD while a save is loading or failing to load.
    void OnPreLoadGame();

    /// @brief Register the combat, hit and equip sinks.
    void Register();

    /// @brief Mark the HUD reading dirty so the next main-update tick publishes fresh state.
    void RequestHudRefresh();

    /// @brief Current state, for the My Bloodline and Diagnostics pages.
    struct Snapshot {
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
        std::int32_t pyreTier{ 0 };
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

    /// @brief Is the Shehai lit on the player right now?
    /// @note Walks the player's active effects, so call it from the main thread.
    [[nodiscard]] bool ShehaiActive();

    /// @brief Is Precision installed and driving Bloodthirst's trickle?
    /// @note When true the trickle is a share of the blow's damage; when false, of max Health.
    [[nodiscard]] bool PrecisionDriving();

    /// @brief Share of a blow's damage returned at six stacks, 0.0 to 1.0. Only meaningful while PrecisionDriving() is true.
    [[nodiscard]] float BloodthirstDamageShare();

    /// @brief Shehai's timing. Owned by the DLL and stored in the INI rather than a GlobalVariable, because no record condition reads it, so a GLOB would cost a CK edit and buy nothing.
    /// @note Atomic because the menu's sliders write it from the menu's thread while hits read it on the game's.
    struct ShehaiTuning
    {
        std::atomic<std::int32_t> hits{ 3 };
        std::atomic<float> window{ 4.0f };
        std::atomic<float> gap{ 0.25f };
    };

    /// @brief The live tuning, mutable so the menu can edit it in place. Loaded from the INI.
    [[nodiscard]] ShehaiTuning& Shehai();

    /// @brief Re-read the Shehai tuning from the INI. Call after Settings::Load.
    void LoadShehaiTuning();

    /// @brief Clear an active Green Pact broken-oath penalty when the player switches Green Pact mode to Off.
    void ClearBosmerOathPenalty();

    /// @brief Force a counter, to test the perk tiers without farming a fight.
    void DebugSetOrcStacks(std::int32_t a_value);
    void DebugSetBosmerStacks(std::int32_t a_value);
    void DebugSetMettleStacks(std::int32_t a_value);
    void DebugSetHistSapStacks(std::int32_t a_value);
    void DebugSetResonanceStacks(std::int32_t a_value);
    void DebugSetCinderEdgeStacks(std::int32_t a_value);
    void DebugSetLegionStacks(std::int32_t a_value);
    void DebugSetLunarRhythmStacks(std::int32_t a_value);
    void DebugSetRiposteStacks(std::int32_t a_value);

    /// @brief The player's Sovngarde's Mettle, 0 when the counter is missing.
    /// @note Reads an actor value, so call it from the main thread.
    [[nodiscard]] std::int32_t MettleStacks();

    /// @brief Log the next @p a_hits hits the player lands, and any counter cleared meanwhile.
    void StartHitLog(std::int32_t a_hits);

    /// @brief Log the next @p a_tags animation tags containing "dodge", from any graph we are sinked to.
    /// @note Matches on substring rather than TKDR_DodgeStart, because the tag that should arrive never has.
    void StartAnimTagLog(std::int32_t a_tags);

}
