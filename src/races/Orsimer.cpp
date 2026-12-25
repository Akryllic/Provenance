#include "PCH.h"
#include "RacialsInternal.h"

#include <algorithm>
#include <atomic>
#include <chrono>

#pragma warning(push)
#pragma warning(disable : 4189)  // unreferenced local, third-party header at /W4
#include "Precision-API.h"
#pragma warning(pop)

#include "Menu.h"
#include "Notify.h"
#include "Vfx.h"

namespace
{
    namespace Hub = Racials::Internal;

    constexpr std::int32_t ORC_MAX_STACKS = 6;

    // Power attacks only spend Oath-Forged once battle drives Health below 70%
    constexpr float BLOODTHIRST_SPEND_HEALTH = 0.70f;

    // Share of missing Health restored at six stacks (6% per stack), scaling down linearly with stacks held
    constexpr float BLOODTHIRST_SPEND_MISSING = 0.36f;

    // Converts the slider's max-Health share into a share of the blow's damage (8% at default 1.5% slider)
    constexpr float BLOODTHIRST_DAMAGE_SCALE = 16.0f / 3.0f;

    // Caps Precision per-hit healing at 1.25x the max-Health share (1.875% max Health at default 1.5% slider)
    constexpr float BLOODTHIRST_PRECISION_CAP_RATIO = 1.25f;

    // A cleaving swing that strikes several actors still counts as one attack for stacks and Onryo Dread
    constexpr float OATHFORGED_SWING_GAP = 0.25f;

    constexpr const char* BLOODTHIRST_SPEND_MESSAGE = "Mauloch keeps the oath.";

    struct Forms
    {
        RE::BGSPerk* perk{ nullptr };
        RE::SpellItem* bloodthirstHealSpell{ nullptr };
        RE::SpellItem* pariahSpell{ nullptr };
        RE::BGSListForm* bloodless{ nullptr };
    };

    Forms g_forms;

    RE::ActorValue g_orcStacksAV{ RE::ActorValue::kNone };

    // Once Precision takes our callbacks it drives Orsimer melee hits directly, since it has the real damage figure
    bool g_precisionDriving{ false };

    // Both counters only move while Precision drives, so a growing gap means it is not seeing some melee hits
    std::atomic<std::uint64_t> g_precisionHits{ 0 };
    std::uint64_t g_vanillaMeleeSeen{ 0 };

    // Records whether Precision's target was alive before DealDamage ran, so killing blows still count while corpses stay excluded (ersh1/Precision/src/PendingHit.cpp:50-51,228-232)
    std::atomic<RE::FormID> g_preHitAliveTarget{ 0 };

    std::chrono::steady_clock::time_point g_lastSwing{};

    [[nodiscard]] float BloodthirstFromMaxHealth(RE::Actor* a_orc, std::int32_t a_stacks)
    {
        if (!a_orc || a_stacks <= 0) return 0.0f;

        const float atFullStacks = Menu::BloodthirstFraction();
        if (atFullStacks <= 0.0f) return 0.0f;

        const float maxHealth = a_orc->GetActorValueMax(RE::ActorValue::kHealth);
        return maxHealth * atFullStacks * static_cast<float>(a_stacks) / static_cast<float>(ORC_MAX_STACKS);
    }

    [[nodiscard]] float BloodthirstFromDamage(RE::Actor* a_orc, std::int32_t a_stacks, float a_damage)
    {
        if (!a_orc || a_stacks <= 0 || a_damage <= 0.0f) return 0.0f;

        const float slider = Menu::BloodthirstFraction();
        if (slider <= 0.0f) return 0.0f;

        const float stackFrac = static_cast<float>(a_stacks) / static_cast<float>(ORC_MAX_STACKS);
        const float rawHeal = a_damage * (slider * BLOODTHIRST_DAMAGE_SCALE) * stackFrac;
        const float maxHealth = a_orc->GetActorValueMax(RE::ActorValue::kHealth);
        const float capHeal = maxHealth * (slider * BLOODTHIRST_PRECISION_CAP_RATIO) * stackFrac;
        return std::min(rawHeal, capHeal);
    }

    [[nodiscard]] float BloodthirstSpendAmount(RE::Actor* a_orc, std::int32_t a_stacks)
    {
        if (!a_orc || a_stacks <= 0) return 0.0f;

        const float maxHealth = a_orc->GetActorValueMax(RE::ActorValue::kHealth);
        const float currentHealth = a_orc->AsActorValueOwner()->GetActorValue(RE::ActorValue::kHealth);
        const float missing = std::max(0.0f, maxHealth - currentHealth);
        return missing * BLOODTHIRST_SPEND_MISSING * static_cast<float>(a_stacks) / static_cast<float>(ORC_MAX_STACKS);
    }

    void HandleMeleeHit(RE::Actor* a_orc, RE::Actor* a_victim, bool a_powerAttack, bool a_hasDamage, float a_damage,
                        bool a_fromPrecision)
    {
        const auto now = std::chrono::steady_clock::now();
        const bool isPlayer = a_orc == Hub::Player();
        const bool sameSwing = isPlayer && g_lastSwing != std::chrono::steady_clock::time_point{} &&
                               std::chrono::duration<float>(now - g_lastSwing).count() < OATHFORGED_SWING_GAP;
        const auto stacksBefore = Hub::GetStacks(a_orc, g_orcStacksAV);
        const bool isBloodless = Hub::ActorMatchesList(a_victim, g_forms.bloodless);

        // One cleaving swing only runs its stack, Onryo Dread and Bloodthirst Spend check once
        if (!sameSwing) {
            // Read before spending or bumping, so a 6-stack power attack triggers Onryo Dread even if it spends the stack or lands above 70% Health
            if (a_powerAttack && stacksBefore >= ORC_MAX_STACKS && !Hub::IsBrawlActive(a_orc, a_victim)) {
                Hub::TriggerOnryoDread(a_orc, false, a_fromPrecision);
            }

            // Bloodthirst Spend: only power attacks below 70% Health with stacks on a living foe spend the stack
            if (a_powerAttack && stacksBefore > 0) {
                const float healthPct = Hub::GetActorValuePercentage(a_orc, RE::ActorValue::kHealth);
                if (healthPct < BLOODTHIRST_SPEND_HEALTH) {
                    if (!isBloodless) {
                        const float restore = BloodthirstSpendAmount(a_orc, stacksBefore);
                        if (isPlayer) {
                            g_lastSwing = now;
                        }
                        Hub::SetStacks(a_orc, g_orcStacksAV, 0, ORC_MAX_STACKS, "Oath-Forged",
                                       "spent on Bloodthirst power attack");

                        if (restore > 0.0f && g_forms.bloodthirstHealSpell) {
                            Hub::CastOnWithMagnitude(g_forms.bloodthirstHealSpell, a_orc, a_orc, restore);
                        }
                        if (g_forms.pariahSpell) {
                            Hub::CastOn(g_forms.pariahSpell, a_orc, a_orc);
                        }
                        Vfx::PlayOrsimerBloodthirstSpend(a_orc, a_victim, a_fromPrecision);
                        if (isPlayer) {
                            Hub::RecordCrisisSurge();
                            Notify::Show(BLOODTHIRST_SPEND_MESSAGE);
                        }
                        logger::debug("power: Bloodthirst spent {} stacks at {:.0f}% health for {:.1f} health and 5s Unbroken Pariah",
                                      stacksBefore, healthPct * 100.0f, restore);
                        return;
                    }
                    logger::debug("power: Bloodthirst spend declined, {} is bloodless", Hub::Who(a_victim));
                }
            }

            if (isPlayer) {
                g_lastSwing = now;
            }
            Hub::BumpStacks(a_orc, g_orcStacksAV, ORC_MAX_STACKS, "Oath-Forged",
                            a_powerAttack ? "power attack dealt" : "melee hit dealt");
        } else {
            logger::debug("stack: Oath-Forged cleave hit kept on same swing");
        }

        if (isBloodless) {
            logger::debug("power: Bloodthirst declined, {} is bloodless", Hub::Who(a_victim));
            return;
        }

        // Read after the bump, so the first swing of a fight already returns its one stack
        const auto stacks = Hub::GetStacks(a_orc, g_orcStacksAV);
        const float restore =
            a_hasDamage ? BloodthirstFromDamage(a_orc, stacks, a_damage) : BloodthirstFromMaxHealth(a_orc, stacks);
        if (restore <= 0.0f) return;

        // Direct kDamage restore bypasses AbsorbChance and the Orsimer healing spell drawback without per-hit spell overhead
        a_orc->AsActorValueOwner()->ModActorValue(RE::ACTOR_VALUE_MODIFIERS::kDamage, RE::ActorValue::kHealth,
                                                  restore);
        if (a_hasDamage) {
            logger::debug("power: Bloodthirst, {} stacks returned {:.1f} health from {:.1f} damage", stacks, restore,
                          a_damage);
        } else {
            logger::debug("power: Bloodthirst, {} stacks returned {:.1f} health", stacks, restore);
        }
    }

    PRECISION_API::PreHitCallbackReturn OnPrecisionPreHit(const PRECISION_API::PrecisionHitData& a_hit)
    {
        g_preHitAliveTarget.store(0, std::memory_order_relaxed);
        if (!Hub::IsReady()) return {};

        auto* aggressor = a_hit.attacker;
        if (!aggressor || !Hub::HasPerk(aggressor, g_forms.perk)) return {};

        auto* victim = a_hit.target ? a_hit.target->As<RE::Actor>() : nullptr;
        if (victim && victim != aggressor && !victim->IsDead()) {
            g_preHitAliveTarget.store(victim->GetFormID(), std::memory_order_relaxed);
        }
        return {};
    }

    // Precision's figure is the engine's computed damage, not health removed, so an overkill still pays out in full (ersh1/Precision/src/PendingHit.cpp:213-231)
    void OnPrecisionHit(const PRECISION_API::PrecisionHitData& a_hit, const RE::HitData& a_hitData)
    {
        const auto preHitAlive = g_preHitAliveTarget.exchange(0, std::memory_order_relaxed);

        if (!Hub::IsReady()) return;

        auto* aggressor = a_hit.attacker;
        if (!aggressor || !Hub::HasPerk(aggressor, g_forms.perk)) return;
        if (a_hitData.flags.any(RE::HitData::Flag::kBlocked, RE::HitData::Flag::kBash)) return;

        auto* victim = a_hit.target ? a_hit.target->As<RE::Actor>() : nullptr;
        if (!victim || victim == aggressor) return;

        const bool wasAlive = !victim->IsDead() || victim->GetFormID() == preHitAlive;
        if (!wasAlive) return;

        g_precisionHits.fetch_add(1, std::memory_order_relaxed);

        const bool powerAttack = a_hitData.flags.any(RE::HitData::Flag::kPowerAttack);
        HandleMeleeHit(aggressor, victim, powerAttack, true, a_hitData.totalDamage, true);
    }

    void RegisterPrecision()
    {
        auto* api = static_cast<PRECISION_API::IVPrecision1*>(
            // V1 has both AddPreHitCallback and AddPostHitCallback, asking for a newer version than installed returns null
            PRECISION_API::RequestPluginAPI(PRECISION_API::InterfaceVersion::V1));
        if (!api) {
            logger::info("Racials: Precision not found, Bloodthirst uses the max health fallback.");
            return;
        }

        const auto handle = SKSE::GetPluginHandle();
        const auto postRes = api->AddPostHitCallback(handle, OnPrecisionHit);
        if (postRes != PRECISION_API::APIResult::OK) {
            logger::warn("Racials: Precision refused the post hit callback ({}), staying on the fallback.",
                         static_cast<int>(postRes));
            return;
        }

        const auto preRes = api->AddPreHitCallback(handle, OnPrecisionPreHit);
        if (preRes != PRECISION_API::APIResult::OK) {
            api->RemovePostHitCallback(handle);
            logger::warn("Racials: Precision refused the pre hit callback ({}), removed post callback and staying on the fallback.",
                         static_cast<int>(preRes));
            return;
        }

        g_precisionDriving = true;
        logger::info("Racials: Precision drives Bloodthirst, trickle scales with damage dealt.");
    }
}

namespace Racials::Orsimer
{
    void LoadForms()
    {
        g_forms = {};
        g_forms.perk = Hub::Resolve<RE::BGSPerk>("Apo_Prov_Orsimer_OathForgedPerk", 0xC02, Hub::AB_PLUGIN);
        g_forms.bloodthirstHealSpell =
            Hub::Resolve<RE::SpellItem>("Apo_Prov_Orsimer_BloodthirstHealSpell", 0xC03, Hub::AB_PLUGIN);
        g_forms.pariahSpell = Hub::Resolve<RE::SpellItem>("Apo_Prov_Orsimer_PariahSpell", 0xC05, Hub::AB_PLUGIN);
        g_forms.bloodless = Hub::Resolve<RE::BGSListForm>("Apo_Prov_Orsimer_BloodlessList", 0xC07, Hub::AB_PLUGIN);
    }

    bool ResolveExtraValues(bool a_avgPresent)
    {
        g_orcStacksAV = RE::ActorValue::kNone;
        if (!a_avgPresent) return false;

        g_orcStacksAV = Hub::ResolveExtraValue("Apo_OathForgedStacks");
        if (g_orcStacksAV == RE::ActorValue::kNone) {
            logger::error("Racials: AVG did not know Apo_OathForgedStacks, Oath-Forged is inert.");
            return false;
        }

        logger::info("Racials: Oath-Forged resolved, av {}.", static_cast<int>(g_orcStacksAV));
        return true;
    }

    void Register()
    {
        RegisterPrecision();
    }

    void OnGameLoaded()
    {
        g_preHitAliveTarget.store(0, std::memory_order_relaxed);
        g_lastSwing = {};
    }

    bool HasRacialPerk(RE::Actor* a_actor)
    {
        return Hub::HasPerk(a_actor, g_forms.perk);
    }

    void OnOutOfCombatTick(RE::Actor*, bool a_firstPeaceFrame)
    {
        // Reports once per fight on the first frame out of combat, a gap means Precision missed some hits
        if (g_precisionDriving && a_firstPeaceFrame && g_vanillaMeleeSeen > 0) {
            logger::debug("bloodthirst driver: Precision {} of {} eligible melee hits",
                          g_precisionHits.load(std::memory_order_relaxed), g_vanillaMeleeSeen);
        }
    }

    bool HasDecayingStacks(RE::Actor* a_player)
    {
        return Hub::GetStacks(a_player, g_orcStacksAV) > 0;
    }

    void DecayStep(RE::Actor* a_player)
    {
        const auto orc = Hub::GetStacks(a_player, g_orcStacksAV);
        if (orc > 0) {
            Hub::SetStacks(a_player, g_orcStacksAV, orc - 1, ORC_MAX_STACKS, "Oath-Forged", "cooling out of combat",
                           false);
        }
    }

    void OnLeaveCombat(RE::Actor* a_actor)
    {
        Hub::SetStacks(a_actor, g_orcStacksAV, 0, ORC_MAX_STACKS, "Oath-Forged", "left combat", false);
    }

    void OnHitDealt(const Internal::HitContext& a_hit)
    {
        if (a_hit.blocked || a_hit.bashed) return;
        const bool bowEligible = a_hit.byPlayer && a_hit.bowHit && Hub::AnyWeaponMode();
        if (!a_hit.meleeWeaponHit && !bowEligible) return;
        if (!Hub::HasPerk(a_hit.aggressor, g_forms.perk)) return;

        // Precision only hooks melee swings, so bow hits in Any Weapon and Any Source always drive through TESHitEvent
        if (g_precisionDriving && a_hit.meleeWeaponHit) {
            if (a_hit.liveVictim) {
                ++g_vanillaMeleeSeen;
            }
            return;
        }

        if (a_hit.liveVictim) {
            HandleMeleeHit(a_hit.aggressor, a_hit.victim, a_hit.powerAttack, false, 0.0f, false);
        } else if (a_hit.byPlayer) {
            // Logs which part of liveVictim failed, otherwise a corpse, a barrel and the player all look the same
            logger::debug("stack: no Oath-Forged, victim {}",
                          !a_hit.victim                     ? "is not an actor"
                          : a_hit.victim == a_hit.aggressor ? "is the aggressor"
                                                            : "is already dead");
        }
    }

    void OnHitTaken(const Internal::IncomingHitContext& a_hit)
    {
        if (!a_hit.meleeWeaponHit || a_hit.blocked) return;
        if (!Hub::HasPerk(a_hit.victim, g_forms.perk)) return;

        Hub::BumpStacks(a_hit.victim, g_orcStacksAV, ORC_MAX_STACKS, "Oath-Forged", "melee hit taken");
    }

    bool ReadHud(RE::Actor* a_player, Hud::Reading& a_out)
    {
        if (g_orcStacksAV == RE::ActorValue::kNone || !Hub::HasPerk(a_player, g_forms.perk)) {
            return false;
        }

        a_out.counter = Hud::Counter::kOathForged;
        a_out.value = Hub::GetStacks(a_player, g_orcStacksAV);
        a_out.max = ORC_MAX_STACKS;
        a_out.lit = a_out.value >= a_out.max;

        const auto pariah = Hub::ActiveEffectTiming(a_player, g_forms.pariahSpell);
        if (pariah.fraction >= 0.0f) {
            a_out.crisis = true;
            a_out.ticking = true;
            a_out.timerFrac = pariah.fraction;
            a_out.timerSeconds = pariah.remaining;
        }
        return true;
    }

    void FillSnapshot(RE::Actor* a_player, Snapshot& a_out)
    {
        a_out.oathForgedReady = Hub::IsAvgInstalled() && g_orcStacksAV != RE::ActorValue::kNone;
        a_out.orcStacks = Hub::GetStacks(a_player, g_orcStacksAV);
        a_out.pariahActive = Hub::HasActiveEffectFrom(a_player, g_forms.pariahSpell);
    }

    bool PrecisionDriving()
    {
        return g_precisionDriving;
    }

    float BloodthirstDamageShare()
    {
        return Menu::BloodthirstFraction() * BLOODTHIRST_DAMAGE_SCALE;
    }

    void DebugSetStacks(std::int32_t a_value)
    {
        Hub::SetStacks(Hub::Player(), g_orcStacksAV, a_value, ORC_MAX_STACKS, "Oath-Forged",
                       "set from the Debug page");
    }

    bool AddMomentum(RE::Actor* a_player, std::int32_t a_stacks)
    {
        if (g_orcStacksAV == RE::ActorValue::kNone || !Hub::HasPerk(a_player, g_forms.perk)) return false;
        const auto cur = Hub::GetStacks(a_player, g_orcStacksAV);
        Hub::SetStacks(a_player, g_orcStacksAV, cur + a_stacks, ORC_MAX_STACKS, "Oath-Forged", "external API");
        return true;
    }

    // Melee and bow hits already build through OnHitDealt or Precision, so only bashes and offensive magic add here
    bool OnAnySource(const Internal::AnySourceContext& a_ctx)
    {
        if (g_orcStacksAV == RE::ActorValue::kNone || !Hub::HasPerk(a_ctx.player, g_forms.perk)) return false;
        if ((a_ctx.meleeWeaponHit || a_ctx.bowHit) && !a_ctx.bashed) return false;
        if (Hub::GetStacks(a_ctx.player, g_orcStacksAV) >= ORC_MAX_STACKS) return false;
        Hub::BumpStacks(a_ctx.player, g_orcStacksAV, ORC_MAX_STACKS, "Oath-Forged",
                        a_ctx.magic ? "any-source offensive magic" : "any-source bash");
        return true;
    }
}
