#include "PCH.h"
#include "Menu.h"
#include "MenuInternal.h"

#include <algorithm>
#include <functional>
#include <mutex>
#include <string>
#include <string_view>

#include <FUCK_API.h>

#include "FlickCompat.h"
#include "FlickHudKit.h"
#include "Hud.h"
#include "Settings.h"
#include "TargetOverlay.h"

namespace MenuDetail
{
    namespace
    {
        SharedState g_state;

        // Held for the check and the store together, or a click landing between them would be overwritten with the old value
        std::mutex g_switchLock;
    }

    SharedState& State()
    {
        return g_state;
    }

    // Anything that changes the game goes through a game task, never straight from Draw
    void RunOnGame(std::function<void()> a_fn)
    {
        if (const auto* tasks = SKSE::GetTaskInterface()) {
            tasks->AddTask(std::move(a_fn));
        }
    }

    void Refresh(SwitchView& a_view, float a_value)
    {
        std::scoped_lock lock(g_switchLock);
        if (a_view.pending == 0) {
            a_view.shown.store(a_value);
        }
    }

    // The global is the live value, the INI is what the next new game starts from, so a change has to reach both
    void Post(RE::TESGlobal* a_global, SwitchView& a_view, std::string_view a_name, std::string_view a_iniKey,
              float a_value)
    {
        const auto* tasks = SKSE::GetTaskInterface();
        if (!tasks) {
            return;
        }
        {
            std::scoped_lock lock(g_switchLock);
            a_view.shown.store(a_value);
            ++a_view.pending;
        }
        tasks->AddTask([a_global, &a_view, a_name, a_iniKey, a_value]() {
            if (a_global) {
                a_global->value = a_value;
            }
            logger::info("Menu: {} = {}", a_name, a_value);
            Settings::SaveSetting(a_iniKey, a_value);
            std::scoped_lock lock(g_switchLock);
            --a_view.pending;
        });
    }

    void AppendPart(std::string& a_out, const std::string& a_part)
    {
        if (!a_out.empty()) {
            a_out += ", ";
        }
        a_out += a_part;
    }

    ImVec4 VisualColor(const Hud::ColorRGB& a_rgb, float a_alpha)
    {
        return { a_rgb.r, a_rgb.g, a_rgb.b, a_alpha };
    }
}

namespace Menu
{
    bool RacialNegativesEnabled()
    {
        // Default on when the record is missing, so it never silently disarms the mod
        const auto& s = MenuDetail::State();
        return s.racialNegatives ? (s.racialNegatives->value != 0.0f) : true;
    }

    bool DrawbackMasteryEnabled()
    {
        const auto& s = MenuDetail::State();
        return s.drawbackMasteryGlobal ? (s.drawbackMasteryGlobal->value != 0.0f) : s.drawbackMastery.load();
    }

    std::int32_t MomentumMode()
    {
        const auto& s = MenuDetail::State();
        const float raw = s.momentumModeGlobal ? s.momentumModeGlobal->value : static_cast<float>(s.momentumMode.load());
        return std::clamp(static_cast<std::int32_t>(raw + 0.5f), 0, MenuDetail::MOMENTUM_MODE_MAX);
    }

    float PyreHealthThreshold()
    {
        // Stored as a percent for the slider and the console, used as a fraction
        return std::clamp(MenuDetail::State().pyreHealth.load(), 0.0f, 100.0f) * 0.01f;
    }

    float ThuumCutFraction()
    {
        return std::clamp(MenuDetail::State().thuumCooldown.load(), 0.0f,
                          static_cast<float>(MenuDetail::THUUM_CUT_MAX)) *
               0.01f;
    }

    float BloodthirstFraction()
    {
        return std::clamp(MenuDetail::State().bloodthirst.load(), 0.0f, MenuDetail::BLOODTHIRST_MAX) * 0.01f;
    }

    void LoadForms()
    {
        auto& s = MenuDetail::State();

        // Straight from the INI on every load, so an author's edit reaches an existing character
        s.drawbackMastery = Settings::GetSetting("DrawbackMastery", 1.0f) != 0.0f;
        s.momentumMode = std::clamp(static_cast<std::int32_t>(Settings::GetSetting("MomentumMode", MenuDetail::MOMENTUM_MODE_SHIPPED) + 0.5f), 0,
                                    MenuDetail::MOMENTUM_MODE_MAX);
        s.pyreHealth = Settings::GetSetting("PyreHealth", MenuDetail::PYRE_HEALTH_FALLBACK);
        s.thuumCooldown = Settings::GetSetting("ThuumCooldown", MenuDetail::THUUM_CUT_FALLBACK);
        s.bloodthirst = Settings::GetSetting("Bloodthirst", MenuDetail::BLOODTHIRST_FALLBACK);
        logger::info("Menu: from the INI, DrawbackMastery {}, MomentumMode {}, PyreHealth {}, ThuumCooldown {}, Bloodthirst {}.",
                     s.drawbackMastery.load(), s.momentumMode.load(), s.pyreHealth.load(), s.thuumCooldown.load(),
                     s.bloodthirst.load());

        s.thuumMelee = RE::TESForm::LookupByEditorID<RE::TESGlobal>(MenuDetail::GLOBAL_THUUM_MELEE);
        s.thuumPower = RE::TESForm::LookupByEditorID<RE::TESGlobal>(MenuDetail::GLOBAL_THUUM_POWER);
        if (!s.thuumMelee || !s.thuumPower) {
            logger::warn("Menu: {} / {} not found, the Thu'um damage toggles will not work.",
                         MenuDetail::GLOBAL_THUUM_MELEE, MenuDetail::GLOBAL_THUUM_POWER);
        }

        s.drawbackMasteryGlobal = RE::TESForm::LookupByEditorID<RE::TESGlobal>(MenuDetail::GLOBAL_DRAWBACK_MASTERY);
        if (s.drawbackMasteryGlobal) {
            logger::info("Menu: resolved {} -> {:08X}, current value {}", MenuDetail::GLOBAL_DRAWBACK_MASTERY,
                         s.drawbackMasteryGlobal->GetFormID(), s.drawbackMasteryGlobal->value);
        } else {
            logger::warn("Menu: {} not found in {}, the mastery switch lives in the INI only.",
                         MenuDetail::GLOBAL_DRAWBACK_MASTERY, MenuDetail::AB_PLUGIN);
        }

        s.momentumModeGlobal = RE::TESForm::LookupByEditorID<RE::TESGlobal>(MenuDetail::GLOBAL_MOMENTUM_MODE);
        if (s.momentumModeGlobal) {
            logger::info("Menu: resolved {} -> {:08X}, current value {}", MenuDetail::GLOBAL_MOMENTUM_MODE,
                         s.momentumModeGlobal->GetFormID(), s.momentumModeGlobal->value);
        } else {
            logger::warn("Menu: {} not found in {}, the Momentum Mode lives in the INI only and the record gates stay on Mode 0.",
                         MenuDetail::GLOBAL_MOMENTUM_MODE, MenuDetail::AB_PLUGIN);
        }

        s.racialNegatives = RE::TESForm::LookupByEditorID<RE::TESGlobal>(MenuDetail::GLOBAL_RACIAL_NEGATIVES);
        if (s.racialNegatives) {
            logger::info("Menu: resolved {} -> {:08X}, current value {}", MenuDetail::GLOBAL_RACIAL_NEGATIVES,
                         s.racialNegatives->GetFormID(), s.racialNegatives->value);
        } else {
            logger::warn(
                "Menu: {} not found in {}. Run the xEdit toggle script, and check that "
                "powerofthree's Tweaks is installed.",
                MenuDetail::GLOBAL_RACIAL_NEGATIVES, MenuDetail::AB_PLUGIN);
        }

        MenuDetail::LoadCardForms();
    }

    void ApplyDefaults()
    {
        auto& s = MenuDetail::State();
        struct Entry
        {
            RE::TESGlobal* global;
            std::string_view editorID;
            std::string_view iniKey;
        };

        const Entry entries[]{
            // Only the globals saved with the game need setting here, everything else is read from the INI on every load
            { s.racialNegatives, MenuDetail::GLOBAL_RACIAL_NEGATIVES, "RacialDrawbacks" },
            { s.drawbackMasteryGlobal, MenuDetail::GLOBAL_DRAWBACK_MASTERY, "DrawbackMastery" },
            { s.momentumModeGlobal, MenuDetail::GLOBAL_MOMENTUM_MODE, "MomentumMode" },
            { s.thuumMelee, MenuDetail::GLOBAL_THUUM_MELEE, "ThuumMelee" },
            { s.thuumPower, MenuDetail::GLOBAL_THUUM_POWER, "ThuumPower" },
        };

        for (const auto& entry : entries) {
            if (!entry.global) {
                continue;
            }

            // Falling back to the record's own value keeps a partial INI from resetting anything
            const float wanted = Settings::GetSetting(entry.iniKey, entry.global->value);
            if (entry.global->value == wanted) {
                continue;
            }
            logger::info("Menu: {} {} -> {} from the INI", entry.editorID, entry.global->value, wanted);
            entry.global->value = wanted;
        }

        // Record conditions test the raw global, so a hand-typed 1.5 or 7 is snapped to a whole mode the DLL agrees with
        if (s.momentumModeGlobal) {
            const auto mode = static_cast<float>(Menu::MomentumMode());
            if (s.momentumModeGlobal->value != mode) {
                logger::info("Menu: {} {} snapped to {}", MenuDetail::GLOBAL_MOMENTUM_MODE, s.momentumModeGlobal->value, mode);
                s.momentumModeGlobal->value = mode;
            }
        }
    }

    void Register()
    {
        // Connect under our plugin name, then register the pages once, same as ItzIvy05/Show-Player-In-Inventory/src/SettingsUI.cpp:735-741
        if (!FUCK::Connect(SKSE::GetPluginName().data())) {
            logger::info("Menu: FLICK not connected, no menu registered.");
            return;
        }
        FlickCompat::CacheVersion();
        FlickHudKit::CacheVersion();
        logger::info("Menu: FLICK API v{} active (v8 game fonts: {}, v9 themed primitives: {}).",
                     FlickCompat::ApiVersion(), FlickCompat::HasV8(), FlickCompat::HasV9());

        MenuDetail::RegisterBloodlinePage();
        MenuDetail::RegisterSettingsPages();
        logger::info("Menu: registered 4 FLICK pages under Provenance.");

        Hud::Register();
        TargetOverlay::Register();
    }
}
