#pragma once

#include <cstdint>

#include <imgui.h>

#include "EmblemAtlas.h"
#include "Hud.h"
#include "HudInternal.h"
#include "TargetOverlay.h"

// Vel'dun UI rendering helpers for the racial counter HUD and world-space target marks.
// Kept separate from CounterWidget.cpp and TargetOverlay.cpp so standalone Vi rendering stays untouched and every unit stays modular.

namespace Hud::Veldun
{
    struct CounterDrawArgs
    {
        Hud::Internal::Unpacked reading{};
        const Hud::RaceVisual* visual{ nullptr };
        std::int32_t pips{ 5 };
        std::int32_t filled{ 0 };
        std::int32_t notch{ 0 };
        Hud::Style style{ Hud::Style::kDialDiamond };
        Hud::Backdrop backdrop{ Hud::Backdrop::kNone };
        bool showEmblem{ true };
        bool showTimer{ true };
        bool showLabel{ true };
        bool preview{ false };
        bool isPeak{ false };
        bool isHot{ false };
        bool ticking{ false };
        float alpha{ 1.0f };
        float scale{ 1.0f };
        float u{ 1.0f };
        float timerFrac{ 0.0f };
        std::uint16_t timerTenths{ 0 };
        float pulse{ 0.0f };
        std::int32_t popIndex{ -1 };
        float popAge{ 1.0f };
        float popSeconds{ 0.35f };
        Hud::ColorRGB activeRgb{};
    };

    struct TargetMarkArgs
    {
        ImVec2 center{};
        float radius{ 12.0f };
        float u{ 1.0f };
        float userScale{ 1.0f };
        float distScale{ 1.0f };
        float iconDistScale{ 1.0f };
        float alpha{ 1.0f };
        float timerFrac{ 1.0f };
        std::uint8_t remainingTenths{ 0 };
        std::uint8_t tier{ 0 };
        bool urgent{ false };
        bool isPromoted{ false };
        float pulse{ 0.0f };
        TargetOverlay::Placement placement{ TargetOverlay::Placement::kBesideBar };
        EmblemAtlas::Icon emblemIcon{ EmblemAtlas::Icon::kCount };
        const char* iconGlyph{ "" };
        const char* label{ "" };
        Hud::ColorRGB accent{};
    };

    // Deterministic size estimate safe to call from GetDefaultPos before ImGui::Begin.
    [[nodiscard]] ImVec2 MeasureCounterSize(const Hud::Internal::Unpacked& a_reading, const Hud::RaceVisual& a_visual,
                                            std::int32_t a_pips, std::int32_t a_filled, std::int32_t a_notch,
                                            Hud::Style a_style, bool a_showEmblem, bool a_showTimer, bool a_showLabel,
                                            float a_scale, float a_u);

    // Draws the Vel'dun pointed-arc dial (H2 diamond or #5 round core) or classic horizontal bar inside the active FLICK HUD window.
    void DrawCounter(const CounterDrawArgs& a_args);

    // Draws a Vel'dun Morrowind target mark crest plus TrueHUD-matched shadowed label and countdown.
    void DrawTargetMark(const TargetMarkArgs& a_args);
}
