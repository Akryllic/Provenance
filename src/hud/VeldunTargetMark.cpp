#include "PCH.h"
#include "HudVeldun.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>

#include <FUCK_API.h>

#include "EmblemAtlas.h"
#include "FlickCompat.h"
#include "Theme.h"

namespace
{
    [[nodiscard]] ImVec4 WithAlpha(const ImVec4& a_col, float a_alpha) noexcept
    {
        return { a_col.x, a_col.y, a_col.z, std::clamp(a_col.w * a_alpha, 0.0f, 1.0f) };
    }

    [[nodiscard]] ImVec4 RgbAlpha(const Hud::ColorRGB& a_rgb, float a_alpha) noexcept
    {
        return { a_rgb.r, a_rgb.g, a_rgb.b, std::clamp(a_alpha, 0.0f, 1.0f) };
    }

    [[nodiscard]] ImVec4 BlendInk(const ImVec4& a_from, const ImVec4& a_to, float a_t, float a_alpha) noexcept
    {
        return {
            std::clamp(a_from.x + (a_to.x - a_from.x) * a_t, 0.0f, 1.0f),
            std::clamp(a_from.y + (a_to.y - a_from.y) * a_t, 0.0f, 1.0f),
            std::clamp(a_from.z + (a_to.z - a_from.z) * a_t, 0.0f, 1.0f),
            std::clamp(a_alpha, 0.0f, 1.0f),
        };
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

    void DrawDiamondTimerRing(const ImVec2& a_center, float a_radius, float a_fraction, const ImVec4& a_color,
                              float a_thickness)
    {
        const float clamped = std::clamp(a_fraction, 0.0f, 1.0f);
        if (clamped <= 0.0f || a_color.w <= 0.0f || a_thickness <= 0.0f) return;

        const std::array<ImVec2, 5> verts{ {
            { a_center.x, a_center.y - a_radius },
            { a_center.x + a_radius, a_center.y },
            { a_center.x, a_center.y + a_radius },
            { a_center.x - a_radius, a_center.y },
            { a_center.x, a_center.y - a_radius },
        } };

        const float elapsedEdges = (1.0f - clamped) * 4.0f;
        for (std::size_t edge = 0; edge < 4; ++edge) {
            const float edgeStart = static_cast<float>(edge);
            if (elapsedEdges >= edgeStart + 1.0f) continue;

            const float startT = std::max(0.0f, elapsedEdges - edgeStart);
            const ImVec2& p0 = verts[edge];
            const ImVec2& p1 = verts[edge + 1];
            const ImVec2 start{ p0.x + (p1.x - p0.x) * startT, p0.y + (p1.y - p0.y) * startT };
            FUCK::DrawLine(start, p1, a_color, a_thickness);
        }
    }

    void FormatMarkLabel(char* a_buf, std::size_t a_size, const char* a_name, std::uint8_t a_tier) noexcept
    {
        if (!a_buf || a_size == 0) return;
        a_buf[0] = '\0';
        if (!a_name || !*a_name) return;
        if (a_tier == 1) {
            std::snprintf(a_buf, a_size, "%s I", a_name);
        } else if (a_tier == 2) {
            std::snprintf(a_buf, a_size, "%s II", a_name);
        } else if (a_tier >= 3) {
            std::snprintf(a_buf, a_size, "%s III", a_name);
        } else {
            std::snprintf(a_buf, a_size, "%s", a_name);
        }
    }
}

namespace Hud::Veldun
{
    void DrawTargetMark(const TargetMarkArgs& a_args)
    {
        const float u = a_args.u;
        const float alpha = a_args.alpha;
        if (alpha <= 0.01f || u <= 0.0f) return;

        const auto& theme = Theme::Current();
        ImVec4 frameOuter = theme.hudBorderActive;
        ImVec4 frameInner = theme.hudBorderIdle;
        ImVec4 mutedInk = theme.textMuted;
        if (theme.inheritFlickTheme && FlickCompat::HasV9()) {
            const ImVec4 wb = FlickCompat::ThemeColor(FUCK::ThemeColor::kWidgetBorder, frameOuter);
            if (wb.w > 0.05f) frameOuter = wb;
            const ImVec4 tb = FlickCompat::ThemeColor(FUCK::ThemeColor::kTabBorder, frameInner);
            if (tb.w > 0.05f) frameInner = tb;
            const ImVec4 hdr = FlickCompat::ThemeColor(FUCK::ThemeColor::kHeaderText, mutedInk);
            if (hdr.w > 0.05f) mutedInk = hdr;
        }

        const float radius = a_args.radius;
        const ImVec2 center = a_args.center;
        const float stroke = std::max(1.0f, 1.0f * u);

        // Dark obsidian halo plus Morrowind bevelled diamond plate matching TrueHUD's enemy level diamond
        DrawDiamond(center, radius + 1.5f * u, WithAlpha(theme.overlayHalo, alpha), ImVec4(0.0f, 0.0f, 0.0f, 0.0f),
                    0.0f);
        const ImVec4 baseTrack = a_args.isPromoted ? WithAlpha(frameOuter, 0.78f * alpha)
                                                   : WithAlpha(frameInner, 0.68f * alpha);
        DrawDiamond(center, radius, WithAlpha(theme.overlayPlate, alpha), baseTrack, std::max(1.0f, 1.15f * u));

        // Clockwise 4-edge perimeter timer ring in harmonized accent color
        const float ringAlpha = std::min(1.0f, (a_args.isPromoted ? (0.90f + a_args.pulse * 0.10f) : 0.94f) * alpha);
        const float ringThickness = a_args.isPromoted ? std::max(1.9f, 2.3f * u) : std::max(1.5f, 1.85f * u);
        DrawDiamondTimerRing(center, radius, a_args.timerFrac, RgbAlpha(a_args.accent, ringAlpha), ringThickness);

        // Subtle recessed Morrowind inner diamond hairline
        if (radius > 3.5f * u) {
            const ImVec4 innerBezel = a_args.isPromoted ? WithAlpha(frameOuter, 0.72f * alpha)
                                                        : WithAlpha(frameInner, 0.42f * alpha);
            DrawDiamond(center, radius - 2.1f * u, ImVec4(0.0f, 0.0f, 0.0f, 0.0f), innerBezel,
                        std::max(0.8f, 0.85f * u));
        }

        const ImVec4 iconTint = RgbAlpha(a_args.accent, 0.96f * alpha);
        if (!EmblemAtlas::Draw(a_args.emblemIcon, center, radius * 0.94f, iconTint, 0.80f * alpha, 0.65f * u) &&
            a_args.iconGlyph && *a_args.iconGlyph) {
            if (ImFont* iconFont = FlickCompat::Font(FUCK::Font::kGameIcons)) {
                FUCK::PushFontScaled(iconFont, 0.46f * a_args.userScale * a_args.iconDistScale);
                const ImVec2 glyphSize = FUCK::CalcTextSize(a_args.iconGlyph);
                FlickCompat::DrawShadowedText(ImVec2(center.x - glyphSize.x * 0.5f, center.y - glyphSize.y * 0.5f),
                                              iconTint, WithAlpha(theme.hudTextShadow, alpha), stroke,
                                              a_args.iconGlyph);
                FUCK::PopFont();
            }
        }

        // Bevelled tier diamonds above the crest for multi-tier debuffs such as Dunmer Ash-Brand
        float topEdgeY = center.y - radius;
        if (a_args.tier > 0) {
            const float pipR = 2.2f * u;
            const float pipStep = 6.2f * u;
            const float totalW = static_cast<float>(a_args.tier - 1) * pipStep;
            const float startX = center.x - totalW * 0.5f;
            const float pipY = center.y - radius - 4.4f * u;
            topEdgeY = pipY - pipR;
            for (std::uint8_t p = 0; p < a_args.tier; ++p) {
                DrawDiamond(ImVec2(startX + static_cast<float>(p) * pipStep, pipY), pipR,
                            RgbAlpha(a_args.accent, 0.96f * alpha), WithAlpha(frameOuter, 0.90f * alpha),
                            std::max(0.8f, 0.85f * u));
            }
        }

        // TrueHUD-matched shadowed Title Case mark name and countdown using FLICK's active game font
        if (!theme.useFlickFont || a_args.distScale < 0.56f) return;

        const bool showName = a_args.distScale >= 0.68f && a_args.label && *a_args.label;
        char labelBuf[48]{};
        if (showName) {
            FormatMarkLabel(labelBuf, sizeof(labelBuf), a_args.label, a_args.tier);
        }
        char timerBuf[16]{};
        if (a_args.remainingTenths > 0) {
            std::snprintf(timerBuf, sizeof(timerBuf), "%.1fs", static_cast<float>(a_args.remainingTenths) * 0.1f);
        }
        const bool hasLabel = labelBuf[0] != '\0';
        const bool hasTimer = timerBuf[0] != '\0';
        if (!hasLabel && !hasTimer) return;

        const float textScale = a_args.userScale * a_args.iconDistScale;
        const float labelFontScale = 0.44f * textScale;
        const float timerFontScale = 0.39f * textScale;
        const ImVec4 shadowCol = WithAlpha(theme.hudTextShadow, alpha);
        const ImVec4 urgentInk = BlendInk(RgbAlpha(a_args.accent, 1.0f), theme.textPrimary, 0.45f, 0.98f * alpha);
        const ImVec4 labelInk = a_args.urgent ? urgentInk : WithAlpha(theme.textPrimary, 0.96f * alpha);
        const ImVec4 timerInk =
            a_args.urgent ? urgentInk : BlendInk(mutedInk, theme.textPrimary, 0.35f, 0.96f * alpha);
        const float sh = std::max(1.0f, 1.0f * u);

        ImVec2 labelSz{};
        if (hasLabel) {
            FUCK::PushFontScaled(FlickCompat::Font(FUCK::Font::kMedium), labelFontScale);
            labelSz = FUCK::CalcTextSize(labelBuf);
            FUCK::PopFont();
        }
        ImVec2 timerSz{};
        if (hasTimer) {
            FUCK::PushFontScaled(FlickCompat::Font(FUCK::Font::kLight), timerFontScale);
            timerSz = FUCK::CalcTextSize(timerBuf);
            FUCK::PopFont();
        }

        if (a_args.placement == TargetOverlay::Placement::kAboveHead) {
            const float gap = (hasLabel && hasTimer) ? (5.0f * u) : 0.0f;
            const float rowW = labelSz.x + gap + timerSz.x;
            const float rowH = std::max(labelSz.y, timerSz.y);
            const float startX = center.x - rowW * 0.5f;
            const float rowY = topEdgeY - rowH - 2.5f * u;
            if (hasLabel) {
                FUCK::PushFontScaled(FlickCompat::Font(FUCK::Font::kMedium), labelFontScale);
                FlickCompat::DrawShadowedText(ImVec2(startX, rowY + (rowH - labelSz.y) * 0.5f), labelInk, shadowCol,
                                              sh, labelBuf);
                FUCK::PopFont();
            }
            if (hasTimer) {
                FUCK::PushFontScaled(FlickCompat::Font(FUCK::Font::kLight), timerFontScale);
                FlickCompat::DrawShadowedText(ImVec2(startX + labelSz.x + gap, rowY + (rowH - timerSz.y) * 0.5f),
                                              timerInk, shadowCol, sh, timerBuf);
                FUCK::PopFont();
            }
            return;
        }

        // Beside Bar / On Torso: stack compact label over timer cleanly to the right of the diamond crest
        const float textX = center.x + radius + 5.0f * u;
        const float lineGap = (hasLabel && hasTimer) ? (0.5f * u) : 0.0f;
        const float blockH = labelSz.y + lineGap + timerSz.y;
        float curY = center.y - blockH * 0.5f;
        if (hasLabel) {
            FUCK::PushFontScaled(FlickCompat::Font(FUCK::Font::kMedium), labelFontScale);
            FlickCompat::DrawShadowedText(ImVec2(textX, curY), labelInk, shadowCol, sh, labelBuf);
            FUCK::PopFont();
            curY += labelSz.y + lineGap;
        }
        if (hasTimer) {
            FUCK::PushFontScaled(FlickCompat::Font(FUCK::Font::kLight), timerFontScale);
            FlickCompat::DrawShadowedText(ImVec2(textX, curY), timerInk, shadowCol, sh, timerBuf);
            FUCK::PopFont();
        }
    }
}
