#pragma once

#include <cstdint>
#include <string_view>

#include "EmblemAtlas.h"

// The racial counter on the HUD is a FLICK window drawn over the game; the game thread publishes readings into an atomic and FLICK's draw thread only reads them.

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
        kDialDiamond = 0,
        kDialRound = 1,
        kClassicBar = 2,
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
        const char* hudTitleCase{ "" };
        const char* crisisTitleCase{ "" };
        const char* iconGlyph{ "" };
        EmblemAtlas::Icon emblemIcon{ EmblemAtlas::Icon::kPolarStar };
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
        std::int32_t crisisPower{ 0 };
        bool lit{ false };
        bool crisis{ false };
        bool inCombat{ false };
        bool ticking{ false };
        float timerFrac{ 0.0f };
        float timerSeconds{ 0.0f };
    };

    // Looks up a race's emblem, palette, and counter titles by its living EditorID (e.g. "NordRace").
    [[nodiscard]] const RaceVisual* VisualForRace(std::string_view a_baseRaceEditorID);

    // Looks up the visual identity for a counter enum, returning a neutral entry for kNone.
    [[nodiscard]] const RaceVisual& VisualForCounter(Counter a_counter);

    // Publishes the player's current counter reading from the game thread.
    void Publish(const Reading& a_reading);

    // Drops the last reading immediately with no fade; call from the game thread on load.
    void Clear();

    // Registers the counter widget with FLICK once connected.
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

    // Restores every HUD visual option to its shipped default and writes them to Provenance.ini.
    void ResetDefaults();
}
