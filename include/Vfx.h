#pragma once

#include <cstdint>

namespace Vfx
{
    // Monotonic visual density setting stored as CombatVfx in Provenance.ini.
    enum class Mode : std::int32_t
    {
        kOff = 0,
        kMinimal = 1,
        kStandard = 2
    };

    inline constexpr Mode DEFAULT_MODE = Mode::kStandard;
    inline constexpr bool DEFAULT_AUDIO_ENABLED = true;
    inline constexpr float DEFAULT_AUDIO_VOLUME = 1.0f;
    inline constexpr float MIN_AUDIO_VOLUME = 0.10f;
    inline constexpr float MAX_AUDIO_VOLUME = 1.00f;

    // Reads CombatVfx, CombatVfxAudio, and CombatVfxVolume from Settings.
    // Call once at kDataLoaded after Settings::Load completes.
    void LoadSettings();

    // Resolves vanilla and Provenance forms and loads optional Provenance_VFX.ini overrides.
    // Must run on the main thread at kDataLoaded.
    void LoadForms();

    // Clears rapid-hit shader cooldowns and advances the session generation so queued tasks from the prior save drop cleanly.
    // Call at kPreLoadGame and on a failed kPostLoadGame.
    void OnPreLoadGame();

    // Resets per-session cooldown tracking after a save loads or a new game begins.
    void OnGameLoaded();

    // Returns the active CombatVfx mode without locking.
    [[nodiscard]] Mode CurrentMode() noexcept;
    void SetMode(Mode a_mode, bool a_persist = true);

    // Returns whether spatialized VFX audio transients are enabled without locking.
    [[nodiscard]] bool AudioEnabled() noexcept;
    void SetAudioEnabled(bool a_enabled, bool a_persist = true);

    // Returns the normalized [0.10, 1.00] volume multiplier applied to VFX audio transients.
    [[nodiscard]] float AudioVolume() noexcept;
    void SetAudioVolume(float a_volume, bool a_persist = true);

    // Restores CombatVfx, CombatVfxAudio, and CombatVfxVolume to shipped defaults and saves them to Provenance.ini.
    void ResetDefaults();

    // Shared Onryo Dread cues.
    // Set a_defer true when invoked from DeathSink, DodgeSink, or a Precision hit callback.
    void PlayOnryoDreadWave(RE::Actor* a_source, bool a_defer = false);
    void PlayOnryoDreadVictim(RE::Actor* a_victim, bool a_defer = false, float a_duration = 4.0f);

    // Nord cues.
    void PlayNordCrisis(RE::Actor* a_player, bool a_defer = false);
    void PlayThuumRekindled(RE::Actor* a_player, bool a_defer = false);

    // Argonian cues.
    void PlayCorrosiveVenom(RE::Actor* a_victim, bool a_defer = false);
    void PlayHistCrisisPurge(RE::Actor* a_player, bool a_defer = false);

    // Altmer cues.
    void PlayAetherialConvergence(RE::Actor* a_player, bool a_defer = false);

    // Dunmer cues.
    void PlayAshBrandIgnition(RE::Actor* a_player, bool a_defer = false);
    void PlayAshBrandSear(RE::Actor* a_victim, bool a_defer = false);
    void PlayVelothsPyreWave(RE::Actor* a_player, std::int32_t a_stokedStacks, bool a_playTierSound,
                             bool a_defer = false);

    // Imperial cues.
    void PlayImperialShatter(RE::Actor* a_victim, bool a_defer = false);
    void PlayImperialRallyWave(RE::Actor* a_player, bool a_defer = false);
    void PlayImperialRallyAlly(RE::Actor* a_ally, bool a_defer = false);

    // Khajiit cues.
    void PlayKhajiitBleed(RE::Actor* a_victim, bool a_defer = false);
    void PlayArteryRend(RE::Actor* a_victim, bool a_defer = false);
    void PlayJonesPounce(RE::Actor* a_player, bool a_defer = false);

    // Breton cues.
    void PlayBretonCounterSeal(RE::Actor* a_player, RE::Actor* a_victim, bool a_defer = false);

    // Orsimer cues.
    void PlayOrsimerBloodthirstSpend(RE::Actor* a_player, RE::Actor* a_victim, bool a_defer = false);

    // Redguard cues.
    void PlayRedguardShehai(RE::Actor* a_player, bool a_defer = false);

    // Bosmer cues.
    void PlayBosmerMark(RE::Actor* a_victim, bool a_defer = false);
    void PlayBosmerPactShot(RE::Actor* a_victim, bool a_defer = false);
    void PlayBosmerPounce(RE::Actor* a_victim, bool a_defer = false);
    void PlayBosmerOathBroken(RE::Actor* a_player, bool a_defer = false);
}
