#pragma once

#include <atomic>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include <FUCK_API.h>

#include "GreenPactLedger.h"
#include "Hud.h"
#include "Racials.h"
#include "Theme.h"

namespace MenuDetail
{
    inline constexpr std::string_view AB_PLUGIN = "Provenance.esp";
    inline constexpr std::string_view POE_PLUGIN = "PathsOfEmpyrean.esp";
    inline constexpr std::string_view POE_PATCH_PLUGIN = "Provenance - Paths of Empyrean.esp";
    inline constexpr std::string_view ADAMANT_PLUGIN = "Adamant.esp";
    inline constexpr std::string_view ADAMANT_PATCH_PLUGIN = "Provenance - Adamant.esp";
    inline constexpr std::string_view HANDTOHAND_PLUGIN = "HandtoHand.esp";
    inline constexpr std::string_view HANDTOHAND_PATCH_PLUGIN = "Provenance - Hand to Hand.esp";
    inline constexpr std::string_view APPRENTICE_PATCH_PLUGIN = "Provenance - Apprentice.esp";

    inline constexpr std::string_view GLOBAL_RACIAL_NEGATIVES = "Apo_Prov_Core_RacialNegativesSetting";
    inline constexpr std::string_view GLOBAL_DRAWBACK_MASTERY = "Apo_Prov_Core_DrawbackMasterySetting";
    inline constexpr std::string_view GLOBAL_MOMENTUM_MODE = "Apo_Prov_Core_MomentumModeSetting";
    inline constexpr std::string_view GLOBAL_THUUM_MELEE = "Apo_Prov_Nord_ThuumMeleeSetting";
    inline constexpr std::string_view GLOBAL_THUUM_POWER = "Apo_Prov_Nord_ThuumPowerSetting";

    inline constexpr float PYRE_HEALTH_FALLBACK = 30.0f;
    inline constexpr int PYRE_HEALTH_MAX = 30;

    inline constexpr float THUUM_CUT_FALLBACK = 33.0f;
    inline constexpr int THUUM_CUT_MAX = 50;

    // Percent of max health a hit returns at ten stacks, kept small since a fast fighter lands a hit every half second or so
    // With Precision the same number is scaled up into a share of the blow's damage
    inline constexpr float BLOODTHIRST_FALLBACK = 1.5f;
    inline constexpr float BLOODTHIRST_MAX = 5.0f;

    inline constexpr int SHEHAI_HITS_FALLBACK = 3;
    inline constexpr float SHEHAI_WINDOW_FALLBACK = 4.0f;
    inline constexpr float SHEHAI_GAP_FALLBACK = 0.25f;

    // Reset to Defaults puts back what the shipped INI holds, which is not always the fallback above
    inline constexpr float PYRE_HEALTH_SHIPPED = 20.0f;
    inline constexpr float THUUM_MELEE_SHIPPED = 0.0f;
    inline constexpr float THUUM_POWER_SHIPPED = 1.0f;

    // 0 Signature Triggers, 1 Any Weapon, 2 Any Source
    inline constexpr int MOMENTUM_MODE_MAX = 2;
    inline constexpr float MOMENTUM_MODE_SHIPPED = 0.0f;

    // A switch kept in a global.
    // The game owns the global, so a page shows what the last card task read.
    // While a change is still queued the card task leaves the shown value alone, so the box never flicks back.
    struct SwitchView
    {
        std::atomic<float> shown{ 0.0f };
        int pending{ 0 };
    };

    // What the card shows, built on the main thread and copied out by Draw
    struct CardLine
    {
        std::string text;
        std::string halve;
        std::string overcome;
        std::string note;
        std::string status;
        Theme::StatusTone tone{ Theme::StatusTone::kBad };
        bool showProgress{ false };
        float progress{ 0.0f };
        std::string progressLabel;
    };

    struct Card
    {
        bool hasPlayer{ false };
        std::string race;
        std::string raceName;
        std::string baseRaceId;
        bool isVampire{ false };
        bool knownRace{ false };
        bool poeActive{ false };
        bool poePatchActive{ false };
        bool adamantActive{ false };
        bool adamantPatchActive{ false };
        bool handToHandActive{ false };
        bool handToHandPatchActive{ false };
        bool apprenticePatchActive{ false };
        bool versatileActive{ false };
        bool versatileUnpatched{ false };
        std::string statsSummary;
        std::string livePillText;
        std::optional<Hud::ColorRGB> livePillRgb;
        Theme::StatusTone livePillTone{ Theme::StatusTone::kWarn };
        std::vector<std::string> activePerks;
        std::vector<std::string> missingPerks;
        Racials::Snapshot snap;
        bool shehaiActive{ false };
        bool drawbacksOn{ true };
        bool masteryOn{ true };
        std::vector<CardLine> lines;
        GreenPact::LedgerSnapshot greenPactLedger;
        std::string crosshair;
        bool precisionDriving{ false };
        float bloodthirstDamageShare{ 0.0f };
    };

    struct MenuChrome
    {
        bool themed{ false };
        ImVec4 cardBg{};
        ImVec4 rowBg{};
        ImVec4 cardBorder{};
        ImVec4 rowBorder{};
        ImVec4 barTrack{};
        ImVec4 textPrimary{};
        ImVec4 textMuted{};
        ImVec4 textNote{};
        float cardRounding{ 2.0f };
        float pillRounding{ 2.0f };
    };

    [[nodiscard]] MenuChrome ResolveChrome(const Theme::ThemeSnapshot& a_theme);
    void DrawChromeRect(const ImVec2& a_min, const ImVec2& a_max, const ImVec4& a_fill, const ImVec4& a_border,
                        float a_rounding, float a_thickness, bool a_themed);
    [[nodiscard]] std::string FormatBadgeText(std::string_view a_text, bool a_titleCase);
    [[nodiscard]] ImVec2 MeasurePill(const char* a_text, bool a_useFlickFont, float a_u);
    void DrawPill(const ImVec2& a_pos, const char* a_text, const ImVec4& a_ink, const ImVec4& a_edge,
                  const MenuChrome& a_chrome, float a_u);
    void DrawTonePill(const ImVec2& a_pos, const char* a_text, Theme::StatusTone a_tone, const MenuChrome& a_chrome,
                      float a_u);
    void DrawGreenPactLedger(const Card& a_card, const MenuChrome& a_chrome, float a_u);

    struct SharedState
    {
        RE::TESGlobal* racialNegatives{ nullptr };
        RE::TESGlobal* drawbackMasteryGlobal{ nullptr };
        RE::TESGlobal* momentumModeGlobal{ nullptr };
        RE::TESGlobal* thuumMelee{ nullptr };
        RE::TESGlobal* thuumPower{ nullptr };

        std::atomic<bool> drawbackMastery{ true };
        std::atomic<std::int32_t> momentumMode{ 0 };
        std::atomic<float> pyreHealth{ PYRE_HEALTH_FALLBACK };
        std::atomic<float> thuumCooldown{ THUUM_CUT_FALLBACK };
        std::atomic<float> bloodthirst{ BLOODTHIRST_FALLBACK };

        SwitchView negativesView;
        SwitchView masteryView;
        SwitchView momentumView;
        SwitchView meleeView;
        SwitchView powerView;
    };

    [[nodiscard]] SharedState& State();

    void RunOnGame(std::function<void()> a_fn);
    void Refresh(SwitchView& a_view, float a_value);
    void Post(RE::TESGlobal* a_global, SwitchView& a_view, std::string_view a_name, std::string_view a_iniKey,
              float a_value);

    void AppendPart(std::string& a_out, const std::string& a_part);
    [[nodiscard]] ImVec4 VisualColor(const Hud::ColorRGB& a_rgb, float a_alpha = 1.0f);

    struct SkillGate
    {
        RE::ActorValue skill;
        float level;
    };

    // Any one skill gate or perk is enough
    struct Exit
    {
        std::vector<SkillGate> skills;
        std::vector<const char*> perks;
    };

    struct ExitSet
    {
        Exit halve;
        Exit overcome;
        const char* materialPerk{ nullptr };
        std::optional<SkillGate> materialSkill;
    };

    enum class Accommodation
    {
        kNone,
        kSiphon,       // an Alteration armour spell or a Ward halves it while it holds
        kBoundWeapon,  // a bound weapon in either hand lifts it
        kMettle,       // 3 stacks of Sovngarde's Mettle lift it
        kMettleCombat, // 3 stacks of Sovngarde's Mettle lift it, in combat only
    };

    struct DrawbackSpec
    {
        const char* text;
        ExitSet poe;
        ExitSet adamant;
        std::optional<ExitSet> handToHand;
        ExitSet standalone;
        Accommodation accommodation{ Accommodation::kNone };

        // A bypass the card cannot test yet, shown as plain text
        const char* note{ nullptr };

        bool greenPact{ false };
    };

    struct RaceSpec
    {
        std::string_view raceEditorID;
        std::vector<DrawbackSpec> drawbacks;
    };

    struct CardForms
    {
        std::unordered_map<std::string_view, RE::BGSPerk*> perks;
        std::vector<RE::BGSKeyword*> segmented;
        RE::BGSKeyword* magicArmorSpell{ nullptr };
        RE::BGSKeyword* magicWard{ nullptr };
        RE::BGSKeyword* versatileTrait{ nullptr };
    };

    [[nodiscard]] const std::vector<RaceSpec>& RaceSpecs();
    [[nodiscard]] const ExitSet& SelectExits(const DrawbackSpec& a_spec, bool a_poePatchActive,
                                             bool a_adamantPatchActive, bool a_handToHandPatchActive);
    [[nodiscard]] CardLine BuildDrawbackLine(RE::Actor* a_player, const DrawbackSpec& a_spec,
                                             const CardForms& a_forms, bool a_drawbacksOn, bool a_masteryOn,
                                             bool a_poePatchActive, bool a_adamantPatchActive,
                                             bool a_handToHandPatchActive, bool a_versatileActive);
    [[nodiscard]] std::int32_t ComputeRawDrawbackTier(RE::Actor* a_player, const DrawbackSpec& a_spec,
                                                      const CardForms& a_forms, bool a_drawbacksOn, bool a_masteryOn,
                                                      bool a_poePatchActive, bool a_adamantPatchActive,
                                                      bool a_handToHandPatchActive, bool a_versatileActive);

    void LoadCardForms();
    [[nodiscard]] std::shared_ptr<const Card> LatestCard();
    [[nodiscard]] bool EnsureSwitchSync();
    [[nodiscard]] std::int32_t GetRawDrawbackStage() noexcept;

    void RegisterBloodlinePage();
    void RegisterSettingsPages();
    void RegisterDiagnosticsPage();
}
