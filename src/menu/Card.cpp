#include "PCH.h"
#include "Menu.h"
#include "MenuInternal.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <format>
#include <iterator>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

#include "GreenPact.h"
#include "Hud.h"
#include "Racials.h"
#include "RacialsInternal.h"
#include "Settings.h"

namespace MenuDetail
{
    namespace
    {
        struct PerkRow
        {
            const char* race;
            const char* power;
            const char* editorID;
        };

        // One row per race already rebuilt in the plugin
        constexpr PerkRow PERK_ROWS[] = {
            { "Nord", "Sovngarde's Mettle", "Apo_Prov_Nord_MettlePerk" },
            { "Argonian", "Hist-Sap Surge", "Apo_Prov_Argonian_HistSapPerk" },
            { "Altmer", "Aetherial Resonance", "Apo_Prov_Altmer_ResonancePerk" },
            { "Dunmer", "Veloth's Flame", "Apo_Prov_Dunmer_FlamePerk" },
            { "Imperial", "Legion Discipline", "Apo_Prov_Imperial_LegionPerk" },
            { "Khajiit", "Rhythm of Jone and Jode", "Apo_Prov_Khajiit_RhythmPerk" },
            { "Breton", "Direnni Riposte", "Apo_Prov_Breton_RipostePerk" },
            { "Orsimer", "Oath-Forged", "Apo_Prov_Orsimer_OathForgedPerk" },
            { "Redguard", "Ansei's Gambit", "Apo_Prov_Redguard_GambitPerk" },
            { "Bosmer", "Green Pact", "Apo_Prov_Bosmer_GreenPactPerk" },
        };

        std::array<RE::BGSPerk*, std::size(PERK_ROWS)> g_racialPerks{};

        struct RaceStatOffset
        {
            const char* race;
            float health;
            float magicka;
            float stamina;
        };

        // Matches Apo_Prov_Core_PlayerStatsAb so My Bloodline displays true starting pools while RACE::DATA stays 50/50/50
        constexpr RaceStatOffset PLAYER_RACE_OFFSETS[] = {
            { "ArgonianRace", 15.0f, 30.0f, 30.0f },
            { "BretonRace", 5.0f, 60.0f, 5.0f },
            { "DarkElfRace", 15.0f, 45.0f, 15.0f },
            { "HighElfRace", 0.0f, 70.0f, 0.0f },
            { "ImperialRace", 20.0f, 45.0f, 20.0f },
            { "KhajiitRace", 5.0f, 30.0f, 35.0f },
            { "NordRace", 30.0f, 20.0f, 30.0f },
            { "OrcRace", 45.0f, 0.0f, 25.0f },
            { "RedguardRace", 20.0f, 20.0f, 30.0f },
            { "WoodElfRace", 10.0f, 40.0f, 30.0f },
        };

        [[nodiscard]] RaceStatOffset RacialOffsetFor(std::string_view a_baseRace)
        {
            for (const auto& entry : PLAYER_RACE_OFFSETS) {
                if (a_baseRace == entry.race) {
                    return entry;
                }
            }
            return { "", 0.0f, 0.0f, 0.0f };
        }

        // Bonemold, Chitin and Nordic heavy count as segmented or lined, and so does Orcish
        constexpr std::array SEGMENTED_MATERIALS{ "DLC2ArmorMaterialBonemoldHeavy", "DLC2ArmorMaterialChitinHeavy",
            "DLC2ArmorMaterialNordicHeavy", "ArmorMaterialOrcish" };

        CardForms g_cardForms;

        // FLICK draws on its own thread, so the pages read the game only through this copy, which a game task builds
        std::mutex g_cardLock;
        std::shared_ptr<const Card> g_card;
        std::atomic<bool> g_cardQueued{ false };
        std::atomic<bool> g_switchesSynced{ false };
        std::atomic<bool> g_switchesQueued{ false };
        std::atomic<std::uint32_t> g_drawThread{ 0 };
        std::atomic<std::int32_t> g_cachedDrawbackStage{ 2 };
        bool g_poePatchLoaded{ false };
        bool g_adamantPatchLoaded{ false };
        bool g_handToHandPatchLoaded{ false };
        bool g_apprenticePatchLoaded{ false };
        bool g_threadsLogged{ false };

        constexpr auto CARD_REFRESH = std::chrono::milliseconds(250);
        constexpr auto SWITCH_REFRESH = std::chrono::milliseconds(500);

        void RefreshSwitches()
        {
            auto& s = State();
            Refresh(s.negativesView, Menu::RacialNegativesEnabled() ? 1.0f : 0.0f);
            Refresh(s.masteryView, Menu::DrawbackMasteryEnabled() ? 1.0f : 0.0f);
            Refresh(s.momentumView, static_cast<float>(Menu::MomentumMode()));
            Refresh(s.meleeView, s.thuumMelee ? s.thuumMelee->value : 0.0f);
            Refresh(s.powerView, s.thuumPower ? s.thuumPower->value : 0.0f);
            g_switchesSynced.store(true, std::memory_order_release);
        }

        [[nodiscard]] bool IsPluginLoaded(RE::TESDataHandler* a_data, std::string_view a_mod)
        {
            return a_data && (a_data->LookupLoadedModByName(a_mod) != nullptr ||
                              a_data->LookupLoadedLightModByName(a_mod) != nullptr);
        }

        [[nodiscard]] std::string_view StripVampireSuffix(std::string_view a_raceEditorID)
        {
            constexpr std::string_view suffix = "Vampire";
            if (a_raceEditorID.size() > suffix.size() && a_raceEditorID.ends_with(suffix)) {
                return a_raceEditorID.substr(0, a_raceEditorID.size() - suffix.size());
            }
            return a_raceEditorID;
        }

        void SetLivePill(Card& a_card, std::string a_text, const Hud::RaceVisual* a_visual,
                         const Hud::ColorRGB* a_rgb, Theme::StatusTone a_fallback)
        {
            a_card.livePillText = std::move(a_text);
            if (a_visual && a_rgb) {
                a_card.livePillRgb = *a_rgb;
            } else {
                a_card.livePillRgb.reset();
                a_card.livePillTone = a_fallback;
            }
        }

        void FillLivePill(std::string_view a_baseRace, Card& a_card, const Hud::RaceVisual* a_visual)
        {
            if (a_card.versatileActive) {
                SetLivePill(a_card, "VERSATILE (+50 H/M/S)", nullptr, nullptr, Theme::StatusTone::kSuppressed);
                return;
            }
            const auto& snap = a_card.snap;
            if (a_baseRace == "NordRace") {
                if (snap.crisisActive) {
                    SetLivePill(a_card, "CRISIS SURGE", a_visual, a_visual ? &a_visual->crisis : nullptr,
                                Theme::StatusTone::kBad);
                } else if (snap.mettleReady) {
                    const bool peak = snap.mettleStacks >= 5;
                    SetLivePill(a_card, std::format("METTLE {} / 5", snap.mettleStacks), a_visual,
                                a_visual ? (peak ? &a_visual->peak : &a_visual->base) : nullptr,
                                Theme::StatusTone::kWarn);
                }
            } else if (a_baseRace == "ArgonianRace") {
                if (snap.histSapCrisisActive) {
                    SetLivePill(a_card, "HIST AWAKENED", a_visual, a_visual ? &a_visual->crisis : nullptr,
                                Theme::StatusTone::kSuppressed);
                } else if (snap.histSapReady) {
                    const bool peak = snap.histSapStacks >= 4;
                    SetLivePill(a_card, std::format("HIST-SAP {} / 4", snap.histSapStacks), a_visual,
                                a_visual ? (peak ? &a_visual->peak : &a_visual->base) : nullptr,
                                Theme::StatusTone::kGood);
                }
            } else if (a_baseRace == "HighElfRace") {
                if (snap.convergenceActive) {
                    SetLivePill(a_card, "RESONANCE PEAK", a_visual, a_visual ? &a_visual->crisis : nullptr,
                                Theme::StatusTone::kSuppressed);
                } else if (snap.resonanceReady) {
                    const bool peak = snap.resonanceStacks >= 5;
                    SetLivePill(a_card, std::format("RESONANCE {} / 5", snap.resonanceStacks), a_visual,
                                a_visual ? (peak ? &a_visual->peak : &a_visual->base) : nullptr,
                                Theme::StatusTone::kSuppressed);
                }
            } else if (a_baseRace == "OrcRace") {
                if (snap.pariahActive) {
                    SetLivePill(a_card, "UNBROKEN PARIAH", a_visual, a_visual ? &a_visual->crisis : nullptr,
                                Theme::StatusTone::kSuppressed);
                } else if (snap.oathForgedReady) {
                    const bool peak = snap.orcStacks >= 6;
                    SetLivePill(a_card, std::format("OATH-FORGED {} / 6", snap.orcStacks), a_visual,
                                a_visual ? (peak ? &a_visual->peak : &a_visual->base) : nullptr,
                                Theme::StatusTone::kWarn);
                }
            } else if (a_baseRace == "WoodElfRace") {
                if (a_card.drawbacksOn && snap.oathBrokenActive) {
                    SetLivePill(a_card, "GREEN PACT BROKEN", nullptr, nullptr, Theme::StatusTone::kBad);
                } else if (snap.markActive) {
                    SetLivePill(a_card, std::format("MARK OF THE HORN  |  {} / 4", snap.bosmerStacks), a_visual,
                                a_visual ? &a_visual->crisis : nullptr, Theme::StatusTone::kWarn);
                } else if (snap.greenPactReady) {
                    const bool peak = snap.bosmerStacks >= 4;
                    SetLivePill(a_card, std::format("GREEN PACT {} / 4", snap.bosmerStacks), a_visual,
                                a_visual ? (peak ? &a_visual->peak : &a_visual->base) : nullptr,
                                Theme::StatusTone::kWarn);
                }
            } else if (a_baseRace == "RedguardRace") {
                if (a_card.shehaiActive) {
                    SetLivePill(a_card, "SHEHAI ACTIVE", a_visual, a_visual ? &a_visual->crisis : nullptr,
                                Theme::StatusTone::kSuppressed);
                } else {
                    SetLivePill(a_card, std::format("SHEHAI {} / {}", snap.shehaiCount, Racials::Shehai().hits.load()),
                                a_visual, a_visual ? &a_visual->base : nullptr, Theme::StatusTone::kWarn);
                }
            } else if (a_baseRace == "DarkElfRace") {
                if (snap.pyreActive) {
                    const std::string pyreLabel = snap.pyreStokedStacks > 0
                                                      ? std::format("VELOTH'S PYRE +{}", snap.pyreStokedStacks)
                                                      : std::string("VELOTH'S PYRE");
                    SetLivePill(a_card, pyreLabel, a_visual, a_visual ? &a_visual->crisis : nullptr,
                                Theme::StatusTone::kBad);
                } else if (snap.ashBrandActive) {
                    SetLivePill(a_card, std::format("ASH-BRAND T{}", snap.ashBrandTier), a_visual,
                                a_visual ? &a_visual->peak : nullptr, Theme::StatusTone::kWarn);
                } else if (snap.cinderEdgeReady) {
                    const bool peak = snap.cinderEdgeStacks >= 3;
                    SetLivePill(a_card, std::format("CINDER-EDGE {} / 3", snap.cinderEdgeStacks), a_visual,
                                a_visual ? (peak ? &a_visual->peak : &a_visual->base) : nullptr,
                                Theme::StatusTone::kWarn);
                }
            } else if (a_baseRace == "ImperialRace") {
                if (snap.riposteRallyActive && snap.legionStacks == 0) {
                    SetLivePill(a_card, "IMPERIAL FORMATION", a_visual, a_visual ? &a_visual->crisis : nullptr,
                                Theme::StatusTone::kSuppressed);
                } else if (snap.legionReady) {
                    const bool peak = snap.legionStacks >= 5;
                    SetLivePill(a_card, std::format("LEGION DISCIPLINE {} / 5", snap.legionStacks), a_visual,
                                a_visual ? (peak ? &a_visual->peak : &a_visual->base) : nullptr,
                                Theme::StatusTone::kWarn);
                }
            } else if (a_baseRace == "KhajiitRace") {
                if (snap.pounceActive) {
                    SetLivePill(a_card, std::format("JONE'S POUNCE  |  {} / 5", snap.lunarRhythmStacks), a_visual,
                                a_visual ? &a_visual->crisis : nullptr, Theme::StatusTone::kWarn);
                } else if (snap.lunarRhythmReady) {
                    const bool peak = snap.lunarRhythmStacks >= 5;
                    SetLivePill(a_card, std::format("LUNAR RHYTHM {} / 5", snap.lunarRhythmStacks), a_visual,
                                a_visual ? (peak ? &a_visual->peak : &a_visual->base) : nullptr,
                                Theme::StatusTone::kWarn);
                }
            } else if (a_baseRace == "BretonRace") {
                if (snap.riposteReady) {
                    const bool peak = snap.riposteStacks >= 3;
                    SetLivePill(a_card,
                                peak ? std::string("COUNTER-SEAL READY")
                                     : std::format("DIRENNI RIPOSTE {} / 3", snap.riposteStacks),
                                a_visual, a_visual ? (peak ? &a_visual->peak : &a_visual->base) : nullptr,
                                Theme::StatusTone::kSuppressed);
                }
            }
        }

        // Runs as a game task, which SKSE runs on the main thread (alandtse/devbench/src/platform/skyrim/MainThread.cpp:15-18,60)
        [[nodiscard]] Card BuildCard()
        {
            Card card;
            card.drawbacksOn = Menu::RacialNegativesEnabled();
            card.masteryOn = Menu::DrawbackMasteryEnabled();
            card.precisionDriving = Racials::PrecisionDriving();
            card.bloodthirstDamageShare = Racials::BloodthirstDamageShare();
            card.snap = Racials::GetSnapshot();

            if (auto* data = RE::TESDataHandler::GetSingleton()) {
                card.poeActive = IsPluginLoaded(data, POE_PLUGIN);
                card.poePatchActive = IsPluginLoaded(data, POE_PATCH_PLUGIN);
                card.adamantActive = IsPluginLoaded(data, ADAMANT_PLUGIN);
                card.adamantPatchActive = !card.poePatchActive && IsPluginLoaded(data, ADAMANT_PATCH_PLUGIN);
                card.handToHandActive = IsPluginLoaded(data, HANDTOHAND_PLUGIN);
                card.handToHandPatchActive = !card.poePatchActive && IsPluginLoaded(data, HANDTOHAND_PATCH_PLUGIN);
                card.apprenticePatchActive = IsPluginLoaded(data, APPRENTICE_PATCH_PLUGIN);
            }

            // Keep the smart pointer alive across DescribeTarget so a transient crosshair ref cannot unload underneath it
            RE::TESObjectREFRPtr target;
            if (auto* pick = RE::CrosshairPickData::GetSingleton()) {
                target = pick->GetActiveTarget().get();
            }
            card.crosshair = GreenPact::DescribeTarget(target.get());

            auto* player = RE::PlayerCharacter::GetSingleton();
            if (!player) {
                return card;
            }
            card.hasPlayer = true;

            std::string_view baseRace;
            if (auto* race = player->GetRace()) {
                const char* name = race->GetName();
                const char* edid = race->GetFormEditorID();
                const std::string_view rawId = edid ? edid : "";
                baseRace = StripVampireSuffix(rawId);
                card.raceName = (name && *name) ? name : "Unknown";
                card.baseRaceId = std::string(baseRace);
                card.isVampire = baseRace.size() != rawId.size();
                card.race = std::format("{} ({}){}", card.raceName, rawId.empty() ? "no editor ID" : rawId,
                                        card.isVampire ? " [Vampire Variant]" : "");

                const auto* playerBase = player->GetActorBase();
                const float acbsH = playerBase ? static_cast<float>(playerBase->actorData.healthOffset) : 0.0f;
                const float acbsM = playerBase ? static_cast<float>(playerBase->actorData.magickaOffset) : 0.0f;
                const float acbsS = playerBase ? static_cast<float>(playerBase->actorData.staminaOffset) : 0.0f;
                const auto raceOff = RacialOffsetFor(baseRace);
                const float startH = race->data.startingHealth + acbsH + raceOff.health;
                const float startM = race->data.startingMagicka + acbsM + raceOff.magicka;
                const float startS = race->data.startingStamina + acbsS + raceOff.stamina;

                const auto gains = Settings::GetForRace(race);
                card.statsSummary = std::format(
                    "Base {:.0f} / {:.0f} / {:.0f}  |  Carry {:.0f}  |  Level-Up +{} / +{} / +{}", startH, startM,
                    startS, race->data.baseCarryWeight, gains.health, gains.magicka, gains.stamina);
            }

            for (std::size_t i = 0; i < std::size(PERK_ROWS); ++i) {
                if (!g_racialPerks[i]) {
                    card.missingPerks.emplace_back(PERK_ROWS[i].editorID);
                } else if (player->HasPerk(g_racialPerks[i])) {
                    card.activePerks.push_back(std::format("{} ({})", PERK_ROWS[i].power, PERK_ROWS[i].race));
                }
            }

            if (g_cardForms.versatileTrait) {
                if (auto* magicTarget = player->AsMagicTarget()) {
                    const bool hasVersatileKw =
                        magicTarget->HasMagicEffectWithKeyword(g_cardForms.versatileTrait, nullptr);
                    if (hasVersatileKw) {
                        if (card.apprenticePatchActive && card.activePerks.empty()) {
                            card.versatileActive = true;
                        } else {
                            card.versatileUnpatched = true;
                        }
                    }
                }
            }

            card.shehaiActive = Racials::ShehaiActive();

            const auto* visual = Hud::VisualForRace(baseRace);
            FillLivePill(baseRace, card, visual);

            const auto& specs = RaceSpecs();
            const auto spec = std::ranges::find(specs, baseRace, &RaceSpec::raceEditorID);
            if (spec != specs.end()) {
                card.knownRace = true;
                for (const auto& drawback : spec->drawbacks) {
                    card.lines.push_back(BuildDrawbackLine(player, drawback, g_cardForms, card.drawbacksOn,
                                                           card.masteryOn, card.poePatchActive,
                                                           card.adamantPatchActive, card.handToHandPatchActive,
                                                           card.versatileActive));
                }
            }
            card.greenPactLedger = GreenPact::BuildLedgerSnapshot(player);
            return card;
        }

        // At most one task in flight, and no more than four a second while the page is open
        void RequestCard()
        {
            static std::chrono::steady_clock::time_point lastRequest{};
            const auto now = std::chrono::steady_clock::now();
            if (g_cardQueued.load() || now - lastRequest < CARD_REFRESH) {
                return;
            }

            const auto* tasks = SKSE::GetTaskInterface();
            if (!tasks) {
                return;
            }

            g_drawThread.store(REX::W32::GetCurrentThreadId());
            g_cardQueued.store(true);
            lastRequest = now;
            tasks->AddTask([]() {
                RefreshSwitches();
                auto card = std::make_shared<const Card>(BuildCard());
                {
                    std::scoped_lock lock(g_cardLock);
                    g_card = std::move(card);
                }
                if (!g_threadsLogged) {
                    g_threadsLogged = true;
                    logger::info("Menu: FLICK draws on thread {}, the card is built on thread {}.", g_drawThread.load(),
                                 REX::W32::GetCurrentThreadId());
                }
                g_cardQueued.store(false);
            });
        }
    }

    void LoadCardForms()
    {
        for (std::size_t i = 0; i < std::size(PERK_ROWS); ++i) {
            g_racialPerks[i] = RE::TESForm::LookupByEditorID<RE::BGSPerk>(PERK_ROWS[i].editorID);
        }

        g_cardForms = {};
        std::vector<std::string_view> missing;

        auto* data = RE::TESDataHandler::GetSingleton();
        const bool poePatchLoaded = IsPluginLoaded(data, POE_PLUGIN) && IsPluginLoaded(data, POE_PATCH_PLUGIN);
        const bool adamantPatchLoaded = !poePatchLoaded && IsPluginLoaded(data, ADAMANT_PATCH_PLUGIN);
        const bool handToHandPatchLoaded = !poePatchLoaded && IsPluginLoaded(data, HANDTOHAND_PATCH_PLUGIN);
        g_poePatchLoaded = IsPluginLoaded(data, POE_PATCH_PLUGIN);
        g_adamantPatchLoaded = adamantPatchLoaded;
        g_handToHandPatchLoaded = handToHandPatchLoaded;
        g_apprenticePatchLoaded = IsPluginLoaded(data, APPRENTICE_PATCH_PLUGIN);

        const auto resolve = [&missing](const char* a_editorID) {
            if (!a_editorID || g_cardForms.perks.contains(a_editorID)) {
                return;
            }
            auto* perk = RE::TESForm::LookupByEditorID<RE::BGSPerk>(a_editorID);
            g_cardForms.perks.emplace(a_editorID, perk);
            if (!perk) {
                missing.emplace_back(a_editorID);
            }
        };

        const auto resolveSet = [&resolve](const ExitSet& a_set) {
            for (const auto* perk : a_set.halve.perks) {
                resolve(perk);
            }
            for (const auto* perk : a_set.overcome.perks) {
                resolve(perk);
            }
            resolve(a_set.materialPerk);
        };

        for (const auto& race : RaceSpecs()) {
            for (const auto& drawback : race.drawbacks) {
                const ExitSet& active =
                    SelectExits(drawback, poePatchLoaded, adamantPatchLoaded, handToHandPatchLoaded);
                resolveSet(active);
            }
        }

        for (const auto* editorID : SEGMENTED_MATERIALS) {
            auto* keyword = RE::TESForm::LookupByEditorID<RE::BGSKeyword>(editorID);
            g_cardForms.segmented.push_back(keyword);
            if (!keyword) {
                missing.emplace_back(editorID);
            }
        }

        g_cardForms.magicArmorSpell = RE::TESForm::LookupByEditorID<RE::BGSKeyword>("MagicArmorSpell");
        g_cardForms.magicWard = RE::TESForm::LookupByEditorID<RE::BGSKeyword>("MagicWard");
        g_cardForms.versatileTrait = RE::TESForm::LookupByEditorID<RE::BGSKeyword>("MAG_TraitVersatileKeyword");
        if (!g_cardForms.magicArmorSpell) {
            missing.emplace_back("MagicArmorSpell");
        }
        if (!g_cardForms.magicWard) {
            missing.emplace_back("MagicWard");
        }

        if (missing.empty()) {
            const char* mode = poePatchLoaded                                  ? "PoE patch"
                               : (adamantPatchLoaded && handToHandPatchLoaded) ? "Adamant + Hand to Hand patches"
                               : handToHandPatchLoaded                         ? "Hand to Hand patch (Adamant patch missing)"
                               : adamantPatchLoaded                            ? "Adamant patch"
                                                                               : "standalone";
            logger::info("Menu: all {} drawback exit perks and {} keywords found ({}).", g_cardForms.perks.size(),
                         g_cardForms.segmented.size() + 2, mode);
        } else {
            for (const auto name : missing) {
                logger::warn("Menu: drawback card form {} not found, that exit will never show as met.", name);
            }
        }
    }

    std::shared_ptr<const Card> LatestCard()
    {
        RequestCard();
        std::scoped_lock lock(g_cardLock);
        return g_card;
    }

    bool EnsureSwitchSync()
    {
        static std::chrono::steady_clock::time_point lastSync{};
        const auto now = std::chrono::steady_clock::now();
        if (!g_switchesQueued.load(std::memory_order_acquire) &&
            (!g_switchesSynced.load(std::memory_order_acquire) || now - lastSync >= SWITCH_REFRESH)) {
            if (const auto* tasks = SKSE::GetTaskInterface()) {
                g_switchesQueued.store(true, std::memory_order_release);
                lastSync = now;
                tasks->AddTask([]() {
                    RefreshSwitches();
                    g_switchesQueued.store(false, std::memory_order_release);
                });
            }
        }
        return g_switchesSynced.load(std::memory_order_acquire);
    }

    std::int32_t GetRawDrawbackStage() noexcept
    {
        if (!Racials::Internal::OnMainThread()) {
            return g_cachedDrawbackStage.load(std::memory_order_acquire);
        }

        if (!Racials::Internal::InActiveGame() || !Menu::RacialNegativesEnabled()) {
            g_cachedDrawbackStage.store(2, std::memory_order_release);
            return 2;
        }

        auto* player = RE::PlayerCharacter::GetSingleton();
        auto* race = player ? player->GetRace() : nullptr;
        if (!race) {
            g_cachedDrawbackStage.store(2, std::memory_order_release);
            return 2;
        }

        bool versatileActive = false;
        if (g_cardForms.versatileTrait && g_apprenticePatchLoaded) {
            if (auto* magicTarget = player->AsMagicTarget();
                magicTarget && magicTarget->HasMagicEffectWithKeyword(g_cardForms.versatileTrait, nullptr)) {
                bool anyRacialPerk = false;
                for (auto* perk : g_racialPerks) {
                    if (perk && player->HasPerk(perk)) {
                        anyRacialPerk = true;
                        break;
                    }
                }
                versatileActive = !anyRacialPerk;
            }
        }
        if (versatileActive) {
            g_cachedDrawbackStage.store(2, std::memory_order_release);
            return 2;
        }

        const char* edid = race->GetFormEditorID();
        const std::string_view baseRace = StripVampireSuffix(edid ? edid : "");
        const auto& specs = RaceSpecs();
        const auto spec = std::ranges::find(specs, baseRace, &RaceSpec::raceEditorID);
        if (spec == specs.end()) {
            g_cachedDrawbackStage.store(2, std::memory_order_release);
            return 2;
        }

        const bool masteryOn = Menu::DrawbackMasteryEnabled();
        std::int32_t stage = 2;
        for (const auto& drawback : spec->drawbacks) {
            if (drawback.greenPact) {
                continue;
            }
            const auto tier = ComputeRawDrawbackTier(player, drawback, g_cardForms, true, masteryOn, g_poePatchLoaded,
                                                     g_adamantPatchLoaded, g_handToHandPatchLoaded, false);
            stage = std::min(stage, tier);
        }
        g_cachedDrawbackStage.store(stage, std::memory_order_release);
        return stage;
    }
}
