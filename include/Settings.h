#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace RE
{
    enum class ActorValue;
    class TESRace;
}

namespace Settings
{
    // Ceiling for a per-level attribute gain, shared by the INI parser and menu sliders so both agree on legal values.
    inline constexpr std::int32_t MAX_GAIN = 50;

    // Standard per-level attribute budget across Health, Magicka, and Stamina.
    inline constexpr std::int32_t STANDARD_TOTAL = 30;

    struct AttributeGains
    {
        std::int32_t health{ 10 };
        std::int32_t magicka{ 10 };
        std::int32_t stamina{ 10 };

        std::int32_t Get(RE::ActorValue a_actorValue) const;
    };

    void Load();
    AttributeGains GetForRace(RE::TESRace* a_race);
    const char* GetRaceEditorID(RE::TESRace* a_race);

    // Reads one key from the INI's [Settings] section, returning a_fallback when absent so a stale INI never disables a feature.
    [[nodiscard]] float GetSetting(std::string_view a_key, float a_fallback);

    // Returns true when INI values re-apply on every load for a locked-down modlist, making the in-game menu read-only.
    [[nodiscard]] bool ForceSettingsOnLoad();

    // Rewrites one key inside [Settings] in place so comments, ordering, and other sections survive.
    // Creates the [Settings] section or key when either is missing.
    void SaveSetting(std::string_view a_key, float a_value);

    // Rewrites one key inside any named INI section in place behind the shared settings lock.
    void WriteKey(std::string_view a_section, std::string_view a_key, const std::string& a_formatted);

    // Returns a by-value copy of every attribute-gain section in file order and original casing for cross-thread menu reads.
    [[nodiscard]] std::vector<std::string> GainSections();

    // Returns the gains currently stored for an INI section such as "NordRace" or "Default".
    [[nodiscard]] AttributeGains GetGainsForSection(std::string_view a_section);

    // Returns the built-in 30-point default gains for a race section, or 10/10/10 for unknown sections.
    [[nodiscard]] AttributeGains DefaultGainsForSection(std::string_view a_section);

    // Updates one attribute gain in memory for the next level-up without rewriting the INI on every slider drag frame.
    void SetGain(std::string_view a_section, RE::ActorValue a_actorValue, std::int32_t a_value);

    // Persists the in-memory value for one attribute gain to the INI once slider editing finishes.
    void PersistGain(std::string_view a_section, RE::ActorValue a_actorValue);

    // Restores every race section's level-up gains to the 30-point standard and writes them to Provenance.ini.
    void ResetGainsToDefaults();
}
