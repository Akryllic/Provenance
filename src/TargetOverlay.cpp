#include "PCH.h"
#include "TargetOverlay.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <string_view>

#include <FUCK_API.h>
#include <IconsGameIcons.h>
#include <REX/W32/KERNEL32.h>

#include "EmblemAtlas.h"
#include "FlickCompat.h"
#include "Hud.h"
#include "HudVeldun.h"
#include "RacialsInternal.h"
#include "Settings.h"
#include "Theme.h"

namespace
{
    namespace Hub = Racials::Internal;

    constexpr std::size_t MAX_SLOTS = 8;
    constexpr std::uint32_t PUBLISH_BANKS = 3;

    // Grace period before a missing active effect evicts a freshly cast debuff while the instant cast settles
    constexpr float EFFECT_SETTLE_GRACE = 0.25f;
    constexpr float FADE_IN_SECONDS = 0.14f;
    constexpr float URGENT_THRESHOLD = 0.28f;
    constexpr float MAX_TICK_DT = 0.5f;

    // Match TrueHUD's default head anchor offset and distance scale so the badge stays locked beside the health bar at every range (ersh1/TrueHUD/src/Settings.h:123-124, ersh1/TrueHUD/src/Widgets/ActorInfoBar.cpp:47,72-75)
    constexpr float TRUEHUD_HEAD_OFFSET_Z = 30.0f;
    constexpr float NEAR_SCALE_DIST = 500.0f;
    constexpr float FAR_SCALE_DIST = 2000.0f;
    constexpr float MIN_DIST_SCALE = 0.50f;
    constexpr float MAX_DIST_SCALE = 1.00f;
    constexpr float MIN_ICON_DIST_SCALE = 0.58f;
    constexpr float FADE_START_DIST = 2200.0f;
    constexpr float MAX_DRAW_DIST = 3000.0f;

    // Base screen-space offsets in 1080p reference pixels, scaled by resolution scale and distance scale
    constexpr float BESIDE_BAR_BASE_X = 94.0f;
    constexpr float BESIDE_BAR_BASE_Y = 0.0f;
    constexpr float ABOVE_HEAD_BASE_Y = -44.0f;

    constexpr float PACK_DIST_MIN = 0.50f;
    constexpr float PACK_DIST_SPAN = 0.50f;

    constexpr Hud::ColorRGB Rgb(int a_r, int a_g, int a_b)
    {
        return { static_cast<float>(a_r) / 255.0f, static_cast<float>(a_g) / 255.0f, static_cast<float>(a_b) / 255.0f };
    }

    constexpr ImVec4 Rgba(const Hud::ColorRGB& a_rgb, float a_alpha)
    {
        return { a_rgb.r, a_rgb.g, a_rgb.b, a_alpha };
    }

    struct KindVisual
    {
        const char* icon{ "" };
        EmblemAtlas::Icon emblemIcon{ EmblemAtlas::Icon::kCount };
        const char* name{ "" };
        Hud::ColorRGB base{};
        Hud::ColorRGB urgent{};
    };

    // Harmonized with each race's HUD palette in Hud.cpp so target marks and the player counter read as one system
    constexpr std::array<KindVisual, 8> KIND_VISUALS{ {
        { "", EmblemAtlas::Icon::kCount, "None", Rgb(232, 232, 232), Rgb(232, 232, 232) },
        { ICON_GI_STAG_HEAD, EmblemAtlas::Icon::kStagHead, "Mark of the Horn", Rgb(212, 112, 72), Rgb(242, 92, 76) },
        { ICON_GI_FLAME, EmblemAtlas::Icon::kFlame, "Ash-Brand", Rgb(232, 126, 76), Rgb(242, 68, 54) },
        { ICON_GI_SILENCED, EmblemAtlas::Icon::kSilenced, "Counter-Seal", Rgb(126, 178, 232), Rgb(158, 212, 248) },
        { ICON_GI_CHEMICAL_DROP, EmblemAtlas::Icon::kChemicalDrop, "Corrosive Venom", Rgb(92, 214, 162),
          Rgb(148, 244, 188) },
        { ICON_GI_CRACKED_SHIELD, EmblemAtlas::Icon::kCrackedShield, "Shattered Guard", Rgb(220, 212, 198),
          Rgb(216, 74, 74) },
        { ICON_GI_BLEEDING_WOUND, EmblemAtlas::Icon::kBleedingWound, "Bleeding", Rgb(226, 82, 96),
          Rgb(248, 114, 118) },
        { ICON_GI_FLAME, EmblemAtlas::Icon::kFlame, "Onryo Dread", Rgb(206, 78, 86), Rgb(242, 68, 54) },
    } };

    [[nodiscard]] const KindVisual& VisualFor(TargetOverlay::Kind a_kind)
    {
        const auto idx = static_cast<std::size_t>(a_kind);
        return idx < KIND_VISUALS.size() ? KIND_VISUALS[idx] : KIND_VISUALS[0];
    }

    // Game-thread tracking entry; holds an ActorHandle instead of a raw pointer so unloaded targets never dangle
    struct TrackedSlot
    {
        RE::ActorHandle handle{};
        TargetOverlay::Kind kind{ TargetOverlay::Kind::kNone };
        RE::SpellItem* spell{ nullptr };
        float duration{ 0.0f };
        float remaining{ 0.0f };
        float fadeAge{ 0.0f };
        float graceAge{ 0.0f };
        std::uint8_t tier{ 0 };

        [[nodiscard]] bool Active() const { return kind != TargetOverlay::Kind::kNone; }
        void Reset() { *this = {}; }
    };

    struct UnpackedSlot
    {
        TargetOverlay::Kind kind{ TargetOverlay::Kind::kNone };
        std::uint8_t tier{ 0 };
        float nx{ 0.0f };
        float ny{ 0.0f };
        float timerFrac{ 0.0f };
        float distScale{ 1.0f };
        float alpha{ 0.0f };
        bool urgent{ false };
        std::uint8_t remainingTenths{ 0 };
    };

    // Game-thread state
    std::array<TrackedSlot, MAX_SLOTS> g_slots{};
    std::uint32_t g_writeBank{ 0 };

    // Cross-thread state; triple-buffered packed 64-bit atomics publish whole frames lock-free and without torn reads
    std::atomic<bool> g_registered{ false };
    std::atomic<bool> g_hasTracked{ false };
    std::atomic<bool> g_trueHudPresent{ false };
    std::atomic<std::uint32_t> g_publishedState{ 0 };
    std::array<std::array<std::atomic<std::uint64_t>, MAX_SLOTS>, PUBLISH_BANKS> g_published{};

    std::atomic<bool> g_enabled{ true };
    std::atomic<std::int32_t> g_placement{ static_cast<std::int32_t>(TargetOverlay::Placement::kAuto) };
    std::atomic<float> g_scale{ TargetOverlay::DEFAULT_SCALE };
    std::atomic<float> g_offsetX{ TargetOverlay::DEFAULT_OFFSET_X };
    std::atomic<float> g_offsetY{ TargetOverlay::DEFAULT_OFFSET_Y };

    [[nodiscard]] TargetOverlay::Placement ResolvePlacement()
    {
        const auto mode = static_cast<TargetOverlay::Placement>(
            std::clamp(g_placement.load(std::memory_order_relaxed), 0, 3));
        if (mode != TargetOverlay::Placement::kAuto) return mode;
        return g_trueHudPresent.load(std::memory_order_relaxed) ? TargetOverlay::Placement::kBesideBar
                                                                : TargetOverlay::Placement::kAboveHead;
    }

    [[nodiscard]] std::uint64_t PackSlot(TargetOverlay::Kind a_kind, std::uint8_t a_tier, float a_nx, float a_ny,
                                         float a_timerFrac, float a_distScale, float a_alpha, bool a_urgent,
                                         float a_remainingSec)
    {
        const auto kindBits = static_cast<std::uint64_t>(a_kind) & 0xFULL;
        const auto tierBits = static_cast<std::uint64_t>(std::min<std::uint8_t>(a_tier, 3)) & 0x3ULL;
        const auto xBits = static_cast<std::uint64_t>(std::clamp(a_nx, 0.0f, 1.0f) * 8191.0f + 0.5f) & 0x1FFFULL;
        const auto yBits = static_cast<std::uint64_t>(std::clamp(a_ny, 0.0f, 1.0f) * 8191.0f + 0.5f) & 0x1FFFULL;
        const auto tBits = static_cast<std::uint64_t>(std::clamp(a_timerFrac, 0.0f, 1.0f) * 1000.0f + 0.5f) & 0x3FFULL;
        const float normDist = std::clamp((a_distScale - PACK_DIST_MIN) / PACK_DIST_SPAN, 0.0f, 1.0f);
        const auto dBits = static_cast<std::uint64_t>(normDist * 63.0f + 0.5f) & 0x3FULL;
        const auto aBits = static_cast<std::uint64_t>(std::clamp(a_alpha, 0.0f, 1.0f) * 127.0f + 0.5f) & 0x7FULL;
        const auto uBits = static_cast<std::uint64_t>(a_urgent ? 1 : 0);
        const auto sBits =
            static_cast<std::uint64_t>(std::clamp(a_remainingSec, 0.0f, 25.5f) * 10.0f + 0.5f) & 0xFFULL;

        return kindBits | (tierBits << 4) | (xBits << 6) | (yBits << 19) | (tBits << 32) | (dBits << 42) |
               (aBits << 48) | (uBits << 55) | (sBits << 56);
    }

    [[nodiscard]] UnpackedSlot UnpackSlot(std::uint64_t a_bits)
    {
        UnpackedSlot out;
        out.kind = static_cast<TargetOverlay::Kind>(a_bits & 0xFULL);
        out.tier = static_cast<std::uint8_t>((a_bits >> 4) & 0x3ULL);
        out.nx = static_cast<float>((a_bits >> 6) & 0x1FFFULL) / 8191.0f;
        out.ny = static_cast<float>((a_bits >> 19) & 0x1FFFULL) / 8191.0f;
        out.timerFrac = static_cast<float>((a_bits >> 32) & 0x3FFULL) / 1000.0f;
        out.distScale = PACK_DIST_MIN + (static_cast<float>((a_bits >> 42) & 0x3FULL) / 63.0f) * PACK_DIST_SPAN;
        out.alpha = static_cast<float>((a_bits >> 48) & 0x7FULL) / 127.0f;
        out.urgent = ((a_bits >> 55) & 1ULL) != 0;
        out.remainingTenths = static_cast<std::uint8_t>((a_bits >> 56) & 0xFFULL);
        return out;
    }

    void ClearPublished()
    {
        g_publishedState.store(0, std::memory_order_release);
    }

    void ClearAllSlots()
    {
        for (auto& slot : g_slots) {
            slot.Reset();
        }
        g_hasTracked.store(false, std::memory_order_release);
        ClearPublished();
    }

    // Match TrueHUD's actor anchor lookup: GetLookingAtLocation plus offset for head, or bodyPartData torso node for torso (ersh1/TrueHUD/src/Utils.cpp:24-67)
    [[nodiscard]] bool GetAnchorWorldPos(RE::Actor* a_actor, TargetOverlay::Placement a_mode, RE::NiPoint3& a_out)
    {
        if (!a_actor) return false;
        auto* root = a_actor->Get3D2();
        if (!root) return false;

        if (a_mode == TargetOverlay::Placement::kTorso) {
            if (const auto* race = a_actor->GetRace(); race && race->bodyPartData) {
                if (const auto* torso = race->bodyPartData->parts[RE::BGSBodyPartDefs::LIMB_ENUM::kTorso]) {
                    if (!torso->targetName.empty()) {
                        if (auto* node = root->GetObjectByName(torso->targetName)) {
                            a_out = node->world.translate;
                            return true;
                        }
                    }
                    if (!torso->nodeName.empty()) {
                        if (auto* node = root->GetObjectByName(torso->nodeName)) {
                            a_out = node->world.translate;
                            return true;
                        }
                    }
                }
            }
            a_out = a_actor->GetLookingAtLocation();
            a_out.z -= 32.0f;
            return true;
        }

        a_out = a_actor->GetLookingAtLocation();
        a_out.z += TRUEHUD_HEAD_OFFSET_Z;
        return true;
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

    // Draw a clockwise perimeter timer along the four diamond edges starting from the top vertex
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

    // Fullscreen overlay drawn through RenderOverlay so FLICK's kHideWithHUD and menu suppression apply cleanly (Fuzzlesz/FUCK/src/FUCK-Man.cpp:1121-1163)
    class TargetOverlayWindow final : public FUCK::IWindow
    {
    public:
        const char* Id() const override { return "TargetDebuffOverlay"; }
        const char* Title() const override { return "Target Debuff Indicators"; }

        bool IsOpen() const override
        {
            return g_enabled.load(std::memory_order_relaxed) && !FUCK::IsMenuOpen() &&
                   (g_publishedState.load(std::memory_order_acquire) & 0xFFu) > 0;
        }

        void SetOpen(bool) override {}

        FUCK::WindowFlags GetFlags() const override
        {
            return FUCK::WindowFlags::kNoDecoration | FUCK::WindowFlags::kNoBackground | FUCK::WindowFlags::kNoResize |
                   FUCK::WindowFlags::kNoMove | FUCK::WindowFlags::kPassInputToGame |
                   FUCK::WindowFlags::kCloseOnGameMenu | FUCK::WindowFlags::kHideWithHUD;
        }

        ImVec2 GetDefaultPos() const override { return ImVec2(0.0f, 0.0f); }
        ImVec2 GetDefaultSize() const override { return ImVec2(1.0f, 1.0f); }

        void Draw() override {}

        void RenderOverlay() override
        {
            const std::uint32_t state = g_publishedState.load(std::memory_order_acquire);
            const std::uint32_t count = state & 0xFFu;
            const std::uint32_t bank = (state >> 8) & 0x3u;
            if (count == 0 || bank >= PUBLISH_BANKS || !g_enabled.load(std::memory_order_relaxed)) return;

            const ImVec2 screen = FUCK::GetDisplaySize();
            if (screen.x <= 0.0f || screen.y <= 0.0f) return;

            const float resScale = FUCK::GetResolutionScale();
            const float userScale = std::clamp(g_scale.load(std::memory_order_relaxed), TargetOverlay::MIN_SCALE,
                                               TargetOverlay::MAX_SCALE);
            const float baseU = FUCK::UIScale(1.0f) * userScale;
            if (resScale <= 0.0f || baseU <= 0.0f) return;

            const auto placement = ResolvePlacement();
            float baseX = 0.0f;
            float baseY = 0.0f;
            if (placement == TargetOverlay::Placement::kBesideBar) {
                baseX = BESIDE_BAR_BASE_X;
                baseY = BESIDE_BAR_BASE_Y;
            } else if (placement == TargetOverlay::Placement::kAboveHead) {
                baseY = ABOVE_HEAD_BASE_Y;
            }
            const float totalOffX = baseX + g_offsetX.load(std::memory_order_relaxed);
            const float totalOffY = baseY + g_offsetY.load(std::memory_order_relaxed);

            const auto& theme = Theme::Current();
            const float pulse = 0.5f + 0.5f * std::sin(static_cast<float>(FUCK::GetTime()) * 7.5f);
            const std::size_t limit = std::min<std::size_t>(count, MAX_SLOTS);
            const auto& published = g_published[bank];

            for (std::size_t i = 0; i < limit; ++i) {
                const auto bits = published[i].load(std::memory_order_relaxed);
                if (bits == 0) continue;

                const auto slot = UnpackSlot(bits);
                if (slot.kind == TargetOverlay::Kind::kNone || slot.alpha <= 0.01f) continue;

                const auto& vis = VisualFor(slot.kind);
                const float posScale = resScale * slot.distScale;
                const float iconDistScale = std::max(slot.distScale, MIN_ICON_DIST_SCALE);
                const float u = baseU * iconDistScale;
                const float alpha = slot.alpha;
                const Hud::ColorRGB accent = slot.urgent ? vis.urgent : vis.base;
                const bool isPromoted = slot.urgent || slot.tier >= 3;

                const float radius = (theme.visualStyle == Theme::VisualStyle::kVeldun ? 11.5f : 12.0f) * u;
                const float cx = slot.nx * screen.x + totalOffX * posScale;
                const float cy = slot.ny * screen.y + totalOffY * posScale;
                const ImVec2 center{ cx, cy };

                if (theme.visualStyle == Theme::VisualStyle::kVeldun) {
                    Hud::Veldun::TargetMarkArgs markArgs;
                    markArgs.center = center;
                    markArgs.radius = radius;
                    markArgs.u = u;
                    markArgs.userScale = userScale;
                    markArgs.distScale = slot.distScale;
                    markArgs.iconDistScale = iconDistScale;
                    markArgs.alpha = alpha;
                    markArgs.timerFrac = slot.timerFrac;
                    markArgs.remainingTenths = slot.remainingTenths;
                    markArgs.tier = slot.tier;
                    markArgs.urgent = slot.urgent;
                    markArgs.isPromoted = isPromoted;
                    markArgs.pulse = pulse;
                    markArgs.placement = placement;
                    markArgs.emblemIcon = vis.emblemIcon;
                    markArgs.iconGlyph = vis.icon;
                    markArgs.label = vis.name;
                    markArgs.accent = accent;
                    Hud::Veldun::DrawTargetMark(markArgs);
                    continue;
                }

                // Soft outer aura when urgent or at max tier so critical windows catch peripheral vision
                if (theme.hudGlow && isPromoted) {
                    const float glowAlpha = (0.16f + pulse * 0.14f) * alpha;
                    DrawDiamond(center, radius + 3.0f * u, Rgba(accent, glowAlpha), ImVec4(0.0f, 0.0f, 0.0f, 0.0f),
                                0.0f);
                }

                // Dark obsidian halo plus muted full-perimeter track so the badge stays legible over snow and bright effects
                DrawDiamond(center, radius + 1.5f * u,
                            ImVec4(theme.overlayHalo.x, theme.overlayHalo.y, theme.overlayHalo.z,
                                   theme.overlayHalo.w * alpha),
                            ImVec4(0.0f, 0.0f, 0.0f, 0.0f), 0.0f);
                const ImVec4 trackCol = theme.hudGlow
                                            ? Rgba(accent, 0.24f * alpha)
                                            : ImVec4(theme.hudBorderIdle.x, theme.hudBorderIdle.y,
                                                     theme.hudBorderIdle.z, 0.55f * alpha);
                DrawDiamond(center, radius,
                            ImVec4(theme.overlayPlate.x, theme.overlayPlate.y, theme.overlayPlate.z,
                                   theme.overlayPlate.w * alpha),
                            trackCol, std::max(1.0f, 1.2f * u));

                // Four-edge perimeter timer drains clockwise from top without adding height below the health bar row
                const float ringAlpha =
                    (!theme.hudGlow && isPromoted)
                        ? std::min(1.0f, (0.88f + pulse * 0.12f) * alpha)
                        : std::min(1.0f, (0.94f + (slot.urgent ? pulse * 0.06f : 0.0f)) * alpha);
                const float ringThickness =
                    (!theme.hudGlow && isPromoted) ? std::max(2.0f, 2.6f * u) : std::max(1.5f, 2.0f * u);
                DrawDiamondTimerRing(center, radius, slot.timerFrac, Rgba(accent, ringAlpha), ringThickness);

                if (!theme.hudGlow && isPromoted && radius > 3.0f * u) {
                    DrawDiamond(center, radius - 2.0f * u, ImVec4(0.0f, 0.0f, 0.0f, 0.0f),
                                ImVec4(theme.hudBorderActive.x, theme.hudBorderActive.y, theme.hudBorderActive.z,
                                       0.85f * alpha),
                                std::max(1.0f, 1.0f * u));
                }

                if (!EmblemAtlas::Draw(vis.emblemIcon, center, radius, Rgba(accent, 0.98f * alpha), 0.78f * alpha,
                                       0.65f * u) &&
                    vis.icon && *vis.icon) {
                    if (ImFont* iconFont = FlickCompat::Font(FUCK::Font::kGameIcons)) {
                        FUCK::PushFontScaled(iconFont, 0.48f * userScale * iconDistScale);
                        FUCK::PushStyleColor(ImGuiCol_TextShadow, ImVec4(0.0f, 0.0f, 0.0f, 0.88f * alpha));
                        const ImVec2 glyphSize = FUCK::CalcTextSize(vis.icon);
                        FUCK::SetCursorScreenPos(ImVec2(cx - glyphSize.x * 0.5f, cy - glyphSize.y * 0.5f));
                        FUCK::TextColored(Rgba(accent, 0.98f * alpha), "%s", vis.icon);
                        FUCK::PopStyleColor();
                        FUCK::PopFont();
                    }
                }

                // Tier diamonds above the crest for multi-tier debuffs such as Dunmer Ash-Brand
                if (slot.tier > 0) {
                    const float pipR = 2.3f * u;
                    const float pipStep = 6.6f * u;
                    const float totalW = static_cast<float>(slot.tier - 1) * pipStep;
                    const float startX = cx - totalW * 0.5f;
                    const float pipY = cy - radius - 4.5f * u;
                    for (std::uint8_t p = 0; p < slot.tier; ++p) {
                        DrawDiamond(ImVec2(startX + static_cast<float>(p) * pipStep, pipY), pipR,
                                    Rgba(accent, 0.96f * alpha), ImVec4(0.02f, 0.025f, 0.035f, 0.90f * alpha),
                                    std::max(0.8f, 0.9f * u));
                    }
                }
            }
        }
    };

    TargetOverlayWindow g_window;

    [[nodiscard]] const char* PlacementName(TargetOverlay::Placement a_mode)
    {
        switch (a_mode) {
        case TargetOverlay::Placement::kBesideBar:
            return "Beside Bar";
        case TargetOverlay::Placement::kAboveHead:
            return "Above Head";
        case TargetOverlay::Placement::kTorso:
            return "On Torso";
        default:
            return "Auto";
        }
    }
}

namespace TargetOverlay
{
    void Register()
    {
        g_trueHudPresent.store(REX::W32::GetModuleHandleA("TrueHUD.dll") != nullptr, std::memory_order_relaxed);
        g_enabled.store(Settings::GetSetting("TargetIndicators", 1.0f) != 0.0f, std::memory_order_relaxed);
        g_placement.store(
            std::clamp(static_cast<std::int32_t>(std::lround(Settings::GetSetting("TargetIndicatorPlacement", 0.0f))),
                       0, 3),
            std::memory_order_relaxed);
        g_scale.store(std::clamp(Settings::GetSetting("TargetIndicatorScale", DEFAULT_SCALE), MIN_SCALE, MAX_SCALE),
                      std::memory_order_relaxed);
        g_offsetX.store(
            std::clamp(Settings::GetSetting("TargetIndicatorOffsetX", DEFAULT_OFFSET_X), MIN_OFFSET_X, MAX_OFFSET_X),
            std::memory_order_relaxed);
        g_offsetY.store(
            std::clamp(Settings::GetSetting("TargetIndicatorOffsetY", DEFAULT_OFFSET_Y), MIN_OFFSET_Y, MAX_OFFSET_Y),
            std::memory_order_relaxed);

        FUCK::RegisterWindow(&g_window);
        g_registered.store(true, std::memory_order_release);
        logger::info(
            "TargetOverlay: world-space target debuff overlay registered, {} (placement {} -> {}, TrueHUD {}, scale "
            "{:.2f}, offset {:.0f},{:.0f}).",
            g_enabled.load(std::memory_order_relaxed) ? "shown" : "hidden",
            PlacementName(CurrentPlacement()), PlacementName(ResolvePlacement()),
            g_trueHudPresent.load(std::memory_order_relaxed) ? "detected" : "absent",
            g_scale.load(std::memory_order_relaxed), g_offsetX.load(std::memory_order_relaxed),
            g_offsetY.load(std::memory_order_relaxed));
    }

    void Track(RE::Actor* a_target, Kind a_kind, RE::SpellItem* a_spell, float a_duration, std::uint8_t a_tier)
    {
        if (!a_target || a_kind == Kind::kNone || a_duration <= 0.0f) return;
        if (!g_registered.load(std::memory_order_acquire) || !g_enabled.load(std::memory_order_relaxed)) return;
        if (a_target->IsDead()) return;

        const auto handle = a_target->GetHandle();
        if (!handle) return;

        // Refresh in place if this actor already carries the same debuff kind
        TrackedSlot* chosen = nullptr;
        for (auto& slot : g_slots) {
            if (slot.Active() && slot.handle == handle && slot.kind == a_kind) {
                chosen = &slot;
                break;
            }
        }

        if (!chosen) {
            for (auto& slot : g_slots) {
                if (!slot.Active()) {
                    chosen = &slot;
                    break;
                }
            }
        }

        if (!chosen) {
            chosen = &g_slots[0];
            for (auto& slot : g_slots) {
                if (slot.remaining < chosen->remaining) {
                    chosen = &slot;
                }
            }
        }

        const bool refreshing = chosen->Active() && chosen->handle == handle && chosen->kind == a_kind;
        chosen->handle = handle;
        chosen->kind = a_kind;
        chosen->spell = a_spell;
        if (refreshing && a_kind == Kind::kKhajiitBleed) {
            chosen->remaining = std::max(chosen->remaining, a_duration);
            chosen->duration = std::max(chosen->duration, chosen->remaining);
        } else {
            chosen->duration = a_duration;
            chosen->remaining = a_duration;
        }
        chosen->fadeAge = refreshing ? std::max(chosen->fadeAge, FADE_IN_SECONDS) : 0.0f;
        chosen->graceAge = 0.0f;
        chosen->tier = std::min<std::uint8_t>(a_tier, 3);

        g_hasTracked.store(true, std::memory_order_release);
        logger::debug("overlay: tracking {} on {} (tier {}, {:.1f}s)", VisualFor(a_kind).name, Hub::Who(a_target),
                      chosen->tier, a_duration);
    }

    void Untrack(RE::Actor* a_target, Kind a_kind)
    {
        if (!a_target || !g_hasTracked.load(std::memory_order_relaxed)) return;

        const auto handle = a_target->GetHandle();
        if (!handle) return;

        bool anyLeft = false;
        bool removed = false;
        for (auto& slot : g_slots) {
            if (!slot.Active()) continue;
            if (slot.handle == handle && (a_kind == Kind::kNone || slot.kind == a_kind)) {
                slot.Reset();
                removed = true;
            } else {
                anyLeft = true;
            }
        }

        if (removed && !anyLeft) {
            g_hasTracked.store(false, std::memory_order_release);
            ClearPublished();
        }
    }

    void Tick(float a_delta, RE::Actor* a_player)
    {
        if (!g_hasTracked.load(std::memory_order_relaxed)) return;

        if (!g_registered.load(std::memory_order_relaxed) || !g_enabled.load(std::memory_order_relaxed)) {
            ClearAllSlots();
            return;
        }

        auto* ui = RE::UI::GetSingleton();
        const bool paused = ui && ui->GameIsPaused();
        const float dt = paused ? 0.0f : std::clamp(a_delta, 0.0f, MAX_TICK_DT);

        // Project on the game thread so RenderOverlay never touches NiCamera or actor 3D (Fuzzlesz/FUCK/src/FUCK-Host.cpp:1070-1102)
        auto* camera = RE::Main::WorldRootCamera();
        const auto placement = ResolvePlacement();
        const RE::NiPoint3 eyePos = camera ? camera->world.translate : (a_player ? a_player->GetPosition() : RE::NiPoint3{});

        bool anyTracked = false;
        std::uint32_t outCount = 0;
        const std::uint32_t nextBank = (g_writeBank + 1u) % PUBLISH_BANKS;
        auto& outBank = g_published[nextBank];

        for (auto& slot : g_slots) {
            if (!slot.Active()) continue;

            auto actor = slot.handle.get();
            if (!actor || actor->IsDead() || !actor->Is3DLoaded()) {
                slot.Reset();
                continue;
            }

            slot.fadeAge += dt;
            slot.graceAge += dt;
            slot.remaining -= dt;

            const bool effectBacked = slot.spell != nullptr || slot.kind == Kind::kKhajiitBleed;
            float timerFrac = -1.0f;
            float remainingSec = std::max(0.0f, slot.remaining);
            if (slot.kind == Kind::kKhajiitBleed) {
                const auto timing = Racials::Khajiit::BleedTiming(actor.get());
                timerFrac = timing.fraction;
                if (timing.fraction >= 0.0f) {
                    remainingSec = timing.remaining;
                }
            } else if (slot.spell) {
                const auto timing = Hub::ActiveEffectTiming(actor.get(), slot.spell);
                timerFrac = timing.fraction;
                if (timing.fraction >= 0.0f) {
                    remainingSec = timing.remaining;
                }
            }

            if (effectBacked) {
                if (timerFrac < 0.0f) {
                    if (slot.graceAge >= EFFECT_SETTLE_GRACE || slot.remaining <= 0.0f) {
                        slot.Reset();
                        continue;
                    }
                    remainingSec = std::max(0.0f, slot.remaining);
                    timerFrac = std::clamp(remainingSec / slot.duration, 0.0f, 1.0f);
                }
            } else {
                if (slot.remaining <= 0.0f) {
                    slot.Reset();
                    continue;
                }
                remainingSec = std::max(0.0f, slot.remaining);
                timerFrac = std::clamp(remainingSec / slot.duration, 0.0f, 1.0f);
            }

            anyTracked = true;
            if (!camera) continue;

            RE::NiPoint3 worldPos{};
            if (!GetAnchorWorldPos(actor.get(), placement, worldPos)) continue;

            const float dist = worldPos.GetDistance(eyePos);
            if (dist > MAX_DRAW_DIST) continue;

            float sx = 0.0f;
            float sy = 0.0f;
            float sz = 0.0f;
            if (!camera->WorldPtToScreenPt3(worldPos, sx, sy, sz, 1e-5f)) continue;
            if (sz <= 0.0f || sz >= 1.0f) continue;
            if (sx < 0.01f || sx > 0.99f || sy < 0.01f || sy > 0.99f) continue;

            // Flip Y from DirectX/NiCamera bottom-left origin into top-left viewport space (Fuzzlesz/FUCK/src/FUCK-Host.cpp:1099)
            const float ny = 1.0f - sy;

            const float distT = std::clamp((dist - NEAR_SCALE_DIST) / (FAR_SCALE_DIST - NEAR_SCALE_DIST), 0.0f, 1.0f);
            const float distScale = MAX_DIST_SCALE - distT * (MAX_DIST_SCALE - MIN_DIST_SCALE);

            float alpha = std::clamp(slot.fadeAge / FADE_IN_SECONDS, 0.25f, 1.0f);
            if (dist > FADE_START_DIST) {
                alpha *= std::clamp(1.0f - (dist - FADE_START_DIST) / (MAX_DRAW_DIST - FADE_START_DIST), 0.0f, 1.0f);
            }
            if (timerFrac < 0.10f) {
                alpha *= std::clamp(timerFrac / 0.10f, 0.0f, 1.0f);
            }
            if (alpha <= 0.01f) continue;

            const bool urgent = timerFrac <= URGENT_THRESHOLD || slot.kind == Kind::kBretonSilence;
            outBank[outCount].store(
                PackSlot(slot.kind, slot.tier, sx, ny, timerFrac, distScale, alpha, urgent, remainingSec),
                std::memory_order_relaxed);
            ++outCount;
        }

        if (outCount > 0) {
            g_writeBank = nextBank;
            g_publishedState.store((nextBank << 8) | outCount, std::memory_order_release);
        } else {
            g_publishedState.store(0, std::memory_order_release);
        }

        if (!anyTracked) {
            g_hasTracked.store(false, std::memory_order_release);
        }
    }

    void Clear()
    {
        if (!g_hasTracked.load(std::memory_order_relaxed) &&
            (g_publishedState.load(std::memory_order_relaxed) & 0xFFu) == 0) {
            return;
        }
        ClearAllSlots();
    }

    bool Enabled()
    {
        return g_enabled.load(std::memory_order_relaxed);
    }

    void SetEnabled(bool a_enabled)
    {
        g_enabled.store(a_enabled, std::memory_order_relaxed);
        Settings::SaveSetting("TargetIndicators", a_enabled ? 1.0f : 0.0f);
        logger::info("Menu: TargetIndicators = {}", a_enabled ? 1 : 0);
    }

    Placement CurrentPlacement()
    {
        return static_cast<Placement>(std::clamp(g_placement.load(std::memory_order_relaxed), 0, 3));
    }

    void SetPlacement(Placement a_placement)
    {
        const auto clamped = std::clamp(static_cast<std::int32_t>(a_placement), 0, 3);
        g_placement.store(clamped, std::memory_order_relaxed);
        Settings::SaveSetting("TargetIndicatorPlacement", static_cast<float>(clamped));
        logger::info("Menu: TargetIndicatorPlacement = {}", clamped);
    }

    bool TrueHudDetected()
    {
        return g_trueHudPresent.load(std::memory_order_relaxed);
    }

    float Scale()
    {
        return g_scale.load(std::memory_order_relaxed);
    }

    void SetScale(float a_scale, bool a_save)
    {
        const float clamped = std::clamp(a_scale, MIN_SCALE, MAX_SCALE);
        g_scale.store(clamped, std::memory_order_relaxed);
        if (a_save) {
            Settings::SaveSetting("TargetIndicatorScale", clamped);
            logger::info("Menu: TargetIndicatorScale = {:.2f}", clamped);
        }
    }

    float OffsetX()
    {
        return g_offsetX.load(std::memory_order_relaxed);
    }

    void SetOffsetX(float a_offset, bool a_save)
    {
        const float clamped = std::clamp(a_offset, MIN_OFFSET_X, MAX_OFFSET_X);
        g_offsetX.store(clamped, std::memory_order_relaxed);
        if (a_save) {
            Settings::SaveSetting("TargetIndicatorOffsetX", clamped);
            logger::info("Menu: TargetIndicatorOffsetX = {:.0f}", clamped);
        }
    }

    float OffsetY()
    {
        return g_offsetY.load(std::memory_order_relaxed);
    }

    void SetOffsetY(float a_offset, bool a_save)
    {
        const float clamped = std::clamp(a_offset, MIN_OFFSET_Y, MAX_OFFSET_Y);
        g_offsetY.store(clamped, std::memory_order_relaxed);
        if (a_save) {
            Settings::SaveSetting("TargetIndicatorOffsetY", clamped);
            logger::info("Menu: TargetIndicatorOffsetY = {:.0f}", clamped);
        }
    }

    void ResetDefaults()
    {
        SetEnabled(true);
        SetPlacement(Placement::kAuto);
        SetScale(DEFAULT_SCALE);
        SetOffsetX(DEFAULT_OFFSET_X);
        SetOffsetY(DEFAULT_OFFSET_Y);
    }
}
