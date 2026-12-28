#include "PCH.h"
#include "Hud.h"
#include "HudInternal.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <string_view>

#include <FUCK_API.h>
#include <IconsGameIcons.h>

#include "Racials.h"
#include "Settings.h"

namespace
{
    // How long the widget takes to fade out once there is nothing left to show
    constexpr float FADE_SECONDS = 1.0f;

    constexpr Hud::ColorRGB Rgb(int a_r, int a_g, int a_b)
    {
        return { static_cast<float>(a_r) / 255.0f, static_cast<float>(a_g) / 255.0f, static_cast<float>(a_b) / 255.0f };
    }

    constexpr Hud::RaceVisual NEUTRAL_VISUAL{
        .counter = Hud::Counter::kNone,
        .baseRaceEditorID = "",
        .abilityName = "",
        .hudTitle = "",
        .crisisTitle = "",
        .hudTitleCase = "",
        .crisisTitleCase = "",
        .iconGlyph = ICON_GI_POLAR_STAR,
        .emblemIcon = EmblemAtlas::Icon::kPolarStar,
        .defaultMax = 5,
        .notch = 0,
        .base = Rgb(234, 228, 220),
        .peak = Rgb(196, 54, 78),
        .crisis = Rgb(220, 74, 88),
    };

    // Visual identity per playable race, shared between the HUD widget and the My Bloodline card
    constexpr std::array<Hud::RaceVisual, 10> RACE_VISUALS{ {
        { Hud::Counter::kMettle, "NordRace", "Sovngarde's Mettle", "SOVNGARDE'S METTLE", "CRISIS SURGE",
          "Sovngarde's Mettle", "Crisis Surge", ICON_GI_BATTLE_AXE, EmblemAtlas::Icon::kBattleAxe, 5, 3,
          Rgb(176, 206, 232), Rgb(91, 155, 213), Rgb(196, 54, 78) },
        { Hud::Counter::kHistSap, "ArgonianRace", "Hist-Sap Surge", "HIST-SAP SURGE", "HIST AWAKENED",
          "Hist-Sap Surge", "Hist Awakened", ICON_GI_DROP, EmblemAtlas::Icon::kDrop, 4, 0, Rgb(62, 140, 111),
          Rgb(92, 198, 154), Rgb(44, 140, 120) },
        { Hud::Counter::kResonance, "HighElfRace", "Aetherial Resonance", "AETHERIAL RESONANCE", "RESONANCE PEAK",
          "Aetherial Resonance", "Resonance Peak", ICON_GI_POLAR_STAR, EmblemAtlas::Icon::kPolarStar, 5, 0,
          Rgb(61, 126, 166), Rgb(91, 155, 213), Rgb(212, 55, 115) },
        { Hud::Counter::kCinderEdge, "DarkElfRace", "Veloth's Flame", "CINDER-EDGE", "VELOTH'S PYRE", "Cinder-Edge",
          "Veloth's Pyre", ICON_GI_FLAME, EmblemAtlas::Icon::kFlame, 3, 0, Rgb(212, 102, 72), Rgb(224, 78, 56),
          Rgb(196, 54, 78) },
        { Hud::Counter::kLegion, "ImperialRace", "Legion Discipline", "LEGION DISCIPLINE", "IMPERIAL FORMATION",
          "Legion Discipline", "Imperial Formation", ICON_GI_DRAGON_SHIELD, EmblemAtlas::Icon::kDragonShield, 5, 0,
          Rgb(234, 228, 220), Rgb(196, 54, 78), Rgb(168, 50, 68) },
        { Hud::Counter::kLunarRhythm, "KhajiitRace", "Rhythm of Jone and Jode", "RHYTHM OF JONE & JODE",
          "JONE'S POUNCE", "Lunar Rhythm", "Jone's Pounce", ICON_GI_MOON, EmblemAtlas::Icon::kMoon, 5, 0,
          Rgb(196, 188, 204), Rgb(212, 55, 115), Rgb(224, 92, 74) },
        { Hud::Counter::kRiposte, "BretonRace", "Direnni Riposte", "DIRENNI RIPOSTE", "WARD RIPOSTE READY",
          "Direnni Riposte", "Ward Riposte Ready", ICON_GI_WHITE_TOWER, EmblemAtlas::Icon::kWhiteTower, 3, 0,
          Rgb(59, 115, 185), Rgb(91, 155, 213), Rgb(46, 141, 181) },
        { Hud::Counter::kOathForged, "OrcRace", "Oath-Forged", "OATH-FORGED", "UNBROKEN PARIAH", "Oath-Forged",
          "Unbroken Pariah", ICON_GI_ANVIL, EmblemAtlas::Icon::kAnvil, 6, 0, Rgb(204, 107, 73), Rgb(196, 54, 78),
          Rgb(224, 74, 62) },
        { Hud::Counter::kShehai, "RedguardRace", "Ansei's Gambit", "ANSEI'S GAMBIT", "SHEHAI MANIFESTED",
          "Ansei's Gambit", "Shehai Manifested", ICON_GI_CROSSED_SABRES, EmblemAtlas::Icon::kCrossedSabres, 3, 0,
          Rgb(212, 112, 82), Rgb(196, 54, 78), Rgb(61, 126, 166) },
        { Hud::Counter::kGreenPact, "WoodElfRace", "Green Pact", "GREEN PACT", "MARK OF THE HORN", "Green Pact",
          "Mark of the Horn", ICON_GI_STAG_HEAD, EmblemAtlas::Icon::kStagHead, 4, 0, Rgb(62, 140, 111),
          Rgb(88, 178, 134), Rgb(204, 107, 73) },
    } };

    // FLICK draws on its own thread, so the game thread packs each reading into one atomic and Draw never sees half of one
    std::atomic<std::uint64_t> g_reading{ 0 };
    std::atomic<std::int64_t> g_lastWanted{ 0 };
    std::atomic<std::uint32_t> g_generation{ 0 };

    std::atomic<bool> g_enabled{ true };
    std::atomic<std::int32_t> g_style{ static_cast<std::int32_t>(Hud::Style::kDialDiamond) };
    std::atomic<std::int32_t> g_backdrop{ static_cast<std::int32_t>(Hud::Backdrop::kGlass) };
    std::atomic<bool> g_showEmblem{ true };
    std::atomic<bool> g_decayBar{ true };
    std::atomic<bool> g_showLabel{ true };
    std::atomic<bool> g_alwaysShow{ false };

    // Only touched by Publish, which runs on the game thread
    Hud::Counter g_loggedCounter{ Hud::Counter::kNone };
    bool g_wasWanted{ false };

    [[nodiscard]] std::uint64_t Pack(const Hud::Reading& a_reading, bool a_wanted)
    {
        const auto value = static_cast<std::uint64_t>(std::clamp(a_reading.value, 0, 255));
        const auto max = static_cast<std::uint64_t>(std::clamp(a_reading.max, 0, 255));
        const auto notch = static_cast<std::uint64_t>(std::clamp(a_reading.notch, 0, 15));
        const auto crisisPower = static_cast<std::uint64_t>(std::clamp(a_reading.crisisPower, 0, 3));
        const auto timer = static_cast<std::uint64_t>(std::clamp(a_reading.timerFrac, 0.0f, 1.0f) * 1000.0f + 0.5f);
        const auto tenths =
            static_cast<std::uint64_t>(std::clamp(a_reading.timerSeconds, 0.0f, 102.3f) * 10.0f + 0.5f);
        return static_cast<std::uint64_t>(a_reading.counter) | (value << 8) | (max << 16) |
               (static_cast<std::uint64_t>(a_reading.lit) << 24) | (static_cast<std::uint64_t>(a_wanted) << 25) |
               (static_cast<std::uint64_t>(a_reading.crisis) << 26) |
               (static_cast<std::uint64_t>(a_reading.ticking) << 27) | ((timer & 0x3FFULL) << 28) |
               ((notch & 0xFULL) << 38) | ((crisisPower & 0x3ULL) << 42) | ((tenths & 0x3FFULL) << 44);
    }

    [[nodiscard]] Hud::Internal::Unpacked Unpack(std::uint64_t a_bits) noexcept
    {
        Hud::Internal::Unpacked out;
        out.counter = static_cast<Hud::Counter>(a_bits & 0xFF);
        out.value = static_cast<std::int32_t>((a_bits >> 8) & 0xFF);
        out.max = static_cast<std::int32_t>((a_bits >> 16) & 0xFF);
        out.lit = ((a_bits >> 24) & 1) != 0;
        out.wanted = ((a_bits >> 25) & 1) != 0;
        out.crisis = ((a_bits >> 26) & 1) != 0;
        out.ticking = ((a_bits >> 27) & 1) != 0;
        out.timerFrac = static_cast<float>((a_bits >> 28) & 0x3FF) / 1000.0f;
        out.notch = static_cast<std::int32_t>((a_bits >> 38) & 0xF);
        out.crisisPower = static_cast<std::int32_t>((a_bits >> 42) & 0x3);
        out.timerTenths = static_cast<std::uint16_t>((a_bits >> 44) & 0x3FF);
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
}

namespace Hud::Internal
{
    Unpacked ReadState() noexcept
    {
        return Unpack(g_reading.load(std::memory_order_acquire));
    }

    // Full while there is something to show, then fading out, and always full while the FLICK menu is open so it can be placed
    float Alpha(const Unpacked& a_reading)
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

    std::uint32_t Generation() noexcept
    {
        return g_generation.load(std::memory_order_relaxed);
    }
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

        FUCK::RegisterWindow(Internal::CounterWidgetWindow());
        logger::info(
            "Hud: racial counter widget registered (H2 dial kit), {}, style {} (backdrop {}, emblem {}, timer {}, label {}, always {}).",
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
        SetStyle(Style::kDialDiamond);
        SetBackdrop(Backdrop::kGlass);
        SetShowEmblem(true);
        SetDecayBar(true);
        SetShowLabel(true);
        SetAlwaysShow(false);
    }
}
