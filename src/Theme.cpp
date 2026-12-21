#include "PCH.h"
#include "Theme.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <string>
#include <string_view>

#include "IniText.h"

namespace
{
    using IniText::ToLower;
    using IniText::Trim;

    constexpr auto THEME_INI_PATH = "Data/SKSE/Plugins/Provenance_Theme.ini";
    constexpr auto LAYOUT_INI_PATH = "Data/SKSE/Plugins/Provenance_Layout.ini";

    // Storage for the loaded snapshot, written once on load before publishing the pointer to the draw thread
    Theme::ThemeSnapshot g_loadedTheme{};
    std::atomic<const Theme::ThemeSnapshot*> g_active{ &Theme::DEFAULT_THEME };

    // Hex colour values start with '#', so '#' only begins a comment when it is the first non-space character on a line
    [[nodiscard]] std::string StripSidecarComment(std::string a_line)
    {
        a_line = Trim(std::move(a_line));
        if (a_line.empty() || a_line[0] == ';' || a_line[0] == '#') {
            return {};
        }
        if (a_line.size() >= 2 && a_line[0] == '/' && a_line[1] == '/') {
            return {};
        }

        auto cut = std::string::npos;
        for (const auto pos : { a_line.find(';'), a_line.find("//") }) {
            if (pos != std::string::npos) {
                cut = cut == std::string::npos ? pos : std::min(cut, pos);
            }
        }
        if (cut != std::string::npos) {
            a_line.resize(cut);
        }
        return Trim(std::move(a_line));
    }

    [[nodiscard]] bool TryParseHexByte(std::string_view a_pair, std::uint8_t& a_out)
    {
        if (a_pair.size() != 2) {
            return false;
        }
        unsigned int val = 0;
        const auto [ptr, ec] = std::from_chars(a_pair.data(), a_pair.data() + a_pair.size(), val, 16);
        if (ec != std::errc{} || ptr != a_pair.data() + a_pair.size() || val > 255u) {
            return false;
        }
        a_out = static_cast<std::uint8_t>(val);
        return true;
    }

    [[nodiscard]] bool TryParseColor(std::string_view a_raw, ImVec4& a_out)
    {
        const std::string s = Trim(std::string(a_raw));
        if (s.empty()) {
            return false;
        }

        if (s[0] == '#') {
            const std::string_view hex(s.data() + 1, s.size() - 1);
            if (hex.size() != 6 && hex.size() != 8) {
                return false;
            }
            std::uint8_t r = 0;
            std::uint8_t g = 0;
            std::uint8_t b = 0;
            std::uint8_t a = 255;
            if (!TryParseHexByte(hex.substr(0, 2), r) || !TryParseHexByte(hex.substr(2, 2), g) ||
                !TryParseHexByte(hex.substr(4, 2), b)) {
                return false;
            }
            if (hex.size() == 8 && !TryParseHexByte(hex.substr(6, 2), a)) {
                return false;
            }
            a_out = ImVec4(static_cast<float>(r) / 255.0f, static_cast<float>(g) / 255.0f,
                           static_cast<float>(b) / 255.0f, static_cast<float>(a) / 255.0f);
            return true;
        }

        // Also accept comma-separated 0..255 quadruples matching FLICK's own Styles::ToStyle (Fuzzlesz/FUCK/src/ImGui/Styles.h:195-206)
        std::uint8_t ch[4]{ 0, 0, 0, 255 };
        std::size_t start = 0;
        int idx = 0;
        while (start <= s.size()) {
            if (idx >= 4) {
                return false;
            }
            const auto comma = s.find(',', start);
            const std::string part =
                Trim(comma == std::string::npos ? s.substr(start) : s.substr(start, comma - start));
            int val = 0;
            const auto [ptr, ec] = std::from_chars(part.data(), part.data() + part.size(), val, 10);
            if (ec != std::errc{} || ptr != part.data() + part.size() || val < 0 || val > 255) {
                return false;
            }
            ch[idx++] = static_cast<std::uint8_t>(val);
            if (comma == std::string::npos) {
                break;
            }
            start = comma + 1;
        }
        if (idx != 3 && idx != 4) {
            return false;
        }
        a_out = ImVec4(static_cast<float>(ch[0]) / 255.0f, static_cast<float>(ch[1]) / 255.0f,
                       static_cast<float>(ch[2]) / 255.0f, static_cast<float>(ch[3]) / 255.0f);
        return true;
    }

    [[nodiscard]] bool TryParseFloat(std::string_view a_raw, float& a_out)
    {
        const std::string s = Trim(std::string(a_raw));
        if (s.empty()) {
            return false;
        }
        char* end = nullptr;
        const float val = std::strtof(s.c_str(), &end);
        if (end != s.c_str() + s.size() || !std::isfinite(val)) {
            return false;
        }
        a_out = val;
        return true;
    }

    [[nodiscard]] bool TryParseBool(std::string_view a_raw, bool& a_out)
    {
        const std::string s = ToLower(Trim(std::string(a_raw)));
        if (s == "1" || s == "true") {
            a_out = true;
            return true;
        }
        if (s == "0" || s == "false") {
            a_out = false;
            return true;
        }
        return false;
    }

    [[nodiscard]] bool TryParseInt(std::string_view a_raw, std::int32_t& a_out)
    {
        const std::string s = Trim(std::string(a_raw));
        if (s.empty()) {
            return false;
        }
        std::int32_t val = 0;
        const auto [ptr, ec] = std::from_chars(s.data(), s.data() + s.size(), val, 10);
        if (ec != std::errc{} || ptr != s.data() + s.size()) {
            return false;
        }
        a_out = val;
        return true;
    }

    void ApplyBool(const std::string& a_key, std::string_view a_raw, bool& a_target, bool& a_explicitFlag,
                   const char* a_path, std::size_t& a_applied)
    {
        bool parsed = false;
        if (TryParseBool(a_raw, parsed)) {
            a_target = parsed;
            a_explicitFlag = true;
            ++a_applied;
        } else {
            logger::warn("Theme: invalid boolean '{}' for {} in {}, keeping default.", Trim(std::string(a_raw)), a_key,
                         a_path);
        }
    }

    void ApplyClampedFloat(const std::string& a_key, std::string_view a_raw, float a_min, float a_max, float& a_target,
                           const char* a_path, std::size_t& a_applied)
    {
        float val = 0.0f;
        if (!TryParseFloat(a_raw, val)) {
            logger::warn("Theme: invalid float '{}' for {} in {}, keeping default.", Trim(std::string(a_raw)), a_key,
                         a_path);
            return;
        }
        const float clamped = std::clamp(val, a_min, a_max);
        if (clamped != val) {
            logger::warn("Theme: clamped {} from {} to {} in {}.", a_key, val, clamped, a_path);
        }
        a_target = clamped;
        ++a_applied;
    }

    [[nodiscard]] ImVec4* ColorSlot(Theme::ThemeSnapshot& a_theme, std::string_view a_lowerKey)
    {
        if (a_lowerKey == "rcardbg") return &a_theme.cardBg;
        if (a_lowerKey == "rrowbg") return &a_theme.rowBg;
        if (a_lowerKey == "rcardborder") return &a_theme.cardBorder;
        if (a_lowerKey == "rrowborder") return &a_theme.rowBorder;
        if (a_lowerKey == "rbartrack") return &a_theme.barTrack;
        if (a_lowerKey == "rtextprimary") return &a_theme.textPrimary;
        if (a_lowerKey == "rtextmuted") return &a_theme.textMuted;
        if (a_lowerKey == "rtextnote") return &a_theme.textNote;
        if (a_lowerKey == "rgoodink") return &a_theme.goodInk;
        if (a_lowerKey == "rgoodedge") return &a_theme.goodEdge;
        if (a_lowerKey == "rsuppressedink") return &a_theme.suppressedInk;
        if (a_lowerKey == "rsuppressededge") return &a_theme.suppressedEdge;
        if (a_lowerKey == "rwarnink") return &a_theme.warnInk;
        if (a_lowerKey == "rwarnedge") return &a_theme.warnEdge;
        if (a_lowerKey == "rbadink") return &a_theme.badInk;
        if (a_lowerKey == "rbadedge") return &a_theme.badEdge;
        if (a_lowerKey == "rhudplate") return &a_theme.hudPlate;
        if (a_lowerKey == "rhudborderidle") return &a_theme.hudBorderIdle;
        if (a_lowerKey == "rhudborderactive") return &a_theme.hudBorderActive;
        if (a_lowerKey == "rhudemblemfill") return &a_theme.hudEmblemFill;
        if (a_lowerKey == "rhudtitleidle") return &a_theme.hudTitleIdle;
        if (a_lowerKey == "rhudsegemptyfill") return &a_theme.hudSegEmptyFill;
        if (a_lowerKey == "rhudsegemptyborder") return &a_theme.hudSegEmptyBorder;
        if (a_lowerKey == "rhudnotchidle") return &a_theme.hudNotchIdle;
        if (a_lowerKey == "rhudtimertrack") return &a_theme.hudTimerTrack;
        if (a_lowerKey == "rhudaccent") return &a_theme.hudAccent;
        if (a_lowerKey == "rhudtrackbg") return &a_theme.hudTrackBg;
        if (a_lowerKey == "rhudtextshadow") return &a_theme.hudTextShadow;
        if (a_lowerKey == "roverlayplate") return &a_theme.overlayPlate;
        if (a_lowerKey == "roverlayhalo") return &a_theme.overlayHalo;
        return nullptr;
    }

    void StripUtf8Bom(std::string& a_line)
    {
        if (a_line.size() >= 3 && static_cast<unsigned char>(a_line[0]) == 0xEF &&
            static_cast<unsigned char>(a_line[1]) == 0xBB && static_cast<unsigned char>(a_line[2]) == 0xBF) {
            a_line.erase(0, 3);
        }
    }

    [[nodiscard]] bool LoadThemeFile(Theme::ThemeSnapshot& a_theme, std::size_t& a_applied)
    {
        std::ifstream file(THEME_INI_PATH);
        if (!file.is_open()) {
            return false;
        }

        std::string section;
        std::string line;
        bool firstLine = true;
        bool setUseFlickFont = false;
        bool setTitleCase = false;
        bool setFramelessHud = false;
        bool setInheritFlick = false;
        bool setHudGlow = false;
        while (std::getline(file, line)) {
            if (firstLine) {
                StripUtf8Bom(line);
                firstLine = false;
            }
            line = StripSidecarComment(std::move(line));
            if (line.empty()) {
                continue;
            }
            if (line.front() == '[' && line.back() == ']') {
                section = ToLower(Trim(line.substr(1, line.size() - 2)));
                continue;
            }
            const auto eq = line.find('=');
            if (eq == std::string::npos) {
                continue;
            }

            const std::string rawKey = Trim(line.substr(0, eq));
            const std::string key = ToLower(rawKey);
            const std::string_view val(line.data() + eq + 1, line.size() - eq - 1);

            if (section == "style") {
                if (key == "ivisualstyle") {
                    std::int32_t parsed = 0;
                    if (TryParseInt(val, parsed)) {
                        const std::int32_t clamped = std::clamp(parsed, 0, 1);
                        if (clamped != parsed) {
                            logger::warn("Theme: clamped {} from {} to {} in {}.", rawKey, parsed, clamped,
                                         THEME_INI_PATH);
                        }
                        a_theme.visualStyle = static_cast<Theme::VisualStyle>(clamped);
                        ++a_applied;
                    } else {
                        logger::warn("Theme: invalid integer '{}' for {} in {}, keeping default.",
                                     Trim(std::string(val)), rawKey, THEME_INI_PATH);
                    }
                } else if (key == "buseflickfont") {
                    ApplyBool(rawKey, val, a_theme.useFlickFont, setUseFlickFont, THEME_INI_PATH, a_applied);
                } else if (key == "btitlecaselabels") {
                    ApplyBool(rawKey, val, a_theme.titleCaseLabels, setTitleCase, THEME_INI_PATH, a_applied);
                } else if (key == "bframelesshud") {
                    ApplyBool(rawKey, val, a_theme.framelessHud, setFramelessHud, THEME_INI_PATH, a_applied);
                } else if (key == "binheritflicktheme") {
                    ApplyBool(rawKey, val, a_theme.inheritFlickTheme, setInheritFlick, THEME_INI_PATH, a_applied);
                } else if (key == "bhudglow") {
                    ApplyBool(rawKey, val, a_theme.hudGlow, setHudGlow, THEME_INI_PATH, a_applied);
                } else if (key == "fcardrounding") {
                    ApplyClampedFloat(rawKey, val, 0.0f, 8.0f, a_theme.cardRounding, THEME_INI_PATH, a_applied);
                } else if (key == "fpillfillalpha") {
                    ApplyClampedFloat(rawKey, val, 0.0f, 1.0f, a_theme.pillFillAlpha, THEME_INI_PATH, a_applied);
                } else if (key == "fpilledgealpha") {
                    ApplyClampedFloat(rawKey, val, 0.0f, 1.0f, a_theme.pillEdgeAlpha, THEME_INI_PATH, a_applied);
                } else {
                    logger::warn("Theme: unknown [Style] key '{}' in {}, ignored.", rawKey, THEME_INI_PATH);
                }
            } else if (section == "colors") {
                if (auto* slot = ColorSlot(a_theme, key)) {
                    ImVec4 parsed{};
                    if (TryParseColor(val, parsed)) {
                        *slot = parsed;
                        ++a_applied;
                    } else {
                        logger::warn("Theme: invalid color '{}' for {} in {}, keeping default.", Trim(std::string(val)),
                                     rawKey, THEME_INI_PATH);
                    }
                } else {
                    logger::warn("Theme: unknown [Colors] key '{}' in {}, ignored.", rawKey, THEME_INI_PATH);
                }
            }
        }

        // Setting iVisualStyle = 1 enables the full Vel'dun presentation unless an explicit flag turns a piece back off
        if (a_theme.visualStyle == Theme::VisualStyle::kVeldun) {
            if (!setUseFlickFont) a_theme.useFlickFont = true;
            if (!setTitleCase) a_theme.titleCaseLabels = true;
            if (!setFramelessHud) a_theme.framelessHud = true;
            if (!setInheritFlick) a_theme.inheritFlickTheme = true;
            if (!setHudGlow) a_theme.hudGlow = false;
        }
        return true;
    }

    [[nodiscard]] bool LoadLayoutFile(Theme::LayoutPreset& a_layout, std::size_t& a_applied)
    {
        std::ifstream file(LAYOUT_INI_PATH);
        if (!file.is_open()) {
            return false;
        }

        std::string section;
        std::string line;
        bool firstLine = true;
        bool hasAnchor = false;
        while (std::getline(file, line)) {
            if (firstLine) {
                StripUtf8Bom(line);
                firstLine = false;
            }
            line = StripSidecarComment(std::move(line));
            if (line.empty()) {
                continue;
            }
            if (line.front() == '[' && line.back() == ']') {
                section = ToLower(Trim(line.substr(1, line.size() - 2)));
                continue;
            }
            if (section != "layout") {
                continue;
            }
            const auto eq = line.find('=');
            if (eq == std::string::npos) {
                continue;
            }

            const std::string rawKey = Trim(line.substr(0, eq));
            const std::string key = ToLower(rawKey);
            const std::string_view val(line.data() + eq + 1, line.size() - eq - 1);

            const std::size_t before = a_applied;
            if (key == "fanchorx") {
                ApplyClampedFloat(rawKey, val, 0.0f, 1.0f, a_layout.anchorX, LAYOUT_INI_PATH, a_applied);
                if (a_applied > before) hasAnchor = true;
            } else if (key == "fanchory") {
                ApplyClampedFloat(rawKey, val, 0.0f, 1.0f, a_layout.anchorY, LAYOUT_INI_PATH, a_applied);
                if (a_applied > before) hasAnchor = true;
            } else if (key == "fpivotx") {
                ApplyClampedFloat(rawKey, val, 0.0f, 1.0f, a_layout.pivotX, LAYOUT_INI_PATH, a_applied);
            } else if (key == "fpivoty") {
                ApplyClampedFloat(rawKey, val, 0.0f, 1.0f, a_layout.pivotY, LAYOUT_INI_PATH, a_applied);
            } else {
                logger::warn("Theme: unknown [Layout] key '{}' in {}, ignored.", rawKey, LAYOUT_INI_PATH);
            }
        }

        a_layout.enabled = hasAnchor;
        return true;
    }
}

namespace Theme
{
    void Load()
    {
        g_loadedTheme = DEFAULT_THEME;

        std::size_t themeKeys = 0;
        std::size_t layoutKeys = 0;
        const bool hasThemeFile = LoadThemeFile(g_loadedTheme, themeKeys);
        const bool hasLayoutFile = LoadLayoutFile(g_loadedTheme.layout, layoutKeys);

        if (!hasThemeFile && !hasLayoutFile) {
            g_active.store(&DEFAULT_THEME, std::memory_order_release);
            logger::info("Theme: no sidecar overrides found, using built-in Vi defaults.");
            return;
        }

        g_active.store(&g_loadedTheme, std::memory_order_release);
        if (hasThemeFile) {
            logger::info(
                "Theme: loaded {} overrides from {} (visualStyle={}, flickFont={}, titleCase={}, frameless={}, "
                "inheritFlick={}, hudGlow={}, rounding={:.1f}).",
                themeKeys, THEME_INI_PATH, static_cast<int>(g_loadedTheme.visualStyle), g_loadedTheme.useFlickFont,
                g_loadedTheme.titleCaseLabels, g_loadedTheme.framelessHud, g_loadedTheme.inheritFlickTheme,
                g_loadedTheme.hudGlow, g_loadedTheme.cardRounding);
        }
        if (hasLayoutFile && g_loadedTheme.layout.enabled) {
            logger::info("Theme: loaded HUD layout preset from {} (anchor={:.3f},{:.3f} pivot={:.2f},{:.2f}).",
                         LAYOUT_INI_PATH, g_loadedTheme.layout.anchorX, g_loadedTheme.layout.anchorY,
                         g_loadedTheme.layout.pivotX, g_loadedTheme.layout.pivotY);
        } else if (hasLayoutFile) {
            logger::warn("Theme: {} found with no valid anchor keys, keeping default HUD position.", LAYOUT_INI_PATH);
        }
    }

    const ThemeSnapshot& Current() noexcept
    {
        return *g_active.load(std::memory_order_acquire);
    }
}
