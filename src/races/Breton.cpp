#include "PCH.h"
#include "RacialsInternal.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <mutex>
#include <random>
#include <unordered_map>

#include "Notify.h"
#include "TargetOverlay.h"
#include "Vfx.h"

// The ward hit event is only forward-declared in our headers, so define its layout here
namespace RE
{
    struct TESMagicWardHitEvent
    {
        NiPointer<TESObjectREFR> target;  // 00
        NiPointer<TESObjectREFR> caster;  // 08
        FormID spell;                     // 10
        MagicSystem::WardState status;    // 14
    };
    static_assert(sizeof(TESMagicWardHitEvent) == 0x18);
}

namespace
{
    namespace Hub = Racials::Internal;

    constexpr std::int32_t BRETON_MAX_STACKS = 3;
    constexpr float RIPOSTE_DURATION = 6.0f;
    constexpr float RIPOSTE_DECAY_STEP = 2.0f;
    constexpr float SILENCE_DURATION = 2.0f;

    // One incoming spell or multi-effect spell should only build one stack
    constexpr float BRETON_GAIN_GAP = 0.25f;

    // Keep the aimed-spell carry marker briefly after impact so AoE spells boost every target they catch
    constexpr float CARRY_HIT_LINGER = 0.15f;
    constexpr float MAX_TICK_DT = 0.5f;
    constexpr std::size_t MAX_SILENCED_ACTORS = 32;

    constexpr const char* COUNTER_SEAL_MESSAGE = "Lion's Counter-Seal!";
    constexpr const char* SAR_PLUGIN = "SpellAbsorptionRework.esp";

    struct Forms
    {
        RE::BGSPerk* perk{ nullptr };
        RE::SpellItem* counterSealSelfSpell{ nullptr };
        RE::SpellItem* counterSealTargetSpell{ nullptr };
        RE::SpellItem* carrySpell{ nullptr };
        RE::EffectSetting* drainEffect{ nullptr };
        RE::EffectSetting* silenceEffect{ nullptr };
        RE::EffectSetting* sarHitEffect{ nullptr };
        RE::EffectSetting* sarHitConcEffect{ nullptr };
        RE::EffectSetting* sarStaffEffect{ nullptr };
    };

    Forms g_forms;

    RE::ActorValue g_riposteAV{ RE::ActorValue::kNone };

    bool g_castingOwnSpell{ false };
    bool g_counterSealPending{ false };
    bool g_checkOrphanedCarry{ false };
    bool g_checkSavedRiposte{ false };
    bool g_hooksInstalled{ false };
    bool g_stackTimerArmed{ false };
    bool g_carryActive{ false };
    std::atomic<bool> g_anySilenced{ false };

    std::uint64_t g_sessionId{ 0 };

    float g_stackRemaining{ 0.0f };
    float g_stackTimerMax{ RIPOSTE_DURATION };
    float g_carryRemaining{ 0.0f };

    std::chrono::steady_clock::time_point g_lastGain{};

    // Set when an Any Source gain fills the counter, so the same swing or spell cannot spend the stack it just earned
    std::chrono::steady_clock::time_point g_reachedMaxAt{};

    [[nodiscard]] bool JustReachedMax()
    {
        if (g_reachedMaxAt == std::chrono::steady_clock::time_point{}) return false;
        const float since = std::chrono::duration<float>(std::chrono::steady_clock::now() - g_reachedMaxAt).count();
        return since >= 0.0f && since < BRETON_GAIN_GAP;
    }

    std::mt19937 g_rng{ std::random_device{}() };

    std::mutex g_silenceMutex;
    std::unordered_map<RE::FormID, float> g_silencedRemaining;

    struct OwnCastGuard
    {
        bool prev{ false };
        OwnCastGuard() : prev(g_castingOwnSpell) { g_castingOwnSpell = true; }
        ~OwnCastGuard() { g_castingOwnSpell = prev; }
    };

    using CheckAbsorb_t = bool (*)(RE::MagicTarget*, RE::Actor*, RE::MagicItem*, const RE::Effect*);

    REL::Relocation<CheckAbsorb_t> g_checkAbsorb;

    [[nodiscard]] bool IsOwnEffect(const RE::EffectSetting* a_effect)
    {
        return a_effect && (a_effect == g_forms.drainEffect || a_effect == g_forms.silenceEffect);
    }

    [[nodiscard]] bool IsSarAbsorbEffect(const RE::EffectSetting* a_effect)
    {
        return a_effect && (a_effect == g_forms.sarHitEffect || a_effect == g_forms.sarHitConcEffect ||
                            a_effect == g_forms.sarStaffEffect);
    }

    [[nodiscard]] bool MagicItemIsHostile(const RE::MagicItem* a_magic)
    {
        if (!a_magic) return false;
        for (const auto* effect : a_magic->effects) {
            if (effect && effect->baseEffect && effect->baseEffect->IsHostile()) {
                return true;
            }
        }
        return false;
    }

    [[nodiscard]] bool HoldingShieldOrWeapon(RE::Actor* a_actor)
    {
        if (!a_actor) return false;
        if (auto* left = a_actor->GetEquippedObject(true)) {
            if (auto* armor = left->As<RE::TESObjectARMO>(); armor && armor->IsShield()) return true;
            if (auto* weapon = left->As<RE::TESObjectWEAP>(); weapon && !weapon->IsHandToHandMelee()) return true;
        }
        if (auto* right = a_actor->GetEquippedObject(false)) {
            if (auto* weapon = right->As<RE::TESObjectWEAP>(); weapon && !weapon->IsHandToHandMelee()) return true;
        }
        return false;
    }

    [[nodiscard]] bool IsSilencedSpellType(RE::MagicSystem::SpellType a_type)
    {
        using Type = RE::MagicSystem::SpellType;
        switch (a_type) {
        case Type::kSpell:
        case Type::kPower:
        case Type::kVoicePower:
        case Type::kLesserPower:
        case Type::kScroll:
        case Type::kStaffEnchantment:
            return true;
        default:
            return false;
        }
    }

    void TickSilenced(float a_dt)
    {
        if (!g_anySilenced.load(std::memory_order_acquire)) return;
        std::scoped_lock lock(g_silenceMutex);
        for (auto it = g_silencedRemaining.begin(); it != g_silencedRemaining.end();) {
            it->second -= a_dt;
            if (it->second <= 0.0f) {
                it = g_silencedRemaining.erase(it);
            } else {
                ++it;
            }
        }
        if (g_silencedRemaining.empty()) {
            g_anySilenced.store(false, std::memory_order_release);
        }
    }

    void SetActorSilenced(RE::FormID a_actorId, float a_duration)
    {
        std::scoped_lock lock(g_silenceMutex);
        if (g_silencedRemaining.size() >= MAX_SILENCED_ACTORS && !g_silencedRemaining.contains(a_actorId)) {
            g_silencedRemaining.clear();
        }
        g_silencedRemaining[a_actorId] = a_duration;
        g_anySilenced.store(true, std::memory_order_release);
    }

    [[nodiscard]] bool IsActorSilenced(RE::Actor* a_actor)
    {
        if (!a_actor || !g_anySilenced.load(std::memory_order_acquire)) return false;
        std::scoped_lock lock(g_silenceMutex);
        const auto it = g_silencedRemaining.find(a_actor->GetFormID());
        return it != g_silencedRemaining.end() && it->second > 0.0f;
    }

    void ClearCarry(RE::Actor* a_player, const char* a_why)
    {
        const bool hadTimer = g_carryActive;
        g_carryActive = false;
        g_carryRemaining = 0.0f;

        bool dispelled = false;
        if (a_player && g_forms.carrySpell && Hub::HasActiveEffectFrom(a_player, g_forms.carrySpell)) {
            Hub::DispelEffectsFrom(a_player, g_forms.carrySpell);
            dispelled = true;
        }

        if (dispelled) {
            logger::debug("power: Direnni Riposte carry-over dispelled ({})", a_why);
        } else if (hadTimer) {
            logger::debug("power: Direnni Riposte carry-over cleared ({})", a_why);
        }
    }

    void BuildRiposteStack(RE::Actor* a_breton, const char* a_why)
    {
        if (!a_breton || g_riposteAV == RE::ActorValue::kNone) return;
        if (!Hub::HasPerk(a_breton, g_forms.perk)) return;

        const auto now = std::chrono::steady_clock::now();
        const float since = std::chrono::duration<float>(now - g_lastGain).count();
        if (since < BRETON_GAIN_GAP) {
            logger::debug("stack: Direnni Riposte ignored ({}), {:.3f}s after the last gain", a_why, since);
            return;
        }
        g_lastGain = now;

        const auto before = Hub::GetStacks(a_breton, g_riposteAV);
        g_stackRemaining = RIPOSTE_DURATION;
        g_stackTimerMax = RIPOSTE_DURATION;
        g_stackTimerArmed = true;

        if (before < BRETON_MAX_STACKS) {
            Hub::SetStacks(a_breton, g_riposteAV, before + 1, BRETON_MAX_STACKS, "Direnni Riposte", a_why);
        } else {
            Hub::MarkHudDirty();
            logger::debug("stack: {} Direnni Riposte refreshed at {}, {}", Hub::Who(a_breton), before, a_why);
        }
    }

    void UnleashCounterSeal(RE::Actor* a_breton, RE::Actor* a_victim, const char* a_trigger, bool a_carrySpellPower)
    {
        Hub::SetStacks(a_breton, g_riposteAV, 0, BRETON_MAX_STACKS, "Direnni Riposte",
                       "spent on Lion's Counter-Seal");
        g_stackRemaining = 0.0f;
        g_stackTimerMax = RIPOSTE_DURATION;
        g_stackTimerArmed = false;

        const bool liveTarget = a_victim && !a_victim->IsDead();
        if (liveTarget) {
            SetActorSilenced(a_victim->GetFormID(), SILENCE_DURATION);
            a_victim->InterruptCast(false);
            TargetOverlay::Track(a_victim, TargetOverlay::Kind::kBretonSilence, nullptr, SILENCE_DURATION);
        }

        {
            OwnCastGuard guard;
            if (g_forms.counterSealSelfSpell) {
                Hub::CastOn(g_forms.counterSealSelfSpell, a_breton, a_breton);
            }
            if (liveTarget && g_forms.counterSealTargetSpell) {
                Hub::CastOn(g_forms.counterSealTargetSpell, a_breton, a_victim);
            }
            // Apply carry-over after Counter-Seal's own spells so only the triggering offensive spell inherits +24%
            if (a_carrySpellPower && g_forms.carrySpell) {
                Hub::CastOn(g_forms.carrySpell, a_breton, a_breton);
                g_carryActive = true;
                g_carryRemaining = CARRY_HIT_LINGER;
            }
        }

        Vfx::PlayBretonCounterSeal(a_breton, liveTarget ? a_victim : nullptr);
        Notify::Show(COUNTER_SEAL_MESSAGE);
        if (liveTarget) {
            logger::debug("power: Lion's Counter-Seal ({}) on {}, drained 40 Magicka and silenced for 2s", a_trigger,
                          Hub::Who(a_victim));
        } else {
            logger::debug("power: Lion's Counter-Seal ({}) spent on a killing blow", a_trigger);
        }
    }

    void DeferCounterSeal(RE::Actor* a_breton, RE::Actor* a_victim, const char* a_trigger, bool a_carrySpellPower)
    {
        // Both weapon hits and weapon enchantments fire before ModAttackDamage finishes, so defer the spend one task tick so 3-stack hits keep +24%
        // Stamp the shared debounce now so an Any Source task from the same hit cannot gain before the spend runs
        Hub::NoteMomentumChange();
        if (auto* tasks = SKSE::GetTaskInterface()) {
            g_counterSealPending = true;
            const auto session = g_sessionId;
            const auto victimHandle = a_victim->GetHandle();
            tasks->AddTask([session, victimHandle, a_trigger, a_carrySpellPower]() {
                if (session != g_sessionId) return;
                g_counterSealPending = false;
                if (!Hub::IsReady() || g_riposteAV == RE::ActorValue::kNone) return;
                auto* player = Hub::Player();
                if (!player || !Hub::HasPerk(player, g_forms.perk)) return;
                if (Hub::GetStacks(player, g_riposteAV) < BRETON_MAX_STACKS) return;
                auto victimRef = victimHandle.get();
                UnleashCounterSeal(player, victimRef.get(), a_trigger, a_carrySpellPower);
            });
            return;
        }

        UnleashCounterSeal(a_breton, a_victim, a_trigger, a_carrySpellPower);
    }

    // Native engine event emitted whenever a spell strikes an active Ward
    class WardHitSink : public RE::BSTEventSink<RE::TESMagicWardHitEvent>
    {
    public:
        static WardHitSink* GetSingleton()
        {
            static WardHitSink instance;
            return &instance;
        }

        RE::BSEventNotifyControl ProcessEvent(const RE::TESMagicWardHitEvent* a_event,
                                              RE::BSTEventSource<RE::TESMagicWardHitEvent>*) override
        {
            if (!a_event || !Hub::IsReady()) {
                return RE::BSEventNotifyControl::kContinue;
            }
            if (a_event->status != RE::MagicSystem::WardState::kAbsorb) {
                return RE::BSEventNotifyControl::kContinue;
            }

            auto* victim = a_event->target ? a_event->target->As<RE::Actor>() : nullptr;
            if (!victim || victim != Hub::Player()) {
                return RE::BSEventNotifyControl::kContinue;
            }
            if (a_event->caster && a_event->caster.get() == victim) {
                return RE::BSEventNotifyControl::kContinue;
            }

            // Friendly projectiles hitting a Ward also emit kAbsorb, so check the spell for a hostile effect
            auto* magic = a_event->spell ? RE::TESForm::LookupByID<RE::MagicItem>(a_event->spell) : nullptr;
            if (!MagicItemIsHostile(magic)) {
                return RE::BSEventNotifyControl::kContinue;
            }

            BuildRiposteStack(victim, "spell absorbed by Ward");
            return RE::BSEventNotifyControl::kContinue;
        }
    };

    // PlayerCharacter VTABLE[4] is MagicTarget (InTheBottle/Empyrean/src/hooks/hooks.cpp:105), and slot 0x0B is CheckAbsorb (Ghidra 1.6.1170 decomp @ 0x1406c2750)
    bool HookCheckAbsorb(RE::MagicTarget* a_this, RE::Actor* a_actor, RE::MagicItem* a_magicItem,
                         const RE::Effect* a_effect)
    {
        const bool absorbed = g_checkAbsorb(a_this, a_actor, a_magicItem, a_effect);
        if (!absorbed || !Hub::IsReady() || !a_this) {
            return absorbed;
        }

        auto* victim = a_this->GetTargetAsActor();
        if (!victim || victim != Hub::Player()) {
            return absorbed;
        }
        // Skip self-casts and friendly effects so own summons or ally heals never feed stacks
        if (a_actor == victim) {
            return absorbed;
        }
        const bool hostile = (a_effect && a_effect->baseEffect && a_effect->baseEffect->IsHostile()) ||
                             MagicItemIsHostile(a_magicItem);
        if (!hostile) {
            return absorbed;
        }

        BuildRiposteStack(victim, "innate Spell Absorption");
        return absorbed;
    }
}

namespace Racials::Breton
{
    void LoadForms()
    {
        g_forms = {};
        g_forms.perk = Hub::Resolve<RE::BGSPerk>("Apo_Prov_Breton_RipostePerk", 0xB82, Hub::AB_PLUGIN);
        g_forms.counterSealSelfSpell =
            Hub::Resolve<RE::SpellItem>("Apo_Prov_Breton_CounterSealSelfSpell", 0xB84, Hub::AB_PLUGIN);
        g_forms.counterSealTargetSpell =
            Hub::Resolve<RE::SpellItem>("Apo_Prov_Breton_CounterSealTargetSpell", 0xB87, Hub::AB_PLUGIN);
        g_forms.carrySpell = Hub::Resolve<RE::SpellItem>("Apo_Prov_Breton_CarrySpell", 0xB8A, Hub::AB_PLUGIN);
        g_forms.drainEffect =
            Hub::Resolve<RE::EffectSetting>("Apo_Prov_Breton_CounterSealDrainEffect", 0xB88, Hub::AB_PLUGIN);
        g_forms.silenceEffect =
            Hub::Resolve<RE::EffectSetting>("Apo_Prov_Breton_CounterSealSilenceEffect", 0xB89, Hub::AB_PLUGIN);

        // Optional interop for Spell Absorption Rework, which flags spells NoAbsorb and marks hostile hits with its own effects
        if (auto* data = RE::TESDataHandler::GetSingleton();
            data && (data->LookupLoadedModByName(SAR_PLUGIN) || data->LookupLoadedLightModByName(SAR_PLUGIN))) {
            g_forms.sarHitEffect = data->LookupForm<RE::EffectSetting>(0x80A, SAR_PLUGIN);
            g_forms.sarHitConcEffect = data->LookupForm<RE::EffectSetting>(0x80F, SAR_PLUGIN);
            g_forms.sarStaffEffect = data->LookupForm<RE::EffectSetting>(0x819, SAR_PLUGIN);
            if (g_forms.sarHitEffect || g_forms.sarHitConcEffect || g_forms.sarStaffEffect) {
                logger::info("Racials: Spell Absorption Rework detected, rolling Direnni Riposte against AbsorbChance.");
            }
        }
    }

    bool ResolveExtraValues(bool a_avgPresent)
    {
        g_riposteAV = RE::ActorValue::kNone;
        if (!a_avgPresent) return false;

        g_riposteAV = Hub::ResolveExtraValue("Apo_DirenniRiposteStacks");
        if (g_riposteAV == RE::ActorValue::kNone) {
            logger::error("Racials: AVG did not know Apo_DirenniRiposteStacks, Direnni Riposte is inert.");
            return false;
        }

        logger::info("Racials: Direnni Riposte resolved, av {}.", static_cast<int>(g_riposteAV));
        return true;
    }

    void Register()
    {
        if (auto* holder = RE::ScriptEventSourceHolder::GetSingleton()) {
            holder->AddEventSink<RE::TESMagicWardHitEvent>(WardHitSink::GetSingleton());
        }

        if (!g_hooksInstalled) {
            g_hooksInstalled = true;
            REL::Relocation<std::uintptr_t> magicTargetVtbl{ RE::PlayerCharacter::VTABLE[4] };
            g_checkAbsorb = magicTargetVtbl.write_vfunc(0x0B, HookCheckAbsorb);

            logger::info("Racials: Breton ward sink and CheckAbsorb vtable hook registered.");
        }
    }

    bool ShouldRefuseCast(RE::ActorMagicCaster* a_caster, RE::MagicItem* a_spell,
                          RE::MagicSystem::CannotCastReason* a_reason)
    {
        if (!g_anySilenced.load(std::memory_order_acquire)) {
            return false;
        }
        if (!a_caster || !a_caster->actor || a_caster->flags.any(RE::ActorMagicCaster::Flags::kSkipCheckCast)) {
            return false;
        }
        auto* spell = a_spell ? a_spell : a_caster->currentSpell;
        if (!spell || !IsSilencedSpellType(spell->GetSpellType()) || !IsActorSilenced(a_caster->actor)) {
            return false;
        }
        if (a_reason) {
            *a_reason = RE::MagicSystem::CannotCastReason::kOK;
        }
        return true;
    }

    void OnGameLoaded()
    {
        ++g_sessionId;
        g_castingOwnSpell = false;
        g_counterSealPending = false;
        g_checkOrphanedCarry = true;
        g_checkSavedRiposte = true;
        g_stackTimerArmed = false;
        g_carryActive = false;
        g_stackRemaining = 0.0f;
        g_stackTimerMax = RIPOSTE_DURATION;
        g_carryRemaining = 0.0f;
        g_lastGain = {};
        g_reachedMaxAt = {};

        {
            std::scoped_lock lock(g_silenceMutex);
            g_silencedRemaining.clear();
            g_anySilenced.store(false, std::memory_order_release);
        }

        if (auto* player = Hub::Player()) {
            ClearCarry(player, "loaded game");
        }
    }

    void OnTick(RE::Actor* a_player, float a_delta)
    {
        if (!a_player) return;

        const bool checkSaved = g_checkSavedRiposte && a_player->Is3DLoaded();
        if (!g_checkOrphanedCarry && !checkSaved && !g_carryActive && !g_stackTimerArmed &&
            !g_anySilenced.load(std::memory_order_acquire)) {
            return;
        }

        if (auto* ui = RE::UI::GetSingleton(); ui && ui->GameIsPaused()) {
            return;
        }

        const float dt = std::clamp(a_delta, 0.0f, MAX_TICK_DT);

        if (g_checkOrphanedCarry) {
            g_checkOrphanedCarry = false;
            if (!g_carryActive) {
                ClearCarry(a_player, "first tick after load");
            }
        }

        if (checkSaved) {
            g_checkSavedRiposte = false;
            if (!g_stackTimerArmed && g_riposteAV != RE::ActorValue::kNone &&
                Hub::GetStacks(a_player, g_riposteAV) > 0) {
                g_stackRemaining = RIPOSTE_DURATION;
                g_stackTimerMax = RIPOSTE_DURATION;
                g_stackTimerArmed = true;
            }
        }

        if (dt > 0.0f) {
            TickSilenced(dt);
        }

        if (g_carryActive) {
            g_carryRemaining -= dt;
            if (g_carryRemaining <= 0.0f) {
                ClearCarry(a_player, "spell impact finished");
            }
        }

        if (!g_stackTimerArmed || g_riposteAV == RE::ActorValue::kNone) return;

        const float decayDt = Hub::ConsumeDecayDelta(dt);
        if (decayDt <= 0.0f) return;

        g_stackRemaining -= decayDt;
        if (g_stackRemaining <= 0.0f) {
            const auto cur = Hub::GetStacks(a_player, g_riposteAV);
            if (cur > 1) {
                g_stackRemaining = RIPOSTE_DECAY_STEP;
                g_stackTimerMax = RIPOSTE_DECAY_STEP;
                Hub::SetStacks(a_player, g_riposteAV, cur - 1, BRETON_MAX_STACKS, "Direnni Riposte",
                               "stepped decay", false);
            } else {
                g_stackRemaining = 0.0f;
                g_stackTimerMax = RIPOSTE_DURATION;
                g_stackTimerArmed = false;
                Hub::SetStacks(a_player, g_riposteAV, 0, BRETON_MAX_STACKS, "Direnni Riposte",
                               "expired", false);
            }
        }
    }

    void OnLeaveCombat(RE::Actor* a_actor)
    {
        if (!a_actor || a_actor == Hub::Player()) return;
        Hub::SetStacks(a_actor, g_riposteAV, 0, BRETON_MAX_STACKS, "Direnni Riposte", "left combat", false);
    }

    void OnHitDealt(const Internal::HitContext& a_hit)
    {
        if (g_castingOwnSpell || g_counterSealPending || !a_hit.byPlayer || !a_hit.liveVictim || a_hit.bashed) return;
        if (!a_hit.weapon || a_hit.weapon->IsStaff()) return;
        if (g_riposteAV == RE::ActorValue::kNone) return;
        if (!Hub::HasPerk(a_hit.aggressor, g_forms.perk)) return;

        const auto stacks = Hub::GetStacks(a_hit.aggressor, g_riposteAV);
        if (stacks < BRETON_MAX_STACKS || JustReachedMax()) return;

        DeferCounterSeal(a_hit.aggressor, a_hit.victim, "weapon strike", false);
    }

    void OnHitTaken(const Internal::IncomingHitContext& a_hit)
    {
        if (!a_hit.isPlayer || !a_hit.victim || !a_hit.source) return;
        if (g_riposteAV == RE::ActorValue::kNone) return;
        if (!a_hit.victim->IsBlocking() || !HoldingShieldOrWeapon(a_hit.victim)) return;

        // Spell hits arrive with TESHitEvent::kHitBlocked cleared, so IsBlocking on an incoming hostile spell or staff detects spell blocks
        bool hostileSpell = false;
        if (auto* spell = a_hit.source->As<RE::SpellItem>()) {
            hostileSpell = MagicItemIsHostile(spell);
        } else if (auto* ench = a_hit.source->As<RE::EnchantmentItem>()) {
            hostileSpell = MagicItemIsHostile(ench);
        } else if (a_hit.weapon && a_hit.weapon->IsStaff()) {
            hostileSpell = MagicItemIsHostile(a_hit.weapon->formEnchanting);
        }
        if (!hostileSpell) return;

        BuildRiposteStack(a_hit.victim, "spell blocked");
    }

    void OnMagicEffectApply(const Internal::MagicEffectApplyContext& a_apply)
    {
        // When Spell Absorption Rework replaces CheckAbsorb, roll its hostile absorption marker against the player's AbsorbChance
        if (!a_apply.casterIsPlayer && a_apply.target == Hub::Player() && a_apply.caster != a_apply.target &&
            IsSarAbsorbEffect(a_apply.effect)) {
            if (g_riposteAV != RE::ActorValue::kNone && Hub::HasPerk(a_apply.target, g_forms.perk)) {
                const float chance = a_apply.target->AsActorValueOwner()->GetActorValue(RE::ActorValue::kAbsorbChance);
                if (chance > 0.0f) {
                    std::uniform_real_distribution<float> roll(0.0f, 100.0f);
                    if (chance >= 100.0f || roll(g_rng) < chance) {
                        BuildRiposteStack(a_apply.target, "Spell Absorption Rework");
                    }
                }
            }
            return;
        }

        if (g_castingOwnSpell || g_counterSealPending || !a_apply.casterIsPlayer || !a_apply.liveVictim || !a_apply.effect) {
            return;
        }
        if (IsOwnEffect(a_apply.effect) || !a_apply.effect->IsHostile()) return;
        if (g_riposteAV == RE::ActorValue::kNone) return;
        if (!Hub::HasPerk(a_apply.caster, g_forms.perk)) return;

        const auto stacks = Hub::GetStacks(a_apply.caster, g_riposteAV);
        if (stacks < BRETON_MAX_STACKS || JustReachedMax()) return;

        DeferCounterSeal(a_apply.caster, a_apply.target, "offensive spell", true);
    }

    bool ReadHud(RE::Actor* a_player, Hud::Reading& a_out)
    {
        if (g_riposteAV == RE::ActorValue::kNone || !Hub::HasPerk(a_player, g_forms.perk)) {
            return false;
        }

        a_out.counter = Hud::Counter::kRiposte;
        a_out.value = Hub::GetStacks(a_player, g_riposteAV);
        a_out.max = BRETON_MAX_STACKS;
        a_out.notch = 0;
        a_out.lit = a_out.value >= a_out.max;

        if (a_out.value > 0 && g_stackTimerArmed) {
            a_out.ticking = true;
            const float denom = g_stackTimerMax > 0.0f ? g_stackTimerMax : RIPOSTE_DURATION;
            a_out.timerFrac = std::clamp(g_stackRemaining / denom, 0.0f, 1.0f);
            a_out.timerSeconds = std::max(0.0f, g_stackRemaining);
        }
        return true;
    }

    void FillSnapshot(RE::Actor* a_player, Snapshot& a_out)
    {
        a_out.riposteReady = Hub::IsAvgInstalled() && g_riposteAV != RE::ActorValue::kNone;
        a_out.riposteStacks = Hub::GetStacks(a_player, g_riposteAV);
        a_out.riposteRemaining = (a_out.riposteStacks > 0 && g_stackTimerArmed) ? std::max(0.0f, g_stackRemaining) : 0.0f;

        std::scoped_lock lock(g_silenceMutex);
        a_out.silencedCount = static_cast<std::int32_t>(g_silencedRemaining.size());
    }

    void DebugSetStacks(std::int32_t a_value)
    {
        if (auto* player = Hub::Player()) {
            if (a_value > 0) {
                g_stackRemaining = RIPOSTE_DURATION;
                g_stackTimerMax = RIPOSTE_DURATION;
                g_stackTimerArmed = true;
            } else {
                g_stackRemaining = 0.0f;
                g_stackTimerMax = RIPOSTE_DURATION;
                g_stackTimerArmed = false;
            }
            Hub::SetStacks(player, g_riposteAV, a_value, BRETON_MAX_STACKS, "Direnni Riposte",
                           "set from the Debug page");
            Hub::MarkHudDirty();
        }
    }

    bool AddMomentum(RE::Actor* a_player, std::int32_t a_stacks)
    {
        if (g_riposteAV == RE::ActorValue::kNone || !Hub::HasPerk(a_player, g_forms.perk)) return false;
        const auto cur = Hub::GetStacks(a_player, g_riposteAV);
        g_stackRemaining = RIPOSTE_DURATION;
        g_stackTimerMax = RIPOSTE_DURATION;
        g_stackTimerArmed = true;
        Hub::SetStacks(a_player, g_riposteAV, cur + a_stacks, BRETON_MAX_STACKS, "Direnni Riposte", "external API");
        Hub::MarkHudDirty();
        return true;
    }

    // At three stacks the weapon strike or offensive spell spends Counter-Seal in its own handler, so a full or pending counter adds nothing
    bool OnAnySource(const Internal::AnySourceContext& a_ctx)
    {
        if (g_castingOwnSpell || g_counterSealPending || g_riposteAV == RE::ActorValue::kNone) return false;
        if (!Hub::HasPerk(a_ctx.player, g_forms.perk)) return false;
        const auto before = Hub::GetStacks(a_ctx.player, g_riposteAV);
        if (before >= BRETON_MAX_STACKS) return false;
        BuildRiposteStack(a_ctx.player, a_ctx.magic ? "any-source offensive magic" : "any-source hit");
        const auto after = Hub::GetStacks(a_ctx.player, g_riposteAV);
        if (after >= BRETON_MAX_STACKS) {
            g_reachedMaxAt = std::chrono::steady_clock::now();
        }
        return after > before;
    }
}
