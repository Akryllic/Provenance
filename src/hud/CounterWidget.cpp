#include "PCH.h"
#include "Hud.h"
#include "HudInternal.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <string>
#include <string_view>

#include <FUCK_API.h>

#include "ArcaneAtlas.h"
#include "FlickCompat.h"
#include "HudVeldun.h"
#include "Theme.h"

namespace
{
    using Hud::Internal::Unpacked;

    // Pips are capped so a stray value can never draw a row across the screen
    constexpr std::int32_t MAX_PIPS = 12;

    // Extra room around the box so glow and vignette layers don't clip on FLICK's window edge
    constexpr float OUTER_MARGIN = 9.0f;

    // How long a newly gained segment scales up and flashes white
    constexpr float POP_SECONDS = 0.35f;

    // Extra letter spacing in cap-height units so Arcane Nine doesn't crowd at HUD size
    constexpr float ATLAS_TRACKING = 0.06f;

    // FLICK loads images relative to Skyrim's game folder
    constexpr const char* ATLAS_PATH = "Data/Interface/Provenance/arcane_atlas.png";

    constexpr ImVec4 Rgba(const Hud::ColorRGB& a_rgb, float a_alpha)
    {
        return { a_rgb.r, a_rgb.g, a_rgb.b, a_alpha };
    }

    [[nodiscard]] float MeasureAtlasText(std::string_view a_text, float a_capH)
    {
        float width = 0.0f;
        for (std::size_t i = 0; i < a_text.size(); ++i) {
            const auto* g = ArcaneAtlas::Find(a_text[i]);
            if (!g) continue;
            width += g->adv * a_capH;
            if (i + 1 < a_text.size()) {
                width += ATLAS_TRACKING * a_capH;
            }
        }
        return width;
    }

    void DrawAtlasText(void* a_atlas, std::string_view a_text, const ImVec2& a_pos, float a_capH, const ImVec4& a_col)
    {
        if (!a_atlas || a_col.w <= 0.0f) return;
        const auto tex = reinterpret_cast<ImTextureID>(a_atlas);
        float cx = a_pos.x;
        for (const char ch : a_text) {
            const auto* g = ArcaneAtlas::Find(ch);
            if (!g) continue;
            if (g->w > 0.0f && g->h > 0.0f) {
                const ImVec2 p0{ cx + g->xOff * a_capH, a_pos.y + g->yOff * a_capH };
                const ImVec2 p1{ p0.x + g->w * a_capH, p0.y + g->h * a_capH };
                FUCK::AddImage(tex, p0, p1, ImVec2(g->u0, g->v0), ImVec2(g->u1, g->v1), a_col);
            }
            cx += (g->adv + ATLAS_TRACKING) * a_capH;
        }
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

    void DrawAngledSegment(const ImVec2& a_center, float a_halfW, float a_halfH, float a_skewHalf,
                           const ImVec4& a_fill, const ImVec4& a_border, float a_thickness)
    {
        const ImVec2 tl{ a_center.x - a_halfW + a_skewHalf, a_center.y - a_halfH };
        const ImVec2 tr{ a_center.x + a_halfW + a_skewHalf, a_center.y - a_halfH };
        const ImVec2 br{ a_center.x + a_halfW - a_skewHalf, a_center.y + a_halfH };
        const ImVec2 bl{ a_center.x - a_halfW - a_skewHalf, a_center.y + a_halfH };
        if (a_fill.w > 0.0f) {
            FUCK::DrawQuadFilled(tl, tr, br, bl, a_fill);
        }
        if (a_border.w > 0.0f && a_thickness > 0.0f) {
            FUCK::DrawQuad(tl, tr, br, bl, a_border, a_thickness);
        }
    }

    struct BoxMetrics
    {
        float segW{ 0.0f };
        float segH{ 0.0f };
        float gap{ 0.0f };
        float notchExtra{ 0.0f };
        float emblemR{ 0.0f };
        float emblemGap{ 0.0f };
        float leftPad{ 0.0f };
        float rightPad{ 0.0f };
        float topPad{ 0.0f };
        float botPad{ 0.0f };
        float outerMargin{ 0.0f };
        float timerH{ 0.0f };
        float labelGap{ 0.0f };
        float capH{ 0.0f };
        float numCapH{ 0.0f };
        float titleW{ 0.0f };
        float countW{ 0.0f };
        float labelH{ 0.0f };
        float emblemBlockW{ 0.0f };
        float rightColW{ 0.0f };
        float rightColH{ 0.0f };
        float boxW{ 0.0f };
        float boxH{ 0.0f };
        float totalW{ 0.0f };
        float totalH{ 0.0f };
        const char* title{ "" };
        std::string countText;
    };

    [[nodiscard]] BoxMetrics MeasureBox(const Unpacked& a_reading, const Hud::RaceVisual& a_visual,
                                        std::int32_t a_pips, std::int32_t a_filled, std::int32_t a_notch,
                                        Hud::Style a_style, bool a_showEmblem, bool a_showTimer, bool a_showLabel,
                                        void* a_atlas, float a_scale, float a_u, bool a_allowFontFallback)
    {
        BoxMetrics m;
        m.segW = (a_style == Hud::Style::kAngled     ? (a_pips > 5 ? 18.0f : 32.0f)
                  : a_style == Hud::Style::kDiamonds ? 16.0f
                                                     : 14.0f) *
                 a_u;
        m.segH = (a_style == Hud::Style::kAngled     ? 10.0f
                  : a_style == Hud::Style::kDiamonds ? 16.0f
                                                     : 14.0f) *
                 a_u;
        m.gap = (a_style == Hud::Style::kAngled ? (a_pips > 5 ? 4.0f : 6.0f) : (a_pips > 5 ? 6.0f : 10.0f)) * a_u;
        m.notchExtra = a_notch > 0 ? 8.0f * a_u : 0.0f;
        const float barW =
            static_cast<float>(a_pips) * m.segW + static_cast<float>(a_pips - 1) * m.gap + m.notchExtra;

        m.emblemR = 16.0f * a_u;
        m.emblemGap = 12.0f * a_u;
        m.leftPad = 14.0f * a_u;
        m.rightPad = 16.0f * a_u;
        m.topPad = 10.0f * a_u;
        m.botPad = 10.0f * a_u;
        m.outerMargin = OUTER_MARGIN * a_u;
        m.timerH = a_showTimer ? 7.5f * a_u : 0.0f;
        m.labelGap = a_showLabel ? 5.0f * a_u : 0.0f;

        m.capH = 12.0f * a_u;
        m.numCapH = 12.5f * a_u;
        m.title = a_reading.crisis ? a_visual.crisisTitle : a_visual.hudTitle;
        if (a_reading.crisis && a_reading.counter == Hud::Counter::kCinderEdge && a_reading.crisisPower > 0) {
            constexpr std::array<const char*, 3> PYRE_STOKED_TITLES{
                "VELOTH'S PYRE +1",
                "VELOTH'S PYRE +2",
                "VELOTH'S PYRE +3",
            };
            m.title = PYRE_STOKED_TITLES[static_cast<std::size_t>(std::clamp(a_reading.crisisPower, 1, 3) - 1)];
        }
        m.countText = std::format("{}/{}", a_filled, a_pips);

        float minLabelW = 0.0f;
        if (a_showLabel) {
            if (a_atlas || !a_allowFontFallback) {
                m.titleW = MeasureAtlasText(m.title, m.capH);
                m.countW = MeasureAtlasText(m.countText, m.numCapH);
                m.labelH = std::max(m.capH, m.numCapH) + 1.5f * a_u;
            } else {
                const auto fallbackFont = Theme::Current().useFlickFont ? FUCK::Font::kBold : FUCK::Font::kRegular;
                FUCK::PushFontScaled(FlickCompat::Font(fallbackFont), 0.45f * a_scale);
                const ImVec2 tSz = FUCK::CalcTextSize(m.title);
                const ImVec2 cSz = FUCK::CalcTextSize(m.countText.c_str());
                FUCK::PopFont();
                m.titleW = tSz.x;
                m.countW = cSz.x;
                m.labelH = std::max(tSz.y, cSz.y);
            }
            minLabelW = m.titleW + 14.0f * a_u + m.countW;
        }

        m.emblemBlockW = a_showEmblem ? (m.emblemR * 2.0f + m.emblemGap) : 0.0f;
        m.rightColW = std::max(barW, minLabelW);
        m.rightColH = m.labelH + m.labelGap + m.segH + m.timerH;
        const float contentW = m.emblemBlockW + m.rightColW;
        const float contentH = std::max(a_showEmblem ? m.emblemR * 2.0f : 0.0f, m.rightColH);

        m.boxW = contentW + m.leftPad + m.rightPad;
        m.boxH = contentH + m.topPad + m.botPad;
        m.totalW = m.boxW + m.outerMargin * 2.0f;
        m.totalH = m.boxH + m.outerMargin * 2.0f;
        return m;
    }

    // A FLICK window that reports itself open draws over the game with the menu closed (legendman89/MCMMemory/include/menu/flick.hpp:239-249)
    class CounterWidget final : public FUCK::IWindow
    {
    public:
        const char* Id() const override { return "RacialCounter"; }
        const char* Title() const override { return "Racial Counter"; }

        bool IsOpen() const override { return Hud::Internal::Alpha(Hud::Internal::ReadState()) > 0.0f; }
        void SetOpen(bool) override {}

        // kHideWithHUD makes it a HUD widget, kEditable and kScalable let the player move and size it from the FLICK menu
        FUCK::WindowFlags GetFlags() const override
        {
            return FUCK::WindowFlags::kNoDecoration | FUCK::WindowFlags::kNoBackground |
                   FUCK::WindowFlags::kAutoResize | FUCK::WindowFlags::kPassInputToGame |
                   FUCK::WindowFlags::kCloseOnGameMenu | FUCK::WindowFlags::kEditable |
                   FUCK::WindowFlags::kScalable | FUCK::WindowFlags::kHideWithHUD;
        }

        ImVec2 GetDefaultSize() const override { return ImVec2(FUCK::UIScale(270.0f), FUCK::UIScale(68.0f)); }

        // Centred low on the screen by default, or anchored from Provenance_Layout.ini in physical display pixels (Fuzzlesz/FUCK/src/FUCK-Windows.cpp:572-580)
        ImVec2 GetDefaultPos() const override
        {
            const auto screen = FUCK::GetDisplaySize();
            const auto& layout = Theme::Current().layout;
            if (!layout.enabled) {
                const auto size = GetDefaultSize();
                return ImVec2((screen.x - size.x) * 0.5f, screen.y * 0.82f - size.y);
            }
            const auto size = MeasureTotalSize();
            return ImVec2(screen.x * layout.anchorX - size.x * layout.pivotX,
                          screen.y * layout.anchorY - size.y * layout.pivotY);
        }

        void Draw() override
        {
            const auto reading = Hud::Internal::ReadState();
            const float alpha = Hud::Internal::Alpha(reading);
            if (alpha <= 0.0f) return;

            const float scale = FUCK::GetWindowScale();
            m_lastWindowScale = scale > 0.0f ? scale : 1.0f;
            const float u = FUCK::UIScale(1.0f) * scale;
            if (u <= 0.0f) return;

            const auto& theme = Theme::Current();
            const auto& visual = Hud::VisualForCounter(reading.counter);
            const auto style = Hud::CurrentStyle();
            const auto backdrop = Hud::CurrentBackdrop();
            const bool showEmblem = Hud::ShowEmblem();
            const bool showTimer = Hud::DecayBar();
            const bool showLabel = Hud::ShowLabel();

            const std::int32_t pips = std::clamp(reading.max, 1, MAX_PIPS);
            const std::int32_t liveFilled = std::clamp(reading.value, 0, pips);
            const std::int32_t notch = (reading.notch > 0 && reading.notch < pips) ? reading.notch : 0;

            // Track stack gains on the draw thread so newly lit segments pop and flash once
            const std::uint32_t gen = Hud::Internal::Generation();
            if (gen != m_lastGen || reading.counter != m_lastCounter) {
                m_lastGen = gen;
                m_lastCounter = reading.counter;
                m_lastValue = liveFilled;
                m_popIndex = -1;
                m_popAge = POP_SECONDS;
            } else {
                if (liveFilled > m_lastValue) {
                    m_popIndex = liveFilled - 1;
                    m_popAge = 0.0f;
                }
                m_lastValue = liveFilled;
                m_popAge += std::clamp(FUCK::GetDeltaTime(), 0.0f, 0.05f);
            }

            // Show sample stacks while F7 is open at zero so style, colour, notch and timer toggles preview live
            const bool preview = FUCK::IsMenuOpen() && liveFilled == 0 && !reading.crisis && !reading.lit;
            const std::int32_t filled =
                preview ? (notch > 0 ? notch : std::max(1, (pips * 3 + 4) / 5)) : liveFilled;
            const float timerFrac = preview ? 0.65f : std::clamp(reading.timerFrac, 0.0f, 1.0f);
            const std::uint16_t timerTenths = preview ? 42u : reading.timerTenths;
            const bool ticking = preview || reading.ticking;

            const bool isPeak = !preview && (reading.lit || filled >= pips);
            const bool isHot = isPeak || reading.crisis;
            const Hud::ColorRGB activeRgb = reading.crisis ? visual.crisis : (isPeak ? visual.peak : visual.base);
            const float pulse = isHot ? (0.5f + 0.5f * std::sin(static_cast<float>(FUCK::GetTime()) * 6.0f)) : 0.0f;

            if (theme.visualStyle == Theme::VisualStyle::kVeldun) {
                Hud::Veldun::CounterDrawArgs args;
                args.reading = reading;
                args.visual = &visual;
                args.pips = pips;
                args.filled = filled;
                args.notch = notch;
                args.style = style;
                args.backdrop = backdrop;
                args.showEmblem = showEmblem;
                args.showTimer = showTimer;
                args.showLabel = showLabel;
                args.preview = preview;
                args.isPeak = isPeak;
                args.isHot = isHot;
                args.ticking = ticking;
                args.alpha = alpha;
                args.scale = scale;
                args.u = u;
                args.timerFrac = timerFrac;
                args.timerTenths = timerTenths;
                args.pulse = pulse;
                args.popIndex = m_popIndex;
                args.popAge = m_popAge;
                args.popSeconds = POP_SECONDS;
                args.activeRgb = activeRgb;
                Hud::Veldun::DrawCounter(args);
                return;
            }

            void* atlas = theme.useFlickFont ? nullptr : EnsureAtlas();

            const BoxMetrics m = MeasureBox(reading, visual, pips, filled, notch, style, showEmblem, showTimer,
                                            showLabel, atlas, scale, u, true);

            // Leave FLICK's cursor alone instead of resetting to (0, 0), kEditable pads the window by editMargin while F7 is open
            const ImVec2 origin = FUCK::GetCursorScreenPos();
            FUCK::Dummy(ImVec2(m.totalW, m.totalH));

            const ImVec2 boxMin{ origin.x + m.outerMargin, origin.y + m.outerMargin };
            const ImVec2 boxMax{ boxMin.x + m.boxW, boxMin.y + m.boxH };

            if (backdrop == Hud::Backdrop::kGlass) {
                const float rounding = theme.cardRounding * u;
                if (theme.hudGlow && isHot) {
                    const float glowScale = 0.65f + pulse * 0.35f;
                    for (int pass = 3; pass >= 1; --pass) {
                        const float spread = static_cast<float>(pass) * 2.2f * u;
                        const float passAlpha = (0.11f / static_cast<float>(pass)) * glowScale * alpha;
                        FUCK::DrawRectFilled(ImVec2(boxMin.x - spread, boxMin.y - spread),
                                             ImVec2(boxMax.x + spread, boxMax.y + spread), Rgba(activeRgb, passAlpha),
                                             rounding + spread * 0.5f);
                    }
                }
                FUCK::DrawRectFilled(
                    boxMin, boxMax,
                    ImVec4(theme.hudPlate.x, theme.hudPlate.y, theme.hudPlate.z, theme.hudPlate.w * alpha), rounding);

                ImVec4 borderCol{};
                float borderThickness = std::max(1.0f, 1.1f * u);
                if (theme.hudGlow) {
                    borderCol = isHot ? Rgba(activeRgb, (0.55f + pulse * 0.30f) * alpha)
                                      : ImVec4(theme.hudBorderIdle.x, theme.hudBorderIdle.y, theme.hudBorderIdle.z,
                                               theme.hudBorderIdle.w * alpha);
                } else if (reading.crisis) {
                    borderCol = Rgba(activeRgb, (0.85f + pulse * 0.15f) * alpha);
                    borderThickness = std::max(1.5f, 1.6f * u);
                } else if (isPeak) {
                    borderCol = Rgba(activeRgb, 0.95f * alpha);
                    borderThickness = std::max(1.25f, 1.4f * u);
                } else if (filled > 0) {
                    borderCol = ImVec4(theme.hudBorderActive.x, theme.hudBorderActive.y, theme.hudBorderActive.z,
                                       theme.hudBorderActive.w * alpha);
                    borderThickness = std::max(1.0f, 1.0f * u);
                } else {
                    borderCol = ImVec4(theme.hudBorderIdle.x, theme.hudBorderIdle.y, theme.hudBorderIdle.z,
                                       theme.hudBorderIdle.w * alpha);
                    borderThickness = std::max(1.0f, 1.0f * u);
                }
                FUCK::DrawRect(boxMin, boxMax, borderCol, rounding, borderThickness);
            } else if (backdrop == Hud::Backdrop::kVignette) {
                const float baseRound = std::min(m.boxH * 0.45f, 18.0f * u);
                for (int pass = 5; pass >= 0; --pass) {
                    const float expand = static_cast<float>(pass) * 1.7f * u - 1.5f * u;
                    const float layerAlpha = 0.082f * alpha;
                    FUCK::DrawRectFilled(ImVec2(boxMin.x - expand, boxMin.y - expand),
                                         ImVec2(boxMax.x + expand, boxMax.y + expand),
                                         ImVec4(0.02f, 0.025f, 0.035f, layerAlpha),
                                         std::max(2.0f, baseRound + expand));
                }
                if (theme.hudGlow && isHot) {
                    const float tintExpand = 2.0f * u;
                    FUCK::DrawRectFilled(ImVec2(boxMin.x - tintExpand, boxMin.y - tintExpand),
                                         ImVec2(boxMax.x + tintExpand, boxMax.y + tintExpand),
                                         Rgba(activeRgb, (0.06f + pulse * 0.05f) * alpha), baseRound + tintExpand);
                }
            }

            if (showEmblem) {
                const ImVec2 embCenter{ boxMin.x + m.leftPad + m.emblemR, boxMin.y + m.boxH * 0.5f };
                if (theme.hudGlow && isHot) {
                    DrawDiamond(embCenter, m.emblemR + 2.5f * u, Rgba(activeRgb, (0.16f + pulse * 0.12f) * alpha),
                                ImVec4(0.0f, 0.0f, 0.0f, 0.0f), 0.0f);
                }
                const float emblemStroke =
                    (!theme.hudGlow && reading.crisis) ? std::max(1.5f, 1.8f * u) : std::max(1.0f, 1.4f * u);
                DrawDiamond(embCenter, m.emblemR,
                            ImVec4(theme.hudEmblemFill.x, theme.hudEmblemFill.y, theme.hudEmblemFill.z,
                                   theme.hudEmblemFill.w * alpha),
                            Rgba(activeRgb, 0.88f * alpha), emblemStroke);

                if (!EmblemAtlas::Draw(visual.emblemIcon, embCenter, m.emblemR, Rgba(activeRgb, 0.96f * alpha),
                                       0.72f * alpha, 0.75f * u) &&
                    visual.iconGlyph && *visual.iconGlyph) {
                    if (ImFont* iconFont = FlickCompat::Font(FUCK::Font::kGameIcons)) {
                        FUCK::PushFontScaled(iconFont, 0.58f * scale);
                        FUCK::PushStyleColor(ImGuiCol_TextShadow, ImVec4(0.0f, 0.0f, 0.0f, 0.80f * alpha));
                        const ImVec2 iconSize = FUCK::CalcTextSize(visual.iconGlyph);
                        FUCK::SetCursorScreenPos(
                            ImVec2(embCenter.x - iconSize.x * 0.5f, embCenter.y - iconSize.y * 0.5f));
                        FUCK::TextColored(Rgba(activeRgb, 0.96f * alpha), "%s", visual.iconGlyph);
                        FUCK::PopStyleColor();
                        FUCK::PopFont();
                    }
                }
            }

            const float colX = boxMin.x + m.leftPad + m.emblemBlockW;
            const float colRight = boxMax.x - m.rightPad;
            float curY = boxMin.y + (m.boxH - m.rightColH) * 0.5f;

            if (showLabel) {
                const ImVec4 titleCol =
                    isHot ? Rgba(activeRgb, 0.98f * alpha)
                          : ImVec4(theme.hudTitleIdle.x, theme.hudTitleIdle.y, theme.hudTitleIdle.z,
                                   theme.hudTitleIdle.w * alpha);
                const ImVec4 countCol = Rgba(activeRgb, 0.96f * alpha);
                if (atlas) {
                    const float sh = 1.0f * u;
                    const ImVec4 shadowCol{ 0.0f, 0.0f, 0.0f, 0.82f * alpha };
                    DrawAtlasText(atlas, m.title, ImVec2(colX + sh, curY + sh), m.capH, shadowCol);
                    DrawAtlasText(atlas, m.title, ImVec2(colX, curY), m.capH, titleCol);

                    const float numY = curY - (m.numCapH - m.capH) * 0.5f;
                    const float countX = colRight - m.countW;
                    DrawAtlasText(atlas, m.countText, ImVec2(countX + sh, numY + sh), m.numCapH, shadowCol);
                    DrawAtlasText(atlas, m.countText, ImVec2(countX, numY), m.numCapH, countCol);
                } else {
                    const auto fallbackFont = theme.useFlickFont ? FUCK::Font::kBold : FUCK::Font::kRegular;
                    FUCK::PushFontScaled(FlickCompat::Font(fallbackFont), 0.45f * scale);
                    FUCK::PushStyleColor(ImGuiCol_TextShadow, ImVec4(0.0f, 0.0f, 0.0f, 0.80f * alpha));
                    FUCK::SetCursorScreenPos(ImVec2(colX, curY));
                    FUCK::TextColored(titleCol, "%s", m.title);
                    FUCK::SetCursorScreenPos(ImVec2(colRight - m.countW, curY));
                    FUCK::TextColored(countCol, "%s", m.countText.c_str());
                    FUCK::PopStyleColor();
                    FUCK::PopFont();
                }
                curY += m.labelH + m.labelGap;
            }

            float x = colX;
            const float skewHalf = 2.5f * u;
            const float emptyDiamondFillA = theme.hudSegEmptyFill.w * 0.8f;
            const float emptyDiamondBorderA = std::min(1.0f, theme.hudSegEmptyBorder.w * (0.42f / 0.34f));
            const float emptyPipBorderA = std::min(1.0f, theme.hudSegEmptyBorder.w * (0.48f / 0.34f));
            for (std::int32_t i = 0; i < pips; ++i) {
                if (notch > 0 && i == notch) {
                    const ImVec4 notchCol =
                        filled >= notch ? Rgba(activeRgb, 0.88f * alpha)
                                        : ImVec4(theme.hudNotchIdle.x, theme.hudNotchIdle.y, theme.hudNotchIdle.z,
                                                 theme.hudNotchIdle.w * alpha);
                    const float ext = 2.0f * u;
                    const float midX = x - m.gap * 0.5f + m.notchExtra * 0.5f;
                    const float slant =
                        (style == Hud::Style::kAngled) ? skewHalf * (1.0f + (2.0f * ext) / m.segH) : 0.0f;
                    FUCK::DrawLine(ImVec2(midX + slant, curY - ext), ImVec2(midX - slant, curY + m.segH + ext),
                                   notchCol, std::max(1.2f, 1.5f * u));
                    x += m.notchExtra;
                }

                const bool isFilled = i < filled;
                const float popT = (i == m_popIndex && m_popAge < POP_SECONDS) ? (1.0f - m_popAge / POP_SECONDS) : 0.0f;
                const float popScale = 1.0f + popT * 0.22f;
                const ImVec2 center{ x + m.segW * 0.5f, curY + m.segH * 0.5f };

                if (style == Hud::Style::kAngled) {
                    const float hw = (m.segW * 0.5f) * popScale;
                    const float hh = (m.segH * 0.5f) * popScale;
                    const float sk = skewHalf * popScale;

                    if (theme.hudGlow && isFilled && (isHot || popT > 0.0f)) {
                        const float haloAlpha = (0.20f + pulse * 0.14f + popT * 0.25f) * alpha;
                        DrawAngledSegment(center, hw + 2.0f * u, hh + 2.0f * u, sk, Rgba(activeRgb, haloAlpha),
                                          ImVec4(0.0f, 0.0f, 0.0f, 0.0f), 0.0f);
                    }
                    const ImVec4 segFill =
                        isFilled ? Rgba(activeRgb, (0.92f + popT * 0.08f) * alpha)
                                 : ImVec4(theme.hudSegEmptyFill.x, theme.hudSegEmptyFill.y, theme.hudSegEmptyFill.z,
                                          theme.hudSegEmptyFill.w * alpha);
                    const ImVec4 segBorder =
                        isFilled ? ImVec4(1.0f, 1.0f, 1.0f, 0.35f * alpha)
                                 : ImVec4(theme.hudSegEmptyBorder.x, theme.hudSegEmptyBorder.y,
                                          theme.hudSegEmptyBorder.z, theme.hudSegEmptyBorder.w * alpha);
                    DrawAngledSegment(center, hw, hh, sk, segFill, segBorder, std::max(1.0f, 1.0f * u));
                    if (isFilled && popT > 0.0f) {
                        DrawAngledSegment(center, hw, hh, sk, ImVec4(1.0f, 1.0f, 1.0f, popT * 0.65f * alpha),
                                          ImVec4(0.0f, 0.0f, 0.0f, 0.0f), 0.0f);
                    }
                } else if (style == Hud::Style::kDiamonds) {
                    const float hr = (m.segH * 0.5f) * popScale;
                    if (theme.hudGlow && isFilled && (isHot || popT > 0.0f)) {
                        const float haloAlpha = (0.20f + pulse * 0.14f + popT * 0.25f) * alpha;
                        DrawDiamond(center, hr + 2.2f * u, Rgba(activeRgb, haloAlpha),
                                    ImVec4(0.0f, 0.0f, 0.0f, 0.0f), 0.0f);
                    }
                    const ImVec4 segFill =
                        isFilled ? Rgba(activeRgb, 0.95f * alpha)
                                 : ImVec4(theme.hudSegEmptyFill.x, theme.hudSegEmptyFill.y, theme.hudSegEmptyFill.z,
                                          emptyDiamondFillA * alpha);
                    const ImVec4 segBorder =
                        isFilled ? ImVec4(1.0f, 1.0f, 1.0f, 0.42f * alpha)
                                 : ImVec4(theme.hudSegEmptyBorder.x, theme.hudSegEmptyBorder.y,
                                          theme.hudSegEmptyBorder.z, emptyDiamondBorderA * alpha);
                    DrawDiamond(center, hr, segFill, segBorder, std::max(1.0f, 1.2f * u));
                    if (isFilled && popT > 0.0f) {
                        DrawDiamond(center, hr, ImVec4(1.0f, 1.0f, 1.0f, popT * 0.65f * alpha),
                                    ImVec4(0.0f, 0.0f, 0.0f, 0.0f), 0.0f);
                    }
                } else {
                    const float rad = (m.segH * 0.5f) * popScale;
                    const float outline = std::max(1.2f, 1.4f * u);
                    if (isFilled) {
                        if (theme.hudGlow && (isHot || popT > 0.0f)) {
                            const float haloAlpha = (0.20f + pulse * 0.14f + popT * 0.25f) * alpha;
                            FUCK::DrawCircleFilled(center, rad + 2.0f * u, Rgba(activeRgb, haloAlpha));
                        }
                        FUCK::DrawCircleFilled(center, rad, Rgba(activeRgb, 0.95f * alpha));
                        if (popT > 0.0f) {
                            FUCK::DrawCircleFilled(center, rad, ImVec4(1.0f, 1.0f, 1.0f, popT * 0.65f * alpha));
                        }
                    } else {
                        FUCK::DrawCircle(center, rad - outline * 0.5f,
                                         ImVec4(theme.hudSegEmptyBorder.x, theme.hudSegEmptyBorder.y,
                                                theme.hudSegEmptyBorder.z, emptyPipBorderA * alpha),
                                         0, outline);
                    }
                }

                x += m.segW + m.gap;
            }

            if (showTimer) {
                const float ty = curY + m.segH + 5.0f * u;
                const float barH = std::max(2.0f, 2.5f * u);
                const float tw = colRight - colX;
                const float rounding = std::min(1.0f, theme.cardRounding) * u;

                FUCK::DrawRectFilled(
                    ImVec2(colX, ty), ImVec2(colX + tw, ty + barH),
                    ImVec4(theme.hudTimerTrack.x, theme.hudTimerTrack.y, theme.hudTimerTrack.z,
                           theme.hudTimerTrack.w * alpha),
                    rounding);

                const float fillFrac = (filled == 0 && !reading.crisis && !reading.lit) ? 0.0f : timerFrac;
                if (fillFrac > 0.0f) {
                    const float fillAlpha = (ticking ? 0.88f : 0.48f) * alpha;
                    FUCK::DrawRectFilled(ImVec2(colX, ty), ImVec2(colX + tw * fillFrac, ty + barH),
                                         Rgba(activeRgb, fillAlpha), rounding);
                }
            }
        }

    private:
        // Shared with GetDefaultPos() before ImGui::Begin(), so skip font-stack queries and measure from constexpr atlas metrics
        [[nodiscard]] ImVec2 MeasureTotalSize() const
        {
            const float u = FUCK::UIScale(1.0f) * m_lastWindowScale;
            if (u <= 0.0f) {
                return GetDefaultSize();
            }
            const auto reading = Hud::Internal::ReadState();
            const auto& visual = Hud::VisualForCounter(reading.counter);
            const std::int32_t pips = std::clamp(reading.max > 0 ? reading.max : visual.defaultMax, 1, MAX_PIPS);
            const std::int32_t notch = (reading.notch > 0 && reading.notch < pips) ? reading.notch : 0;
            const std::int32_t liveFilled = std::clamp(reading.value, 0, pips);
            const bool preview = FUCK::IsMenuOpen() && liveFilled == 0 && !reading.crisis && !reading.lit;
            const std::int32_t filled =
                preview ? (notch > 0 ? notch : std::max(1, (pips * 3 + 4) / 5)) : liveFilled;
            if (Theme::Current().visualStyle == Theme::VisualStyle::kVeldun) {
                return Hud::Veldun::MeasureCounterSize(reading, visual, pips, filled, notch, Hud::CurrentStyle(),
                                                       Hud::ShowEmblem(), Hud::DecayBar(), Hud::ShowLabel(),
                                                       m_lastWindowScale, u);
            }
            const BoxMetrics m = MeasureBox(reading, visual, pips, filled, notch, Hud::CurrentStyle(),
                                            Hud::ShowEmblem(), Hud::DecayBar(), Hud::ShowLabel(), nullptr,
                                            m_lastWindowScale, u, false);
            return ImVec2(m.totalW, m.totalH);
        }

        // Request the atlas once on the draw thread and keep a raw handle, so shutdown doesn't call into an unloaded FUCK.dll
        void* EnsureAtlas()
        {
            if (!m_atlasRequested) {
                m_atlasRequested = true;
                FUCK::ImageRequest req{};
                req.path = ATLAS_PATH;
                req.scale = 1.0f;
                req.background = true;
                req.urgent = true;
                m_atlasHandle = FUCK::RequestImage(req);
                if (!m_atlasHandle) {
                    m_atlasLogged = true;
                    logger::warn("Hud: Arcane Nine atlas request returned null ({}), falling back to FLICK bold font.",
                                 ATLAS_PATH);
                    return nullptr;
                }
            }
            if (!m_atlasHandle) return nullptr;

            const auto state = FUCK::GetImageState(m_atlasHandle);
            if (state == FUCK::ImageState::kReady) {
                if (!m_atlasLogged) {
                    m_atlasLogged = true;
                    logger::info("Hud: Arcane Nine atlas ready ({}).", ATLAS_PATH);
                }
                return m_atlasHandle;
            }
            if (state == FUCK::ImageState::kFailed && !m_atlasLogged) {
                m_atlasLogged = true;
                logger::warn("Hud: Arcane Nine atlas failed to load ({}), falling back to FLICK bold font.",
                             ATLAS_PATH);
            }
            return nullptr;
        }

        void* m_atlasHandle{ nullptr };
        bool m_atlasRequested{ false };
        bool m_atlasLogged{ false };

        std::uint32_t m_lastGen{ 0 };
        Hud::Counter m_lastCounter{ Hud::Counter::kNone };
        std::int32_t m_lastValue{ 0 };
        std::int32_t m_popIndex{ -1 };
        float m_popAge{ POP_SECONDS };
        float m_lastWindowScale{ 1.0f };
    };

    CounterWidget g_widget;
}

namespace Hud::Internal
{
    FUCK::IWindow* CounterWidgetWindow() noexcept
    {
        return &g_widget;
    }
}
