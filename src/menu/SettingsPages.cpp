#include "PCH.h"
#include "MenuInternal.h"

#include <algorithm>
#include <atomic>
#include <iterator>
#include <string>
#include <string_view>

#include "GreenPact.h"
#include "Hud.h"
#include "Racials.h"
#include "Settings.h"
#include "TargetOverlay.h"
#include "Vfx.h"

namespace MenuDetail
{
    namespace
    {
        int g_orcOverride{ 0 };
        int g_bosmerOverride{ 0 };
        int g_mettleOverride{ 0 };
        int g_histSapOverride{ 0 };
        int g_resonanceOverride{ 0 };
        int g_cinderEdgeOverride{ 0 };
        int g_legionOverride{ 0 };
        int g_lunarOverride{ 0 };
        int g_riposteOverride{ 0 };
        int g_hitLogCount{ 20 };
        int g_animTagLogCount{ 20 };

        // Applies the value while you drag so you see it change, and only writes the INI once you let go
        void SliderSettingLocal(const char* a_label, std::atomic<float>& a_value, std::string_view a_iniKey,
                                float a_min, float a_max, const char* a_format, const char* a_tooltip)
        {
            float value = std::clamp(a_value.load(), a_min, a_max);
            if (FUCK::SliderFloat(a_label, &value, a_min, a_max, a_format)) {
                a_value.store(std::clamp(value, a_min, a_max));
            }
            if (a_tooltip && *a_tooltip) {
                FUCK::SetTooltip(a_tooltip);
            }
            if (FUCK::IsItemDeactivatedAfterEdit()) {
                const float saved = a_value.load();
                logger::info("Menu: {} = {}", a_iniKey, saved);
                Settings::SaveSetting(a_iniKey, saved);
            }
        }

        void SliderSettingInt(const char* a_label, std::atomic<std::int32_t>& a_value, std::string_view a_iniKey,
                              int a_min, int a_max, const char* a_tooltip)
        {
            int value = std::clamp(static_cast<int>(a_value.load()), a_min, a_max);
            if (FUCK::SliderInt(a_label, &value, a_min, a_max, "%d")) {
                a_value.store(std::clamp(value, a_min, a_max));
            }
            if (a_tooltip && *a_tooltip) {
                FUCK::SetTooltip(a_tooltip);
            }
            if (FUCK::IsItemDeactivatedAfterEdit()) {
                const auto saved = a_value.load();
                logger::info("Menu: {} = {}", a_iniKey, saved);
                Settings::SaveSetting(a_iniKey, static_cast<float>(saved));
            }
        }

        // Mod Attack Damage already covers power attacks, so ticking one clears the other
        void ExclusiveCheckbox(const char* a_label, RE::TESGlobal* a_global, SwitchView& a_view,
                               std::string_view a_name, std::string_view a_iniKey, RE::TESGlobal* a_other,
                               SwitchView& a_otherView, std::string_view a_otherName, std::string_view a_otherIniKey,
                               const char* a_tooltip)
        {
            bool on = a_view.shown.load() != 0.0f;
            if (FUCK::Checkbox(a_label, &on)) {
                Post(a_global, a_view, a_name, a_iniKey, on ? 1.0f : 0.0f);
                if (on && a_otherView.shown.load() != 0.0f) {
                    Post(a_other, a_otherView, a_otherName, a_otherIniKey, 0.0f);
                }
            }
            if (a_tooltip && *a_tooltip) {
                FUCK::SetTooltip(a_tooltip);
            }
        }

        [[nodiscard]] std::string GainSectionLabel(const std::string& a_section)
        {
            constexpr std::string_view suffix = "Race";
            if (a_section.size() > suffix.size() && a_section.ends_with(suffix)) {
                return a_section.substr(0, a_section.size() - suffix.size());
            }
            return a_section;
        }

        void GainSlider(const std::string& a_section, const char* a_label, RE::ActorValue a_actorValue,
                        std::int32_t a_current)
        {
            int value = std::clamp(static_cast<int>(a_current), 0, Settings::MAX_GAIN);
            FUCK::SetNextItemWidth(-1.0f);
            if (FUCK::SliderInt(a_label, &value, 0, Settings::MAX_GAIN, "%d")) {
                Settings::SetGain(a_section, a_actorValue, std::clamp(value, 0, Settings::MAX_GAIN));
            }
            if (FUCK::IsItemDeactivatedAfterEdit()) {
                Settings::PersistGain(a_section, a_actorValue);
            }
        }

        class GameplayBalancePage : public FUCK::ITool
        {
        public:
            const char* Name() const override { return "Gameplay & Balance"; }
            const char* Group() const override { return "Provenance"; }

            void Draw() override
            {
                if (!EnsureSwitchSync()) {
                    FUCK::TextDisabledWrapped("%s", "Reading your settings...");
                    return;
                }

                auto& s = State();
                FUCK::SeparatorText("Drawback System");

                if (!s.racialNegatives) {
                    FUCK::TextColoredWrapped(Theme::Current().badInk, "%s",
                                             "Racial Drawbacks setting missing from Provenance.esp.");
                    return;
                }

                bool enabled = s.negativesView.shown.load() != 0.0f;
                if (FUCK::Checkbox("Racial Drawbacks", &enabled)) {
                    Post(s.racialNegatives, s.negativesView, GLOBAL_RACIAL_NEGATIVES, "RacialDrawbacks",
                         enabled ? 1.0f : 0.0f);
                    if (!enabled) {
                        RunOnGame([]() { Racials::ClearBosmerOathPenalty(); });
                    }
                }
                FUCK::SetTooltip(
                    "Every race trades a strength for a weakness: elemental weaknesses, weaker healing,\n"
                    "heavier armour, the Green Pact ban on harvesting, and so on.\n\n"
                    "Toggle this to keep every racial strength and disable the negatives.\n"
                    "Takes effect immediately.");

                bool mastery = s.masteryView.shown.load() != 0.0f;
                if (FUCK::Checkbox("Drawback Mastery Progression", &mastery)) {
                    s.drawbackMastery = mastery;
                    Post(s.drawbackMasteryGlobal, s.masteryView, GLOBAL_DRAWBACK_MASTERY, "DrawbackMastery",
                         mastery ? 1.0f : 0.0f);
                }
                FUCK::SetTooltip(
                    "Lets the skills and perks named for each drawback halve it and then remove it.\n"
                    "The My Bloodline page lists them for your race.\n\n"
                    "Turn off to keep every drawback at full strength.");

                int pactMode = static_cast<int>(GreenPact::CurrentMode());
                const char* pactModes[] = { "Block Harvesting", "Allow with Penalty Spell", "Off" };
                if (FUCK::Combo("Bosmer Green Pact", &pactMode, pactModes, static_cast<int>(std::size(pactModes)))) {
                    const auto mode = static_cast<GreenPact::Mode>(pactMode);
                    GreenPact::SetMode(mode);
                    Settings::SaveSetting("GreenPactMode", static_cast<float>(pactMode));
                    if (mode == GreenPact::Mode::kOff) {
                        RunOnGame([]() { Racials::ClearBosmerOathPenalty(); });
                    }
                    logger::info("Menu: GreenPactMode = {}", pactMode);
                }
                FUCK::SetTooltip(
                    "Controls how the Green Pact treats flora and wood harvesting for Bosmer.\n\n"
                    "Block Harvesting: blocks activation of forbidden plants and trees.\n"
                    "Allow with Penalty Spell: allows harvesting but casts the Green Pact Oath penalty spell.\n"
                    "Off: no harvesting restriction and no forbidden food penalty, the rest of Bosmer stays.");

                FUCK::SeparatorText("Momentum");
                int momentumMode = std::clamp(static_cast<int>(s.momentumView.shown.load() + 0.5f), 0, MOMENTUM_MODE_MAX);
                const char* momentumModes[] = { "Signature Triggers", "Any Weapon", "Any Source" };
                if (FUCK::Combo("Momentum Mode", &momentumMode, momentumModes, static_cast<int>(std::size(momentumModes)))) {
                    momentumMode = std::clamp(momentumMode, 0, MOMENTUM_MODE_MAX);
                    s.momentumMode = momentumMode;
                    Post(s.momentumModeGlobal, s.momentumView, GLOBAL_MOMENTUM_MODE, "MomentumMode",
                         static_cast<float>(momentumMode));
                    RunOnGame([]() { Racials::OnMomentumModeChanged(); });
                }
                FUCK::SetTooltip(
                    "What builds your race's momentum counter and which weapons its bonuses reach.\n\n"
                    "Signature Triggers: each race builds stacks its own way with its signature weapons.\n"
                    "Lunar Rhythm and Shehai bonuses still reach any weapon once earned.\n\n"
                    "Any Weapon: the same race triggers, but every weapon and off-hand counts,\n"
                    "including two-handed, unarmed, bows, crossbows, shields and off-hand spells.\n\n"
                    "Any Source: Any Weapon, plus any hostile hit or offensive spell, staff or shout\n"
                    "builds stacks for every race, at most one gain every quarter second.");
                if (!s.momentumModeGlobal) {
                    FUCK::TextColoredWrapped(Theme::Current().badInk, "%s",
                                             "Momentum Mode setting missing from Provenance.esp, record bonuses stay on Signature Triggers.");
                }

                FUCK::SeparatorText("Dunmer");
                SliderSettingLocal(
                    "Veloth's Pyre", s.pyreHealth, "PyreHealth", 0.0f, static_cast<float>(PYRE_HEALTH_MAX),
                    "%.0f%% health",
                    "Health a Dunmer must drop to from hostile combat damage before Veloth's Pyre erupts once per fight.\n"
                    "Consumes 0 to 3 Cinder-Edge stacks to scale blast radius, shove, 3 to 6s Onryo Dread and terror,\n"
                    "10 to 17.5 Fire/s over 5s, +40% Fire Resistance for 20s, and matching Ash-Brand on a right-hand blade\n"
                    "(any weapon under Any Weapon or Any Source momentum).\n"
                    "Re-arms after 10s continuously out of combat. Set to 0 to disable.");

                FUCK::SeparatorText("Nord");
                SliderSettingLocal("Thu'um Rekindled", s.thuumCooldown, "ThuumCooldown", 0.0f,
                                   static_cast<float>(THUUM_CUT_MAX), "%.0f%% off",
                                   "Share of the remaining shout cooldown a Nord's kill removes, once per shout.\n"
                                   "Set to 0 to disable.");

                ExclusiveCheckbox("Melee & Power Attacks", s.thuumMelee, s.meleeView, GLOBAL_THUUM_MELEE, "ThuumMelee",
                                  s.thuumPower, s.powerView, GLOBAL_THUUM_POWER, "ThuumPower",
                                  "Enables the Thu'um Rekindled bonus for both melee and power attacks.");

                ExclusiveCheckbox("Power Attacks Only", s.thuumPower, s.powerView, GLOBAL_THUUM_POWER, "ThuumPower",
                                  s.thuumMelee, s.meleeView, GLOBAL_THUUM_MELEE, "ThuumMelee",
                                  "Enables the Thu'um Rekindled bonus for power attacks only.\n"
                                  "Turning one of these on turns the other off so the two never multiply.");

                if (!s.thuumMelee || !s.thuumPower) {
                    FUCK::TextColoredWrapped(Theme::Current().badInk, "%s",
                                             "Thu'um Rekindled attack settings missing from Provenance.esp.");
                }

                FUCK::SeparatorText("Redguard");
                auto& shehai = Racials::Shehai();
                SliderSettingInt("Shehai Steps", shehai.hits, "ShehaiHits", 2, 6,
                                 "Strikes or combat dodges in Redguard stance that awaken the Shehai.\n"
                                 "Signature Triggers needs a one-handed sword stance and blade strikes; Any Weapon and Any Source take any loadout.");

                SliderSettingLocal("Shehai Window", shehai.window, "ShehaiWindow", 1.0f, 10.0f, "%.1f s",
                                   "How long you have between steps before the combo count resets.");

                SliderSettingLocal("Shehai Strike Gap", shehai.gap, "ShehaiGap", 0.0f, 1.0f, "%.2f s",
                                   "Shortest gap between two blows that both count, so a single dual-wield swing does not count twice.");

                FUCK::SeparatorText("Orsimer");
                SliderSettingLocal(
                    "Bloodthirst", s.bloodthirst, "Bloodthirst", 0.0f, BLOODTHIRST_MAX, "%.1f%% a hit",
                    "Health an Orsimer's melee hit returns at six Oath-Forged stacks.\n"
                    "With Precision installed this scales off blow damage (capped at 1.25x max-health share); without it, a share of max health.\n"
                    "Set to 0 to disable.");

                if (Racials::PrecisionDriving()) {
                    FUCK::TextDisabledWrapped(
                        "Precision: Active (returns %.0f%% of hit damage at six stacks, capped at 1.25x max-health share).",
                        Racials::BloodthirstDamageShare() * 100.0f);
                } else {
                    FUCK::TextDisabledWrapped(
                        "%s", "Precision: Not detected (returns a share of max health instead).");
                }

                FUCK::SeparatorText("HUD");
                bool counterHud = Hud::Enabled();
                if (FUCK::Checkbox("Racial Counter", &counterHud)) {
                    Hud::SetEnabled(counterHud);
                }
                FUCK::SetTooltip(
                    "Shows your race's counter above the health bar with a per-race emblem, segments and timer bar.\n"
                    "It shows in combat and while stacks or buffs remain, then fades out.\n\n"
                    "Drag or resize it while this menu is open.");

                FUCK::BeginDisabled(!counterHud);

                int hudStyle = static_cast<int>(Hud::CurrentStyle());
                const char* hudStyles[] = { "Angled Bar", "Runic Diamonds", "Minimal Pips" };
                if (FUCK::Combo("Counter Style", &hudStyle, hudStyles, static_cast<int>(std::size(hudStyles)))) {
                    Hud::SetStyle(static_cast<Hud::Style>(hudStyle));
                }
                FUCK::SetTooltip("Changes how each stack segment is drawn on the HUD widget.");

                int hudBackdrop = static_cast<int>(Hud::CurrentBackdrop());
                const char* hudBackdrops[] = { "Off", "Glass Plate", "Soft Vignette" };
                if (FUCK::Combo("Backdrop", &hudBackdrop, hudBackdrops, static_cast<int>(std::size(hudBackdrops)))) {
                    Hud::SetBackdrop(static_cast<Hud::Backdrop>(hudBackdrop));
                }
                FUCK::SetTooltip(
                    "Off: floating elements only.\n"
                    "Glass Plate: crisp dark translucent card with border.\n"
                    "Soft Vignette: subtle feathered dark shadow behind the counter, like subtitle shading.");

                bool showEmblem = Hud::ShowEmblem();
                if (FUCK::Checkbox("Race Emblem", &showEmblem)) {
                    Hud::SetShowEmblem(showEmblem);
                }
                FUCK::SetTooltip("Shows the per-race diamond emblem beside the HUD counter.");

                bool decayBar = Hud::DecayBar();
                if (FUCK::Checkbox("Decay & Buff Timer Bar", &decayBar)) {
                    Hud::SetDecayBar(decayBar);
                }
                FUCK::SetTooltip(
                    "Draws a thin timer bar underneath the segments that drains as stacks cool down or a crisis buff expires.");

                bool showLabel = Hud::ShowLabel();
                if (FUCK::Checkbox("Counter Label & Readout", &showLabel)) {
                    Hud::SetShowLabel(showLabel);
                }
                FUCK::SetTooltip(
                    "Shows the signature ability name and numeric stack readout in Arcane Nine lettering above the segments.");

                bool alwaysShow = Hud::AlwaysShow();
                if (FUCK::Checkbox("Always Show", &alwaysShow)) {
                    Hud::SetAlwaysShow(alwaysShow);
                }
                FUCK::SetTooltip("Keeps the HUD counter visible out of combat at zero stacks instead of fading out.");

                FUCK::EndDisabled();

                FUCK::Spacing();
                bool targetIndicators = TargetOverlay::Enabled();
                if (FUCK::Checkbox("Target Debuff Indicators", &targetIndicators)) {
                    TargetOverlay::SetEnabled(targetIndicators);
                }
                FUCK::SetTooltip(
                    "Shows a compact world-space crest with a perimeter timer on enemies carrying your racial debuffs\n"
                    "(Mark of the Horn, Ash-Brand, Onryo Dread, Counter-Seal Silence, Corrosive Venom, Shattered Guard, and Bleeding).");

                FUCK::BeginDisabled(!targetIndicators);

                int indPlacement = static_cast<int>(TargetOverlay::CurrentPlacement());
                const char* indPlacements[] = { "Auto", "Beside Bar (Right)", "Above Head", "On Torso" };
                if (FUCK::Combo("Indicator Position", &indPlacement, indPlacements,
                                static_cast<int>(std::size(indPlacements)))) {
                    TargetOverlay::SetPlacement(static_cast<TargetOverlay::Placement>(indPlacement));
                }
                FUCK::SetTooltip(
                    "Auto: places the crest to the right of TrueHUD's health bar (clear of names and Floating Subtitles), "
                    "or above the head when TrueHUD is absent.\n"
                    "Beside Bar (Right): locks to the right side of the floating health bar.\n"
                    "Above Head: centered above the target's head.\n"
                    "On Torso: centered on the target's chest.");

                float indScale = TargetOverlay::Scale();
                if (FUCK::SliderFloat("Indicator Scale", &indScale, TargetOverlay::MIN_SCALE, TargetOverlay::MAX_SCALE,
                                      "%.2fx")) {
                    TargetOverlay::SetScale(indScale, false);
                }
                FUCK::SetTooltip("Scales the target debuff crest.");
                if (FUCK::IsItemDeactivatedAfterEdit()) {
                    TargetOverlay::SetScale(TargetOverlay::Scale(), true);
                }

                float indOffX = TargetOverlay::OffsetX();
                if (FUCK::SliderFloat("Indicator Offset X", &indOffX, TargetOverlay::MIN_OFFSET_X,
                                      TargetOverlay::MAX_OFFSET_X, "%.0f px")) {
                    TargetOverlay::SetOffsetX(indOffX, false);
                }
                FUCK::SetTooltip(
                    "Horizontal screen-space nudge scaled with target distance so the crest aligns cleanly with custom health bar widths.");
                if (FUCK::IsItemDeactivatedAfterEdit()) {
                    TargetOverlay::SetOffsetX(TargetOverlay::OffsetX(), true);
                }

                float indOffY = TargetOverlay::OffsetY();
                if (FUCK::SliderFloat("Indicator Offset Y", &indOffY, TargetOverlay::MIN_OFFSET_Y,
                                      TargetOverlay::MAX_OFFSET_Y, "%.0f px")) {
                    TargetOverlay::SetOffsetY(indOffY, false);
                }
                FUCK::SetTooltip(
                    "Vertical screen-space nudge scaled with target distance (negative moves up, positive moves down).");
                if (FUCK::IsItemDeactivatedAfterEdit()) {
                    TargetOverlay::SetOffsetY(TargetOverlay::OffsetY(), true);
                }

                FUCK::EndDisabled();

                FUCK::Spacing();
                FUCK::SeparatorText("Combat Visuals & Audio");

                int vfxMode = static_cast<int>(Vfx::CurrentMode());
                const char* vfxModes[] = { "Off", "Minimal", "Standard" };
                if (FUCK::Combo("Combat Visuals", &vfxMode, vfxModes, static_cast<int>(std::size(vfxModes)))) {
                    Vfx::SetMode(static_cast<Vfx::Mode>(vfxMode));
                }
                FUCK::SetTooltip(
                    "Controls 3D bursts and shader rims for racial payoffs.\n"
                    "Off: disables all Provenance combat visuals and audio cues.\n"
                    "Minimal: major payoffs and crises only (Onryo Dread, Artery Rend, Veloth's Pyre, Riposte, Counter-Seal, Convergence, Venom, Bloodthirst, Shehai, Nord and Hist crises).\n"
                    "Standard: all combat cues including Ticking Bleeding, Mark of the Horn, Pact Shot, Pounces, Thu'um Rekindled, and Ash-Brand.");

                const bool vfxDisabled = vfxMode == static_cast<int>(Vfx::Mode::kOff);
                FUCK::BeginDisabled(vfxDisabled);

                bool vfxAudio = Vfx::AudioEnabled();
                if (FUCK::Checkbox("Combat Visuals Audio", &vfxAudio)) {
                    Vfx::SetAudioEnabled(vfxAudio);
                }
                FUCK::SetTooltip("Plays spatialized impact and activation sounds alongside combat visual cues.");

                FUCK::BeginDisabled(!vfxAudio);
                float vfxVol = Vfx::AudioVolume();
                if (FUCK::SliderFloat("Combat Visuals Volume", &vfxVol, Vfx::MIN_AUDIO_VOLUME, Vfx::MAX_AUDIO_VOLUME,
                                      "%.2fx")) {
                    Vfx::SetAudioVolume(vfxVol, false);
                }
                FUCK::SetTooltip("Scales the volume of Provenance combat cue sounds.");
                if (FUCK::IsItemDeactivatedAfterEdit()) {
                    Vfx::SetAudioVolume(Vfx::AudioVolume(), true);
                }
                FUCK::EndDisabled();

                FUCK::EndDisabled();

                FUCK::Spacing();
                if (FUCK::Button("Reset to Defaults")) {
                    Hud::ResetDefaults();
                    TargetOverlay::ResetDefaults();
                    Vfx::ResetDefaults();

                    Post(s.racialNegatives, s.negativesView, GLOBAL_RACIAL_NEGATIVES, "RacialDrawbacks", 1.0f);
                    s.drawbackMastery = true;
                    Post(s.drawbackMasteryGlobal, s.masteryView, GLOBAL_DRAWBACK_MASTERY, "DrawbackMastery", 1.0f);
                    s.momentumMode = static_cast<std::int32_t>(MOMENTUM_MODE_SHIPPED);
                    Post(s.momentumModeGlobal, s.momentumView, GLOBAL_MOMENTUM_MODE, "MomentumMode", MOMENTUM_MODE_SHIPPED);
                    RunOnGame([]() { Racials::OnMomentumModeChanged(); });
                    GreenPact::SetMode(GreenPact::Mode::kBlock);
                    Settings::SaveSetting("GreenPactMode", 0.0f);

                    s.pyreHealth = PYRE_HEALTH_SHIPPED;
                    Settings::SaveSetting("PyreHealth", PYRE_HEALTH_SHIPPED);

                    s.thuumCooldown = THUUM_CUT_FALLBACK;
                    Settings::SaveSetting("ThuumCooldown", THUUM_CUT_FALLBACK);

                    Post(s.thuumMelee, s.meleeView, GLOBAL_THUUM_MELEE, "ThuumMelee", THUUM_MELEE_SHIPPED);
                    Post(s.thuumPower, s.powerView, GLOBAL_THUUM_POWER, "ThuumPower", THUUM_POWER_SHIPPED);

                    s.bloodthirst = BLOODTHIRST_FALLBACK;
                    Settings::SaveSetting("Bloodthirst", BLOODTHIRST_FALLBACK);

                    auto& sh = Racials::Shehai();
                    sh.hits = SHEHAI_HITS_FALLBACK;
                    sh.window = SHEHAI_WINDOW_FALLBACK;
                    sh.gap = SHEHAI_GAP_FALLBACK;
                    Settings::SaveSetting("ShehaiHits", static_cast<float>(SHEHAI_HITS_FALLBACK));
                    Settings::SaveSetting("ShehaiWindow", SHEHAI_WINDOW_FALLBACK);
                    Settings::SaveSetting("ShehaiGap", SHEHAI_GAP_FALLBACK);
                }
            }
        };

        class LevelUpAttributesPage : public FUCK::ITool
        {
        public:
            const char* Name() const override { return "Level-Up Attributes"; }
            const char* Group() const override { return "Provenance"; }

            void Draw() override
            {
                const auto& theme = Theme::Current();
                const auto sections = Settings::GainSections();
                if (sections.empty()) {
                    FUCK::TextColoredWrapped(theme.badInk, "%s", "No attribute sections found in Provenance.ini.");
                    return;
                }

                FUCK::TextDisabledWrapped(
                    "%s", "Points gained when you pick that attribute on leveling up (standard total: 30 pts).");
                FUCK::TextDisabledWrapped("%s", "Default applies to any unlisted or custom race.");
                FUCK::Spacing();

                if (!FUCK::BeginTable("levelup", 5, FUCK::TableFlags::kSizingStretchSame)) {
                    return;
                }

                FUCK::TableSetupColumn("Race", FUCK::TableColumnFlags::kWidthFixed);
                FUCK::TableSetupColumn("Health", FUCK::TableColumnFlags::kWidthStretch, 1.0f);
                FUCK::TableSetupColumn("Magicka", FUCK::TableColumnFlags::kWidthStretch, 1.0f);
                FUCK::TableSetupColumn("Stamina", FUCK::TableColumnFlags::kWidthStretch, 1.0f);
                FUCK::TableSetupColumn("Total", FUCK::TableColumnFlags::kWidthFixed);
                FUCK::TableHeadersRow();

                for (const auto& section : sections) {
                    const auto gains = Settings::GetGainsForSection(section);
                    const std::int32_t total = gains.health + gains.magicka + gains.stamina;

                    FUCK::PushID(section.c_str());
                    FUCK::TableNextRow();

                    FUCK::TableNextColumn();
                    FUCK::Text("%s", GainSectionLabel(section).c_str());

                    FUCK::TableNextColumn();
                    GainSlider(section, "##health", RE::ActorValue::kHealth, gains.health);

                    FUCK::TableNextColumn();
                    GainSlider(section, "##magicka", RE::ActorValue::kMagicka, gains.magicka);

                    FUCK::TableNextColumn();
                    GainSlider(section, "##stamina", RE::ActorValue::kStamina, gains.stamina);

                    FUCK::TableNextColumn();
                    FUCK::TextColored(total == Settings::STANDARD_TOTAL ? theme.goodInk : theme.warnInk,
                                      "Total: %d pts", total);

                    FUCK::PopID();
                }

                FUCK::EndTable();

                FUCK::Spacing();
                if (FUCK::Button("Reset All to Defaults")) {
                    Settings::ResetGainsToDefaults();
                }
                FUCK::TextDisabledWrapped("%s", "Changes save automatically and apply on your next level up.");
            }
        };

        class DiagnosticsPage : public FUCK::ITool
        {
        public:
            const char* Name() const override { return "Diagnostics"; }
            const char* Group() const override { return "Provenance"; }

            void Draw() override
            {
                const auto card = LatestCard();
                if (!card) {
                    FUCK::TextDisabledWrapped("%s", "Reading game state...");
                    return;
                }
                const auto& snap = card->snap;

                const auto& theme = Theme::Current();
                if (FUCK::CollapsingHeader("Crosshair (Green Pact Inspector)", ImGuiTreeNodeFlags_DefaultOpen)) {
                    FUCK::TextUnformatted(card->crosshair.c_str());
                }

                if (FUCK::CollapsingHeader("Shouts (Recovery Inspector)", ImGuiTreeNodeFlags_DefaultOpen)) {
                    if (!snap.voiceBlockFound) {
                        FUCK::TextColoredWrapped(theme.badInk, "%s", "No high process on the player yet.");
                    } else {
                        FUCK::Text("Recovery   %.2f s (record %.2f s)", snap.voiceRecovery, snap.shoutWordRecovery);
                        FUCK::Text("Shout      %s (word %d)", snap.shoutName.c_str(), snap.shoutWord);
                        FUCK::Text("State      %d", snap.voiceState);
                        FUCK::Text("Elapsed    %.2f s", snap.voiceElapsed);
                        FUCK::TextDisabledWrapped("%s", "Shout and word clear before recovery reaches zero.");
                    }
                }

                if (FUCK::CollapsingHeader("Stack Override Testers", ImGuiTreeNodeFlags_DefaultOpen)) {
                    if (!snap.avgReady) {
                        FUCK::TextColoredWrapped(theme.badInk, "%s", "Actor Value Generator missing; counters are inert.");
                    } else {
                        FUCK::Text("Oath-Forged      %d of 6", snap.orcStacks);
                        FUCK::Text("Green Pact Oath  %d of 4", snap.bosmerStacks);

                        FUCK::SliderInt("Oath-Forged Override", &g_orcOverride, 0, 6);
                        if (FUCK::Button("Apply Oath-Forged")) {
                            RunOnGame([value = g_orcOverride]() { Racials::DebugSetOrcStacks(value); });
                        }

                        FUCK::SliderInt("Green Pact Oath Override", &g_bosmerOverride, 0, 4);
                        if (FUCK::Button("Apply Green Pact Oath")) {
                            RunOnGame([value = g_bosmerOverride]() { Racials::DebugSetBosmerStacks(value); });
                        }

                        FUCK::Text("Sovngarde's Mettle  %d of 5", snap.mettleStacks);
                        FUCK::SliderInt("Sovngarde's Mettle Override", &g_mettleOverride, 0, 5);
                        if (FUCK::Button("Apply Sovngarde's Mettle")) {
                            RunOnGame([value = g_mettleOverride]() { Racials::DebugSetMettleStacks(value); });
                        }

                        FUCK::Text("Hist-Sap Surge      %d of 4", snap.histSapStacks);
                        FUCK::SliderInt("Hist-Sap Surge Override", &g_histSapOverride, 0, 4);
                        if (FUCK::Button("Apply Hist-Sap Surge")) {
                            RunOnGame([value = g_histSapOverride]() { Racials::DebugSetHistSapStacks(value); });
                        }

                        FUCK::Text("Aetherial Resonance %d of 5", snap.resonanceStacks);
                        FUCK::SliderInt("Aetherial Resonance Override", &g_resonanceOverride, 0, 5);
                        if (FUCK::Button("Apply Aetherial Resonance")) {
                            RunOnGame([value = g_resonanceOverride]() { Racials::DebugSetResonanceStacks(value); });
                        }

                        FUCK::Text("Cinder-Edge         %d of 3", snap.cinderEdgeStacks);
                        FUCK::SliderInt("Cinder-Edge Override", &g_cinderEdgeOverride, 0, 3);
                        if (FUCK::Button("Apply Cinder-Edge")) {
                            RunOnGame([value = g_cinderEdgeOverride]() { Racials::DebugSetCinderEdgeStacks(value); });
                        }

                        FUCK::Text("Legion Discipline   %d of 5", snap.legionStacks);
                        FUCK::SliderInt("Legion Discipline Override", &g_legionOverride, 0, 5);
                        if (FUCK::Button("Apply Legion Discipline")) {
                            RunOnGame([value = g_legionOverride]() { Racials::DebugSetLegionStacks(value); });
                        }

                        FUCK::Text("Lunar Rhythm        %d of 5", snap.lunarRhythmStacks);
                        FUCK::SliderInt("Lunar Rhythm Override", &g_lunarOverride, 0, 5);
                        if (FUCK::Button("Apply Lunar Rhythm")) {
                            RunOnGame([value = g_lunarOverride]() { Racials::DebugSetLunarRhythmStacks(value); });
                        }

                        FUCK::Text("Direnni Riposte     %d of 3", snap.riposteStacks);
                        FUCK::SliderInt("Direnni Riposte Override", &g_riposteOverride, 0, 3);
                        if (FUCK::Button("Apply Direnni Riposte")) {
                            RunOnGame([value = g_riposteOverride]() { Racials::DebugSetRiposteStacks(value); });
                        }
                    }
                }

                if (FUCK::CollapsingHeader("Logging", ImGuiTreeNodeFlags_DefaultOpen)) {
                    const auto level = spdlog::get_level();
                    const auto levelButton = [&](const char* a_label, spdlog::level::level_enum a_level) {
                        if (level == a_level) {
                            FUCK::TextColored(theme.goodInk, "[%s]", a_label);
                        } else if (FUCK::Button(a_label)) {
                            spdlog::set_level(a_level);
                            spdlog::flush_on(a_level);
                            logger::info("Log level set to {}.", a_label);
                        }
                    };

                    FUCK::Text("%s", "Log Level:");
                    FUCK::SameLine();
                    levelButton("Info", spdlog::level::info);
                    FUCK::SameLine();
                    levelButton("Debug", spdlog::level::debug);
                    FUCK::SameLine();
                    levelButton("Trace", spdlog::level::trace);
                    FUCK::TextDisabledWrapped("%s", "Debug logs every stack change, hit classification, and combat exit.");

                    FUCK::SeparatorText("Hit Log");
                    FUCK::SliderInt("Hits to Log", &g_hitLogCount, 1, 100);
                    if (FUCK::Button(snap.hitLogRemaining > 0 ? "Stop Hit Log" : "Start Hit Log")) {
                        RunOnGame([value = snap.hitLogRemaining > 0 ? 0 : g_hitLogCount]() {
                            Racials::StartHitLog(value);
                        });
                    }
                    if (snap.hitLogRemaining > 0) {
                        FUCK::SameLine();
                        FUCK::TextColored(theme.goodInk, "%d remaining", snap.hitLogRemaining);
                    }

                    FUCK::SeparatorText("Dodge Tag Log");
                    FUCK::SliderInt("Tags to Log", &g_animTagLogCount, 1, 100);
                    if (FUCK::Button(snap.animTagLogRemaining > 0 ? "Stop Dodge Tag Log" : "Start Dodge Tag Log")) {
                        RunOnGame([value = snap.animTagLogRemaining > 0 ? 0 : g_animTagLogCount]() {
                            Racials::StartAnimTagLog(value);
                        });
                    }
                    if (snap.animTagLogRemaining > 0) {
                        FUCK::SameLine();
                        FUCK::TextColored(theme.goodInk, "%d remaining", snap.animTagLogRemaining);
                    }
                }
            }
        };

        GameplayBalancePage g_gameplayBalancePage;
        LevelUpAttributesPage g_levelUpAttributesPage;
        DiagnosticsPage g_diagnosticsPage;
    }

    void RegisterSettingsPages()
    {
        FUCK::RegisterTool(&g_gameplayBalancePage);
        FUCK::RegisterTool(&g_levelUpAttributesPage);
        FUCK::RegisterTool(&g_diagnosticsPage);
    }
}
