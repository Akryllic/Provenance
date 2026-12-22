#include "PCH.h"
#include "MenuInternal.h"

#include <algorithm>
#include <cctype>
#include <string>
#include <string_view>

#include "FlickCompat.h"

namespace MenuDetail
{
    MenuChrome ResolveChrome(const Theme::ThemeSnapshot& a_theme)
    {
        MenuChrome c;
        c.themed = a_theme.inheritFlickTheme && FlickCompat::HasV9();
        c.cardBg = a_theme.cardBg;
        c.rowBg = a_theme.rowBg;
        c.cardBorder = a_theme.cardBorder;
        c.rowBorder = a_theme.rowBorder;
        c.barTrack = a_theme.barTrack;
        c.textPrimary = a_theme.textPrimary;
        c.textMuted = a_theme.textMuted;
        c.textNote = a_theme.textNote;
        c.cardRounding = a_theme.cardRounding;
        c.pillRounding = c.themed ? std::min(a_theme.cardRounding, 3.0f) : a_theme.cardRounding;

        if (c.themed) {
            const ImVec4 winBg = FlickCompat::StyleColor(ImGuiCol_WindowBg, c.cardBg);
            if (winBg.w > 0.05f) c.cardBg = winBg;
            const ImVec4 widgetBorder = FlickCompat::ThemeColor(FUCK::ThemeColor::kWidgetBorder, c.cardBorder);
            if (widgetBorder.w > 0.05f) c.cardBorder = widgetBorder;
            const ImVec4 tabBorder = FlickCompat::ThemeColor(FUCK::ThemeColor::kTabBorder, c.rowBorder);
            if (tabBorder.w > 0.05f) c.rowBorder = tabBorder;
            const ImVec4 headerText = FlickCompat::ThemeColor(FUCK::ThemeColor::kHeaderText, c.textMuted);
            if (headerText.w > 0.05f) c.textMuted = headerText;
            const ImVec4 disabledText = FlickCompat::StyleColor(ImGuiCol_TextDisabled, c.textNote);
            if (disabledText.w > 0.05f) c.textNote = disabledText;
        }
        return c;
    }

    void DrawChromeRect(const ImVec2& a_min, const ImVec2& a_max, const ImVec4& a_fill, const ImVec4& a_border,
                        float a_rounding, float a_thickness, bool a_themed)
    {
        if (a_themed) {
            FlickCompat::DrawThemedRectFilled(a_min, a_max, a_fill, a_rounding);
            FlickCompat::DrawThemedRect(a_min, a_max, a_border, a_rounding, a_thickness);
            return;
        }
        FUCK::DrawRectFilled(a_min, a_max, a_fill, a_rounding);
        FUCK::DrawRect(a_min, a_max, a_border, a_rounding, a_thickness);
    }

    // Convert forced ALL-CAPS badge copy into clean Title Case when Vel'dun typography is active, preserving short tokens
    std::string FormatBadgeText(std::string_view a_text, bool a_titleCase)
    {
        if (!a_titleCase) {
            return std::string(a_text);
        }
        std::string out;
        out.reserve(a_text.size());
        bool wordStart = true;
        for (std::size_t i = 0; i < a_text.size(); ++i) {
            const unsigned char ch = static_cast<unsigned char>(a_text[i]);
            if (std::isalpha(ch)) {
                const bool slashAcronym =
                    (i + 1 < a_text.size() && a_text[i + 1] == '/') || (i > 0 && a_text[i - 1] == '/');
                const bool tierCode = wordStart && ch == 'T' && i + 1 < a_text.size() &&
                                      std::isdigit(static_cast<unsigned char>(a_text[i + 1]));
                if (slashAcronym || tierCode || wordStart) {
                    out.push_back(static_cast<char>(std::toupper(ch)));
                } else {
                    out.push_back(static_cast<char>(std::tolower(ch)));
                }
                wordStart = false;
            } else {
                out.push_back(static_cast<char>(ch));
                wordStart = (ch != '\'');
            }
        }
        return out;
    }

    // Status and badge pills share one compact font size so inline and stacked rows line up cleanly
    ImVec2 MeasurePill(const char* a_text, bool a_useFlickFont, float a_u)
    {
        FUCK::PushFontScaled(FlickCompat::Font(a_useFlickFont ? FUCK::Font::kBold : FUCK::Font::kRegular), 0.48f);
        const ImVec2 ts = FUCK::CalcTextSize(a_text);
        FUCK::PopFont();
        return { ts.x + 14.0f * a_u, ts.y + 6.0f * a_u };
    }

    void DrawPill(const ImVec2& a_pos, const char* a_text, const ImVec4& a_ink, const ImVec4& a_edge,
                  const MenuChrome& a_chrome, float a_u)
    {
        const auto& theme = Theme::Current();
        const ImVec2 size = MeasurePill(a_text, theme.useFlickFont, a_u);
        const ImVec2 max{ a_pos.x + size.x, a_pos.y + size.y };
        const float rounding = a_chrome.pillRounding * a_u;

        DrawChromeRect(a_pos, max, ImVec4(a_edge.x, a_edge.y, a_edge.z, theme.pillFillAlpha),
                       ImVec4(a_edge.x, a_edge.y, a_edge.z, theme.pillEdgeAlpha), rounding, 1.0f, a_chrome.themed);

        FUCK::PushFontScaled(FlickCompat::Font(theme.useFlickFont ? FUCK::Font::kBold : FUCK::Font::kRegular), 0.48f);
        FUCK::SetCursorScreenPos(ImVec2(a_pos.x + 7.0f * a_u, a_pos.y + 3.0f * a_u));
        FUCK::TextColored(a_ink, "%s", a_text);
        FUCK::PopFont();
    }

    void DrawTonePill(const ImVec2& a_pos, const char* a_text, Theme::StatusTone a_tone, const MenuChrome& a_chrome,
                      float a_u)
    {
        const auto& theme = Theme::Current();
        DrawPill(a_pos, a_text, Theme::ToneInk(theme, a_tone), Theme::ToneEdge(theme, a_tone), a_chrome, a_u);
    }
}
