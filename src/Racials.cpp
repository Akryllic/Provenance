#include "PCH.h"
#include "Racials.h"
#include "RacialSinks.h"
#include "RacialsInternal.h"

#include <algorithm>
#include <array>
#include <string>
#include <vector>

// The AVG API reaches for GetModuleHandle and GetProcAddress, which CommonLibSSE-NG does not pull in
#include <Windows.h>

#pragma warning(push)
#pragma warning(disable : 4100)  // unreferenced parameter, third-party header at /W4
#include "AVG/API_ActorValueGenerator.h"
#pragma warning(pop)

#include "CallSite.h"
#include "Hud.h"

namespace
{
    namespace Hub = Racials::Internal;

    // 15 ft, at the 0.046875 ft per unit Simple Spells' LuDetectMoneySCRIPT divides by to turn feet into units
    constexpr float ONRYO_RADIUS = 320.0f;

    // The HUD only needs a fresh reading ten times a second, and each one costs a perk check
    constexpr float HUD_INTERVAL = 0.1f;

    bool g_ready{ false };
    bool g_avgInstalled{ false };
    bool g_avgReady{ false };

    std::size_t g_resolved{ 0 };
    std::size_t g_missing{ 0 };

    struct SharedForms
    {
        RE::BGSKeyword* weapTypeBow{ nullptr };
        RE::BGSKeyword* weapTypeSword{ nullptr };
        RE::SpellItem* onryoDread{ nullptr };
    };

    SharedForms g_sharedForms;

    float g_outOfCombatFor{ 0.0f };
    float g_decayAccum{ 0.0f };
    float g_hudAccum{ 0.0f };

    // Separate from g_outOfCombatFor, which bails on empty stacks and so never runs for a race without stacks
    float g_peaceFor{ 0.0f };
    bool g_peaceSettled{ false };

    // Latched false once all eight house-decay counters hit zero so idle frames skip eight actor value reads
    bool g_hasDecayingStacks{ false };
    bool g_postLoadStackSync{ false };
    std::size_t g_lastHudRace{ 0 };

    // Stops at the first effect a_fn returns true for
    template <class Fn>
    void ForEachEffectFrom(RE::Actor* a_actor, RE::MagicItem* a_spell, Fn&& a_fn)
    {
        if (!a_actor || !a_spell) return;

        auto* magicTarget = a_actor->AsMagicTarget();
        if (!magicTarget) return;

        auto* effects = magicTarget->GetActiveEffectList();
        if (!effects) return;

        for (auto* effect : *effects) {
            if (effect && effect->spell == a_spell && a_fn(effect)) return;
        }
    }

    [[nodiscard]] std::string ShoutName(RE::HighProcessData* a_high)
    {
        if (!a_high || !a_high->currentShout) return "<none>";
        const auto* name = a_high->currentShout->GetName();
        return (name && *name) ? name : "<unnamed>";
    }

    // What the SHOU record says this word costs, to compare against what the engine is holding
    [[nodiscard]] float RecordRecoveryTime(RE::HighProcessData* a_high)
    {
        if (!a_high || !a_high->currentShout) return 0.0f;
        const auto word = static_cast<std::int32_t>(a_high->currentShoutVariation);
        if (word < 0 || word >= RE::TESShout::VariationIDs::kTotal) return 0.0f;
        return a_high->currentShout->variations[word].recoveryTime;
    }

    // Stacks fall on a tick, because the player almost never fires a combat event
    void TickDecay(float a_delta)
    {
        if (!g_ready) return;

        auto* player = Hub::Player();
        if (!player) return;

        Racials::Sinks::TryAttachDodgeSink();
        Racials::Nord::OnTick(player);
        Racials::Altmer::OnTick(player);
        Racials::Dunmer::OnTick(player);
        Racials::Breton::OnTick(player);

        // One-shot re-check once 3D settles so saved AVG stacks loaded after kPostLoadGame still decay
        if (g_postLoadStackSync && player->Is3DLoaded()) {
            g_postLoadStackSync = false;
            g_hasDecayingStacks = true;
        }

        if (player->IsInCombat()) {
            g_outOfCombatFor = 0.0f;
            g_decayAccum = 0.0f;
            g_peaceFor = 0.0f;
            g_peaceSettled = false;
            Racials::Nord::OnCombatTick(player);
            Racials::Argonian::OnCombatTick(player);
            Racials::Dunmer::OnCombatTick(player);
            return;
        }

        if (!g_peaceSettled) {
            const bool firstPeaceFrame = g_peaceFor == 0.0f;
            g_peaceFor += a_delta;
            Racials::Nord::OnOutOfCombatTick(player, g_peaceFor);
            Racials::Argonian::OnOutOfCombatTick(player, g_peaceFor);
            Racials::Dunmer::OnOutOfCombatTick(player, g_peaceFor);
            Racials::Orsimer::OnOutOfCombatTick(player, firstPeaceFrame);
            if (g_peaceFor >= Hub::FIGHT_REARM_DELAY) {
                g_peaceSettled = true;
            }
        }

        if (!g_hasDecayingStacks) {
            g_outOfCombatFor = 0.0f;
            g_decayAccum = 0.0f;
            return;
        }

        if (!Racials::Nord::HasDecayingStacks(player) && !Racials::Argonian::HasDecayingStacks(player) &&
            !Racials::Altmer::HasDecayingStacks(player) && !Racials::Dunmer::HasDecayingStacks(player) &&
            !Racials::Imperial::HasDecayingStacks(player) && !Racials::Khajiit::HasDecayingStacks(player) &&
            !Racials::Orsimer::HasDecayingStacks(player) && !Racials::Bosmer::HasDecayingStacks(player)) {
            g_hasDecayingStacks = false;
            g_outOfCombatFor = 0.0f;
            g_decayAccum = 0.0f;
            return;
        }

        g_outOfCombatFor += a_delta;
        if (g_outOfCombatFor < Hub::DECAY_DELAY) return;

        g_decayAccum += a_delta;
        if (g_decayAccum < Hub::DECAY_INTERVAL) return;
        g_decayAccum = 0.0f;

        Racials::Nord::DecayStep(player);
        Racials::Argonian::DecayStep(player);
        Racials::Altmer::DecayStep(player);
        Racials::Dunmer::DecayStep(player);
        Racials::Imperial::DecayStep(player);
        Racials::Khajiit::DecayStep(player);
        Racials::Orsimer::DecayStep(player);
        Racials::Bosmer::DecayStep(player);
    }

    // The player only ever holds one race's counter, so try the last matched race first before scanning the rest
    [[nodiscard]] Hud::Reading ReadHud(RE::Actor* a_player)
    {
        using ReadFn = bool (*)(RE::Actor*, Hud::Reading&);
        constexpr std::array<ReadFn, 10> READERS = {
            &Racials::Nord::ReadHud,     &Racials::Argonian::ReadHud, &Racials::Altmer::ReadHud,
            &Racials::Dunmer::ReadHud,   &Racials::Imperial::ReadHud, &Racials::Khajiit::ReadHud,
            &Racials::Breton::ReadHud,   &Racials::Orsimer::ReadHud,  &Racials::Redguard::ReadHud,
            &Racials::Bosmer::ReadHud,
        };

        Hud::Reading r;
        r.inCombat = a_player->IsInCombat();

        bool found = READERS[g_lastHudRace](a_player, r);
        if (!found) {
            for (std::size_t i = 0; i < READERS.size(); ++i) {
                if (i == g_lastHudRace) continue;
                if (READERS[i](a_player, r)) {
                    g_lastHudRace = i;
                    found = true;
                    break;
                }
            }
        }
        if (!found) return r;

        if (!r.ticking && r.value > 0) {
            if (!r.inCombat) {
                if (g_outOfCombatFor < Hub::DECAY_DELAY) {
                    r.timerFrac = std::clamp(1.0f - g_outOfCombatFor / Hub::DECAY_DELAY, 0.0f, 1.0f);
                } else {
                    r.timerFrac = std::clamp(1.0f - g_decayAccum / Hub::DECAY_INTERVAL, 0.0f, 1.0f);
                }
                r.ticking = true;
            } else {
                r.timerFrac = 1.0f;
            }
        }
        return r;
    }

    void TickHud(float a_delta)
    {
        g_hudAccum += a_delta;
        if (g_hudAccum < HUD_INTERVAL) return;
        g_hudAccum = 0.0f;

        auto* player = Hub::Player();
        if (g_ready && player) {
            Racials::Redguard::SyncDodgeCost(player);
        }
        Hud::Publish(g_ready && player ? ReadHud(player) : Hud::Reading{});
    }

    // Main update call site (NoahBoddie/poison-aid/src/Hooks.h:545-548, Styyx1/STweaks-Rewrite/src/hooks.h:81)
    struct MainUpdateHook
    {
        static void thunk()
        {
            func();
            const float delta = RE::GetSecondsSinceLastFrame();
            TickDecay(delta);
            TickHud(delta);
        }

        static inline REL::Relocation<decltype(thunk)> func;
    };
}

namespace Racials::Internal
{
    void RecordFormLookup(bool a_found)
    {
        if (a_found) {
            ++g_resolved;
        } else {
            ++g_missing;
        }
    }

    bool IsReady()
    {
        return g_ready;
    }

    bool IsAvgInstalled()
    {
        return g_avgInstalled;
    }

    RE::Actor* Player()
    {
        return RE::PlayerCharacter::GetSingleton();
    }

    bool HasPerk(RE::Actor* a_actor, RE::BGSPerk* a_perk)
    {
        if (!a_actor || !a_perk) return false;
        return a_actor->HasPerk(a_perk);
    }

    const char* Who(RE::Actor* a_actor)
    {
        if (!a_actor) return "<none>";
        const auto* name = a_actor->GetName();
        return (name && *name) ? name : "<unnamed>";
    }

    // The engine's own actor value percentage function, same relocation as Styyx1/StyyxUtils/include/st-actor.h:701
    float GetActorValuePercentage(RE::Actor* a_actor, RE::ActorValue a_av)
    {
        using func_t = float (*)(RE::Actor*, RE::ActorValue);
        static REL::Relocation<func_t> func{ RELOCATION_ID(36347, 37337) };
        return func(a_actor, a_av);
    }

    void CastOn(RE::SpellItem* a_spell, RE::Actor* a_caster, RE::TESObjectREFR* a_target)
    {
        CastOnWithMagnitude(a_spell, a_caster, a_target, 0.0f);
    }

    // Magnitude override lets instant spells scale at cast time while still crediting the caster (vinymayan/PayloadInterpreter/src/payloadHandlers/spellCastHandler.cpp:63)
    void CastOnWithMagnitude(RE::SpellItem* a_spell, RE::Actor* a_caster, RE::TESObjectREFR* a_target,
                             float a_magnitude)
    {
        if (!a_spell || !a_caster) return;

        // DoCombatSpellApply has no CommonLibSSE-NG equivalent afaik, CastSpellImmediate replaces it
        if (auto* caster = a_caster->GetMagicCaster(RE::MagicSystem::CastingSource::kInstant)) {
            caster->CastSpellImmediate(a_spell, false, a_target ? a_target : a_caster, 1.0f, false, a_magnitude,
                                       a_caster);
            if (a_magnitude != 0.0f) {
                caster->magnitudeOverride = 0.0f;
            }
        }
    }

    // Collect every hostile in reach first so no cast runs while walking the process list
    void TriggerOnryoDread(RE::Actor* a_source)
    {
        if (!g_sharedForms.onryoDread || !a_source) return;

        auto* lists = RE::ProcessLists::GetSingleton();
        if (!lists) return;

        const auto origin = a_source->GetPosition();
        std::vector<RE::NiPointer<RE::Actor>> struck;

        // The high process actors, the same set Ivy's alt death calms (ItzIvy05/IvysAltDeathMod/src/CalmSystem.cpp:54-61)
        for (auto& handle : lists->highActorHandles) {
            auto actor = handle.get();
            if (!actor || actor.get() == a_source || actor->IsDead()) continue;
            if (!actor->IsHostileToActor(a_source)) continue;
            if (actor->GetPosition().GetDistance(origin) > ONRYO_RADIUS) continue;
            struck.push_back(std::move(actor));
        }

        for (const auto& actor : struck) {
            CastOn(g_sharedForms.onryoDread, a_source, actor.get());
        }
        logger::debug("power: Onryo Dread, {} enemies within 15 ft", struck.size());
    }

    RE::HighProcessData* VoiceBlock(RE::Actor* a_actor)
    {
        if (!a_actor) return nullptr;

        // currentProcess moved between 1.5 and 1.6, so it is only reachable through the accessor
        auto* process = a_actor->GetActorRuntimeData().currentProcess;
        return process ? process->high : nullptr;
    }

    // Matches on the effect's spell, so the record stays in charge of how long it lasts
    bool HasActiveEffectFrom(RE::Actor* a_actor, RE::MagicItem* a_spell)
    {
        bool found = false;
        ForEachEffectFrom(a_actor, a_spell, [&found](RE::ActiveEffect* a_effect) {
            found = !a_effect->flags.any(RE::ActiveEffect::Flag::kInactive);
            return found;
        });
        return found;
    }

    float ActiveEffectRemainingFraction(RE::Actor* a_actor, RE::MagicItem* a_spell)
    {
        float best = -1.0f;
        ForEachEffectFrom(a_actor, a_spell, [&best](RE::ActiveEffect* a_effect) {
            if (a_effect->flags.any(RE::ActiveEffect::Flag::kInactive) || a_effect->duration <= 0.0f) {
                return false;
            }
            const float rem = std::clamp(1.0f - a_effect->elapsedSeconds / a_effect->duration, 0.0f, 1.0f);
            best = std::max(best, rem);
            return false;
        });
        return best;
    }

    // Collects them first and dispels after the walk is done
    void DispelEffectsFrom(RE::Actor* a_actor, RE::MagicItem* a_spell)
    {
        std::vector<RE::ActiveEffect*> doomed;
        ForEachEffectFrom(a_actor, a_spell, [&doomed](RE::ActiveEffect* a_effect) {
            doomed.push_back(a_effect);
            return false;
        });
        for (auto* effect : doomed) {
            effect->Dispel(true);
        }
    }

    // Direct entries first since those are plain pointer compares, keywords and factions in the list need a HasKeyword or IsInFaction call each
    bool ActorMatchesList(RE::Actor* a_actor, RE::BGSListForm* a_list)
    {
        if (!a_actor || !a_list) return false;

        if (auto* race = a_actor->GetRace(); race && a_list->HasForm(race)) return true;
        if (auto* base = a_actor->GetActorBase(); base && a_list->HasForm(base)) return true;
        if (a_list->HasForm(a_actor)) return true;

        bool matched = false;
        a_list->ForEachForm([&](RE::TESForm* a_form) {
            if (auto* keyword = a_form ? a_form->As<RE::BGSKeyword>() : nullptr) {
                // Actor overrides HasKeywordHelper, so this sees keywords a runtime race swap added
                if (a_actor->HasKeyword(keyword)) matched = true;
            } else if (auto* faction = a_form ? a_form->As<RE::TESFaction>() : nullptr) {
                if (a_actor->IsInFaction(faction)) matched = true;
            }
            return matched ? RE::BSContainer::ForEachResult::kStop
                           : RE::BSContainer::ForEachResult::kContinue;
        });
        return matched;
    }

    RE::BGSKeyword* WeapTypeBow()
    {
        return g_sharedForms.weapTypeBow;
    }

    RE::BGSKeyword* WeapTypeSword()
    {
        return g_sharedForms.weapTypeSword;
    }

    // Resolve by name
    // ExtraValue::Resolve only remaps an id we already have and passes anything <= kTotal straight through (API_ActorValueGenerator.cpp:18), so an ExtraValue built from a name never resolves
    RE::ActorValue ResolveExtraValue(const char* a_name)
    {
        if (!g_avgInstalled || !a_name) return RE::ActorValue::kNone;
        const auto av = RE::GetActorValueIDFromName(a_name);
        return (av == RE::ActorValue::kNone || av == RE::ActorValue::kTotal) ? RE::ActorValue::kNone : av;
    }

    std::int32_t GetStacks(RE::Actor* a_actor, RE::ActorValue a_av)
    {
        if (!g_avgInstalled || !a_actor || a_av == RE::ActorValue::kNone) return 0;
        return static_cast<std::int32_t>(a_actor->AsActorValueOwner()->GetActorValue(a_av));
    }

    // Every stack change goes through here, so the log always shows who, which counter, and why
    void SetStacks(RE::Actor* a_actor, RE::ActorValue a_av, std::int32_t a_value, std::int32_t a_max,
                   const char* a_counter, const char* a_why)
    {
        if (!a_actor) return;
        if (!g_avgInstalled || a_av == RE::ActorValue::kNone) {
            logger::debug("stack: {} {} ignored, AVG not ready", Who(a_actor), a_counter);
            return;
        }

        const auto before = GetStacks(a_actor, a_av);
        const auto after = std::clamp(a_value, 0, a_max);
        if (before == after) {
            logger::debug("stack: {} {} already {}, {}", Who(a_actor), a_counter, after, a_why);
            return;
        }

        a_actor->AsActorValueOwner()->SetActorValue(a_av, static_cast<float>(after));

        const auto readback = GetStacks(a_actor, a_av);
        if (readback != after) {
            logger::error("stack: {} {} write failed, asked {} got {} ({})", Who(a_actor), a_counter, after, readback,
                          a_why);
            return;
        }
        if (after > 0 && a_actor == Player()) {
            g_hasDecayingStacks = true;
        }
        logger::debug("stack: {} {} {} -> {}, {}", Who(a_actor), a_counter, before, after, a_why);
    }

    void BumpStacks(RE::Actor* a_actor, RE::ActorValue a_av, std::int32_t a_max, const char* a_counter,
                    const char* a_why)
    {
        SetStacks(a_actor, a_av, GetStacks(a_actor, a_av) + 1, a_max, a_counter, a_why);
    }

    // Re-opens the out-of-combat re-arm timer if a fight-scoped crisis triggers outside combat or on load
    void WakeOutOfCombat()
    {
        g_peaceFor = 0.0f;
        g_peaceSettled = false;
    }
}

namespace Racials
{
    void LoadForms()
    {
        g_ready = false;
        g_sharedForms = {};
        g_resolved = 0;
        g_missing = 0;

        g_sharedForms.weapTypeSword = Hub::Resolve<RE::BGSKeyword>("WeapTypeSword", 0x1E711, Hub::SKYRIM_ESM);
        g_sharedForms.weapTypeBow = Hub::Resolve<RE::BGSKeyword>("WeapTypeBow", 0x1E715, Hub::SKYRIM_ESM);
        g_sharedForms.onryoDread = Hub::Resolve<RE::SpellItem>("Apo_Prov_Core_OnryoDreadSpell", 0x805, Hub::AB_PLUGIN);

        Nord::LoadForms();
        Argonian::LoadForms();
        Altmer::LoadForms();
        Dunmer::LoadForms();
        Imperial::LoadForms();
        Khajiit::LoadForms();
        Breton::LoadForms();
        Orsimer::LoadForms();
        Redguard::LoadForms();
        Bosmer::LoadForms();

        g_ready = true;
        logger::info("Racials: {} forms resolved, {} missing.", g_resolved, g_missing);
    }

    void ResolveExtraValues()
    {
        g_avgInstalled = false;
        g_avgReady = false;

        // Try the newest interface first and fall back to V1, the result only confirms AVG is there and logs its version
        // Asking for a newer version than the installed one returns null without saying why (API_ActorValueGenerator.cpp:89)
        auto* avg =
            static_cast<AVG::API::InterfaceVersion1*>(AVG::API::RequestInterface<AVG::API::InterfaceVersion3>(false));
        if (!avg) avg = AVG::API::RequestInterface<AVG::API::InterfaceVersion2>(false);
        if (!avg) avg = AVG::API::RequestInterface<AVG::API::InterfaceVersion1>(false);

        if (!avg) {
            logger::warn("Racials: Actor Value Generator did not hand out an interface, counters are inert.");
            Nord::ResolveExtraValues(false);
            Argonian::ResolveExtraValues(false);
            Altmer::ResolveExtraValues(false);
            Dunmer::ResolveExtraValues(false);
            Imperial::ResolveExtraValues(false);
            Khajiit::ResolveExtraValues(false);
            Breton::ResolveExtraValues(false);
            Orsimer::ResolveExtraValues(false);
            Redguard::ResolveExtraValues(false);
            Bosmer::ResolveExtraValues(false);
            return;
        }

        g_avgInstalled = true;
        logger::info("Racials: AVG interface version {}.", static_cast<int>(avg->GetVersion()));

        const bool mettleOk = Nord::ResolveExtraValues(true);
        const bool histSapOk = Argonian::ResolveExtraValues(true);
        const bool resonanceOk = Altmer::ResolveExtraValues(true);
        const bool cinderEdgeOk = Dunmer::ResolveExtraValues(true);
        const bool legionOk = Imperial::ResolveExtraValues(true);
        const bool lunarOk = Khajiit::ResolveExtraValues(true);
        const bool riposteOk = Breton::ResolveExtraValues(true);
        const bool oathForgedOk = Orsimer::ResolveExtraValues(true);
        Redguard::ResolveExtraValues(true);
        const bool greenPactOk = Bosmer::ResolveExtraValues(true);
        g_avgReady = mettleOk || histSapOk || resonanceOk || cinderEdgeOk || legionOk || lunarOk || riposteOk ||
                     oathForgedOk || greenPactOk;
    }

    void OnGameLoaded()
    {
        g_outOfCombatFor = 0.0f;
        g_decayAccum = 0.0f;
        g_peaceFor = 0.0f;
        g_peaceSettled = false;
        g_hasDecayingStacks = true;
        g_postLoadStackSync = true;
        g_hudAccum = 0.0f;
        g_lastHudRace = 0;
        Hud::Clear();

        Sinks::OnGameLoaded();

        Nord::OnGameLoaded();
        Argonian::OnGameLoaded();
        Altmer::OnGameLoaded();
        Dunmer::OnGameLoaded();
        Imperial::OnGameLoaded();
        Khajiit::OnGameLoaded();
        Breton::OnGameLoaded();
        Orsimer::OnGameLoaded();
        Redguard::OnGameLoaded();
        Bosmer::OnGameLoaded();

        logger::info("Racials: per-session state cleared for the loaded game.");
    }

    void Register()
    {
        Sinks::Register();
        Breton::Register();
        Orsimer::Register();

        // 1.7.104 moved this call to +0xC38 and REL::Relocate cannot tell 1.6 from 1.7 (ersh1/OpenAnimationReplacer/src/Hooks.h:20)
        // Verified across all three runtimes, patchsite 36564+0xC26/5, 1.7.104:36564+0xC38/5, 1.5.97:35565+0x743/5
        const bool ae1799 = REL::Module::IsAtLeast(SKSE::RUNTIME_SSE_1_7_99);
        REL::Relocation<std::uintptr_t> target{ RELOCATION_ID(35565, 36564),
                                                REL::Relocate(0x743, ae1799 ? 0xC38 : 0xC26) };

        const auto site = target.address();
        const auto dest = CallSite::Destination(site);
        const auto prevCallee = REL::Relocation<std::uintptr_t>{ RELOCATION_ID(21438, 21923) }.address();
        const auto nextCallee = REL::Relocation<std::uintptr_t>{ RELOCATION_ID(76765, 78641) }.address();
        const auto expectedCallee = REL::Relocation<std::uintptr_t>{ RELOCATION_ID(21400, 21873) }.address();
        // Other plugins hook this call too (ersh1/Precision/src/Hooks.h:18), so the untouched calls either side vouch for the site
        const bool anchored = CallSite::Destination(site - 5) == prevCallee ||
                              CallSite::Destination(site + 5) == nextCallee;
        if (!CallSite::Hookable(dest, expectedCallee, anchored)) {
            logger::error("Racials: stack decay, the Veloth's Pyre and Nord crisis re-arms, shouts building Mettle, "
                          "the dodge sink attach and the counter HUD are off, "
                          "SkyrimSE.exe+{:X} is not a verified main update call.",
                          site - REL::Module::get().base());
            return;
        }

        const bool chained = !CallSite::InExe(dest);
        MainUpdateHook::func = SKSE::GetTrampoline().write_call<5>(site, MainUpdateHook::thunk);
        logger::info("Racials: stack decay hooked onto the main update{}.",
                     chained ? ", behind another plugin's hook" : "");
    }

    Snapshot GetSnapshot()
    {
        Snapshot s;
        s.ready = g_ready;
        s.avgReady = g_avgReady;
        s.hitLogRemaining = Sinks::HitLogRemaining();
        s.animTagLogRemaining = Sinks::AnimTagLogRemaining();

        auto* player = Hub::Player();
        Nord::FillSnapshot(player, s);
        Argonian::FillSnapshot(player, s);
        Altmer::FillSnapshot(player, s);
        Dunmer::FillSnapshot(player, s);
        Imperial::FillSnapshot(player, s);
        Khajiit::FillSnapshot(player, s);
        Breton::FillSnapshot(player, s);
        Orsimer::FillSnapshot(player, s);
        Redguard::FillSnapshot(player, s);
        Bosmer::FillSnapshot(player, s);

        if (auto* high = Hub::VoiceBlock(player)) {
            s.voiceBlockFound = true;
            s.voiceState = static_cast<std::int32_t>(high->voiceState.underlying());
            s.shoutWord = static_cast<std::int32_t>(high->currentShoutVariation);
            s.voiceElapsed = high->voiceTimeElapsed;
            s.voiceRecovery = high->voiceRecoveryTime;
            s.shoutWordRecovery = RecordRecoveryTime(high);
            s.shoutName = ShoutName(high);
        }
        return s;
    }

    bool ShehaiActive()
    {
        return Redguard::ShehaiActive();
    }

    bool PrecisionDriving()
    {
        return Orsimer::PrecisionDriving();
    }

    float BloodthirstDamageShare()
    {
        return Orsimer::BloodthirstDamageShare();
    }

    ShehaiTuning& Shehai()
    {
        return Redguard::Shehai();
    }

    void LoadShehaiTuning()
    {
        Redguard::LoadShehaiTuning();
    }

    void ClearBosmerOathPenalty()
    {
        Bosmer::ClearOathPenalty();
    }

    void DebugSetOrcStacks(std::int32_t a_value)
    {
        Orsimer::DebugSetStacks(a_value);
    }

    void DebugSetBosmerStacks(std::int32_t a_value)
    {
        Bosmer::DebugSetStacks(a_value);
    }

    void DebugSetMettleStacks(std::int32_t a_value)
    {
        Nord::DebugSetStacks(a_value);
    }

    void DebugSetHistSapStacks(std::int32_t a_value)
    {
        Argonian::DebugSetStacks(a_value);
    }

    void DebugSetResonanceStacks(std::int32_t a_value)
    {
        Altmer::DebugSetStacks(a_value);
    }

    void DebugSetCinderEdgeStacks(std::int32_t a_value)
    {
        Dunmer::DebugSetStacks(a_value);
    }

    void DebugSetLegionStacks(std::int32_t a_value)
    {
        Imperial::DebugSetStacks(a_value);
    }

    void DebugSetLunarRhythmStacks(std::int32_t a_value)
    {
        Khajiit::DebugSetStacks(a_value);
    }

    void DebugSetRiposteStacks(std::int32_t a_value)
    {
        Breton::DebugSetStacks(a_value);
    }

    std::int32_t MettleStacks()
    {
        return Nord::Stacks(Hub::Player());
    }

    void StartHitLog(std::int32_t a_hits)
    {
        Sinks::StartHitLog(a_hits);
    }

    void StartAnimTagLog(std::int32_t a_tags)
    {
        Sinks::StartAnimTagLog(a_tags);
    }
}
