#pragma once

#include <cstdint>

#include <imgui.h>

namespace Theme
{
    enum class VisualStyle : std::int32_t
    {
        kArcane = 0,
        kVeldun = 1,
    };

    enum class StatusTone
    {
        kGood,
        kSuppressed,
        kWarn,
        kBad,
    };

    struct LayoutPreset
    {
        bool enabled{ false };
        float anchorX{ 0.5f };
        float anchorY{ 0.82f };
        float pivotX{ 0.5f };
        float pivotY{ 1.0f };
    };

    struct ThemeSnapshot
    {
        VisualStyle visualStyle{ VisualStyle::kArcane };
        bool useFlickFont{ false };
        bool titleCaseLabels{ false };
        bool framelessHud{ false };
        bool inheritFlickTheme{ false };
        bool hudGlow{ true };
        float cardRounding{ 2.0f };
        float pillFillAlpha{ 0.16f };
        float pillEdgeAlpha{ 0.36f };

        ImVec4 cardBg{ 0.106f, 0.098f, 0.129f, 0.86f };
        ImVec4 rowBg{ 0.075f, 0.071f, 0.090f, 0.90f };
        ImVec4 cardBorder{ 0.208f, 0.188f, 0.259f, 0.85f };
        ImVec4 rowBorder{ 0.208f, 0.188f, 0.259f, 0.85f };
        ImVec4 barTrack{ 0.208f, 0.188f, 0.259f, 0.55f };

        ImVec4 textPrimary{ 0.918f, 0.894f, 0.863f, 1.0f };
        ImVec4 textMuted{ 0.647f, 0.627f, 0.682f, 1.0f };
        ImVec4 textNote{ 0.431f, 0.412f, 0.471f, 1.0f };

        ImVec4 goodInk{ 0.243f, 0.549f, 0.435f, 1.0f };
        ImVec4 goodEdge{ 0.243f, 0.549f, 0.435f, 1.0f };
        ImVec4 suppressedInk{ 0.239f, 0.494f, 0.651f, 1.0f };
        ImVec4 suppressedEdge{ 0.239f, 0.494f, 0.651f, 1.0f };
        ImVec4 warnInk{ 0.800f, 0.420f, 0.286f, 1.0f };
        ImVec4 warnEdge{ 0.800f, 0.420f, 0.286f, 1.0f };
        ImVec4 badInk{ 0.769f, 0.212f, 0.306f, 1.0f };
        ImVec4 badEdge{ 0.769f, 0.212f, 0.306f, 1.0f };

        ImVec4 hudPlate{ 0.075f, 0.071f, 0.090f, 0.84f };
        ImVec4 hudBorderIdle{ 0.208f, 0.188f, 0.259f, 0.82f };
        ImVec4 hudBorderActive{ 0.208f, 0.188f, 0.259f, 0.82f };
        ImVec4 hudEmblemFill{ 0.047f, 0.055f, 0.071f, 0.84f };
        ImVec4 hudTitleIdle{ 0.941f, 0.925f, 0.886f, 0.94f };
        ImVec4 hudSegEmptyFill{ 1.0f, 1.0f, 1.0f, 0.10f };
        ImVec4 hudSegEmptyBorder{ 0.824f, 0.808f, 0.769f, 0.34f };
        ImVec4 hudNotchIdle{ 0.855f, 0.839f, 0.800f, 0.40f };
        ImVec4 hudTimerTrack{ 1.0f, 1.0f, 1.0f, 0.14f };
        ImVec4 hudAccent{ 0.918f, 0.894f, 0.863f, 1.0f };
        ImVec4 hudTrackBg{ 0.094f, 0.086f, 0.125f, 0.92f };
        ImVec4 hudTextShadow{ 0.0f, 0.0f, 0.0f, 0.82f };

        ImVec4 overlayPlate{ 0.047f, 0.055f, 0.071f, 0.88f };
        ImVec4 overlayHalo{ 0.015f, 0.020f, 0.028f, 0.60f };

        LayoutPreset layout{};
    };

    inline constexpr ThemeSnapshot DEFAULT_THEME{};

    // Reads optional Provenance_Theme.ini and Provenance_Layout.ini sidecars without ever writing to them.
    // Called from Settings::Load() before Menu::Register() connects FLICK, and published via release/acquire atomic pointer.
    void Load();

    // Lock-free access to the active immutable theme snapshot, safe from FLICK's render thread.
    [[nodiscard]] const ThemeSnapshot& Current() noexcept;

    [[nodiscard]] inline ImVec4 ToneInk(const ThemeSnapshot& a_theme, StatusTone a_tone) noexcept
    {
        switch (a_tone) {
        case StatusTone::kGood:
            return a_theme.goodInk;
        case StatusTone::kSuppressed:
            return a_theme.suppressedInk;
        case StatusTone::kWarn:
            return a_theme.warnInk;
        case StatusTone::kBad:
        default:
            return a_theme.badInk;
        }
    }

    [[nodiscard]] inline ImVec4 ToneEdge(const ThemeSnapshot& a_theme, StatusTone a_tone) noexcept
    {
        switch (a_tone) {
        case StatusTone::kGood:
            return a_theme.goodEdge;
        case StatusTone::kSuppressed:
            return a_theme.suppressedEdge;
        case StatusTone::kWarn:
            return a_theme.warnEdge;
        case StatusTone::kBad:
        default:
            return a_theme.badEdge;
        }
    }
}
