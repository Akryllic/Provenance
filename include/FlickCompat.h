#pragma once

#include <atomic>
#include <cstdint>

#include <FUCK_API.h>

// Runtime ABI version gating over FLICK's append-only FUCK_Interface table (Fuzzlesz/FUCK_API/FUCK_API.h:436-446,945-957).
// Keeps v7 as the minimum host floor while enabling v8 game-font faces and v9 themed primitives on newer hosts.

namespace FlickCompat
{
    namespace Detail
    {
        inline std::atomic<int> g_apiVersion{ 0 };
    }

    // Call once on the game thread immediately after FUCK::Connect succeeds.
    inline void CacheVersion() noexcept
    {
        const auto* iface = FUCK::GetInterface();
        Detail::g_apiVersion.store(iface ? static_cast<int>(iface->version) : 0, std::memory_order_release);
    }

    [[nodiscard]] inline int ApiVersion() noexcept
    {
        return Detail::g_apiVersion.load(std::memory_order_acquire);
    }

    [[nodiscard]] inline bool HasV8() noexcept
    {
        return ApiVersion() >= 8;
    }

    [[nodiscard]] inline bool HasV9() noexcept
    {
        return ApiVersion() >= 9;
    }

    // Resolves kLight, kMedium, kBold, and kGameIcons on v8+ hosts and degrades cleanly on v7 hosts (Fuzzlesz/FUCK/src/FUCK-Host.cpp:56-71).
    [[nodiscard]] inline ImFont* Font(FUCK::Font a_font) noexcept
    {
        if (!FUCK::GetInterface()) {
            return nullptr;
        }
        if (a_font == FUCK::Font::kRegular || a_font == FUCK::Font::kLarge) {
            return FUCK::GetFont(a_font);
        }
        if (!HasV8()) {
            return a_font == FUCK::Font::kGameIcons ? nullptr : FUCK::GetFont(FUCK::Font::kRegular);
        }
        if (ImFont* resolved = FUCK::GetFont(a_font)) {
            return resolved;
        }
        return a_font == FUCK::Font::kGameIcons ? nullptr : FUCK::GetFont(FUCK::Font::kRegular);
    }

    // Draws a filled rect honoring FLICK's active inverted-corner theme on v9+, or a plain rect on v7 and v8 (Fuzzlesz/FUCK/src/ImGui/Widgets/Corners.cpp:115-121).
    inline void DrawThemedRectFilled(const ImVec2& a_min, const ImVec2& a_max, const ImVec4& a_col, float a_rounding,
                                     int a_corners = ImDrawFlags_RoundCornersAll)
    {
        if (a_col.w <= 0.0f) return;
        const auto* iface = FUCK::GetInterface();
        if (HasV9() && iface && iface->DrawThemedRectFilled) {
            iface->DrawThemedRectFilled(a_min, a_max, a_col, a_rounding, a_corners);
            return;
        }
        FUCK::DrawRectFilled(a_min, a_max, a_col, a_rounding);
    }

    // Draws a rect border honoring FLICK's active inverted-corner theme on v9+, or a plain border on v7 and v8 (Fuzzlesz/FUCK/src/ImGui/Widgets/Corners.cpp:123-129).
    inline void DrawThemedRect(const ImVec2& a_min, const ImVec2& a_max, const ImVec4& a_col, float a_rounding,
                               float a_thickness = 1.0f)
    {
        if (a_col.w <= 0.0f || a_thickness <= 0.0f) return;
        const auto* iface = FUCK::GetInterface();
        if (HasV9() && iface && iface->DrawThemedRect) {
            iface->DrawThemedRect(a_min, a_max, a_col, a_rounding, a_thickness);
            return;
        }
        FUCK::DrawRect(a_min, a_max, a_col, a_rounding, a_thickness);
    }

    // Reads a live ImGui style color from FLICK (present since API v1), or returns a_fallback if disconnected.
    [[nodiscard]] inline ImVec4 StyleColor(ImGuiCol a_col, const ImVec4& a_fallback)
    {
        const auto* iface = FUCK::GetInterface();
        if (iface && iface->GetStyleColorVec4) {
            ImVec4 col{};
            iface->GetStyleColorVec4(a_col, &col.x, &col.y, &col.z, &col.w);
            return col;
        }
        return a_fallback;
    }

    // Reads a named FLICK theme color on v9+ hosts, or returns a_fallback on older hosts (Fuzzlesz/FUCK/src/FUCK-Host.cpp:1306-1327).
    // Upstream GetColorVec4 omits kWidgetBorder, kWidgetBorderActive, and kSeparator, so read the ImGuiCol slots OnStyleRefresh populates (Fuzzlesz/FUCK/src/ImGui/Styles.cpp:87-123,564-569).
    [[nodiscard]] inline ImVec4 ThemeColor(FUCK::ThemeColor a_which, const ImVec4& a_fallback)
    {
        if (a_which == FUCK::ThemeColor::kWidgetBorder) {
            const ImVec4 grip = StyleColor(ImGuiCol_ResizeGrip, a_fallback);
            return grip.w > 0.05f ? grip : StyleColor(ImGuiCol_Border, a_fallback);
        }
        if (a_which == FUCK::ThemeColor::kWidgetBorderActive) {
            return StyleColor(ImGuiCol_ResizeGripHovered, a_fallback);
        }
        if (a_which == FUCK::ThemeColor::kSeparator) {
            return StyleColor(ImGuiCol_Separator, a_fallback);
        }
        const auto* iface = FUCK::GetInterface();
        if (HasV9() && iface && iface->GetThemeColor) {
            ImVec4 col{};
            iface->GetThemeColor(static_cast<int>(a_which), &col.x, &col.y, &col.z, &col.w);
            return col;
        }
        return a_fallback;
    }

    // Draws crisp 1px drop-shadowed text in screen space while suppressing ImGui's secondary text shadow pass.
    inline void DrawShadowedText(const ImVec2& a_pos, const ImVec4& a_ink, const ImVec4& a_shadow, float a_shadowOffset,
                                 const char* a_text)
    {
        if (!a_text || !*a_text || a_ink.w <= 0.0f) return;
        FUCK::PushStyleColor(ImGuiCol_TextShadow, ImVec4(0.0f, 0.0f, 0.0f, 0.0f));
        if (a_shadow.w > 0.0f && a_shadowOffset > 0.0f) {
            FUCK::SetCursorScreenPos(ImVec2(a_pos.x + a_shadowOffset, a_pos.y + a_shadowOffset));
            FUCK::TextColored(a_shadow, "%s", a_text);
        }
        FUCK::SetCursorScreenPos(a_pos);
        FUCK::TextColored(a_ink, "%s", a_text);
        FUCK::PopStyleColor();
    }
}
