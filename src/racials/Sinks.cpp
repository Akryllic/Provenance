#include "PCH.h"
#include "RacialSinks.h"
#include "RacialsInternal.h"
#include "TargetOverlay.h"

#include <format>

namespace
{
    namespace Hub = Racials::Internal;

    constexpr std::int32_t DODGE_ATTACH_TRIES = 60;

    std::int32_t g_hitLogRemaining{ 0 };
    bool g_dodgeSinkAttached{ false };
    bool g_casterHookInstalled{ false };
    std::int32_t g_dodgeAttachTries{ 0 };
    std::int32_t g_animTagLogRemaining{ 0 };
    std::uint64_t g_anySourceGen{ 0 };
    RE::BSFixedString g_tagGraphDeleting{};
    RE::BSFixedString g_tagDodgeStart{};

    using CheckCast_t = bool (*)(RE::ActorMagicCaster*, RE::MagicItem*, bool, float*,
                                 RE::MagicSystem::CannotCastReason*, bool);
    REL::Relocation<CheckCast_t> g_checkCast;

    // ActorMagicCaster::CheckCast vtable slot 0x0A blocks silenced casters and latches player dual-casts before release clears the flag (CommonLibSSE-NG/include/RE/A/ActorMagicCaster.h:51)
    bool HookCheckCast(RE::ActorMagicCaster* a_this, RE::MagicItem* a_spell, bool a_dualCast, float* a_effectStrength,
                       RE::MagicSystem::CannotCastReason* a_reason, bool a_useBaseValueForCost)
    {
        if (Hub::IsReady() && a_this && Racials::Breton::ShouldRefuseCast(a_this, a_spell, a_reason)) {
            return false;
        }
        const bool ok = g_checkCast(a_this, a_spell, a_dualCast, a_effectStrength, a_reason, a_useBaseValueForCost);
        if (Hub::IsReady() && a_this) {
            Racials::Altmer::OnCheckCast(a_this, a_spell, a_dualCast, ok, a_useBaseValueForCost);
        }
        return ok;
    }

    [[nodiscard]] bool IsBowWeapon(RE::TESObjectWEAP* a_weapon)
    {
        if (!a_weapon) return false;
        if (a_weapon->IsBow() || a_weapon->IsCrossbow()) return true;
        auto* kw = Hub::WeapTypeBow();
        return kw && a_weapon->HasKeyword(kw);
    }

    // Any Source gains reach every race after its own handler has run, behind one shared quarter-second gap.
    // A normal gain or spend on the same event already started that gap, which is what keeps a discharge from re-adding a stack.
    void DispatchAnySource(const Hub::AnySourceContext& a_ctx)
    {
        // Dunmer Ash-Brand sears on subsequent casts run outside the stack-gain gap so a close-range Fire cast that just built a stack still sears
        Racials::Dunmer::TryAnySourceAshBrandSear(a_ctx);

        if (!Hub::AnySourceGainReady()) {
            return;
        }
        bool acted = false;
        acted = Racials::Nord::OnAnySource(a_ctx) || acted;
        acted = Racials::Argonian::OnAnySource(a_ctx) || acted;
        acted = Racials::Altmer::OnAnySource(a_ctx) || acted;
        acted = Racials::Dunmer::OnAnySource(a_ctx) || acted;
        acted = Racials::Imperial::OnAnySource(a_ctx) || acted;
        acted = Racials::Khajiit::OnAnySource(a_ctx) || acted;
        acted = Racials::Breton::OnAnySource(a_ctx) || acted;
        acted = Racials::Orsimer::OnAnySource(a_ctx) || acted;
        acted = Racials::Redguard::OnAnySource(a_ctx) || acted;
        acted = Racials::Bosmer::OnAnySource(a_ctx) || acted;
        if (acted) {
            Hub::NoteMomentumChange();
        }
    }

    // Weapon swings and bashes count as attacks, staves and hostile spells count as magic, and our own procs never count
    void OfferHitToAnySource(const Hub::HitContext& a_hit)
    {
        Hub::AnySourceContext any;
        any.player = a_hit.aggressor;
        any.victim = a_hit.victim;
        any.bashed = a_hit.bashed;
        any.bowHit = a_hit.bowHit;
        any.meleeWeaponHit = a_hit.meleeWeaponHit;
        any.powerAttack = a_hit.powerAttack;

        if (a_hit.weapon && a_hit.weapon->IsStaff() && !a_hit.bashed) {
            // A healing or buff staff on an ally is not an attack
            auto* enchantment = a_hit.weapon->formEnchanting;
            if (!enchantment || !enchantment->IsHostile()) {
                return;
            }
            any.magic = true;
            any.magicItem = enchantment;
        } else if (a_hit.weapon || a_hit.bashed) {
            any.weapon = a_hit.weapon;
        } else {
            auto* magic = a_hit.source ? a_hit.source->As<RE::MagicItem>() : nullptr;
            if (!magic || !magic->IsHostile() || Hub::IsOwnForm(magic)) {
                return;
            }
            any.magic = true;
            any.magicItem = magic;
        }
        DispatchAnySource(any);
    }

    // Only the hit log uses this, to show what kind of form a hit's source is
    [[nodiscard]] const char* SourceKind(RE::TESForm* a_form)
    {
        if (!a_form) return "none";
        if (a_form->As<RE::TESObjectWEAP>()) return "weapon";
        if (a_form->As<RE::TESAmmo>()) return "ammo";
        if (a_form->As<RE::SpellItem>()) return "spell";
        if (a_form->As<RE::EnchantmentItem>()) return "enchantment";
        if (a_form->As<RE::BGSExplosion>()) return "explosion";
        return "other";
    }

    [[nodiscard]] bool TagLooksLikeDodge(const RE::BSFixedString& a_tag)
    {
        const char* tag = a_tag.c_str();
        if (!tag) return false;
        for (const char* p = tag; *p; ++p) {
            if ((*p | 0x20) != 'd') continue;
            const char* want = "odge";
            const char* q = p + 1;
            for (; *want && *q && (*q | 0x20) == *want; ++q, ++want) {}
            if (!*want) return true;
        }
        return false;
    }

    // Listens for TK Dodge RE's TKDR_DodgeStart animation graph event tag (CommonLibSSE-NG/include/RE/B/BSAnimationGraphEvent.h:9)
    class DodgeSink : public RE::BSTEventSink<RE::BSAnimationGraphEvent>
    {
    public:
        static DodgeSink* GetSingleton()
        {
            static DodgeSink instance;
            return &instance;
        }

        RE::BSEventNotifyControl ProcessEvent(const RE::BSAnimationGraphEvent* a_event,
                                              RE::BSTEventSource<RE::BSAnimationGraphEvent>*) override
        {
            if (!a_event || !Hub::IsReady()) {
                return RE::BSEventNotifyControl::kContinue;
            }

            // Logs any tag with dodge in it, not just TKDR_DodgeStart, in case another dodge mod uses its own name
            if (g_animTagLogRemaining > 0 && TagLooksLikeDodge(a_event->tag)) {
                --g_animTagLogRemaining;
                logger::info("anim: \"{}\" | {} left", a_event->tag.c_str(), g_animTagLogRemaining);
            }

            // Comparing interned fixed strings is a single pointer check rather than a string compare
            if (a_event->tag == g_tagGraphDeleting) {
                g_dodgeSinkAttached = false;
                g_dodgeAttachTries = 0;
                logger::info("Racials: animation graph deleted, dodge sink will reattach.");
                return RE::BSEventNotifyControl::kContinue;
            }

            if (a_event->tag != g_tagDodgeStart) {
                return RE::BSEventNotifyControl::kContinue;
            }

            if (auto* player = Hub::Player()) {
                Racials::Khajiit::OnPlayerDodge(player);
                Racials::Redguard::OnPlayerDodge(player);
            }
            return RE::BSEventNotifyControl::kContinue;
        }
    };

    // Per graph rather than through Actor::AddAnimationGraphEventSink, which only ever adds to graphs.front() and returns false when already registered (NoahBoddie/CommonLibSSE/src/RE/A/Actor.cpp:49)
    bool AttachDodgeSink()
    {
        auto* player = Hub::Player();
        if (!player) return false;

        RE::BSAnimationGraphManagerPtr manager;
        player->GetAnimationGraphManager(manager);
        if (!manager) return false;

        std::size_t attached = 0;
        for (const auto& graph : manager->graphs) {
            if (!graph) continue;
            auto* source = graph->GetEventSource<RE::BSAnimationGraphEvent>();
            if (!source) continue;
            source->RemoveEventSink(DodgeSink::GetSingleton());
            source->AddEventSink(DodgeSink::GetSingleton());
            ++attached;
        }

        if (attached == 0) return false;

        g_dodgeSinkAttached = true;
        logger::info("Racials: dodge sink attached to {} graph(s).", attached);
        return true;
    }

    class CombatSink : public RE::BSTEventSink<RE::TESCombatEvent>
    {
    public:
        static CombatSink* GetSingleton()
        {
            static CombatSink instance;
            return &instance;
        }

        RE::BSEventNotifyControl ProcessEvent(const RE::TESCombatEvent* a_event,
                                              RE::BSTEventSource<RE::TESCombatEvent>*) override
        {
            if (!a_event || !Hub::IsReady()) {
                return RE::BSEventNotifyControl::kContinue;
            }

            auto* actor = a_event->actor ? a_event->actor->As<RE::Actor>() : nullptr;
            if (!actor) {
                return RE::BSEventNotifyControl::kContinue;
            }

            // Guard actor name resolution so normal info-level play skips GetName() on every NPC combat transition
            if (spdlog::should_log(spdlog::level::debug)) {
                logger::debug("combat: {} state -> {}", Hub::Who(actor), static_cast<int>(a_event->newState.get()));
            }

            // The player's own fall is handled by the update tick; the player barely ever appears in a combat event
            // Reset whoever left combat, not just the player
            if (a_event->newState != RE::ACTOR_COMBAT_STATE::kNone) {
                return RE::BSEventNotifyControl::kContinue;
            }

            if (actor == Hub::Player()) {
                Racials::Nord::OnLeaveCombat(actor);
                Racials::Argonian::OnLeaveCombat(actor);
                Racials::Altmer::OnLeaveCombat(actor);
                Racials::Dunmer::OnLeaveCombat(actor);
                Racials::Imperial::OnLeaveCombat(actor);
                Racials::Khajiit::OnLeaveCombat(actor);
                Racials::Breton::OnLeaveCombat(actor);
                Racials::Orsimer::OnLeaveCombat(actor);
                Racials::Bosmer::OnLeaveCombat(actor);
            } else {
                if (Racials::Nord::HasRacialPerk(actor)) {
                    Racials::Nord::OnLeaveCombat(actor);
                }
                if (Racials::Orsimer::HasRacialPerk(actor)) {
                    Racials::Orsimer::OnLeaveCombat(actor);
                }
            }

            return RE::BSEventNotifyControl::kContinue;
        }
    };

    // Racial perks come and go with their abilities' effects, so a change on the player re-checks which race kit applies
    // Same player filter as ItzIvy05/TearsofKyne/src/Events.cpp:63-70
    class ActiveEffectSink : public RE::BSTEventSink<RE::TESActiveEffectApplyRemoveEvent>
    {
    public:
        static ActiveEffectSink* GetSingleton()
        {
            static ActiveEffectSink instance;
            return &instance;
        }

        RE::BSEventNotifyControl ProcessEvent(const RE::TESActiveEffectApplyRemoveEvent* a_event,
                                              RE::BSTEventSource<RE::TESActiveEffectApplyRemoveEvent>*) override
        {
            if (!a_event || !Hub::IsReady()) {
                return RE::BSEventNotifyControl::kContinue;
            }

            auto* player = Hub::Player();
            if (!player || a_event->target.get() != player) {
                return RE::BSEventNotifyControl::kContinue;
            }

            Hub::MarkPlayerEffectsChanged();
            return RE::BSEventNotifyControl::kContinue;
        }
    };

    class HitSink : public RE::BSTEventSink<RE::TESHitEvent>
    {
    public:
        static HitSink* GetSingleton()
        {
            static HitSink instance;
            return &instance;
        }

        RE::BSEventNotifyControl ProcessEvent(const RE::TESHitEvent* a_event,
                                              RE::BSTEventSource<RE::TESHitEvent>*) override
        {
            if (!a_event || !Hub::IsReady()) {
                return RE::BSEventNotifyControl::kContinue;
            }

            auto* aggressor = a_event->cause ? a_event->cause->As<RE::Actor>() : nullptr;
            auto* victim = a_event->target ? a_event->target->As<RE::Actor>() : nullptr;
            if (!aggressor && !victim) {
                return RE::BSEventNotifyControl::kContinue;
            }

            auto* player = Hub::Player();
            const bool byPlayer = aggressor && aggressor == player;
            const bool victimIsPlayer = victim && victim == player;
            if (!byPlayer && !victimIsPlayer && !Racials::Nord::HasRacialPerk(aggressor) &&
                !Racials::Orsimer::HasRacialPerk(aggressor) && !Racials::Orsimer::HasRacialPerk(victim)) {
                return RE::BSEventNotifyControl::kContinue;
            }

            auto* source = a_event->source ? RE::TESForm::LookupByID(a_event->source) : nullptr;
            auto* weapon = source ? source->As<RE::TESObjectWEAP>() : nullptr;
            const bool blocked = a_event->flags.all(RE::TESHitEvent::Flag::kHitBlocked);
            const bool meleeWeaponHit = weapon && weapon->IsMelee();

            if (aggressor) {
                Hub::HitContext hit;
                hit.aggressor = aggressor;
                hit.victim = victim;
                hit.source = source;
                hit.weapon = weapon;
                hit.byPlayer = byPlayer;
                hit.blocked = blocked;
                hit.bashed = a_event->flags.all(RE::TESHitEvent::Flag::kBashAttack);
                hit.powerAttack = a_event->flags.all(RE::TESHitEvent::Flag::kPowerAttack);
                // TESHitEvent flags carry stealth attacks directly (powerof3/PapyrusExtenderSSE/src/Game/HookedEventHandler.cpp:82)
                hit.sneakAttack = a_event->flags.all(RE::TESHitEvent::Flag::kSneakAttack);
                // projectile is 0 on almost every arrow hit, so the weapon type is the only way to tell
                hit.meleeWeaponHit = meleeWeaponHit;
                hit.bowHit = weapon && !hit.bashed && IsBowWeapon(weapon);

                // A corpse is not a fight, so it feeds neither stacks nor lifesteal
                hit.liveVictim = victim && victim != aggressor && !victim->IsDead();

                // While the hit log is counting down these go out at info, so a short capture doesn't need debug turned on
                if (byPlayer && (g_hitLogRemaining > 0 || spdlog::should_log(spdlog::level::debug))) {
                    const auto line = std::format(
                        "hit: source {:08X} {} \"{}\" | projectile {:08X} | victim {:08X} \"{}\" live={} | melee={} bow={} bash={} power={} sneak={} blocked={}",
                        a_event->source, SourceKind(source), source ? source->GetName() : "", a_event->projectile,
                        victim ? victim->GetFormID() : 0, Hub::Who(victim), hit.liveVictim,
                        hit.meleeWeaponHit, hit.bowHit, hit.bashed, hit.powerAttack, hit.sneakAttack, blocked);
                    if (g_hitLogRemaining > 0) {
                        --g_hitLogRemaining;
                        logger::info("{} | {} left", line, g_hitLogRemaining);
                    } else {
                        logger::debug("{}", line);
                    }
                }

                if (byPlayer) {
                    Racials::Nord::OnHitDealt(hit);
                    Racials::Argonian::OnHitDealt(hit);
                    Racials::Altmer::OnHitDealt(hit);
                    Racials::Dunmer::OnHitDealt(hit);
                    Racials::Imperial::OnHitDealt(hit);
                    Racials::Khajiit::OnHitDealt(hit);
                    Racials::Breton::OnHitDealt(hit);
                    Racials::Orsimer::OnHitDealt(hit);
                    Racials::Redguard::OnHitDealt(hit);
                    Racials::Bosmer::OnHitDealt(hit);
                    if (hit.liveVictim && Hub::AnySourceMode()) {
                        OfferHitToAnySource(hit);
                    }
                } else {
                    Racials::Nord::OnHitDealt(hit);
                    Racials::Orsimer::OnHitDealt(hit);
                }
            }

            if (victim && !victim->IsDead() && (!a_event->cause || a_event->cause.get() != victim)) {
                Hub::IncomingHitContext hit;
                hit.victim = victim;
                hit.cause = a_event->cause.get();
                hit.source = source;
                hit.weapon = weapon;
                hit.isPlayer = victimIsPlayer;
                hit.blocked = blocked;
                hit.meleeWeaponHit = meleeWeaponHit;

                if (victimIsPlayer) {
                    Racials::Nord::OnHitTaken(hit);
                    Racials::Argonian::OnHitTaken(hit);
                    Racials::Dunmer::OnHitTaken(hit);
                    Racials::Imperial::OnHitTaken(hit);
                    Racials::Breton::OnHitTaken(hit);
                    Racials::Orsimer::OnHitTaken(hit);
                    Racials::Redguard::OnHitTaken(hit);
                } else {
                    Racials::Orsimer::OnHitTaken(hit);
                }
            }

            return RE::BSEventNotifyControl::kContinue;
        }
    };

    // Watch the main menu, race menu and console so idle ticks and cached race flags stay in sync (lambdacdm1/Apprentice/src/events.cpp:8-19)
    class MenuSink : public RE::BSTEventSink<RE::MenuOpenCloseEvent>
    {
    public:
        static MenuSink* GetSingleton()
        {
            static MenuSink instance;
            return &instance;
        }

        RE::BSEventNotifyControl ProcessEvent(const RE::MenuOpenCloseEvent* a_event,
                                              RE::BSTEventSource<RE::MenuOpenCloseEvent>*) override
        {
            if (!a_event) {
                return RE::BSEventNotifyControl::kContinue;
            }

            if (a_event->menuName == RE::MainMenu::MENU_NAME) {
                Hub::SetMainMenuOpen(a_event->opening);
            } else if (!a_event->opening && (a_event->menuName == RE::RaceSexMenu::MENU_NAME ||
                                             a_event->menuName == RE::Console::MENU_NAME)) {
                Hub::OnPlayerStateMenuClosed();
            }

            return RE::BSEventNotifyControl::kContinue;
        }
    };

    // Fires twice per death, so only the settled one is acted on, and actorKiller is null on an unattributed kill
    class DeathSink : public RE::BSTEventSink<RE::TESDeathEvent>
    {
    public:
        static DeathSink* GetSingleton()
        {
            static DeathSink instance;
            return &instance;
        }

        RE::BSEventNotifyControl ProcessEvent(const RE::TESDeathEvent* a_event,
                                              RE::BSTEventSource<RE::TESDeathEvent>*) override
        {
            if (!a_event || !Hub::IsReady()) {
                return RE::BSEventNotifyControl::kContinue;
            }

            auto* dying = a_event->actorDying ? a_event->actorDying->As<RE::Actor>() : nullptr;
            if (dying) {
                TargetOverlay::Untrack(dying);
            }

            auto* player = Hub::Player();
            if (!player || a_event->actorKiller.get() != player) {
                return RE::BSEventNotifyControl::kContinue;
            }

            // Dying fires right on the killing blow, before killmoves or slow death animations finish
            if (!a_event->dead) {
                Racials::Khajiit::OnPlayerDying(player, dying);
                return RE::BSEventNotifyControl::kContinue;
            }

            logger::debug("kill: \"{}\" killed by \"{}\"", Hub::Who(dying), Hub::Who(player));

            Racials::Nord::OnPlayerKill(player);

            return RE::BSEventNotifyControl::kContinue;
        }
    };

    class EquipSink : public RE::BSTEventSink<RE::TESEquipEvent>
    {
    public:
        static EquipSink* GetSingleton()
        {
            static EquipSink instance;
            return &instance;
        }

        RE::BSEventNotifyControl ProcessEvent(const RE::TESEquipEvent* a_event,
                                              RE::BSTEventSource<RE::TESEquipEvent>*) override
        {
            if (!a_event || !Hub::IsReady()) {
                return RE::BSEventNotifyControl::kContinue;
            }

            auto* player = Hub::Player();
            if (!player || a_event->actor.get() != player) {
                return RE::BSEventNotifyControl::kContinue;
            }

            Hub::EquipContext equip;
            equip.actor = player;
            // baseObject is a FormID, not a pointer
            equip.base = a_event->baseObject ? RE::TESForm::LookupByID(a_event->baseObject) : nullptr;
            equip.isPlayer = true;
            equip.equipped = a_event->equipped;

            Racials::Argonian::OnEquip(equip);
            Racials::Redguard::OnEquip(equip);
            Racials::Bosmer::OnEquip(equip);

            return RE::BSEventNotifyControl::kContinue;
        }
    };

    // Spell casts (shazdeh/State-Globals-Framework/include/Magic.h:29-39)
    class SpellCastSink : public RE::BSTEventSink<RE::TESSpellCastEvent>
    {
    public:
        static SpellCastSink* GetSingleton()
        {
            static SpellCastSink instance;
            return &instance;
        }

        RE::BSEventNotifyControl ProcessEvent(const RE::TESSpellCastEvent* a_event,
                                              RE::BSTEventSource<RE::TESSpellCastEvent>*) override
        {
            if (!a_event || !Hub::IsReady() || !a_event->spell) {
                return RE::BSEventNotifyControl::kContinue;
            }

            auto* player = Hub::Player();
            if (!player || a_event->object.get() != player) {
                return RE::BSEventNotifyControl::kContinue;
            }

            auto* magic = RE::TESForm::LookupByID<RE::MagicItem>(a_event->spell);
            if (!magic) {
                return RE::BSEventNotifyControl::kContinue;
            }

            Hub::SpellCastContext cast;
            cast.caster = player;
            cast.magic = magic;
            cast.spell = magic->As<RE::SpellItem>();
            cast.isPlayer = true;

            Racials::Nord::OnSpellCast(cast);
            Racials::Argonian::OnSpellCast(cast);
            Racials::Altmer::OnSpellCast(cast);
            Racials::Dunmer::OnSpellCast(cast);

            return RE::BSEventNotifyControl::kContinue;
        }
    };

    // Applied effects (alandtse/FloatingDamageNG/src/Capture.cpp:128,158-163)
    class MagicEffectApplySink : public RE::BSTEventSink<RE::TESMagicEffectApplyEvent>
    {
    public:
        static MagicEffectApplySink* GetSingleton()
        {
            static MagicEffectApplySink instance;
            return &instance;
        }

        RE::BSEventNotifyControl ProcessEvent(const RE::TESMagicEffectApplyEvent* a_event,
                                              RE::BSTEventSource<RE::TESMagicEffectApplyEvent>*) override
        {
            if (!a_event || !Hub::IsReady() || !a_event->magicEffect) {
                return RE::BSEventNotifyControl::kContinue;
            }

            // Skip NPC-only magic effects before touching RTTI or the global form table
            auto* player = Hub::Player();
            if (!player) {
                return RE::BSEventNotifyControl::kContinue;
            }
            const bool casterIsPlayer = a_event->caster.get() == player;
            const bool targetIsPlayer = a_event->target.get() == player;
            if (!casterIsPlayer && !targetIsPlayer) {
                return RE::BSEventNotifyControl::kContinue;
            }

            auto* caster = a_event->caster ? a_event->caster->As<RE::Actor>() : nullptr;
            auto* target = a_event->target ? a_event->target->As<RE::Actor>() : nullptr;
            auto* effect = RE::TESForm::LookupByID<RE::EffectSetting>(a_event->magicEffect);
            if (!caster || !target || !effect) {
                return RE::BSEventNotifyControl::kContinue;
            }

            Hub::MagicEffectApplyContext apply;
            apply.caster = caster;
            apply.target = target;
            apply.effect = effect;
            apply.casterIsPlayer = casterIsPlayer;
            apply.liveVictim = target != caster && !target->IsDead();

            Racials::Argonian::OnMagicEffectApply(apply);
            Racials::Altmer::OnMagicEffectApply(apply);
            Racials::Dunmer::OnMagicEffectApply(apply);
            Racials::Khajiit::OnMagicEffectApply(apply);
            Racials::Breton::OnMagicEffectApply(apply);

            // Shouts, cloaks, area spells and touch spells all land here, so this is where Any Source sees offensive magic.
            // The gain runs as a game task, so its casts, dispels and kills never happen inside this dispatch and every hit event of the same swing is handled first.
            if (Hub::AnySourceMode() && casterIsPlayer && apply.liveVictim && effect->IsHostile() &&
                !Hub::IsOwnForm(effect)) {
                if (auto* tasks = SKSE::GetTaskInterface()) {
                    const auto sessionGen = g_anySourceGen;
                    const auto casterHandle = caster->GetHandle();
                    const auto targetHandle = target->GetHandle();
                    tasks->AddTask([sessionGen, casterHandle, targetHandle, effect]() {
                        if (sessionGen != g_anySourceGen || !Hub::IsReady() || !Hub::AnySourceMode()) return;
                        auto casterRef = casterHandle.get();
                        auto targetRef = targetHandle.get();
                        if (!casterRef || !targetRef || casterRef.get() != Hub::Player() || targetRef->IsDead()) return;
                        Hub::AnySourceContext any;
                        any.player = casterRef.get();
                        any.victim = targetRef.get();
                        any.effect = effect;
                        any.magic = true;
                        DispatchAnySource(any);
                    });
                }
            }

            return RE::BSEventNotifyControl::kContinue;
        }
    };
}

namespace Racials::Sinks
{
    void Register()
    {
        auto* holder = RE::ScriptEventSourceHolder::GetSingleton();
        if (!holder) {
            logger::error("Racials: ScriptEventSourceHolder unavailable, no sinks registered.");
            return;
        }

        // Registered unconditionally, each sink early-outs on its own INI switch
        holder->AddEventSink<RE::TESCombatEvent>(CombatSink::GetSingleton());
        holder->AddEventSink<RE::TESHitEvent>(HitSink::GetSingleton());
        holder->AddEventSink<RE::TESEquipEvent>(EquipSink::GetSingleton());
        holder->AddEventSink<RE::TESDeathEvent>(DeathSink::GetSingleton());
        holder->AddEventSink<RE::TESSpellCastEvent>(SpellCastSink::GetSingleton());
        holder->AddEventSink<RE::TESMagicEffectApplyEvent>(MagicEffectApplySink::GetSingleton());
        holder->AddEventSink<RE::TESActiveEffectApplyRemoveEvent>(ActiveEffectSink::GetSingleton());

        if (auto* ui = RE::UI::GetSingleton()) {
            ui->AddEventSink<RE::MenuOpenCloseEvent>(MenuSink::GetSingleton());
            Hub::SetMainMenuOpen(ui->IsMenuOpen(RE::MainMenu::MENU_NAME));
        }

        if (!g_casterHookInstalled) {
            g_casterHookInstalled = true;
            REL::Relocation<std::uintptr_t> casterVtbl{ RE::ActorMagicCaster::VTABLE[0] };
            g_checkCast = casterVtbl.write_vfunc(0x0A, HookCheckCast);
        }

        g_tagGraphDeleting = "GraphDeleting";
        g_tagDodgeStart = "TKDR_DodgeStart";

        TryAttachDodgeSink();
        logger::info("Racials: event sinks and CheckCast vtable hook registered (combat, hit, equip, death, spell cast, magic apply, active effect, menu).");
    }

    void OnPreLoadGame()
    {
        ++g_anySourceGen;
    }

    void OnGameLoaded()
    {
        ++g_anySourceGen;
        // The load rebuilds the player's graph, so the sink is gone and the flag that says otherwise is stale (ersh1/Precision/src/main.cpp:25-30)
        g_dodgeSinkAttached = false;
        g_dodgeAttachTries = 0;
        AttachDodgeSink();
    }

    // The graph is not ready at kDataLoaded, so the tick keeps asking until one exists
    void TryAttachDodgeSink()
    {
        if (g_dodgeSinkAttached || g_dodgeAttachTries >= DODGE_ATTACH_TRIES) return;

        auto* player = Hub::Player();
        // A load screen has no player 3D to attach to, so those ticks are not failed attempts
        if (!player || !player->Is3DLoaded()) return;

        ++g_dodgeAttachTries;
        if (!AttachDodgeSink() && g_dodgeAttachTries >= DODGE_ATTACH_TRIES) {
            logger::warn("Racials: dodge sink never attached, dodge-driven racials will not see dodges.");
        }
    }

    void StartHitLog(std::int32_t a_hits)
    {
        g_hitLogRemaining = a_hits;
        logger::info("Hit logging armed for the next {} hits.", a_hits);
    }

    void StartAnimTagLog(std::int32_t a_tags)
    {
        g_animTagLogRemaining = a_tags;
        logger::info("Dodge tag logging armed for the next {} tags.", a_tags);
    }

    std::int32_t HitLogRemaining()
    {
        return g_hitLogRemaining;
    }

    std::int32_t AnimTagLogRemaining()
    {
        return g_animTagLogRemaining;
    }
}
