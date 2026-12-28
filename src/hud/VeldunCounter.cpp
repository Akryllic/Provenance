#include "PCH.h"
#include "HudVeldun.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>

#include <FUCK_API.h>

#include "EmblemAtlas.h"
#include "FlickCompat.h"
#include "FlickHudKit.h"
#include "Theme.h"

namespace
{
    constexpr float VELDUN_OUTER_MARGIN = 6.0f;
    constexpr float VELDUN_BAR_WIDTH = 224.0f;
    constexpr float VELDUN_BAR_HEIGHT = 9.5f;
    constexpr float VELDUN_CHAMFER = 3.5f;
    constexpr float VELDUN_EMBLEM_R = 13.5f;
    constexpr float VELDUN_EMBLEM_GAP = 8.5f;
    constexpr float VELDUN_TITLE_SCALE = 0.48f;
    constexpr float VELDUN_TIMER_TEXT_SCALE = 0.43f;

    struct ResolvedPalette
    {
        ImVec4 plateBg{};
        ImVec4 frameOuter{};
        ImVec4 frameInner{};
        ImVec4 trackBg{};
        ImVec4 emblemFill{};
        ImVec4 textPrimary{};
        ImVec4 textMuted{};
        ImVec4 accent{};
        ImVec4 shadow{};
    };

    [[nodiscard]] ImVec4 WithAlpha(const ImVec4& a_col, float a_alpha) noexcept
    {
        return { a_col.x, a_col.y, a_col.z, std::clamp(a_col.w * a_alpha, 0.0f, 1.0f) };
    }

    [[nodiscard]] ImVec4 RgbAlpha(const Hud::ColorRGB& a_rgb, float a_alpha) noexcept
    {
        return { a_rgb.r, a_rgb.g, a_rgb.b, std::clamp(a_alpha, 0.0f, 1.0f) };
    }

    [[nodiscard]] ImVec4 LiftTone(const Hud::ColorRGB& a_rgb, float a_lift, float a_alpha) noexcept
    {
        return {
            std::clamp(a_rgb.r + (1.0f - a_rgb.r) * a_lift, 0.0f, 1.0f),
            std::clamp(a_rgb.g + (1.0f - a_rgb.g) * a_lift, 0.0f, 1.0f),
            std::clamp(a_rgb.b + (1.0f - a_rgb.b) * a_lift, 0.0f, 1.0f),
            std::clamp(a_alpha, 0.0f, 1.0f),
        };
    }

    // Soften high-chroma race tones slightly so they sit inside Vel'dun's matte parchment and obsidian chrome
    [[nodiscard]] Hud::ColorRGB HarmonizeFill(const Hud::ColorRGB& a_rgb, bool a_crisis) noexcept
    {
        const float luma = a_rgb.r * 0.299f + a_rgb.g * 0.587f + a_rgb.b * 0.114f;
        const float keepSat = a_crisis ? 0.88f : 0.78f;
        const float dim = a_crisis ? 0.94f : 0.86f;
        return {
            std::clamp((luma + (a_rgb.r - luma) * keepSat) * dim, 0.0f, 1.0f),
            std::clamp((luma + (a_rgb.g - luma) * keepSat) * dim, 0.0f, 1.0f),
            std::clamp((luma + (a_rgb.b - luma) * keepSat) * dim, 0.0f, 1.0f),
        };
    }

    // Resolve live FLICK Vel'dun.ini chrome tokens on v9+ hosts while keeping sidecar colors as fallback
    [[nodiscard]] ResolvedPalette ResolvePalette(const Theme::ThemeSnapshot& a_theme)
    {
        ResolvedPalette p;
        p.plateBg = a_theme.hudPlate;
        p.frameOuter = a_theme.hudBorderActive;
        p.frameInner = a_theme.hudBorderIdle;
        p.trackBg = a_theme.hudTrackBg;
        p.emblemFill = a_theme.hudEmblemFill;
        p.textPrimary = a_theme.textPrimary;
        p.textMuted = a_theme.textMuted;
        p.accent = a_theme.hudAccent;
        p.shadow = a_theme.hudTextShadow;

        if (a_theme.inheritFlickTheme && FlickCompat::HasV9()) {
            const ImVec4 winBg = FlickCompat::StyleColor(ImGuiCol_WindowBg, p.plateBg);
            if (winBg.w > 0.05f) {
                p.plateBg = winBg;
            }
            const ImVec4 wBorder = FlickCompat::ThemeColor(FUCK::ThemeColor::kWidgetBorder, p.frameOuter);
            if (wBorder.w > 0.05f) {
                p.frameOuter = wBorder;
            }
            const ImVec4 tBorder = FlickCompat::ThemeColor(FUCK::ThemeColor::kTabBorder, p.frameInner);
            if (tBorder.w > 0.05f) {
                p.frameInner = tBorder;
            }
            const ImVec4 hdrText = FlickCompat::ThemeColor(FUCK::ThemeColor::kHeaderText, p.textMuted);
            if (hdrText.w > 0.05f) {
                p.textMuted = hdrText;
            }
        }
        return p;
    }

    [[nodiscard]] const char* SelectTitle(const Hud::Internal::Unpacked& a_reading, const Hud::RaceVisual& a_visual,
                                          bool a_titleCase) noexcept
    {
        if (a_reading.crisis && a_reading.counter == Hud::Counter::kCinderEdge && a_reading.crisisPower > 0) {
            constexpr std::array<const char*, 3> PYRE_UPPER{
                "VELOTH'S PYRE +1",
                "VELOTH'S PYRE +2",
                "VELOTH'S PYRE +3",
            };
            constexpr std::array<const char*, 3> PYRE_TITLE{
                "Veloth's Pyre +1",
                "Veloth's Pyre +2",
                "Veloth's Pyre +3",
            };
            const auto idx = static_cast<std::size_t>(std::clamp(a_reading.crisisPower, 1, 3) - 1);
            return a_titleCase ? PYRE_TITLE[idx] : PYRE_UPPER[idx];
        }
        if (a_titleCase) {
            const char* picked = a_reading.crisis ? a_visual.crisisTitleCase : a_visual.hudTitleCase;
            if (picked && *picked) {
                return picked;
            }
        }
        return a_reading.crisis ? a_visual.crisisTitle : a_visual.hudTitle;
    }

    void DrawDiamond(const ImVec2& a_center, float a_radius, const ImVec4& a_fill, const ImVec4& a_border,
                     float a_thickness)
    {
        const ImVec2 top{ a_center.x, a_center.y - a_radius };
        const ImVec2 right{ a_center.x + a_radius, a_center.y };
        const ImVec2 bottom{ a_center.x, a_center.y + a_radius };
        const ImVec2 left{ a_center.x - a_radius, a_center.y };
        if (a_fill.w > 0.0f) {
            FUCK::DrawQuadFilled(top, right, bottom, left, a_fill);
        }
        if (a_border.w > 0.0f && a_thickness > 0.0f) {
            FUCK::DrawQuad(top, right, bottom, left, a_border, a_thickness);
        }
    }

    // Draws a horizontally chamfered bar polygon using three convex pieces to echo Vel'dun's TrueHUD bar ends
    void DrawChamferBarFilled(const ImVec2& a_min, const ImVec2& a_max, float a_chamfer, const ImVec4& a_col)
    {
        if (a_col.w <= 0.0f || a_max.x <= a_min.x || a_max.y <= a_min.y) return;
        const float ch = std::min({ a_chamfer, (a_max.x - a_min.x) * 0.45f, (a_max.y - a_min.y) * 0.5f });
        if (ch <= 0.5f) {
            FUCK::DrawRectFilled(a_min, a_max, a_col, 0.0f);
            return;
        }
        const float midY = (a_min.y + a_max.y) * 0.5f;
        FUCK::DrawTriangleFilled(ImVec2(a_min.x, midY), ImVec2(a_min.x + ch, a_min.y), ImVec2(a_min.x + ch, a_max.y),
                                 a_col);
        FUCK::DrawRectFilled(ImVec2(a_min.x + ch, a_min.y), ImVec2(a_max.x - ch, a_max.y), a_col, 0.0f);
        FUCK::DrawTriangleFilled(ImVec2(a_max.x, midY), ImVec2(a_max.x - ch, a_max.y), ImVec2(a_max.x - ch, a_min.y),
                                 a_col);
    }

    void DrawChamferBarOutline(const ImVec2& a_min, const ImVec2& a_max, float a_chamfer, const ImVec4& a_col,
                               float a_thickness)
    {
        if (a_col.w <= 0.0f || a_thickness <= 0.0f || a_max.x <= a_min.x || a_max.y <= a_min.y) return;
        const float ch = std::min({ a_chamfer, (a_max.x - a_min.x) * 0.45f, (a_max.y - a_min.y) * 0.5f });
        if (ch <= 0.5f) {
            FUCK::DrawRect(a_min, a_max, a_col, 0.0f, a_thickness);
            return;
        }
        const float midY = (a_min.y + a_max.y) * 0.5f;
        const std::array<ImVec2, 6> pts{ {
            { a_min.x, midY },
            { a_min.x + ch, a_min.y },
            { a_max.x - ch, a_min.y },
            { a_max.x, midY },
            { a_max.x - ch, a_max.y },
            { a_min.x + ch, a_max.y },
        } };
        for (std::size_t i = 0; i < pts.size(); ++i) {
            FUCK::DrawLine(pts[i], pts[(i + 1) % pts.size()], a_col, a_thickness);
        }
    }

    struct VeldunMetrics
    {
        float outerMargin{ 0.0f };
        float padX{ 0.0f };
        float padY{ 0.0f };
        float emblemR{ 0.0f };
        float emblemGap{ 0.0f };
        float emblemBlockW{ 0.0f };
        float labelH{ 0.0f };
        float labelGap{ 0.0f };
        float titleW{ 0.0f };
        float countW{ 0.0f };
        float timerTextW{ 0.0f };
        float barW{ 0.0f };
        float barH{ 0.0f };
        float timerGap{ 0.0f };
        float timerH{ 0.0f };
        float rightColW{ 0.0f };
        float rightColH{ 0.0f };
        float boxW{ 0.0f };
        float boxH{ 0.0f };
        float totalW{ 0.0f };
        float totalH{ 0.0f };
        const char* title{ "" };
        char countText[20]{};
        char timerText[16]{};
    };

    [[nodiscard]] VeldunMetrics MeasureVeldun(const Hud::Internal::Unpacked& a_reading, const Hud::RaceVisual& a_visual,
                                              std::int32_t a_pips, std::int32_t a_filled, std::int32_t a_notch,
                                              Hud::Style a_style, bool a_showEmblem, bool a_showTimer, bool a_showLabel,
                                              bool a_ticking, std::uint16_t a_timerTenths, float a_scale, float a_u,
                                              bool a_allowFontQuery)
    {
        const auto& theme = Theme::Current();
        VeldunMetrics m;
        m.outerMargin = VELDUN_OUTER_MARGIN * a_u;
        m.padX = theme.framelessHud ? (3.0f * a_u) : (12.0f * a_u);
        m.padY = theme.framelessHud ? (2.0f * a_u) : (8.0f * a_u);
        m.emblemR = VELDUN_EMBLEM_R * a_u;
        m.emblemGap = VELDUN_EMBLEM_GAP * a_u;
        m.emblemBlockW = a_showEmblem ? (m.emblemR * 2.0f + m.emblemGap) : 0.0f;

        m.barW = VELDUN_BAR_WIDTH * a_u;
        m.barH = VELDUN_BAR_HEIGHT * a_u;
        (void)a_style;
        (void)a_notch;

        m.title = SelectTitle(a_reading, a_visual, theme.titleCaseLabels);
        std::snprintf(m.countText, sizeof(m.countText), "%d / %d", a_filled, a_pips);
        if (a_ticking && a_timerTenths > 0) {
            std::snprintf(m.timerText, sizeof(m.timerText), "%.1fs", static_cast<float>(a_timerTenths) * 0.1f);
        }

        float minLabelW = 0.0f;
        if (a_showLabel) {
            if (a_allowFontQuery) {
                ImFont* titleFont = FlickCompat::Font(a_reading.crisis ? FUCK::Font::kBold : FUCK::Font::kMedium);
                FUCK::PushFontScaled(titleFont, VELDUN_TITLE_SCALE * a_scale);
                const ImVec2 tSz = FUCK::CalcTextSize(m.title);
                const ImVec2 cSz = FUCK::CalcTextSize(m.countText);
                FUCK::PopFont();
                m.titleW = tSz.x;
                m.countW = cSz.x;
                m.labelH = std::max(tSz.y, cSz.y);

                if (m.timerText[0] != '\0') {
                    FUCK::PushFontScaled(FlickCompat::Font(FUCK::Font::kLight), VELDUN_TIMER_TEXT_SCALE * a_scale);
                    const ImVec2 tmSz = FUCK::CalcTextSize(m.timerText);
                    FUCK::PopFont();
                    m.timerTextW = tmSz.x;
                    m.labelH = std::max(m.labelH, tmSz.y);
                }
            } else {
                const float approxChar = 7.4f * a_u;
                m.titleW = static_cast<float>(std::strlen(m.title)) * approxChar;
                m.countW = static_cast<float>(std::strlen(m.countText)) * approxChar;
                m.timerTextW = static_cast<float>(std::strlen(m.timerText)) * (6.6f * a_u);
                m.labelH = 14.5f * a_u;
            }
            const float rightTextW = m.countW + (m.timerTextW > 0.0f ? (m.timerTextW + 7.0f * a_u) : 0.0f);
            minLabelW = m.titleW + 12.0f * a_u + rightTextW;
            m.labelGap = 3.5f * a_u;
        }

        m.timerGap = a_showTimer ? 3.5f * a_u : 0.0f;
        m.timerH = a_showTimer ? std::max(2.5f, 3.0f * a_u) : 0.0f;

        m.rightColW = std::max(m.barW, minLabelW);
        m.rightColH = m.labelH + m.labelGap + m.barH + m.timerGap + m.timerH;
        const float contentW = m.emblemBlockW + m.rightColW;
        const float contentH = std::max(a_showEmblem ? m.emblemR * 2.0f : 0.0f, m.rightColH);

        m.boxW = contentW + m.padX * 2.0f;
        m.boxH = contentH + m.padY * 2.0f;
        m.totalW = m.boxW + m.outerMargin * 2.0f;
        m.totalH = m.boxH + m.outerMargin * 2.0f;
        return m;
    }

    void DrawVeldunSegmentedBar(const ImVec2& a_barMin, const ImVec2& a_barMax, const Hud::Veldun::CounterDrawArgs& a_args,
                                const ResolvedPalette& a_pal)
    {
        const float u = a_args.u;
        const float alpha = a_args.alpha;
        const float barW = a_barMax.x - a_barMin.x;
        const float barH = a_barMax.y - a_barMin.y;
        const float chamfer = VELDUN_CHAMFER * u;
        const float stroke = std::max(1.0f, 1.0f * u);
        const float shadowOff = std::max(1.0f, 1.0f * u);

        // Dark outer lift shadow and perimeter outline matching Vel'dun TrueHUD player meters
        DrawChamferBarFilled(ImVec2(a_barMin.x + shadowOff, a_barMin.y + shadowOff),
                             ImVec2(a_barMax.x + shadowOff, a_barMax.y + shadowOff), chamfer,
                             ImVec4(0.0f, 0.0f, 0.0f, 0.52f * alpha));
        DrawChamferBarOutline(ImVec2(a_barMin.x - stroke, a_barMin.y - stroke),
                              ImVec2(a_barMax.x + stroke, a_barMax.y + stroke), chamfer + stroke * 0.5f,
                              ImVec4(0.0f, 0.0f, 0.0f, 0.85f * alpha), stroke);

        // Recessed obsidian-ash bar track with a subtle upper inner shadow band
        DrawChamferBarFilled(a_barMin, a_barMax, chamfer, WithAlpha(a_pal.trackBg, alpha));
        const float innerInset = std::max(1.0f, 1.2f * u);
        const ImVec2 innerMin{ a_barMin.x + innerInset, a_barMin.y + innerInset };
        const ImVec2 innerMax{ a_barMax.x - innerInset, a_barMax.y - innerInset };
        const float innerW = std::max(1.0f, innerMax.x - innerMin.x);
        const float innerH = std::max(1.0f, innerMax.y - innerMin.y);
        const float innerCh = std::max(0.0f, chamfer - innerInset * 0.7f);

        FUCK::DrawRectFilled(ImVec2(innerMin.x + innerCh, innerMin.y),
                             ImVec2(innerMax.x - innerCh, innerMin.y + std::max(1.0f, innerH * 0.24f)),
                             ImVec4(0.0f, 0.0f, 0.0f, 0.34f * alpha), 0.0f);

        // Filled segments inside the recessed track with subtle two-tone metallic sheen and zero neon glow
        const auto fillRgb = HarmonizeFill(a_args.activeRgb, a_args.reading.crisis);
        const float cellW = innerW / static_cast<float>(a_args.pips);
        const float sheenH = std::max(1.5f, innerH * 0.38f);
        for (std::int32_t i = 0; i < a_args.pips; ++i) {
            if (i >= a_args.filled) continue;
            const float x0 = innerMin.x + static_cast<float>(i) * cellW;
            const float x1 = (i + 1 == a_args.pips) ? innerMax.x : (innerMin.x + static_cast<float>(i + 1) * cellW);
            const float popT = (i == a_args.popIndex && a_args.popAge < a_args.popSeconds)
                                   ? (1.0f - a_args.popAge / a_args.popSeconds)
                                   : 0.0f;

            const ImVec4 bodyCol = RgbAlpha(fillRgb, (0.92f + popT * 0.08f) * alpha);
            const ImVec4 sheenCol = LiftTone(fillRgb, 0.22f + popT * 0.35f, (0.86f + popT * 0.14f) * alpha);

            const float leftClip = (i == 0) ? innerCh : 0.0f;
            const float rightClip = (i + 1 == a_args.pips) ? innerCh : 0.0f;
            if (i == 0 && innerCh > 0.5f) {
                const float midY = (innerMin.y + innerMax.y) * 0.5f;
                FUCK::DrawTriangleFilled(ImVec2(x0, midY), ImVec2(x0 + innerCh, innerMin.y),
                                         ImVec2(x0 + innerCh, innerMax.y), bodyCol);
            }
            if (i + 1 == a_args.pips && innerCh > 0.5f) {
                const float midY = (innerMin.y + innerMax.y) * 0.5f;
                FUCK::DrawTriangleFilled(ImVec2(x1, midY), ImVec2(x1 - innerCh, innerMax.y),
                                         ImVec2(x1 - innerCh, innerMin.y), bodyCol);
            }
            const float rx0 = x0 + leftClip;
            const float rx1 = x1 - rightClip;
            if (rx1 > rx0) {
                FUCK::DrawRectFilled(ImVec2(rx0, innerMin.y), ImVec2(rx1, innerMax.y), bodyCol, 0.0f);
                FUCK::DrawRectFilled(ImVec2(rx0, innerMin.y), ImVec2(rx1, innerMin.y + sheenH), sheenCol, 0.0f);
                if (popT > 0.0f) {
                    FUCK::DrawRectFilled(ImVec2(rx0, innerMin.y), ImVec2(rx1, innerMax.y),
                                         ImVec4(1.0f, 1.0f, 1.0f, popT * 0.45f * alpha), 0.0f);
                }
            }
        }

        // Architectural vertical segment dividers
        for (std::int32_t i = 1; i < a_args.pips; ++i) {
            const float divX = std::floor(innerMin.x + static_cast<float>(i) * cellW);
            FUCK::DrawLine(ImVec2(divX, innerMin.y), ImVec2(divX, innerMax.y),
                           ImVec4(0.0f, 0.0f, 0.0f, 0.78f * alpha), std::max(1.0f, 1.1f * u));
            FUCK::DrawLine(ImVec2(divX + stroke, innerMin.y), ImVec2(divX + stroke, innerMax.y),
                           WithAlpha(a_pal.frameInner, 0.55f * alpha), stroke);
        }

        // Double-bevel Morrowind frame (inner stone bezel + outer bone or active rim)
        const ImVec4 outerFrameCol = a_args.reading.crisis
                                         ? RgbAlpha(a_args.activeRgb, (0.86f + a_args.pulse * 0.14f) * alpha)
                                     : a_args.isPeak ? WithAlpha(a_pal.accent, 0.96f * alpha)
                                     : (a_args.filled > 0) ? WithAlpha(a_pal.frameOuter, 0.92f * alpha)
                                                           : WithAlpha(a_pal.frameInner, 0.88f * alpha);
        DrawChamferBarOutline(innerMin, innerMax, innerCh, WithAlpha(a_pal.frameInner, 0.65f * alpha), stroke);
        DrawChamferBarOutline(a_barMin, a_barMax, chamfer, outerFrameCol,
                              a_args.reading.crisis ? std::max(1.25f, 1.35f * u) : stroke);

        // Micro-diamond endcap finials at both tips of the Morrowind frame
        const float finialR = 2.1f * u;
        const float midY = a_barMin.y + barH * 0.5f;
        DrawDiamond(ImVec2(a_barMin.x, midY), finialR, outerFrameCol, ImVec4(0.0f, 0.0f, 0.0f, 0.85f * alpha),
                    std::max(0.8f, 0.8f * u));
        DrawDiamond(ImVec2(a_barMax.x, midY), finialR, outerFrameCol, ImVec4(0.0f, 0.0f, 0.0f, 0.85f * alpha),
                    std::max(0.8f, 0.8f * u));

        // Threshold notch diamond (e.g. Nord 3 / 5 Shake Off milestone)
        if (a_args.notch > 0 && a_args.notch < a_args.pips) {
            const float notchX = innerMin.x + static_cast<float>(a_args.notch) * cellW;
            const bool reached = a_args.filled >= a_args.notch;
            const ImVec4 pipFill = reached ? WithAlpha(a_pal.frameOuter, alpha) : WithAlpha(a_pal.emblemFill, alpha);
            const ImVec4 pipEdge = reached ? RgbAlpha(a_args.activeRgb, alpha) : WithAlpha(a_pal.frameInner, alpha);
            DrawDiamond(ImVec2(notchX, midY), 3.3f * u, pipFill, pipEdge, std::max(1.0f, 1.0f * u));
        }

        (void)barW;
    }

    [[nodiscard]] ImVec2 MeasureDialSize(std::int32_t a_pips, std::int32_t a_filled, bool a_showLabel, float a_u) noexcept
    {
        const float dialBox = (FlickHudKit::kDefaultDialOuterRadius + FlickHudKit::kDefaultDialPad) * 2.0f * a_u;
        if (!a_showLabel) {
            return ImVec2(dialBox, dialBox);
        }
        char buf[16]{};
        const int len = std::snprintf(buf, sizeof(buf), "%d/%d", a_filled, a_pips);
        const float numW = static_cast<float>(std::max(3, len)) * 7.2f * a_u;
        return ImVec2(dialBox + 7.0f * a_u + numW + 3.0f * a_u, dialBox);
    }

    void DrawVeldunPointedDial(const Hud::Veldun::CounterDrawArgs& a_args)
    {
        const float u = a_args.u;
        const float alpha = a_args.alpha;
        const auto pal = FlickHudKit::ResolveVeldunPalette(Theme::Current().inheritFlickTheme);
        const bool isDiamond = (a_args.style == Hud::Style::kDialDiamond);
        const auto coreShape = isDiamond ? FlickHudKit::DialCoreShape::kDiamond : FlickHudKit::DialCoreShape::kRound;

        const float rOut = FlickHudKit::kDefaultDialOuterRadius * u;
        const float bandW = FlickHudKit::kDefaultDialBandWidth * u;
        const float coreR = FlickHudKit::kDefaultDialCoreRadius * u;
        const float pad = FlickHudKit::kDefaultDialPad * u;
        const float dialBox = (rOut + pad) * 2.0f;
        const float shadowOff = std::max(1.0f, 1.0f * u);

        char countBuf[16]{};
        ImFont* numFont = nullptr;
        ImVec2 numSz{ 0.0f, 0.0f };
        const float numGap = a_args.showLabel ? (7.0f * u) : 0.0f;
        if (a_args.showLabel) {
            std::snprintf(countBuf, sizeof(countBuf), "%d/%d", a_args.filled, a_args.pips);
            numFont = FlickHudKit::Font(a_args.isHot ? FUCK::Font::kBold : FUCK::Font::kMedium);
            const float fontSize = std::max(10.0f, 12.5f * u);
            if (numFont) {
                FUCK::PushFont(numFont, fontSize);
            }
            numSz = FUCK::CalcTextSize(countBuf);
        }

        const float totalW = a_args.showLabel ? (dialBox + numGap + numSz.x + 3.0f * u) : dialBox;
        const float totalH = dialBox;

        const ImVec2 origin = FUCK::GetCursorScreenPos();
        FUCK::Dummy(ImVec2(totalW, totalH));

        const ImVec2 center{ origin.x + rOut + pad, origin.y + rOut + pad };
        const auto fillRgb = HarmonizeFill(a_args.activeRgb, a_args.reading.crisis);
        const float popT = (a_args.popIndex >= 0 && a_args.popAge < a_args.popSeconds)
                               ? (1.0f - a_args.popAge / a_args.popSeconds)
                               : 0.0f;

        FlickHudKit::DiscreteDialParams dial{};
        dial.center = center;
        dial.outerRadius = rOut;
        dial.bandWidth = bandW;
        dial.coreRadius = coreR;
        dial.coreShape = coreShape;
        dial.pips = a_args.pips;
        dial.filled = a_args.filled;
        dial.notch = a_args.notch;
        dial.fillColor = RgbAlpha(fillRgb, 1.0f);
        dial.alertCoreFill = pal.coreAlertBg;
        dial.timerFrac = (a_args.filled == 0 && !a_args.reading.crisis && !a_args.reading.lit)
                             ? 0.0f
                             : std::clamp(a_args.timerFrac, 0.0f, 1.0f);
        dial.timerTicking = a_args.ticking;
        dial.showTimer = a_args.showTimer;
        dial.alert = a_args.isHot;
        dial.popIndex = a_args.popIndex;
        dial.popFrac = popT;
        dial.alpha = alpha;
        dial.u = u;
        FlickHudKit::DrawDiscretePointedDial(dial, pal);

        const ImVec4 iconTint = a_args.isHot
                                    ? ImVec4(0.949f, 0.925f, 0.894f, 0.98f * alpha)
                                    : (a_args.filled > 0 ? FlickHudKit::WithAlpha(pal.frameOuter, 0.96f * alpha)
                                                         : FlickHudKit::WithAlpha(pal.frameOuter, 0.84f * alpha));
        const float emblemRadius = coreR * (isDiamond ? 0.78f : 0.94f);
        if (!EmblemAtlas::Draw(a_args.visual->emblemIcon, center, emblemRadius, iconTint, 0.78f * alpha,
                               0.75f * u) &&
            a_args.visual->iconGlyph && *a_args.visual->iconGlyph) {
            if (ImFont* iconFont = FlickHudKit::Font(FUCK::Font::kGameIcons)) {
                FUCK::PushFontScaled(iconFont, 0.44f * a_args.scale);
                const ImVec2 iconSize = FUCK::CalcTextSize(a_args.visual->iconGlyph);
                FlickHudKit::DrawShadowedText(ImVec2(center.x - iconSize.x * 0.5f, center.y - iconSize.y * 0.5f),
                                              iconTint, FlickHudKit::WithAlpha(pal.shadow, alpha), shadowOff,
                                              a_args.visual->iconGlyph);
                FUCK::PopFont();
            }
        }

        if (a_args.showLabel) {
            const ImVec4 numInk = a_args.isHot ? LiftTone(a_args.activeRgb, 0.52f, 0.98f * alpha)
                                               : FlickHudKit::WithAlpha(pal.frameOuter, 0.98f * alpha);
            const ImVec4 outlineCol{ 0.0f, 0.0f, 0.0f, 0.90f * alpha };
            const ImVec2 numPos{ origin.x + dialBox + numGap, origin.y + (totalH - numSz.y) * 0.5f };
            FlickHudKit::DrawOutlinedText(numPos, numInk, outlineCol, shadowOff, countBuf);
            if (numFont) {
                FUCK::PopFont();
            }
        }
    }
}

namespace Hud::Veldun
{
    ImVec2 MeasureCounterSize(const Hud::Internal::Unpacked& a_reading, const Hud::RaceVisual& a_visual,
                              std::int32_t a_pips, std::int32_t a_filled, std::int32_t a_notch, Hud::Style a_style,
                              bool a_showEmblem, bool a_showTimer, bool a_showLabel, float a_scale, float a_u)
    {
        if (a_style == Hud::Style::kDialDiamond || a_style == Hud::Style::kDialRound) {
            return MeasureDialSize(a_pips, a_filled, a_showLabel, a_u);
        }
        const auto m = MeasureVeldun(a_reading, a_visual, a_pips, a_filled, a_notch, a_style, a_showEmblem, a_showTimer,
                                     a_showLabel, a_reading.ticking, a_reading.timerTenths, a_scale, a_u, false);
        return ImVec2(m.totalW, m.totalH);
    }

    void DrawCounter(const CounterDrawArgs& a_args)
    {
        if (!a_args.visual || a_args.alpha <= 0.0f || a_args.u <= 0.0f) return;

        if (a_args.style == Hud::Style::kDialDiamond || a_args.style == Hud::Style::kDialRound) {
            DrawVeldunPointedDial(a_args);
            return;
        }

        const auto& theme = Theme::Current();
        const auto pal = ResolvePalette(theme);
        const float u = a_args.u;
        const float alpha = a_args.alpha;
        const float stroke = std::max(1.0f, 1.0f * u);

        const auto m = MeasureVeldun(a_args.reading, *a_args.visual, a_args.pips, a_args.filled, a_args.notch,
                                     a_args.style, a_args.showEmblem, a_args.showTimer, a_args.showLabel,
                                     a_args.ticking, a_args.timerTenths, a_args.scale, u, true);

        const ImVec2 origin = FUCK::GetCursorScreenPos();
        FUCK::Dummy(ImVec2(m.totalW, m.totalH));

        const ImVec2 boxMin{ origin.x + m.outerMargin, origin.y + m.outerMargin };
        const ImVec2 boxMax{ boxMin.x + m.boxW, boxMin.y + m.boxH };

        // Frameless mode floats directly over the world like Vel'dun's TrueHUD meters; vignette or explicit card mode remain opt-in
        if (!theme.framelessHud && a_args.backdrop == Hud::Backdrop::kGlass) {
            const float rounding = theme.cardRounding * u;
            FlickCompat::DrawThemedRectFilled(boxMin, boxMax, WithAlpha(pal.plateBg, alpha), rounding);
            const ImVec4 borderCol = a_args.reading.crisis
                                         ? RgbAlpha(a_args.activeRgb, (0.88f + a_args.pulse * 0.12f) * alpha)
                                     : a_args.filled > 0 ? WithAlpha(pal.frameOuter, 0.92f * alpha)
                                                         : WithAlpha(pal.frameInner, 0.85f * alpha);
            FlickCompat::DrawThemedRect(boxMin, boxMax, borderCol, rounding, stroke);
        } else if (a_args.backdrop == Hud::Backdrop::kVignette) {
            const float baseRound = std::min(m.boxH * 0.45f, 14.0f * u);
            for (int pass = 4; pass >= 0; --pass) {
                const float expand = static_cast<float>(pass) * 1.6f * u;
                FUCK::DrawRectFilled(ImVec2(boxMin.x - expand, boxMin.y - expand),
                                     ImVec2(boxMax.x + expand, boxMax.y + expand),
                                     ImVec4(0.03f, 0.025f, 0.02f, 0.075f * alpha), baseRound + expand);
            }
        }

        const float colX = boxMin.x + m.padX + m.emblemBlockW;
        const float colRight = boxMax.x - m.padX;
        float curY = boxMin.y + (m.boxH - m.rightColH) * 0.5f;

        if (a_args.showEmblem) {
            const ImVec2 embCenter{ boxMin.x + m.padX + m.emblemR, boxMin.y + m.boxH * 0.5f };
            const ImVec4 embOuterBorder = a_args.reading.crisis
                                              ? RgbAlpha(a_args.activeRgb, (0.90f + a_args.pulse * 0.10f) * alpha)
                                          : a_args.isPeak ? WithAlpha(pal.accent, 0.96f * alpha)
                                          : a_args.filled > 0 ? WithAlpha(pal.frameOuter, 0.94f * alpha)
                                                              : WithAlpha(pal.frameInner, 0.88f * alpha);
            const ImVec4 iconTint =
                (a_args.filled > 0 || a_args.isHot) ? RgbAlpha(a_args.activeRgb, 0.96f * alpha)
                                                    : WithAlpha(pal.frameOuter, 0.92f * alpha);

            // Double-bevel Morrowind diamond crest with a dark obsidian halo
            DrawDiamond(embCenter, m.emblemR + 1.4f * u, ImVec4(0.0f, 0.0f, 0.0f, 0.78f * alpha),
                        ImVec4(0.0f, 0.0f, 0.0f, 0.0f), 0.0f);
            DrawDiamond(embCenter, m.emblemR, WithAlpha(pal.emblemFill, alpha), embOuterBorder,
                        a_args.reading.crisis ? std::max(1.4f, 1.5f * u) : std::max(1.1f, 1.2f * u));
            if (m.emblemR > 4.0f * u) {
                DrawDiamond(embCenter, m.emblemR - 2.2f * u, ImVec4(0.0f, 0.0f, 0.0f, 0.0f),
                            WithAlpha(pal.frameInner, 0.55f * alpha), std::max(0.8f, 0.85f * u));
            }

            if (!EmblemAtlas::Draw(a_args.visual->emblemIcon, embCenter, m.emblemR * 0.92f, iconTint, 0.78f * alpha,
                                   0.75f * u) &&
                a_args.visual->iconGlyph && *a_args.visual->iconGlyph) {
                if (ImFont* iconFont = FlickCompat::Font(FUCK::Font::kGameIcons)) {
                    FUCK::PushFontScaled(iconFont, 0.52f * a_args.scale);
                    const ImVec2 iconSize = FUCK::CalcTextSize(a_args.visual->iconGlyph);
                    FlickCompat::DrawShadowedText(
                        ImVec2(embCenter.x - iconSize.x * 0.5f, embCenter.y - iconSize.y * 0.5f), iconTint,
                        WithAlpha(pal.shadow, alpha), stroke, a_args.visual->iconGlyph);
                    FUCK::PopFont();
                }
            }
        }

        if (a_args.showLabel) {
            const ImVec4 titleInk = a_args.reading.crisis
                                        ? LiftTone(a_args.activeRgb, 0.45f, 0.98f * alpha)
                                    : a_args.isPeak ? WithAlpha(pal.accent, 0.98f * alpha)
                                                    : WithAlpha(pal.textPrimary, 0.96f * alpha);
            const ImVec4 countInk = a_args.isHot ? LiftTone(a_args.activeRgb, 0.45f, 0.98f * alpha)
                                                 : WithAlpha(pal.textPrimary, 0.94f * alpha);
            const ImVec4 shadowCol = WithAlpha(pal.shadow, alpha);
            const float sh = std::max(1.0f, 1.0f * u);

            ImFont* titleFont = FlickCompat::Font(a_args.reading.crisis ? FUCK::Font::kBold : FUCK::Font::kMedium);
            FUCK::PushFontScaled(titleFont, VELDUN_TITLE_SCALE * a_args.scale);
            FlickCompat::DrawShadowedText(ImVec2(colX, curY), titleInk, shadowCol, sh, m.title);
            FlickCompat::DrawShadowedText(ImVec2(colRight - m.countW, curY), countInk, shadowCol, sh, m.countText);
            FUCK::PopFont();

            if (m.timerText[0] != '\0') {
                FUCK::PushFontScaled(FlickCompat::Font(FUCK::Font::kLight), VELDUN_TIMER_TEXT_SCALE * a_args.scale);
                const ImVec2 tmSz = FUCK::CalcTextSize(m.timerText);
                const float timerX = colRight - m.countW - 7.0f * u - tmSz.x;
                const float timerY = curY + (m.labelH - tmSz.y) * 0.5f;
                FlickCompat::DrawShadowedText(ImVec2(timerX, timerY), WithAlpha(pal.textMuted, 0.95f * alpha),
                                              shadowCol, sh, m.timerText);
                FUCK::PopFont();
            }

            curY += m.labelH + m.labelGap;
        }

        const ImVec2 barMin{ colX, curY };
        const ImVec2 barMax{ colRight, curY + m.barH };
        DrawVeldunSegmentedBar(barMin, barMax, a_args, pal);

        if (a_args.showTimer) {
            const float ty = barMax.y + m.timerGap;
            const float tw = colRight - colX;
            const float insetCh = VELDUN_CHAMFER * u * 0.8f;
            const ImVec2 tMin{ colX + insetCh, ty };
            const ImVec2 tMax{ colX + tw - insetCh, ty + m.timerH };

            FUCK::DrawRectFilled(tMin, tMax, WithAlpha(pal.trackBg, 0.88f * alpha), 0.0f);
            FUCK::DrawRect(tMin, tMax, WithAlpha(pal.frameInner, 0.55f * alpha), 0.0f, stroke);

            const float fillFrac = (a_args.filled == 0 && !a_args.reading.crisis && !a_args.reading.lit)
                                       ? 0.0f
                                       : std::clamp(a_args.timerFrac, 0.0f, 1.0f);
            if (fillFrac > 0.0f) {
                const ImVec4 fillCol =
                    a_args.isHot ? RgbAlpha(a_args.activeRgb, (a_args.ticking ? 0.92f : 0.58f) * alpha)
                                 : WithAlpha(pal.accent, (a_args.ticking ? 0.88f : 0.50f) * alpha);
                const float innerW = std::max(0.0f, (tMax.x - tMin.x) * fillFrac);
                if (innerW > 0.5f) {
                    FUCK::DrawRectFilled(tMin, ImVec2(tMin.x + innerW, tMax.y), fillCol, 0.0f);
                }
            }
        }
    }
}
