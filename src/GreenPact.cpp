#include "PCH.h"
#include "GreenPact.h"
#include "GreenPactInternal.h"

#include <algorithm>
#include <atomic>
#include <charconv>
#include <fstream>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

#include "IniText.h"
#include "Menu.h"
#include "RacialsInternal.h"
#include "Settings.h"

namespace
{
    constexpr auto INI_PATH = "Data/SKSE/Plugins/Provenance.ini";
    constexpr auto INI_SECTION = "greenpact";

    constexpr std::string_view AB_PLUGIN = "Provenance.esp";
    constexpr std::string_view WT_PLUGIN = "Woodcutting Tweaks.esp";

    // Same text as the perk entry's EPFD label, so the fallback reads like the normal prompt
    constexpr auto FALLBACK_MESSAGE = "The Green Pact Forbids Harming Nature.";

    // Caps recursive TESLevItem produce unwrapping so malformed cyclic leveled lists terminate cleanly
    constexpr int MAX_LVLI_DEPTH = 4;

    struct Config
    {
        bool useChoppableTreeList{ true };
        bool castPenaltySpell{ false };
        float notifyCooldown{ 3.0f };
        std::vector<std::string> extraForbidden;
    };

    Config g_config;
    std::atomic<GreenPact::Mode> g_mode{ GreenPact::Mode::kBlock };
    std::atomic<bool> g_castPenaltySpell{ false };

    struct Forms
    {
        RE::BGSListForm* forbiddenPlants{ nullptr };
        RE::BGSListForm* forbiddenTrees{ nullptr };
        RE::BGSListForm* forbiddenIngredients{ nullptr };
        RE::BGSListForm* veggieFoods{ nullptr };     // Apo_Prov_Bosmer_VeggieFoodsList, optional for cross-DLL food prompt checks
        RE::BGSListForm* choppableTrees{ nullptr };  // ANDR_ChoppableTreeList, optional
        RE::TESBoundObject* treeLog{ nullptr };      // ANDR_TreeLog_MISC, optional
        RE::BGSPerk* oathPerk{ nullptr };
        RE::BGSKeyword* greenPactKeyword{ nullptr };
        RE::BGSMessage* oathBrokenMsg{ nullptr };
        RE::SpellItem* penaltySpell{ nullptr };
        RE::TESObjectBOOK* introBook{ nullptr };
        RE::TESGlobal* introShownGlobal{ nullptr };
    };

    Forms g_forms;
    std::unordered_set<const RE::TESBoundObject*> g_extraForbidden;
    std::unordered_set<const RE::TESBoundObject*> g_extraForbiddenProduce;
    std::string g_messageText{ FALLBACK_MESSAGE };
    std::atomic<bool> g_ready{ false };

    // Reads the [GreenPact] section itself with the shared IniText helpers, only the mode comes through Settings
    // This project doesn't pull in an INI library

    using IniText::StripComment;
    using IniText::ToLower;
    using IniText::Trim;

    [[nodiscard]] bool ParseBool(const std::string& a_value, bool a_fallback)
    {
        const auto value = ToLower(Trim(a_value));
        if (value == "1" || value == "true" || value == "yes" || value == "on") {
            return true;
        }
        if (value == "0" || value == "false" || value == "no" || value == "off") {
            return false;
        }
        logger::warn("Green Pact: unreadable boolean '{}', keeping {}.", a_value, a_fallback);
        return a_fallback;
    }

    [[nodiscard]] float ParseFloat(const std::string& a_value, float a_fallback)
    {
        const auto text = Trim(a_value);
        float value = 0.0f;
        const auto* first = text.data();
        const auto* last = first + text.size();

        if (const auto [ptr, ec] = std::from_chars(first, last, value); ec == std::errc{} && ptr == last) {
            return std::clamp(value, 0.0f, 60.0f);
        }

        logger::warn("Green Pact: unreadable number '{}', keeping {}.", a_value, a_fallback);
        return a_fallback;
    }

    [[nodiscard]] std::vector<std::string> SplitList(const std::string& a_value)
    {
        std::vector<std::string> out;
        std::size_t start = 0;

        while (start <= a_value.size()) {
            const auto comma = a_value.find(',', start);
            const auto piece =
                Trim(a_value.substr(start, comma == std::string::npos ? std::string::npos : comma - start));
            if (!piece.empty()) {
                out.push_back(piece);
            }
            if (comma == std::string::npos) {
                break;
            }
            start = comma + 1;
        }

        return out;
    }

    // Editor ID first, the plugin and local FormID as the fallback
    // Optional forms just log a miss, same as Seb263/SkyrimSE_UnpoisonedBlocking/src/Initialization.hpp:34-36
    template <class T>
    [[nodiscard]] T* ResolveForm(std::string_view a_editorID, RE::FormID a_localID, std::string_view a_plugin,
                                 bool a_optional)
    {
        if (auto* byEditorID = RE::TESForm::LookupByEditorID<T>(a_editorID)) {
            logger::debug("Green Pact: resolved {} by editor ID -> {:08X}", a_editorID, byEditorID->GetFormID());
            return byEditorID;
        }

        if (auto* dataHandler = RE::TESDataHandler::GetSingleton()) {
            if (auto* form = dataHandler->LookupForm(a_localID, a_plugin)) {
                if (auto* typed = form->As<T>()) {
                    logger::debug("Green Pact: resolved {} by {}|{:06X} -> {:08X}", a_editorID, a_plugin, a_localID,
                                  typed->GetFormID());
                    return typed;
                }
                logger::error("Green Pact: {}|{:06X} exists but is the wrong form type for {}.", a_plugin, a_localID,
                              a_editorID);
                return nullptr;
            }
        }

        if (a_optional) {
            logger::info("Green Pact: optional form {} not found ({}|{:06X}). Continuing without it.", a_editorID,
                         a_plugin, a_localID);
        } else {
            logger::error("Green Pact: REQUIRED form {} not found ({}|{:06X}). Enforcement disabled.", a_editorID,
                          a_plugin, a_localID);
        }

        return nullptr;
    }

    void CacheMessageText()
    {
        g_messageText = FALLBACK_MESSAGE;

        auto* msg = g_forms.oathBrokenMsg;
        if (!msg) {
            return;
        }

        // BGSMessage is a TESDescription, and GetDescription's default field type 'CSED' is just DESC written backwards
        RE::BSString description;
        msg->GetDescription(description, msg);

        if (description.size() > 0) {
            g_messageText = description.c_str();
            return;
        }

        if (const auto* full = msg->GetFullName(); full && *full) {
            g_messageText = full;
            return;
        }

        logger::warn("Green Pact: the oath-broken message has no DESC or FULL text. Using the built-in string.");
    }

    [[nodiscard]] bool InList(const RE::BGSListForm* a_list, const RE::TESForm* a_form)
    {
        // HasForm checks both forms and scriptAddedTempForms in one call (CommonLibSSE-NG/src/RE/B/BGSListForm.cpp:25-42)
        return a_list && a_form && a_list->HasForm(a_form);
    }

    // Unwraps leveled-list produce without heap allocation so mods wrapping PFIG in an LVLI still trigger the pact
    [[nodiscard]] bool IsProduceForbidden(const RE::TESBoundObject* a_produce, int a_depth = 0)
    {
        if (!a_produce) {
            return false;
        }
        if (InList(g_forms.forbiddenIngredients, a_produce) || g_extraForbiddenProduce.contains(a_produce)) {
            return true;
        }
        if (a_depth >= MAX_LVLI_DEPTH) {
            return false;
        }
        if (const auto* lev = a_produce->As<RE::TESLevItem>()) {
            // Index entries.data() bounded by numEntries to walk static leveled-list forms safely (InTheBottle/Empyrean/src/LeveledList/LeveledList.cpp:112-115)
            if (const auto* entries = lev->entries.data()) {
                for (std::uint8_t i = 0; i < lev->numEntries; ++i) {
                    const auto* form = entries[i].form;
                    const auto* item = form ? form->As<RE::TESBoundObject>() : nullptr;
                    if (item && IsProduceForbidden(item, a_depth + 1)) {
                        return true;
                    }
                }
            }
        }
        return false;
    }
}

namespace GreenPact::Internal
{
    bool IsReady() noexcept
    {
        return g_ready;
    }

    bool UseChoppableTreeList() noexcept
    {
        return g_config.useChoppableTreeList;
    }

    bool CastPenaltySpell() noexcept
    {
        return g_castPenaltySpell.load(std::memory_order_relaxed);
    }

    float NotifyCooldown() noexcept
    {
        return g_config.notifyCooldown;
    }

    RE::SpellItem* PenaltySpell() noexcept
    {
        return g_forms.penaltySpell;
    }

    RE::TESObjectBOOK* IntroBook() noexcept
    {
        return g_forms.introBook;
    }

    RE::TESGlobal* IntroShownGlobal() noexcept
    {
        return g_forms.introShownGlobal;
    }

    const std::string& MessageText() noexcept
    {
        return g_messageText;
    }

    // Packs list counts across all four enforcement FormLists so runtime script AddForm or Revert calls invalidate the crosshair cache immediately
    std::uint64_t FormListSignature() noexcept
    {
        std::uint64_t sig = 0xCBF29CE484222325ULL;
        const auto mix = [&sig](std::uint64_t a_val) {
            sig ^= a_val;
            sig *= 0x100000001B3ULL;
        };
        const auto mixList = [&mix](const RE::BGSListForm* a_list) {
            if (!a_list) {
                mix(0);
                return;
            }
            mix(a_list->forms.size());
            mix(a_list->scriptAddedFormCount);
            mix(a_list->scriptAddedTempForms ? a_list->scriptAddedTempForms->size() : 0u);
        };

        mixList(g_forms.forbiddenPlants);
        mixList(g_forms.forbiddenTrees);
        mixList(g_forms.forbiddenIngredients);
        mixList(g_forms.veggieFoods);
        if (g_config.useChoppableTreeList) {
            mixList(g_forms.choppableTrees);
        }
        return sig;
    }

    const RE::TESBoundObject* GetProduce(const RE::TESBoundObject* a_base)
    {
        if (!a_base) {
            return nullptr;
        }
        if (auto* flora = a_base->As<RE::TESFlora>()) {
            return flora->produceItem;
        }
        if (auto* tree = a_base->As<RE::TESObjectTREE>()) {
            return tree->produceItem;
        }
        return nullptr;
    }

    bool IsForbidden(const RE::TESBoundObject* a_base, const RE::TESBoundObject* a_produce)
    {
        // 1. base form is a forbidden plant or tree
        if (InList(g_forms.forbiddenPlants, a_base) || InList(g_forms.forbiddenTrees, a_base)) {
            return true;
        }

        // 2. anything on Woodcutting Tweaks' own choppable list, so trees it adds are covered too
        if (g_config.useChoppableTreeList && InList(g_forms.choppableTrees, a_base)) {
            return true;
        }

        // 3. chopping blocks and the sawmill, listed in the INI so they can change without a rebuild
        if (!g_extraForbidden.empty() && g_extraForbidden.contains(a_base)) {
            return true;
        }

        // 4. anything that yields a forbidden ingredient directly or through a leveled list
        if (IsProduceForbidden(a_produce)) {
            return true;
        }

        // 5. If you're reading this, I forgot to add NOTWL and Aspen Trees....

        return false;
    }

    // Distinguishes timber and choppable trees from harvestable shrubs or chopping blocks so forests stay silent while plants keep their refusal warning
    bool IsForbiddenTree(const RE::TESBoundObject* a_base, const RE::TESBoundObject* a_produce)
    {
        if (!a_base) {
            return false;
        }
        if (InList(g_forms.forbiddenTrees, a_base)) {
            return true;
        }
        if (g_config.useChoppableTreeList && InList(g_forms.choppableTrees, a_base)) {
            return true;
        }
        return g_forms.treeLog && a_produce == g_forms.treeLog;
    }

    RE::Actor* GetOathBoundActor(RE::TESObjectREFR* a_activatorRef)
    {
        if (!a_activatorRef || (!g_forms.oathPerk && !g_forms.greenPactKeyword)) {
            return nullptr;
        }

        auto* actor = a_activatorRef->As<RE::Actor>();
        if (!actor) {
            return nullptr;
        }

        // Bind the player through the bloodline perk so Apprentice's Versatile trait lifts it cleanly, while Bosmer followers stay bound through the race keyword
        const bool bound = actor->IsPlayerRef()
                               ? (g_forms.oathPerk && actor->HasPerk(g_forms.oathPerk))
                               : (g_forms.greenPactKeyword && actor->HasKeyword(g_forms.greenPactKeyword));
        return bound ? actor : nullptr;
    }

    // Would the player be refused this reference once the Bosmer and mode gates already passed?
    bool WouldRefuseRef(RE::TESObjectREFR* a_ref)
    {
        if (!a_ref) {
            return false;
        }

        auto* base = a_ref->GetBaseObject();
        if (!base) {
            return false;
        }

        return IsForbidden(base, GetProduce(base));
    }
}

namespace GreenPact
{
    Mode CurrentMode()
    {
        return g_mode.load(std::memory_order_relaxed);
    }

    void SetMode(Mode a_mode)
    {
        g_mode.store(a_mode, std::memory_order_relaxed);
    }

    bool CastPenaltySpell() noexcept
    {
        return g_castPenaltySpell.load(std::memory_order_relaxed);
    }

    void SetCastPenaltySpell(bool a_enabled, bool a_persist)
    {
        g_castPenaltySpell.store(a_enabled, std::memory_order_relaxed);
        if (a_persist) {
            Settings::WriteKey("GreenPact", "bCastPenaltySpell",
                               std::format("bCastPenaltySpell = {}", a_enabled ? 1 : 0));
            logger::info("Menu: bCastPenaltySpell = {}", a_enabled ? 1 : 0);
        }
    }

    bool IsForbiddenFood(const RE::AlchemyItem* a_item)
    {
        return a_item && a_item->IsFood() && InList(g_forms.veggieFoods, a_item);
    }

    std::string DescribeTarget(RE::TESObjectREFR* a_ref)
    {
        if (!g_ready) {
            return "Green Pact not ready (required forms missing).";
        }
        if (!a_ref) {
            return "Nothing under the crosshair.";
        }

        auto* base = a_ref->GetBaseObject();
        if (!base) {
            return "Reference has no base object.";
        }

        // Read produce off the concrete type, as the hook thunks do
        const RE::TESBoundObject* produce = Internal::GetProduce(base);

        const auto nameOf = [](const RE::TESForm* a_form) -> const char* {
            const auto* n = a_form ? a_form->GetName() : nullptr;
            return (n && *n) ? n : "<no name>";
        };

        const bool inPlants = InList(g_forms.forbiddenPlants, base);
        const bool inTrees = InList(g_forms.forbiddenTrees, base);
        const bool inChoppable = g_config.useChoppableTreeList && InList(g_forms.choppableTrees, base);
        const bool inExtra = g_extraForbidden.contains(base);
        const bool produceForbidden = IsProduceForbidden(produce);

        std::vector<std::string> lines;
        lines.push_back(std::format("{} [{:08X}] formType {}", nameOf(base), base->GetFormID(),
                                    static_cast<int>(base->GetFormType())));
        lines.push_back(std::format("  ForbiddenPlants      : {}", inPlants ? "yes" : "no"));
        lines.push_back(std::format("  ForbiddenTrees       : {}", inTrees ? "yes" : "no"));
        lines.push_back(std::format("  ANDR_ChoppableTrees  : {}", inChoppable ? "yes" : "no"));
        lines.push_back(std::format("  ExtraForbiddenForms  : {}", inExtra ? "yes" : "no"));

        if (produce) {
            lines.push_back(std::format("  produce (PFIG)       : {} [{:08X}] -> {}", nameOf(produce),
                                        produce->GetFormID(), produceForbidden ? "FORBIDDEN" : "allowed"));
        } else {
            lines.push_back("  produce (PFIG)       : none");
        }

        const bool forbidden = inPlants || inTrees || inChoppable || inExtra || produceForbidden;
        const auto mode = CurrentMode();
        std::string verdict = forbidden ? "  => would be REFUSED" : "  => would be ALLOWED";
        if (forbidden && !Menu::RacialNegativesEnabled()) {
            verdict += " (but racial drawbacks are off, so it is allowed)";
        } else if (forbidden && mode == Mode::kOff) {
            verdict += " (but Green Pact mode is Off, so it is allowed)";
        } else if (forbidden && mode == Mode::kPenaltyOnly) {
            verdict = "  => would be ALLOWED with Penalty Spell";
        }
        lines.push_back(verdict);

        std::string out;
        for (const auto& line : lines) {
            out += line;
            out += "\n";
        }
        return out;
    }

    void LoadSettings()
    {
        g_config = {};
        g_castPenaltySpell.store(g_config.castPenaltySpell, std::memory_order_relaxed);
        g_extraForbidden.clear();
        Internal::ClearCrosshairCache();
        const int modeInt = std::clamp(static_cast<int>(Settings::GetSetting("GreenPactMode", 0.0f)), 0, 2);
        g_mode.store(static_cast<Mode>(modeInt), std::memory_order_relaxed);

        std::ifstream file(INI_PATH);
        if (!file.is_open()) {
            logger::warn("Green Pact: {} not found. Using defaults.", INI_PATH);
            return;
        }

        std::string section;
        std::string line;
        while (std::getline(file, line)) {
            line = StripComment(std::move(line));
            if (line.empty()) {
                continue;
            }

            if (line.front() == '[' && line.back() == ']') {
                section = ToLower(Trim(line.substr(1, line.size() - 2)));
                continue;
            }

            if (section != INI_SECTION) {
                continue;
            }

            const auto eq = line.find('=');
            if (eq == std::string::npos) {
                continue;
            }

            const auto key = ToLower(Trim(line.substr(0, eq)));
            const auto value = Trim(line.substr(eq + 1));

            if (key == "busechoppabletreelist") {
                g_config.useChoppableTreeList = ParseBool(value, g_config.useChoppableTreeList);
            } else if (key == "bcastpenaltyspell") {
                g_config.castPenaltySpell = ParseBool(value, g_config.castPenaltySpell);
                g_castPenaltySpell.store(g_config.castPenaltySpell, std::memory_order_relaxed);
            } else if (key == "fnotifycooldown") {
                g_config.notifyCooldown = ParseFloat(value, g_config.notifyCooldown);
            } else if (key == "extraforbiddenforms") {
                g_config.extraForbidden = SplitList(value);
            } else {
                logger::warn("Green Pact: unknown INI key ignored: {}", key);
            }
        }

        logger::info("Green Pact settings: mode={} choppableTreeList={} penaltySpell={} cooldown={}s extraForms={}",
                     modeInt, g_config.useChoppableTreeList, g_config.castPenaltySpell, g_config.notifyCooldown,
                     g_config.extraForbidden.size());
    }

    void LoadForms()
    {
        g_ready = false;
        g_forms = {};
        g_extraForbidden.clear();
        g_extraForbiddenProduce.clear();
        Internal::ClearCrosshairCache();

        g_forms.forbiddenPlants =
            ResolveForm<RE::BGSListForm>("Apo_Prov_Bosmer_ForbiddenPlantsList", 0xD0D, AB_PLUGIN, false);
        g_forms.forbiddenTrees =
            ResolveForm<RE::BGSListForm>("Apo_Prov_Bosmer_ForbiddenTreesList", 0xD0E, AB_PLUGIN, false);
        g_forms.forbiddenIngredients =
            ResolveForm<RE::BGSListForm>("Apo_Prov_Bosmer_ForbiddenIngredientsList", 0xD0F, AB_PLUGIN, false);
        g_forms.veggieFoods =
            ResolveForm<RE::BGSListForm>("Apo_Prov_Bosmer_VeggieFoodsList", 0xD10, AB_PLUGIN, true);
        g_forms.oathPerk = ResolveForm<RE::BGSPerk>("Apo_Prov_Bosmer_GreenPactPerk", 0xD02, AB_PLUGIN, false);
        g_forms.greenPactKeyword = ResolveForm<RE::BGSKeyword>("GreenPact", 0xD0C, AB_PLUGIN, true);
        g_forms.oathBrokenMsg = ResolveForm<RE::BGSMessage>("Apo_Prov_Bosmer_OathBrokenMsg", 0xD0B, AB_PLUGIN, true);
        g_forms.penaltySpell =
            ResolveForm<RE::SpellItem>("Apo_Prov_Bosmer_OathPenaltySpell", 0xD08, AB_PLUGIN, true);
        g_forms.introBook =
            ResolveForm<RE::TESObjectBOOK>("Apo_Prov_Bosmer_GreenPactBook", 0xD11, AB_PLUGIN, true);
        g_forms.introShownGlobal =
            ResolveForm<RE::TESGlobal>("Apo_Prov_Bosmer_GreenPactIntroShown", 0xD12, AB_PLUGIN, true);

        // Resolved optionally so _ResourcePack.esl stays safe on 1.5.97 and works without po3_Tweaks on AE
        if (auto* aloe = ResolveForm<RE::TESBoundObject>("RP_AloeVeraLeaves01", 0xD0, "_ResourcePack.esl", true)) {
            g_extraForbiddenProduce.insert(aloe);
        }

        if (g_config.useChoppableTreeList) {
            g_forms.choppableTrees = ResolveForm<RE::BGSListForm>("ANDR_ChoppableTreeList", 0x807, WT_PLUGIN, true);
            if (auto* treeLog = ResolveForm<RE::TESBoundObject>("ANDR_TreeLog_MISC", 0x802, WT_PLUGIN, true)) {
                g_forms.treeLog = treeLog;
                g_extraForbiddenProduce.insert(treeLog);
            }
        }

        for (const auto& editorID : g_config.extraForbidden) {
            if (auto* form = RE::TESForm::LookupByEditorID<RE::TESBoundObject>(editorID)) {
                g_extraForbidden.insert(form);
                logger::debug("Green Pact: extra forbidden form {} -> {:08X}", editorID, form->GetFormID());
            } else {
                logger::warn(
                    "Green Pact: extra forbidden form '{}' not found. Requires powerofthree's Tweaks for editor-ID "
                    "lookup.",
                    editorID);
            }
        }

        CacheMessageText();

        const bool haveRequired =
            g_forms.forbiddenPlants && g_forms.forbiddenTrees && g_forms.forbiddenIngredients && g_forms.oathPerk;
        if (!haveRequired) {
            logger::error("Green Pact: required forms missing, enforcement will not run.");
            return;
        }

        g_ready = true;
        logger::info(
            "Green Pact forms loaded: plants={} trees={} ingredients={} choppable={} extra={} extraProduce={} "
            "msg=\"{}\"",
            g_forms.forbiddenPlants->forms.size(), g_forms.forbiddenTrees->forms.size(),
            g_forms.forbiddenIngredients->forms.size(),
            g_forms.choppableTrees ? g_forms.choppableTrees->forms.size() : 0, g_extraForbidden.size(),
            g_extraForbiddenProduce.size(), g_messageText);
    }
}
