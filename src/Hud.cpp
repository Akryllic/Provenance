#include "PCH.h"
#include "Hud.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <format>
#include <string_view>

#include <FUCK_API.h>
#include <IconsGameIcons.h>

#include "ArcaneAtlas.h"
#include "Racials.h"
#include "Settings.h"

namespace
{
    // Pips are capped so a stray value can never draw a row across the screen
    constexpr std::int32_t MAX_PIPS = 12;

    // Extra room around the box so glow and vignette layers don't clip on FLICK's window edge
    constexpr float OUTER_MARGIN = 9.0f;

    // How long the widget takes to fade out once there is nothing left to show
    constexpr float FADE_SECONDS = 1.0f;

    // How long a newly gained segment scales up and flashes white
    constexpr float POP_SECONDS = 0.35f;

    // Extra letter spacing in cap-height units so Arcane Nine doesn't crowd at HUD size
    constexpr float ATLAS_TRACKING = 0.06f;

    // FLICK loads images relative to Skyrim's game folder
    constexpr const char* ATLAS_PATH = "Data/Interface/Provenance/arcane_atlas.png";

    constexpr Hud::ColorRGB Rgb(int a_r, int a_g, int a_b)
    {
        return { static_cast<float>(a_r) / 255.0f, static_cast<float>(a_g) / 255.0f, static_cast<float>(a_b) / 255.0f };
    }

    constexpr ImVec4 Rgba(const Hud::ColorRGB& a_rgb, float a_alpha)
    {
        return { a_rgb.r, a_rgb.g, a_rgb.b, a_alpha };
    }

    constexpr Hud::RaceVisual NEUTRAL_VISUAL{
        .counter = Hud::Counter::kNone,
        .baseRaceEditorID = "",
        .abilityName = "",
        .hudTitle = "",
        .crisisTitle = "",
        .iconGlyph = ICON_GI_POLAR_STAR,
        .defaultMax = 5,
        .notch = 0,
        .base = Rgb(236, 232, 220),
        .peak = Rgb(248, 196, 76),
        .crisis = Rgb(232, 78, 62),
    };

    // Visual identity per playable race, shared between the HUD widget and the My Bloodline card
    constexpr std::array<Hud::RaceVisual, 10> RACE_VISUALS{ {
        { Hud::Counter::kMettle, "NordRace", "Sovngarde's Mettle", "SOVNGARDE'S METTLE", "CRISIS SURGE",
          ICON_GI_BATTLE_AXE, 5, 3, Rgb(188, 214, 236), Rgb(248, 196, 76), Rgb(232, 78, 62) },
        { Hud::Counter::kHistSap, "ArgonianRace", "Hist-Sap Surge", "HIST-SAP SURGE", "HIST AWAKENED",
          ICON_GI_DROP, 4, 0, Rgb(92, 214, 162), Rgb(148, 255, 196), Rgb(72, 224, 208) },
        { Hud::Counter::kResonance, "HighElfRace", "Aetherial Resonance", "AETHERIAL RESONANCE", "RESONANCE PEAK",
          ICON_GI_POLAR_STAR, 5, 0, Rgb(122, 188, 255), Rgb(248, 216, 112), Rgb(186, 144, 255) },
        { Hud::Counter::kCinderEdge, "DarkElfRace", "Veloth's Flame", "CINDER-EDGE", "VELOTH'S PYRE",
          ICON_GI_FLAME, 3, 0, Rgb(232, 126, 76), Rgb(255, 192, 82), Rgb(242, 68, 54) },
        { Hud::Counter::kLegion, "ImperialRace", "Legion Discipline", "LEGION DISCIPLINE", "IMPERIAL FORMATION",
          ICON_GI_DRAGON_SHIELD, 5, 0, Rgb(224, 188, 128), Rgb(255, 222, 138), Rgb(216, 74, 74) },
        { Hud::Counter::kLunarRhythm, "KhajiitRace", "Rhythm of Jone and Jode", "RHYTHM OF JONE & JODE",
          "JONE'S POUNCE", ICON_GI_MOON, 5, 0, Rgb(212, 184, 242), Rgb(255, 224, 142), Rgb(244, 124, 92) },
        { Hud::Counter::kRiposte, "BretonRace", "Direnni Riposte", "DIRENNI RIPOSTE", "WARD RIPOSTE READY",
          ICON_GI_WHITE_TOWER, 3, 0, Rgb(138, 168, 242), Rgb(196, 156, 255), Rgb(112, 216, 255) },
        { Hud::Counter::kOathForged, "OrcRace", "Oath-Forged", "OATH-FORGED", "UNBROKEN PARIAH",
          ICON_GI_ANVIL, 10, 0, Rgb(224, 154, 96), Rgb(240, 86, 58), Rgb(248, 196, 76) },
        { Hud::Counter::kShehai, "RedguardRace", "Ansei's Gambit", "ANSEI'S GAMBIT", "SHEHAI MANIFESTED",
          ICON_GI_CROSSED_SABRES, 3, 0, Rgb(236, 204, 132), Rgb(255, 232, 148), Rgb(108, 196, 255) },
        { Hud::Counter::kGreenPact, "WoodElfRace", "Green Pact", "GREEN PACT", "MARK OF THE HORN",
          ICON_GI_STAG_HEAD, 6, 0, Rgb(152, 212, 118), Rgb(234, 210, 96), Rgb(212, 112, 72) },
    } };

    // FLICK draws on its own thread, so the game thread packs each reading into one atomic and Draw never sees half of one
    std::atomic<std::uint64_t> g_reading{ 0 };
    std::atomic<std::int64_t> g_lastWanted{ 0 };
    std::atomic<std::uint32_t> g_generation{ 0 };

    std::atomic<bool> g_enabled{ true };
    std::atomic<std::int32_t> g_style{ static_cast<std::int32_t>(Hud::Style::kAngled) };
    std::atomic<std::int32_t> g_backdrop{ static_cast<std::int32_t>(Hud::Backdrop::kGlass) };
    std::atomic<bool> g_showEmblem{ true };
    std::atomic<bool> g_decayBar{ true };
    std::atomic<bool> g_showLabel{ true };
    std::atomic<bool> g_alwaysShow{ false };

    // Only touched by Publish, which runs on the game thread
    Hud::Counter g_loggedCounter{ Hud::Counter::kNone };
    bool g_wasWanted{ false };

    struct Unpacked
    {
        Hud::Counter counter{ Hud::Counter::kNone };
        std::int32_t value{ 0 };
        std::int32_t max{ 0 };
        std::int32_t notch{ 0 };
        bool lit{ false };
        bool wanted{ false };
        bool crisis{ false };
        bool ticking{ false };
        float timerFrac{ 0.0f };
    };

    [[nodiscard]] std::uint64_t Pack(const Hud::Reading& a_reading, bool a_wanted)
    {
        const auto value = static_cast<std::uint64_t>(std::clamp(a_reading.value, 0, 255));
        const auto max = static_cast<std::uint64_t>(std::clamp(a_reading.max, 0, 255));
        const auto notch = static_cast<std::uint64_t>(std::clamp(a_reading.notch, 0, 15));
        const auto timer = static_cast<std::uint64_t>(std::clamp(a_reading.timerFrac, 0.0f, 1.0f) * 1000.0f + 0.5f);
        return static_cast<std::uint64_t>(a_reading.counter) | (value << 8) | (max << 16) |
               (static_cast<std::uint64_t>(a_reading.lit) << 24) | (static_cast<std::uint64_t>(a_wanted) << 25) |
               (static_cast<std::uint64_t>(a_reading.crisis) << 26) |
               (static_cast<std::uint64_t>(a_reading.ticking) << 27) | ((timer & 0x3FFULL) << 28) |
               ((notch & 0xFULL) << 38);
    }

    [[nodiscard]] Unpacked Unpack(std::uint64_t a_bits)
    {
        Unpacked out;
        out.counter = static_cast<Hud::Counter>(a_bits & 0xFF);
        out.value = static_cast<std::int32_t>((a_bits >> 8) & 0xFF);
        out.max = static_cast<std::int32_t>((a_bits >> 16) & 0xFF);
        out.lit = ((a_bits >> 24) & 1) != 0;
        out.wanted = ((a_bits >> 25) & 1) != 0;
        out.crisis = ((a_bits >> 26) & 1) != 0;
        out.ticking = ((a_bits >> 27) & 1) != 0;
        out.timerFrac = static_cast<float>((a_bits >> 28) & 0x3FF) / 1000.0f;
        out.notch = static_cast<std::int32_t>((a_bits >> 38) & 0xF);
        return out;
    }

    [[nodiscard]] std::int64_t Now()
    {
        return std::chrono::steady_clock::now().time_since_epoch().count();
    }

    [[nodiscard]] float SecondsSince(std::int64_t a_then)
    {
        const std::chrono::steady_clock::duration gap{ Now() - a_then };
        return std::chrono::duration<float>(gap).count();
    }

    // Full while there is something to show, then fading out, and always full while the FLICK menu is open so it can be placed
    [[nodiscard]] float Alpha(const Unpacked& a_reading)
    {
        if (!g_enabled.load(std::memory_order_relaxed) || a_reading.counter == Hud::Counter::kNone) return 0.0f;
        if (FUCK::IsMenuOpen() || g_alwaysShow.load(std::memory_order_relaxed) || a_reading.wanted) return 1.0f;
        auto lastWanted = g_lastWanted.load(std::memory_order_relaxed);
        if (lastWanted == 0) return 0.0f;
        const float elapsed = SecondsSince(lastWanted);
        if (elapsed >= FADE_SECONDS) {
            g_lastWanted.compare_exchange_strong(lastWanted, 0, std::memory_order_relaxed);
            return 0.0f;
        }
        return std::clamp(1.0f - elapsed / FADE_SECONDS, 0.0f, 1.0f);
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

    // A FLICK window that reports itself open draws over the game with the menu closed, like legendman89/MCMMemory/include/menu/flick.hpp:238-245
    class CounterWidget final : public FUCK::IWindow
    {
    public:
        const char* Id() const override { return "RacialCounter"; }
        const char* Title() const override { return "Racial Counter"; }

        bool IsOpen() const override { return Alpha(Unpack(g_reading.load(std::memory_order_acquire))) > 0.0f; }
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

        // Centred low on the screen, just above where the health bar sits
        ImVec2 GetDefaultPos() const override
        {
            const auto screen = FUCK::GetDisplaySize();
            const auto size = GetDefaultSize();
            return ImVec2((screen.x - size.x) * 0.5f, screen.y * 0.82f - size.y);
        }

        void Draw() override
        {
            const auto reading = Unpack(g_reading.load(std::memory_order_acquire));
            const float alpha = Alpha(reading);
            if (alpha <= 0.0f) return;

            const float scale = FUCK::GetWindowScale();
            const float u = FUCK::UIScale(1.0f) * scale;
            if (u <= 0.0f) return;

            void* atlas = EnsureAtlas();

            const auto& visual = Hud::VisualForCounter(reading.counter);
            const auto style = static_cast<Hud::Style>(g_style.load());
            const auto backdrop = static_cast<Hud::Backdrop>(g_backdrop.load());
            const bool showEmblem = g_showEmblem.load();
            const bool showTimer = g_decayBar.load();
            const bool showLabel = g_showLabel.load();

            const std::int32_t pips = std::clamp(reading.max, 1, MAX_PIPS);
            const std::int32_t liveFilled = std::clamp(reading.value, 0, pips);
            const std::int32_t notch = (reading.notch > 0 && reading.notch < pips) ? reading.notch : 0;

            // Track stack gains on the draw thread so newly lit segments pop and flash once
            const std::uint32_t gen = g_generation.load();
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
            const bool ticking = preview || reading.ticking;

            const bool isPeak = !preview && (reading.lit || filled >= pips);
            const bool isHot = isPeak || reading.crisis;
            const Hud::ColorRGB activeRgb = reading.crisis ? visual.crisis : (isPeak ? visual.peak : visual.base);
            const float pulse = isHot ? (0.5f + 0.5f * std::sin(static_cast<float>(FUCK::GetTime()) * 6.0f)) : 0.0f;

            const float segW = (style == Hud::Style::kAngled ? (pips > 5 ? 18.0f : 32.0f)
                                : style == Hud::Style::kDiamonds ? 16.0f
                                                                 : 14.0f) *
                               u;
            const float segH = (style == Hud::Style::kAngled     ? 10.0f
                                : style == Hud::Style::kDiamonds ? 16.0f
                                                                 : 14.0f) *
                               u;
            const float gap = (style == Hud::Style::kAngled ? (pips > 5 ? 4.0f : 6.0f)
                                                            : (pips > 5 ? 6.0f : 10.0f)) *
                              u;
            const float notchExtra = notch > 0 ? 8.0f * u : 0.0f;
            const float barW = static_cast<float>(pips) * segW + static_cast<float>(pips - 1) * gap + notchExtra;

            const float emblemR = 16.0f * u;
            const float emblemGap = 12.0f * u;
            const float leftPad = 14.0f * u;
            const float rightPad = 16.0f * u;
            const float topPad = 10.0f * u;
            const float botPad = 10.0f * u;
            const float outerMargin = OUTER_MARGIN * u;
            const float timerH = showTimer ? 7.5f * u : 0.0f;
            const float labelGap = showLabel ? 5.0f * u : 0.0f;

            const float capH = 12.0f * u;
            const float numCapH = 12.5f * u;
            const char* title = reading.crisis ? visual.crisisTitle : visual.hudTitle;
            const std::string countText = std::format("{}/{}", filled, pips);

            float titleW = 0.0f;
            float countW = 0.0f;
            float labelH = 0.0f;
            float minLabelW = 0.0f;
            if (showLabel) {
                if (atlas) {
                    titleW = MeasureAtlasText(title, capH);
                    countW = MeasureAtlasText(countText, numCapH);
                    labelH = std::max(capH, numCapH) + 1.5f * u;
                } else {
                    FUCK::PushFontScaled(FUCK::GetFont(FUCK::Font::kBold), 0.45f * scale);
                    const ImVec2 tSz = FUCK::CalcTextSize(title);
                    const ImVec2 cSz = FUCK::CalcTextSize(countText.c_str());
                    FUCK::PopFont();
                    titleW = tSz.x;
                    countW = cSz.x;
                    labelH = std::max(tSz.y, cSz.y);
                }
                minLabelW = titleW + 14.0f * u + countW;
            }

            const float emblemBlockW = showEmblem ? (emblemR * 2.0f + emblemGap) : 0.0f;
            const float rightColW = std::max(barW, minLabelW);
            const float rightColH = labelH + labelGap + segH + timerH;
            const float contentW = emblemBlockW + rightColW;
            const float contentH = std::max(showEmblem ? emblemR * 2.0f : 0.0f, rightColH);

            const float boxW = contentW + leftPad + rightPad;
            const float boxH = contentH + topPad + botPad;
            const float totalW = boxW + outerMargin * 2.0f;
            const float totalH = boxH + outerMargin * 2.0f;

            // Leave FLICK's cursor alone instead of resetting to (0, 0), kEditable pads the window by editMargin while F7 is open
            const ImVec2 origin = FUCK::GetCursorScreenPos();
            FUCK::Dummy(ImVec2(totalW, totalH));

            const ImVec2 boxMin{ origin.x + outerMargin, origin.y + outerMargin };
            const ImVec2 boxMax{ boxMin.x + boxW, boxMin.y + boxH };

            if (backdrop == Hud::Backdrop::kGlass) {
                const float rounding = 6.0f * u;
                if (isHot) {
                    const float glowScale = 0.65f + pulse * 0.35f;
                    for (int pass = 3; pass >= 1; --pass) {
                        const float spread = static_cast<float>(pass) * 2.2f * u;
                        const float passAlpha = (0.11f / static_cast<float>(pass)) * glowScale * alpha;
                        FUCK::DrawRectFilled(ImVec2(boxMin.x - spread, boxMin.y - spread),
                                             ImVec2(boxMax.x + spread, boxMax.y + spread), Rgba(activeRgb, passAlpha),
                                             rounding + spread * 0.5f);
                    }
                }
                FUCK::DrawRectFilled(boxMin, boxMax, ImVec4(0.055f, 0.067f, 0.086f, 0.72f * alpha), rounding);
                const ImVec4 borderCol =
                    isHot ? Rgba(activeRgb, (0.55f + pulse * 0.30f) * alpha) : ImVec4(0.855f, 0.839f, 0.80f, 0.24f * alpha);
                FUCK::DrawRect(boxMin, boxMax, borderCol, rounding, std::max(1.0f, 1.1f * u));
            } else if (backdrop == Hud::Backdrop::kVignette) {
                const float baseRound = std::min(boxH * 0.45f, 18.0f * u);
                for (int pass = 5; pass >= 0; --pass) {
                    const float expand = static_cast<float>(pass) * 1.7f * u - 1.5f * u;
                    const float layerAlpha = 0.082f * alpha;
                    FUCK::DrawRectFilled(ImVec2(boxMin.x - expand, boxMin.y - expand),
                                         ImVec2(boxMax.x + expand, boxMax.y + expand),
                                         ImVec4(0.02f, 0.025f, 0.035f, layerAlpha),
                                         std::max(2.0f, baseRound + expand));
                }
                if (isHot) {
                    const float tintExpand = 2.0f * u;
                    FUCK::DrawRectFilled(ImVec2(boxMin.x - tintExpand, boxMin.y - tintExpand),
                                         ImVec2(boxMax.x + tintExpand, boxMax.y + tintExpand),
                                         Rgba(activeRgb, (0.06f + pulse * 0.05f) * alpha), baseRound + tintExpand);
                }
            }

            if (showEmblem) {
                const ImVec2 embCenter{ boxMin.x + leftPad + emblemR, boxMin.y + boxH * 0.5f };
                if (isHot) {
                    DrawDiamond(embCenter, emblemR + 2.5f * u, Rgba(activeRgb, (0.16f + pulse * 0.12f) * alpha),
                                ImVec4(0.0f, 0.0f, 0.0f, 0.0f), 0.0f);
                }
                DrawDiamond(embCenter, emblemR, ImVec4(0.047f, 0.055f, 0.071f, 0.84f * alpha),
                            Rgba(activeRgb, 0.88f * alpha), std::max(1.0f, 1.4f * u));

                if (visual.iconGlyph && *visual.iconGlyph) {
                    FUCK::PushFontScaled(FUCK::GetFont(FUCK::Font::kGameIcons), 0.58f * scale);
                    FUCK::PushStyleColor(ImGuiCol_TextShadow, ImVec4(0.0f, 0.0f, 0.0f, 0.80f * alpha));
                    const ImVec2 iconSize = FUCK::CalcTextSize(visual.iconGlyph);
                    FUCK::SetCursorScreenPos(
                        ImVec2(embCenter.x - iconSize.x * 0.5f, embCenter.y - iconSize.y * 0.5f));
                    FUCK::TextColored(Rgba(activeRgb, 0.96f * alpha), "%s", visual.iconGlyph);
                    FUCK::PopStyleColor();
                    FUCK::PopFont();
                }
            }

            const float colX = boxMin.x + leftPad + emblemBlockW;
            const float colRight = boxMax.x - rightPad;
            float curY = boxMin.y + (boxH - rightColH) * 0.5f;

            if (showLabel) {
                const ImVec4 titleCol =
                    isHot ? Rgba(activeRgb, 0.98f * alpha) : ImVec4(0.941f, 0.925f, 0.886f, 0.94f * alpha);
                const ImVec4 countCol = Rgba(activeRgb, 0.96f * alpha);
                if (atlas) {
                    const float sh = 1.0f * u;
                    const ImVec4 shadowCol{ 0.0f, 0.0f, 0.0f, 0.82f * alpha };
                    DrawAtlasText(atlas, title, ImVec2(colX + sh, curY + sh), capH, shadowCol);
                    DrawAtlasText(atlas, title, ImVec2(colX, curY), capH, titleCol);

                    const float numY = curY - (numCapH - capH) * 0.5f;
                    const float countX = colRight - countW;
                    DrawAtlasText(atlas, countText, ImVec2(countX + sh, numY + sh), numCapH, shadowCol);
                    DrawAtlasText(atlas, countText, ImVec2(countX, numY), numCapH, countCol);
                } else {
                    FUCK::PushFontScaled(FUCK::GetFont(FUCK::Font::kBold), 0.45f * scale);
                    FUCK::PushStyleColor(ImGuiCol_TextShadow, ImVec4(0.0f, 0.0f, 0.0f, 0.80f * alpha));
                    FUCK::SetCursorScreenPos(ImVec2(colX, curY));
                    FUCK::TextColored(titleCol, "%s", title);
                    FUCK::SetCursorScreenPos(ImVec2(colRight - countW, curY));
                    FUCK::TextColored(countCol, "%s", countText.c_str());
                    FUCK::PopStyleColor();
                    FUCK::PopFont();
                }
                curY += labelH + labelGap;
            }

            float x = colX;
            const float skewHalf = 2.5f * u;
            for (std::int32_t i = 0; i < pips; ++i) {
                if (notch > 0 && i == notch) {
                    const ImVec4 notchCol =
                        filled >= notch ? Rgba(activeRgb, 0.88f * alpha) : ImVec4(0.855f, 0.839f, 0.80f, 0.40f * alpha);
                    const float ext = 2.0f * u;
                    const float midX = x - gap * 0.5f + notchExtra * 0.5f;
                    const float slant =
                        (style == Hud::Style::kAngled) ? skewHalf * (1.0f + (2.0f * ext) / segH) : 0.0f;
                    FUCK::DrawLine(ImVec2(midX + slant, curY - ext), ImVec2(midX - slant, curY + segH + ext), notchCol,
                                   std::max(1.2f, 1.5f * u));
                    x += notchExtra;
                }

                const bool isFilled = i < filled;
                const float popT = (i == m_popIndex && m_popAge < POP_SECONDS) ? (1.0f - m_popAge / POP_SECONDS) : 0.0f;
                const float popScale = 1.0f + popT * 0.22f;
                const ImVec2 center{ x + segW * 0.5f, curY + segH * 0.5f };

                if (style == Hud::Style::kAngled) {
                    const float hw = (segW * 0.5f) * popScale;
                    const float hh = (segH * 0.5f) * popScale;
                    const float sk = skewHalf * popScale;

                    if (isFilled && (isHot || popT > 0.0f)) {
                        const float haloAlpha = (0.20f + pulse * 0.14f + popT * 0.25f) * alpha;
                        DrawAngledSegment(center, hw + 2.0f * u, hh + 2.0f * u, sk, Rgba(activeRgb, haloAlpha),
                                          ImVec4(0.0f, 0.0f, 0.0f, 0.0f), 0.0f);
                    }
                    const ImVec4 segFill = isFilled ? Rgba(activeRgb, (0.92f + popT * 0.08f) * alpha)
                                                    : ImVec4(1.0f, 1.0f, 1.0f, 0.10f * alpha);
                    const ImVec4 segBorder = isFilled ? ImVec4(1.0f, 1.0f, 1.0f, 0.35f * alpha)
                                                      : ImVec4(0.824f, 0.808f, 0.769f, 0.34f * alpha);
                    DrawAngledSegment(center, hw, hh, sk, segFill, segBorder, std::max(1.0f, 1.0f * u));
                    if (isFilled && popT > 0.0f) {
                        DrawAngledSegment(center, hw, hh, sk, ImVec4(1.0f, 1.0f, 1.0f, popT * 0.65f * alpha),
                                          ImVec4(0.0f, 0.0f, 0.0f, 0.0f), 0.0f);
                    }
                } else if (style == Hud::Style::kDiamonds) {
                    const float hr = (segH * 0.5f) * popScale;
                    if (isFilled && (isHot || popT > 0.0f)) {
                        const float haloAlpha = (0.20f + pulse * 0.14f + popT * 0.25f) * alpha;
                        DrawDiamond(center, hr + 2.2f * u, Rgba(activeRgb, haloAlpha),
                                    ImVec4(0.0f, 0.0f, 0.0f, 0.0f), 0.0f);
                    }
                    const ImVec4 segFill =
                        isFilled ? Rgba(activeRgb, 0.95f * alpha) : ImVec4(1.0f, 1.0f, 1.0f, 0.08f * alpha);
                    const ImVec4 segBorder = isFilled ? ImVec4(1.0f, 1.0f, 1.0f, 0.42f * alpha)
                                                      : ImVec4(0.824f, 0.808f, 0.769f, 0.42f * alpha);
                    DrawDiamond(center, hr, segFill, segBorder, std::max(1.0f, 1.2f * u));
                    if (isFilled && popT > 0.0f) {
                        DrawDiamond(center, hr, ImVec4(1.0f, 1.0f, 1.0f, popT * 0.65f * alpha),
                                    ImVec4(0.0f, 0.0f, 0.0f, 0.0f), 0.0f);
                    }
                } else {
                    const float rad = (segH * 0.5f) * popScale;
                    const float outline = std::max(1.2f, 1.4f * u);
                    if (isFilled) {
                        if (isHot || popT > 0.0f) {
                            const float haloAlpha = (0.20f + pulse * 0.14f + popT * 0.25f) * alpha;
                            FUCK::DrawCircleFilled(center, rad + 2.0f * u, Rgba(activeRgb, haloAlpha));
                        }
                        FUCK::DrawCircleFilled(center, rad, Rgba(activeRgb, 0.95f * alpha));
                        if (popT > 0.0f) {
                            FUCK::DrawCircleFilled(center, rad, ImVec4(1.0f, 1.0f, 1.0f, popT * 0.65f * alpha));
                        }
                    } else {
                        FUCK::DrawCircle(center, rad - outline * 0.5f, ImVec4(0.824f, 0.808f, 0.769f, 0.48f * alpha), 0,
                                         outline);
                    }
                }

                x += segW + gap;
            }

            if (showTimer) {
                const float ty = curY + segH + 5.0f * u;
                const float barH = std::max(2.0f, 2.5f * u);
                const float tw = colRight - colX;
                const float rounding = barH * 0.5f;

                FUCK::DrawRectFilled(ImVec2(colX, ty), ImVec2(colX + tw, ty + barH),
                                     ImVec4(1.0f, 1.0f, 1.0f, 0.14f * alpha), rounding);

                const float fillFrac = (filled == 0 && !reading.crisis && !reading.lit) ? 0.0f : timerFrac;
                if (fillFrac > 0.0f) {
                    const float fillAlpha = (ticking ? 0.88f : 0.48f) * alpha;
                    FUCK::DrawRectFilled(ImVec2(colX, ty), ImVec2(colX + tw * fillFrac, ty + barH),
                                         Rgba(activeRgb, fillAlpha), rounding);
                }
            }
        }

    private:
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
    };

    CounterWidget g_widget;
}

namespace Hud
{
    const RaceVisual* VisualForRace(std::string_view a_baseRaceEditorID)
    {
        for (const auto& visual : RACE_VISUALS) {
            if (visual.baseRaceEditorID == a_baseRaceEditorID) {
                return &visual;
            }
        }
        return nullptr;
    }

    const RaceVisual& VisualForCounter(Counter a_counter)
    {
        for (const auto& visual : RACE_VISUALS) {
            if (visual.counter == a_counter) {
                return visual;
            }
        }
        return NEUTRAL_VISUAL;
    }

    void Publish(const Reading& a_reading)
    {
        const bool wanted = a_reading.counter != Counter::kNone &&
                            (a_reading.inCombat || a_reading.value > 0 || a_reading.lit || a_reading.crisis);
        // Stamped on the first reading with nothing to show too, so the fade starts from full
        if (wanted || g_wasWanted) {
            g_lastWanted.store(Now(), std::memory_order_relaxed);
        }
        g_wasWanted = wanted;
        g_reading.store(Pack(a_reading, wanted), std::memory_order_release);

        if (a_reading.counter != g_loggedCounter) {
            logger::debug("hud: counter {} -> {}", static_cast<int>(g_loggedCounter), static_cast<int>(a_reading.counter));
            g_loggedCounter = a_reading.counter;
        }
    }

    void Clear()
    {
        g_wasWanted = false;
        g_lastWanted.store(0);
        g_reading.store(0);
        g_generation.fetch_add(1);
    }

    void Register()
    {
        g_enabled = Settings::GetSetting("CounterHud", 1.0f) != 0.0f;
        const auto savedStyle = static_cast<std::int32_t>(Settings::GetSetting("HudStyle", 0.0f));
        g_style = std::clamp(savedStyle, 0, 2);
        const float legacyPlate = Settings::GetSetting("HudGlassPlate", 1.0f);
        const auto savedBackdrop = static_cast<std::int32_t>(Settings::GetSetting("HudBackdrop", legacyPlate));
        g_backdrop = std::clamp(savedBackdrop, 0, 2);
        g_showEmblem = Settings::GetSetting("HudEmblem", 1.0f) != 0.0f;
        g_decayBar = Settings::GetSetting("HudDecayBar", 1.0f) != 0.0f;
        g_showLabel = Settings::GetSetting("HudLabel", 1.0f) != 0.0f;
        g_alwaysShow = Settings::GetSetting("HudAlwaysShow", 0.0f) != 0.0f;

        FUCK::RegisterWindow(&g_widget);
        logger::info(
            "Hud: racial counter widget registered, {}, style {} (backdrop {}, emblem {}, timer {}, label {}, always {}).",
            g_enabled.load() ? "shown" : "hidden", g_style.load(), g_backdrop.load(), g_showEmblem.load() ? 1 : 0,
            g_decayBar.load() ? 1 : 0, g_showLabel.load() ? 1 : 0, g_alwaysShow.load() ? 1 : 0);
    }

    bool Enabled()
    {
        return g_enabled.load();
    }

    void SetEnabled(bool a_enabled)
    {
        g_enabled = a_enabled;
        Settings::SaveSetting("CounterHud", a_enabled ? 1.0f : 0.0f);
        if (a_enabled) {
            Racials::RequestHudRefresh();
        }
        logger::info("Menu: CounterHud = {}", a_enabled ? 1 : 0);
    }

    Style CurrentStyle()
    {
        return static_cast<Style>(g_style.load());
    }

    void SetStyle(Style a_style)
    {
        const auto clamped = std::clamp(static_cast<std::int32_t>(a_style), 0, 2);
        g_style = clamped;
        Settings::SaveSetting("HudStyle", static_cast<float>(clamped));
        logger::info("Menu: HudStyle = {}", clamped);
    }

    Backdrop CurrentBackdrop()
    {
        return static_cast<Backdrop>(g_backdrop.load());
    }

    void SetBackdrop(Backdrop a_backdrop)
    {
        const auto clamped = std::clamp(static_cast<std::int32_t>(a_backdrop), 0, 2);
        g_backdrop = clamped;
        Settings::SaveSetting("HudBackdrop", static_cast<float>(clamped));
        logger::info("Menu: HudBackdrop = {}", clamped);
    }

    bool ShowEmblem()
    {
        return g_showEmblem.load();
    }

    void SetShowEmblem(bool a_enabled)
    {
        g_showEmblem = a_enabled;
        Settings::SaveSetting("HudEmblem", a_enabled ? 1.0f : 0.0f);
        logger::info("Menu: HudEmblem = {}", a_enabled ? 1 : 0);
    }

    bool DecayBar()
    {
        return g_decayBar.load();
    }

    void SetDecayBar(bool a_enabled)
    {
        g_decayBar = a_enabled;
        Settings::SaveSetting("HudDecayBar", a_enabled ? 1.0f : 0.0f);
        logger::info("Menu: HudDecayBar = {}", a_enabled ? 1 : 0);
    }

    bool ShowLabel()
    {
        return g_showLabel.load();
    }

    void SetShowLabel(bool a_enabled)
    {
        g_showLabel = a_enabled;
        Settings::SaveSetting("HudLabel", a_enabled ? 1.0f : 0.0f);
        logger::info("Menu: HudLabel = {}", a_enabled ? 1 : 0);
    }

    bool AlwaysShow()
    {
        return g_alwaysShow.load();
    }

    void SetAlwaysShow(bool a_enabled)
    {
        g_alwaysShow = a_enabled;
        Settings::SaveSetting("HudAlwaysShow", a_enabled ? 1.0f : 0.0f);
        if (a_enabled) {
            Racials::RequestHudRefresh();
        }
        logger::info("Menu: HudAlwaysShow = {}", a_enabled ? 1 : 0);
    }

    void ResetDefaults()
    {
        SetEnabled(true);
        SetStyle(Style::kAngled);
        SetBackdrop(Backdrop::kGlass);
        SetShowEmblem(true);
        SetDecayBar(true);
        SetShowLabel(true);
        SetAlwaysShow(false);
    }
}
