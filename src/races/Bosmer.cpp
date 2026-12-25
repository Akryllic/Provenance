#include "PCH.h"
#include "RacialsInternal.h"

#include <algorithm>

#include "GreenPact.h"
#include "Menu.h"
#include "TargetOverlay.h"
#include "Vfx.h"

namespace
{
    namespace Hub = Racials::Internal;

    constexpr std::int32_t BOSMER_MAX_STACKS = 4;

    struct Forms
    {
        RE::BGSPerk* perk{ nullptr };
        RE::SpellItem* markSpell{ nullptr };
        RE::SpellItem* pactStaminaSpell{ nullptr };
        RE::SpellItem* oathPenaltySpell{ nullptr };
        RE::BGSListForm* veggieFoods{ nullptr };
    };

    Forms g_forms;

    RE::ActorValue g_stacksAV{ RE::ActorValue::kNone };
    bool g_castingOwnSpell{ false };
    RE::ActorHandle g_markedTarget{};
    std::uint64_t g_sessionGen{ 0 };

    struct OwnCastGuard
    {
        bool prev{ false };
        OwnCastGuard() : prev(g_castingOwnSpell) { g_castingOwnSpell = true; }
        ~OwnCastGuard() { g_castingOwnSpell = prev; }
    };

    [[nodiscard]] RE::ActorPtr LiveMarkedTarget()
    {
        if (!g_forms.markSpell) return {};

        auto target = g_markedTarget.get();
        if (!target || target->IsDead() || !Hub::HasActiveEffectFrom(target.get(), g_forms.markSpell)) {
            g_markedTarget.reset();
            return {};
        }
        return target;
    }

    // Defer the stack spend to the next task tick so EP 35 always sees the final stack on enchanted or Precision hits
    void DeferPounceSpend(RE::Actor* a_actor)
    {
        if (!a_actor) return;
        // Stamp the shared debounce now so an Any Source task from an enchanted weapon on this swing cannot gain before the spend runs
        if (a_actor == Hub::Player()) {
            Hub::NoteMomentumChange();
        }
        const auto handle = a_actor->GetHandle();
        const auto gen = g_sessionGen;
        if (const auto* tasks = SKSE::GetTaskInterface()) {
            tasks->AddTask([handle, gen]() {
                if (gen != g_sessionGen) return;
                if (auto actor = handle.get()) {
                    const auto cur = Hub::GetStacks(actor.get(), g_stacksAV);
                    if (cur > 0) {
                        Hub::SetStacks(actor.get(), g_stacksAV, cur - 1, BOSMER_MAX_STACKS, "Green Pact",
                                       "Hunter's Pounce on marked prey");
                    }
                }
            });
            return;
        }
        const auto cur = Hub::GetStacks(a_actor, g_stacksAV);
        if (cur > 0) {
            Hub::SetStacks(a_actor, g_stacksAV, cur - 1, BOSMER_MAX_STACKS, "Green Pact",
                           "Hunter's Pounce on marked prey");
        }
    }

    // Brands or refreshes Mark of the Horn and returns whether the target already carried it
    bool ApplyMark(RE::Actor* a_bosmer, RE::Actor* a_victim)
    {
        const bool wasMarked = g_forms.markSpell && Hub::HasActiveEffectFrom(a_victim, g_forms.markSpell);
        if (!g_forms.markSpell || Hub::IsBrawlActive(a_bosmer, a_victim)) return wasMarked;

        {
            OwnCastGuard guard;
            Hub::CastOn(g_forms.markSpell, a_bosmer, a_victim);
        }
        g_markedTarget = a_victim->GetHandle();
        TargetOverlay::Track(a_victim, TargetOverlay::Kind::kBosmerMark, g_forms.markSpell, 6.0f);
        Vfx::PlayBosmerMark(a_victim);
        Hub::MarkHudDirty();
        logger::debug("power: Mark of the Horn {} on {}", wasMarked ? "refreshed" : "branded", Hub::Who(a_victim));
        return wasMarked;
    }
}

namespace Racials::Bosmer
{
    void LoadForms()
    {
        g_forms = {};
        g_forms.perk = Hub::Resolve<RE::BGSPerk>("Apo_Prov_Bosmer_GreenPactPerk", 0xD02, Hub::AB_PLUGIN);
        g_forms.markSpell = Hub::Resolve<RE::SpellItem>("Apo_Prov_Bosmer_MarkSpell", 0xD03, Hub::AB_PLUGIN);
        g_forms.pactStaminaSpell =
            Hub::Resolve<RE::SpellItem>("Apo_Prov_Bosmer_PactStaminaSpell", 0xD06, Hub::AB_PLUGIN);
        g_forms.oathPenaltySpell =
            Hub::Resolve<RE::SpellItem>("Apo_Prov_Bosmer_OathPenaltySpell", 0xD08, Hub::AB_PLUGIN);
        g_forms.veggieFoods =
            Hub::Resolve<RE::BGSListForm>("Apo_Prov_Bosmer_VeggieFoodsList", 0xD10, Hub::AB_PLUGIN);
    }

    bool ResolveExtraValues(bool a_avgPresent)
    {
        g_stacksAV = RE::ActorValue::kNone;
        if (!a_avgPresent) return false;

        g_stacksAV = Hub::ResolveExtraValue("Apo_GreenPactStacks");
        if (g_stacksAV == RE::ActorValue::kNone) {
            logger::error("Racials: AVG did not know Apo_GreenPactStacks, Green Pact cadence is inert.");
            return false;
        }

        logger::info("Racials: Green Pact resolved, av {}.", static_cast<int>(g_stacksAV));
        return true;
    }

    void OnGameLoaded()
    {
        ++g_sessionGen;
        g_castingOwnSpell = false;
        g_markedTarget.reset();
    }

    bool HasDecayingStacks(RE::Actor* a_player)
    {
        return Hub::GetStacks(a_player, g_stacksAV) > 0;
    }

    void DecayStep(RE::Actor* a_player)
    {
        const auto stacks = Hub::GetStacks(a_player, g_stacksAV);
        if (stacks > 0) {
            Hub::SetStacks(a_player, g_stacksAV, stacks - 1, BOSMER_MAX_STACKS, "Green Pact",
                           "cooling out of combat", false);
        }
    }

    void OnLeaveCombat(RE::Actor* a_actor)
    {
        if (a_actor == Hub::Player()) {
            g_markedTarget.reset();
        }
        Hub::SetStacks(a_actor, g_stacksAV, 0, BOSMER_MAX_STACKS, "Green Pact", "left combat", false);
    }

    void OnHitDealt(const Internal::HitContext& a_hit)
    {
        if (g_castingOwnSpell || !a_hit.byPlayer || !a_hit.liveVictim || a_hit.bashed) return;
        if (!Hub::HasPerk(a_hit.aggressor, g_forms.perk)) return;

        if (a_hit.bowHit) {
            const auto stacksBefore = Hub::GetStacks(a_hit.aggressor, g_stacksAV);
            const bool wasMarked = ApplyMark(a_hit.aggressor, a_hit.victim);

            if (stacksBefore >= BOSMER_MAX_STACKS && wasMarked) {
                Hub::NoteMomentumChange();
                if (g_forms.pactStaminaSpell) {
                    OwnCastGuard guard;
                    Hub::CastOn(g_forms.pactStaminaSpell, a_hit.aggressor, a_hit.aggressor);
                }
                Vfx::PlayBosmerPactShot(a_hit.victim);
                logger::debug("power: Pact Shot restored 10 Stamina on {}", Hub::Who(a_hit.victim));
            } else {
                Hub::BumpStacks(a_hit.aggressor, g_stacksAV, BOSMER_MAX_STACKS, "Green Pact", "bow hit");
            }
            return;
        }

        if (a_hit.meleeWeaponHit) {
            const auto stacksBefore = Hub::GetStacks(a_hit.aggressor, g_stacksAV);
            if (stacksBefore <= 0) return;

            const bool isMarked = g_forms.markSpell && Hub::HasActiveEffectFrom(a_hit.victim, g_forms.markSpell);
            if (isMarked) {
                Vfx::PlayBosmerPounce(a_hit.victim);
                DeferPounceSpend(a_hit.aggressor);
            } else if (!Hub::AnySourceMode()) {
                // Any Source lets an unmarked strike mark and build instead of breaking the hunt
                Hub::SetStacks(a_hit.aggressor, g_stacksAV, 0, BOSMER_MAX_STACKS, "Green Pact",
                               "melee hit on unmarked target");
            }
        }
    }

    void OnEquip(const Internal::EquipContext& a_equip)
    {
        if (!a_equip.isPlayer || !a_equip.base || !a_equip.equipped) return;

        auto* potion = a_equip.base->As<RE::AlchemyItem>();
        if (!potion || !potion->IsFood()) return;

        if (!Hub::HasPerk(a_equip.actor, g_forms.perk) || !Menu::RacialNegativesEnabled() ||
            GreenPact::CurrentMode() == GreenPact::Mode::kOff) {
            return;
        }

        // You can't refuse food after it's eaten, so the penalty always fires on forbidden plant foods
        if (g_forms.veggieFoods && g_forms.veggieFoods->HasForm(potion)) {
            {
                OwnCastGuard guard;
                Hub::CastOn(g_forms.oathPenaltySpell, a_equip.actor, a_equip.actor);
            }
            const char* name = potion->GetName();
            GreenPact::RecordViolation(a_equip.actor, potion->GetFormID(), name ? name : "Forbidden Food", true);
            Hub::MarkHudDirty();
            logger::debug("power: Green Pact broken by eating {}", name ? name : "<unnamed>");
            return;
        }

        GreenPact::RecordAllowedFood(a_equip.actor, potion);
    }

    void ClearOathPenalty()
    {
        GreenPact::OnOathPenaltyCleared();
        if (auto* player = Hub::Player(); player && g_forms.oathPenaltySpell) {
            Hub::DispelEffectsFrom(player, g_forms.oathPenaltySpell);
            Hub::MarkHudDirty();
        }
    }

    bool ReadHud(RE::Actor* a_player, Hud::Reading& a_out)
    {
        if (g_stacksAV == RE::ActorValue::kNone || !Hub::HasPerk(a_player, g_forms.perk)) {
            return false;
        }

        a_out.counter = Hud::Counter::kGreenPact;
        a_out.value = Hub::GetStacks(a_player, g_stacksAV);
        a_out.max = BOSMER_MAX_STACKS;
        a_out.lit = a_out.value >= a_out.max;

        if (g_forms.markSpell) {
            auto marked = g_markedTarget.get();
            const auto mark = (marked && !marked->IsDead())
                                  ? Hub::ActiveEffectTiming(marked.get(), g_forms.markSpell)
                                  : Hub::EffectTiming{};
            if (mark.fraction >= 0.0f) {
                a_out.crisis = true;
                a_out.ticking = true;
                a_out.timerFrac = mark.fraction;
                a_out.timerSeconds = mark.remaining;
            } else if (g_markedTarget) {
                g_markedTarget.reset();
            }
        }
        return true;
    }

    void FillSnapshot(RE::Actor* a_player, Snapshot& a_out)
    {
        a_out.greenPactReady = g_stacksAV != RE::ActorValue::kNone;
        a_out.bosmerStacks = Hub::GetStacks(a_player, g_stacksAV);
        a_out.markActive = LiveMarkedTarget() != nullptr;
        a_out.oathBrokenActive =
            g_forms.oathPenaltySpell && Hub::HasActiveEffectFrom(a_player, g_forms.oathPenaltySpell);
    }

    void DebugSetStacks(std::int32_t a_value)
    {
        Hub::SetStacks(Hub::Player(), g_stacksAV, a_value, BOSMER_MAX_STACKS, "Green Pact",
                       "set from the Debug page");
    }

    bool AddMomentum(RE::Actor* a_player, std::int32_t a_stacks)
    {
        if (g_stacksAV == RE::ActorValue::kNone || !Hub::HasPerk(a_player, g_forms.perk)) return false;
        const auto cur = Hub::GetStacks(a_player, g_stacksAV);
        Hub::SetStacks(a_player, g_stacksAV, cur + a_stacks, BOSMER_MAX_STACKS, "Green Pact", "external API");
        return true;
    }

    // Bow hits mark and build in OnHitDealt; any other hostile hit or offensive spell marks the target and adds a stack.
    // A melee strike on marked prey with stacks already spent one on Hunter's Pounce, so it adds nothing back.
    bool OnAnySource(const Internal::AnySourceContext& a_ctx)
    {
        if (g_castingOwnSpell || g_stacksAV == RE::ActorValue::kNone || !Hub::HasPerk(a_ctx.player, g_forms.perk)) {
            return false;
        }
        if (a_ctx.bowHit && !a_ctx.bashed) return false;

        const auto stacks = Hub::GetStacks(a_ctx.player, g_stacksAV);
        const bool marked = g_forms.markSpell && Hub::HasActiveEffectFrom(a_ctx.victim, g_forms.markSpell);
        if (a_ctx.meleeWeaponHit && !a_ctx.bashed && marked && stacks > 0) return false;

        ApplyMark(a_ctx.player, a_ctx.victim);
        if (stacks < BOSMER_MAX_STACKS) {
            Hub::BumpStacks(a_ctx.player, g_stacksAV, BOSMER_MAX_STACKS, "Green Pact",
                            a_ctx.magic ? "any-source offensive magic" : "any-source hit");
        }
        return true;
    }
}
