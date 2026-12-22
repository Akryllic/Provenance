#include "PCH.h"
#include "GreenPact.h"
#include "GreenPactInternal.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <format>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

#include "Menu.h"
#include "Notify.h"
#include "RacialsInternal.h"
#include "Vfx.h"

namespace
{
    namespace GP = GreenPact::Internal;
    namespace Hub = Racials::Internal;

    constexpr std::size_t MAX_LEDGER_ENTRIES = 10;
    constexpr float ZEROED_FOOD_TOAST_COOLDOWN = 4.0f;
    constexpr float INTRO_CLEAR_DELAY = 2.0f;
    constexpr float MAX_INTRO_DELTA = 0.25f;

    constexpr std::array<std::string_view, 9> INTRO_BLOCKING_MENUS = {
        RE::RaceSexMenu::MENU_NAME,
        RE::MessageBoxMenu::MENU_NAME,
        RE::LoadingMenu::MENU_NAME,
        RE::FaderMenu::MENU_NAME,
        RE::MainMenu::MENU_NAME,
        RE::Console::MENU_NAME,
        RE::TweenMenu::MENU_NAME,
        RE::InventoryMenu::MENU_NAME,
        RE::DialogueMenu::MENU_NAME,
    };

    constexpr const char* INTRO_MESSAGE_TEXT =
        "The Green Pact\n\n"
        "As a Bosmer, you are bound by Y'ffre's oath. Living flora, trees, and woodcutting stations are locked "
        "in default Block Harvesting mode so accidental clicks will not break your oath.\n\n"
        "Meat, fish, shellfish, eggs, cheese, alcohol, and potions are permitted. Eating forbidden plant food "
        "breaks the Green Pact for 90 minutes, causing all food to grant zero benefit until penance ends.\n\n"
        "Tenets of the Green Pact has been added to your Books. Open FLICK -> Provenance -> My Bloodline to "
        "view your live Green Pact Ledger and Recent Diet Log.";

    struct RawEntry
    {
        RE::FormID formID{ 0 };
        std::string itemName;
        GreenPact::LogOutcome outcome{ GreenPact::LogOutcome::kNourished };
        std::uint32_t repeatCount{ 1 };
        std::chrono::steady_clock::time_point timestamp{};
    };

    std::mutex g_ledgerLock;
    std::vector<RawEntry> g_entries;
    std::string g_activeCause;
    bool g_oathBrokenTracked{ false };
    std::chrono::steady_clock::time_point g_lastZeroedToast{};

    // Armed only when RaceSex Menu closes on a fresh Bosmer; disarmed permanently once delivered so idle frames do one relaxed load
    std::atomic<bool> g_pendingBosmerIntro{ false };
    std::atomic<bool> g_cachedOathActive{ false };
    float g_introClearSeconds{ 0.0f };

    [[nodiscard]] std::string CleanLabel(std::string_view a_name, const char* a_fallback)
    {
        if (!a_name.empty()) {
            return std::string(a_name);
        }
        return a_fallback ? std::string(a_fallback) : std::string("Unknown");
    }

    void PushEntryLocked(RE::FormID a_formID, std::string_view a_name, GreenPact::LogOutcome a_outcome)
    {
        const auto now = std::chrono::steady_clock::now();
        if (!g_entries.empty() && g_entries.front().formID == a_formID && g_entries.front().outcome == a_outcome) {
            ++g_entries.front().repeatCount;
            g_entries.front().timestamp = now;
            if (!a_name.empty()) {
                g_entries.front().itemName = std::string(a_name);
            }
            return;
        }

        RawEntry entry;
        entry.formID = a_formID;
        entry.itemName = CleanLabel(a_name, "Unknown");
        entry.outcome = a_outcome;
        entry.repeatCount = 1;
        entry.timestamp = now;
        g_entries.insert(g_entries.begin(), std::move(entry));
        if (g_entries.size() > MAX_LEDGER_ENTRIES) {
            g_entries.resize(MAX_LEDGER_ENTRIES);
        }
    }

    [[nodiscard]] bool HasBookInInventory(RE::Actor* a_player, RE::TESObjectBOOK* a_book)
    {
        if (!a_player || !a_book) {
            return false;
        }
        const auto counts = a_player->GetInventoryCounts([a_book](RE::TESBoundObject& a_obj) {
            return &a_obj == a_book;
        });
        const auto it = counts.find(a_book);
        return it != counts.end() && it->second > 0;
    }

    void GrantIntroBookIfMissing(RE::Actor* a_player)
    {
        auto* book = GP::IntroBook();
        if (!a_player || !book) {
            return;
        }
        if (HasBookInInventory(a_player, book)) {
            return;
        }
        a_player->AddObjectToContainer(book, nullptr, 1, nullptr);
        logger::info("Green Pact: added Tenets of the Green Pact ({:08X}) to player inventory.", book->GetFormID());
    }

    [[nodiscard]] bool AnyBlockingIntroMenuOpen(RE::UI* a_ui)
    {
        if (!a_ui) {
            return true;
        }
        if (a_ui->GameIsPaused() || a_ui->IsModalMenuOpen() || a_ui->IsApplicationMenuOpen()) {
            return true;
        }
        for (const auto menuName : INTRO_BLOCKING_MENUS) {
            if (a_ui->IsMenuOpen(menuName)) {
                return true;
            }
        }
        return false;
    }
}

namespace GreenPact::Internal
{
    bool IsBosmerRace(RE::Actor* a_actor)
    {
        auto* race = a_actor ? a_actor->GetRace() : nullptr;
        const char* edid = race ? race->GetFormEditorID() : nullptr;
        if (!edid) {
            return false;
        }
        const std::string_view id{ edid };
        return id == "WoodElfRace" || id == "WoodElfRaceVampire";
    }
}

namespace GreenPact
{
    void OnPreLoadGame()
    {
        g_pendingBosmerIntro.store(false, std::memory_order_release);
        g_introClearSeconds = 0.0f;
        std::scoped_lock lock(g_ledgerLock);
        g_entries.clear();
        g_activeCause.clear();
        g_oathBrokenTracked = false;
        g_lastZeroedToast = {};
    }

    void OnPostLoadExistingSave()
    {
        g_pendingBosmerIntro.store(false, std::memory_order_release);
        g_introClearSeconds = 0.0f;

        auto* player = RE::PlayerCharacter::GetSingleton();
        if (!player) {
            return;
        }

        auto* penaltySpell = GP::PenaltySpell();
        if (penaltySpell && Hub::HasActiveEffectFrom(player, penaltySpell)) {
            std::scoped_lock lock(g_ledgerLock);
            g_oathBrokenTracked = true;
            if (g_activeCause.empty()) {
                g_activeCause = "Active from saved game";
            }
        }

        if (!GP::IsBosmerRace(player)) {
            return;
        }

        auto* shown = GP::IntroShownGlobal();
        if (shown && shown->value == 0.0f) {
            shown->value = 1.0f;
            GrantIntroBookIfMissing(player);
            logger::info("Green Pact: marked intro shown on existing Bosmer save without modal popup.");
        }
    }

    void RecordViolation(RE::Actor* a_actor, RE::FormID a_formID, std::string_view a_sourceName, bool a_consumed)
    {
        if (!a_actor || !a_actor->IsPlayerRef()) {
            return;
        }

        const std::string label = CleanLabel(a_sourceName, a_consumed ? "Forbidden Food" : "Forbidden Flora");
        const std::string cause = std::format("{} {}", a_consumed ? "Consumed" : "Harvested", label);

        {
            std::scoped_lock lock(g_ledgerLock);
            g_activeCause = cause;
            g_oathBrokenTracked = true;
            PushEntryLocked(a_formID, label, LogOutcome::kBrokeOath);
        }

        Vfx::PlayBosmerOathBroken(a_actor);
        const std::string toast =
            std::format("Green Pact Broken ({}): Food grants no benefit for 90 minutes.", label);
        Notify::Show(toast.c_str());
        logger::info("Green Pact: oath broken ({}).", cause);
    }

    void RecordAllowedFood(RE::Actor* a_player, const RE::AlchemyItem* a_food)
    {
        if (!a_player || !a_player->IsPlayerRef() || !a_food) {
            return;
        }

        const char* rawName = a_food->GetName();
        const std::string label = CleanLabel(rawName ? rawName : "", "Food");
        const auto* penaltySpell = GP::PenaltySpell();
        const auto timing =
            penaltySpell ? Hub::ActiveEffectTiming(a_player, const_cast<RE::SpellItem*>(penaltySpell))
                         : Hub::EffectTiming{};

        if (timing.remaining > 0.0f) {
            bool shouldToast = false;
            const auto now = std::chrono::steady_clock::now();
            {
                std::scoped_lock lock(g_ledgerLock);
                g_oathBrokenTracked = true;
                if (g_activeCause.empty()) {
                    g_activeCause = "Active from saved game";
                }
                PushEntryLocked(a_food->GetFormID(), label, LogOutcome::kZeroedFood);
                const float elapsed = std::chrono::duration<float>(now - g_lastZeroedToast).count();
                if (g_lastZeroedToast.time_since_epoch().count() == 0 || elapsed >= ZEROED_FOOD_TOAST_COOLDOWN) {
                    g_lastZeroedToast = now;
                    shouldToast = true;
                }
            }
            if (shouldToast) {
                const int mins = std::max(1, static_cast<int>(std::ceil(timing.remaining / 60.0f)));
                const std::string toast = std::format(
                    "Green Pact Broken: {} grants no nourishment ({}m remaining).", label, mins);
                Notify::Show(toast.c_str());
            }
            logger::debug("Green Pact: {} zeroed while oath broken ({:.0f}s remaining).", label, timing.remaining);
            return;
        }

        std::scoped_lock lock(g_ledgerLock);
        PushEntryLocked(a_food->GetFormID(), label, LogOutcome::kNourished);
        logger::debug("Green Pact: nourished by {}.", label);
    }

    void RecordBlockedHarvest(RE::FormID a_formID, std::string_view a_sourceName)
    {
        const std::string label = CleanLabel(a_sourceName, "Forbidden Flora");
        std::scoped_lock lock(g_ledgerLock);
        PushEntryLocked(a_formID, label, LogOutcome::kBlockedHarvest);
    }

    void OnOathPenaltyCleared() noexcept
    {
        std::scoped_lock lock(g_ledgerLock);
        g_oathBrokenTracked = false;
        g_activeCause.clear();
    }

    void OnPlayerActiveEffectsChanged(RE::Actor* a_player)
    {
        auto* penaltySpell = GP::PenaltySpell();
        if (!a_player || !penaltySpell) {
            return;
        }

        const bool activeNow = Hub::HasActiveEffectFrom(a_player, penaltySpell);
        bool expiredNaturally = false;
        {
            std::scoped_lock lock(g_ledgerLock);
            if (g_oathBrokenTracked && !activeNow) {
                g_oathBrokenTracked = false;
                g_activeCause.clear();
                expiredNaturally = true;
            } else if (!g_oathBrokenTracked && activeNow) {
                g_oathBrokenTracked = true;
                if (g_activeCause.empty()) {
                    g_activeCause = "Active from saved game";
                }
            }
        }

        if (expiredNaturally && Menu::RacialNegativesEnabled() && CurrentMode() != Mode::kOff &&
            GP::GetOathBoundActor(a_player) != nullptr) {
            Notify::Show("Your Green Pact penance has ended.");
            logger::info("Green Pact: penance expired naturally.");
        }
    }

    void OnRaceSexMenuClosed()
    {
        auto* player = RE::PlayerCharacter::GetSingleton();
        auto* shown = GP::IntroShownGlobal();
        if (!player || !shown || shown->value != 0.0f) {
            return;
        }
        if (!GP::IsBosmerRace(player)) {
            return;
        }
        g_introClearSeconds = 0.0f;
        g_pendingBosmerIntro.store(true, std::memory_order_release);
        logger::info("Green Pact: armed post-chargen intro for Bosmer character.");
    }

    bool HasPendingIntro() noexcept
    {
        return g_pendingBosmerIntro.load(std::memory_order_relaxed);
    }

    void TickIntro(float a_delta, RE::Actor* a_player)
    {
        if (!g_pendingBosmerIntro.load(std::memory_order_acquire)) {
            return;
        }
        if (!a_player || !a_player->Is3DLoaded()) {
            g_introClearSeconds = 0.0f;
            return;
        }
        if (AnyBlockingIntroMenuOpen(RE::UI::GetSingleton())) {
            g_introClearSeconds = 0.0f;
            return;
        }

        g_introClearSeconds += std::clamp(a_delta, 0.0f, MAX_INTRO_DELTA);
        if (g_introClearSeconds < INTRO_CLEAR_DELAY) {
            return;
        }

        // Disarm permanently before invoking UI so subsequent Main::Update frames short-circuit on one atomic load
        g_pendingBosmerIntro.store(false, std::memory_order_release);
        g_introClearSeconds = 0.0f;

        auto* shown = GP::IntroShownGlobal();
        if (!shown || shown->value != 0.0f) {
            return;
        }
        if (!GP::IsBosmerRace(a_player) || !Menu::RacialNegativesEnabled() || CurrentMode() == Mode::kOff) {
            return;
        }

        shown->value = 1.0f;
        GrantIntroBookIfMissing(a_player);
        // One-button native modal dialog (CommonLibSSE-NG/include/RE/M/MessageBoxMenu.h:46-54)
        RE::MessageBoxMenu::Create(INTRO_MESSAGE_TEXT, nullptr, 0, RE::WARNING_TYPES::kDefault,
                                   RE::UI_DEPTH_PRIORITY::kMessage, "Understood");
        logger::info("Green Pact: displayed post-chargen intro MessageBox and set intro global to 1.");
    }

    LedgerSnapshot BuildLedgerSnapshot(RE::Actor* a_player)
    {
        LedgerSnapshot out;
        if (!a_player || !GP::IsBosmerRace(a_player)) {
            return out;
        }

        out.isBosmer = true;
        out.mode = CurrentMode();
        out.penaltyOnBlocked = CastPenaltySpell();

        const bool drawbacksOn = Menu::RacialNegativesEnabled();
        const bool bound = GP::GetOathBoundActor(a_player) != nullptr;
        auto* penaltySpell = GP::PenaltySpell();
        const auto timing =
            (drawbacksOn && out.mode != Mode::kOff && bound && penaltySpell)
                ? Hub::ActiveEffectTiming(a_player, penaltySpell)
                : Hub::EffectTiming{};

        if (!drawbacksOn || out.mode == Mode::kOff || !bound) {
            out.oathState = OathState::kSuspended;
        } else if (timing.remaining > 0.0f) {
            out.oathState = OathState::kBroken;
            out.remainingSeconds = timing.remaining;
        } else {
            out.oathState = OathState::kKept;
        }

        const auto now = std::chrono::steady_clock::now();
        std::scoped_lock lock(g_ledgerLock);
        if (out.oathState == OathState::kBroken) {
            g_oathBrokenTracked = true;
            if (g_activeCause.empty()) {
                g_activeCause = "Active from saved game";
            }
            out.activeCauseLabel = g_activeCause;
        }

        out.recent.reserve(g_entries.size());
        for (const auto& raw : g_entries) {
            LedgerEntry row;
            row.itemName = raw.itemName;
            row.outcome = raw.outcome;
            row.repeatCount = raw.repeatCount;
            const auto secs = std::chrono::duration_cast<std::chrono::seconds>(now - raw.timestamp).count();
            row.secondsAgo = static_cast<std::int32_t>(std::max<std::int64_t>(0, secs));
            out.recent.push_back(std::move(row));
        }
        return out;
    }
}

extern "C" __declspec(dllexport) bool __cdecl Provenance_IsGreenPactForbidden(RE::TESObjectREFR* a_ref) noexcept
{
    if (!a_ref || !GreenPact::Internal::IsReady() || GreenPact::CurrentMode() != GreenPact::Mode::kBlock ||
        !Menu::RacialNegativesEnabled()) {
        return false;
    }

    if (!GreenPact::Internal::GetOathBoundActor(RE::PlayerCharacter::GetSingleton())) {
        return false;
    }

    if (GreenPact::Internal::WouldRefuseRef(a_ref)) {
        return true;
    }

    const auto* base = a_ref->GetBaseObject();
    const auto* alchemy = base ? base->As<RE::AlchemyItem>() : nullptr;
    return GreenPact::IsForbiddenFood(alchemy);
}

extern "C" __declspec(dllexport) bool __cdecl Provenance_IsGreenPactActive() noexcept
{
    if (!GreenPact::Internal::IsReady() || GreenPact::CurrentMode() == GreenPact::Mode::kOff) {
        return false;
    }
    if (!Racials::Internal::OnMainThread()) {
        return g_cachedOathActive.load(std::memory_order_acquire);
    }
    if (!Racials::Internal::InActiveGame() || !Menu::RacialNegativesEnabled()) {
        g_cachedOathActive.store(false, std::memory_order_release);
        return false;
    }

    const bool active = GreenPact::Internal::GetOathBoundActor(RE::PlayerCharacter::GetSingleton()) != nullptr;
    g_cachedOathActive.store(active, std::memory_order_release);
    return active;
}
