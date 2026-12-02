#pragma once

#include <cstdint>
#include <string_view>

/// The racial counter on the HUD, a FLICK window drawn over the game.
/// The game thread publishes what to show, and FLICK's draw thread only ever reads that.

namespace Hud
{
    enum class Counter : std::uint8_t
    {
        kNone,
        kMettle,
        kHistSap,
        kResonance,
        kCinderEdge,
        kLegion,
        kLunarRhythm,
        kRiposte,
        kOathForged,
        kShehai,
        kGreenPact,
    };

    enum class Style : std::int32_t
    {
        kAngled = 0,
        kDiamonds = 1,
        kPips = 2,
    };

    enum class Backdrop : std::int32_t
    {
        kNone = 0,
        kGlass = 1,
        kVignette = 2,
    };

    struct ColorRGB
    {
        float r{ 1.0f };
        float g{ 1.0f };
        float b{ 1.0f };
    };

    struct RaceVisual
    {
        Counter counter{ Counter::kNone };
        std::string_view baseRaceEditorID;
        const char* abilityName{ "" };
        const char* hudTitle{ "" };
        const char* crisisTitle{ "" };
        const char* iconGlyph{ "" };
        std::int32_t defaultMax{ 5 };
        std::int32_t notch{ 0 };
        ColorRGB base{};
        ColorRGB peak{};
        ColorRGB crisis{};
    };

    struct Reading
    {
        Counter counter{ Counter::kNone };
        std::int32_t value{ 0 };
        std::int32_t max{ 0 };
        std::int32_t notch{ 0 };
        bool lit{ false };
        bool crisis{ false };
        bool inCombat{ false };
        bool ticking{ false };
        float timerFrac{ 0.0f };
    };

    /// @brief Look up a race's emblem, palette and counter titles by its living EditorID (e.g. "NordRace").
    [[nodiscard]] const RaceVisual* VisualForRace(std::string_view a_baseRaceEditorID);

    /// @brief Look up the visual identity for a counter enum. Returns a neutral entry for kNone.
    [[nodiscard]] const RaceVisual& VisualForCounter(Counter a_counter);

    /// @brief Hand the widget the player's current counter. Call from the game thread.
    void Publish(const Reading& a_reading);

    /// @brief Drop the last reading at once, with no fade. Call from the game thread on a load.
    void Clear();

    /// @brief Register the widget with FLICK. Call once FLICK is connected.
    void Register();

    [[nodiscard]] bool Enabled();
    void SetEnabled(bool a_enabled);

    [[nodiscard]] Style CurrentStyle();
    void SetStyle(Style a_style);

    [[nodiscard]] Backdrop CurrentBackdrop();
    void SetBackdrop(Backdrop a_backdrop);

    [[nodiscard]] bool ShowEmblem();
    void SetShowEmblem(bool a_enabled);

    [[nodiscard]] bool DecayBar();
    void SetDecayBar(bool a_enabled);

    [[nodiscard]] bool ShowLabel();
    void SetShowLabel(bool a_enabled);

    [[nodiscard]] bool AlwaysShow();
    void SetAlwaysShow(bool a_enabled);

    /// @brief Restore every HUD visual option to its shipped default and write them to the INI.
    void ResetDefaults();
}
