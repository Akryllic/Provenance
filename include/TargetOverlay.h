#pragma once

#include <cstdint>

// World-space target indicators for Provenance racial debuffs.
// The game thread projects active targets into packed atomics, and FLICK's draw thread renders them in RenderOverlay.

namespace TargetOverlay
{
    enum class Kind : std::uint8_t
    {
        kNone = 0,
        kBosmerMark = 1,
        kDunmerAshBrand = 2,
        kBretonSilence = 3,
        kArgonianVenom = 4,
        kImperialShatter = 5,
        kKhajiitBleed = 6,
        kOnryoDread = 7,
    };

    enum class Placement : std::int32_t
    {
        kAuto = 0,
        kBesideBar = 1,
        kAboveHead = 2,
        kTorso = 3,
    };

    inline constexpr float MIN_SCALE = 0.60f;
    inline constexpr float MAX_SCALE = 1.60f;
    inline constexpr float DEFAULT_SCALE = 1.00f;

    inline constexpr float MIN_OFFSET_X = -160.0f;
    inline constexpr float MAX_OFFSET_X = 160.0f;
    inline constexpr float DEFAULT_OFFSET_X = 0.0f;

    inline constexpr float MIN_OFFSET_Y = -120.0f;
    inline constexpr float MAX_OFFSET_Y = 120.0f;
    inline constexpr float DEFAULT_OFFSET_Y = 0.0f;

    // Loads INI settings and registers the FLICK overlay window once FUCK::Connect succeeds.
    void Register();

    // Register or refresh a tracked target debuff from the game thread.
    // Pass a_spell so the perimeter timer follows the live active effect, or nullptr for timer-only or multi-source kinds.
    void Track(RE::Actor* a_target, Kind a_kind, RE::SpellItem* a_spell, float a_duration, std::uint8_t a_tier = 0);

    // Clears one kind on a_target from the game thread, or every kind when a_kind is kNone.
    void Untrack(RE::Actor* a_target, Kind a_kind = Kind::kNone);

    // Project active targets on the game thread; returns immediately on one atomic load when idle.
    void Tick(float a_delta, RE::Actor* a_player);

    // Drops every tracked target and hides the overlay immediately from the game thread on load or main menu.
    void Clear();

    [[nodiscard]] bool Enabled();
    void SetEnabled(bool a_enabled);

    [[nodiscard]] Placement CurrentPlacement();
    void SetPlacement(Placement a_placement);

    [[nodiscard]] bool TrueHudDetected();

    [[nodiscard]] float Scale();
    void SetScale(float a_scale, bool a_save = true);

    [[nodiscard]] float OffsetX();
    void SetOffsetX(float a_offset, bool a_save = true);

    [[nodiscard]] float OffsetY();
    void SetOffsetY(float a_offset, bool a_save = true);

    // Restore every target indicator option to its shipped default and write them to the INI.
    void ResetDefaults();
}
