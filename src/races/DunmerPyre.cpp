#include "PCH.h"
#include "DunmerInternal.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <vector>

#include "Menu.h"
#include "Notify.h"
#include "TargetOverlay.h"
#include "Vfx.h"

namespace
{
    namespace Hub = Racials::Internal;
    namespace DunmerDetail = Racials::Dunmer::Detail;

    constexpr std::int32_t PYRE_MAX_STACKS = 3;
    constexpr std::int32_t PYRE_LEGACY_TIERS = 3;

    // Output scaling across 0..3 consumed Cinder-Edge stacks
    constexpr float PYRE_RADIUS_BASE = 280.0f;
    constexpr float PYRE_RADIUS_PER_STACK = 40.0f;
    constexpr float PYRE_DREAD_DURATION_BASE = 3.0f;
    constexpr float PYRE_DREAD_DURATION_PER_STACK = 1.0f;
    constexpr float PYRE_BURN_DPS_BASE = 10.0f;
    constexpr float PYRE_BURN_DPS_PER_STACK = 2.5f;
    constexpr float PYRE_PUSH_HAVOK_BASE = 4.5f;
    constexpr float PYRE_PUSH_HAVOK_PER_STACK = 1.0f;

    constexpr float PYRE_MAX_Z_DELTA = 160.0f;
    constexpr float PYRE_PUSH_TIME = 0.24f;
    constexpr float PYRE_STAGGER_MIN = 0.55f;
    constexpr float PYRE_STAGGER_MAX = 0.85f;
    constexpr float PYRE_FEAR_LEVEL_MARGIN = 5.0f;

    // Hold re-arm across the Demoralize rout window plus 10s continuous out-of-combat peace
    constexpr float PYRE_TERROR_GUARD_BUFFER = 2.5f;
    constexpr float PYRE_OOC_REARM_DELAY = 10.0f;
    constexpr float HOSTILE_WATCH_WINDOW = 0.35f;
    constexpr float HEALTH_DROP_EPSILON = 0.05f;
    constexpr float MAX_TICK_DT = 0.5f;

    constexpr const char* PYRE_IGNITED_MESSAGE = "Veloth's Pyre answers.";

    struct PyreForms
    {
        RE::BGSKeyword* actorTypeDragon{ nullptr };
        RE::BGSKeyword* actorTypeGiant{ nullptr };
        RE::BGSKeyword* actorTypeDwarven{ nullptr };
        RE::BGSKeyword* immuneParalysis{ nullptr };
        RE::TESRace* mammothRace{ nullptr };

        RE::SpellItem* onryoDreadSpell{ nullptr };
        RE::SpellItem* pyreTerrorSpell{ nullptr };
        std::array<RE::SpellItem*, PYRE_LEGACY_TIERS> pyreSpells{};
        std::array<RE::SpellItem*, PYRE_LEGACY_TIERS> pyreDamageSpells{};
    };

    PyreForms g_forms;
    bool g_pyreUsedThisFight{ false };
    std::int32_t g_pyreStokedStacks{ 0 };
    std::atomic<std::uint64_t> g_pyreGen{ 0 };

    float g_terrorGuardRemaining{ 0.0f };
    float g_peaceAfterGuard{ 0.0f };

    bool g_trackingCombatHealth{ false };
    float g_lastCombatHealth{ 0.0f };
    float g_hostileWatchRemaining{ 0.0f };
    float g_preHitHealth{ 0.0f };

    [[nodiscard]] float UnpausedDelta(float a_delta)
    {
        if (auto* ui = RE::UI::GetSingleton(); ui && ui->GameIsPaused()) {
            return 0.0f;
        }
        return std::clamp(a_delta, 0.0f, MAX_TICK_DT);
    }

    [[nodiscard]] bool IsPlayerAllyOrSummon(RE::Actor* a_actor)
    {
        // Mirrors TrueHUD teammate and commanded-summon filtering so followers and conjurations are never blasted (ersh1/TrueHUD/src/Utils.cpp:69-85)
        if (!a_actor) return false;
        if (a_actor->IsPlayerTeammate()) return true;
        if (a_actor->IsCommandedActor()) {
            const auto commander = a_actor->GetCommandingActor();
            if (commander && (commander->IsPlayerRef() || commander->IsPlayerTeammate())) return true;
        }
        return false;
    }

    [[nodiscard]] bool IsPushImmune(const RE::Actor* a_actor)
    {
        if (!a_actor) return true;
        if (g_forms.mammothRace && a_actor->GetRace() == g_forms.mammothRace) return true;
        return (g_forms.actorTypeDragon && a_actor->HasKeyword(g_forms.actorTypeDragon)) ||
               (g_forms.actorTypeGiant && a_actor->HasKeyword(g_forms.actorTypeGiant)) ||
               (g_forms.actorTypeDwarven && a_actor->HasKeyword(g_forms.actorTypeDwarven)) ||
               (g_forms.immuneParalysis && a_actor->HasKeyword(g_forms.immuneParalysis));
    }

    [[nodiscard]] bool IsHealthDamagingEffectSetting(const RE::EffectSetting* a_base)
    {
        if (!a_base) return false;
        const bool detrimental = a_base->IsDetrimental();
        const bool hostile = a_base->IsHostile();
        if (!detrimental && !hostile) return false;

        if (a_base->GetArchetype() == RE::EffectSetting::Archetype::kAbsorb &&
            a_base->data.primaryAV == RE::ActorValue::kHealth) {
            return true;
        }
        if (detrimental && (a_base->data.primaryAV == RE::ActorValue::kHealth ||
                            a_base->data.secondaryAV == RE::ActorValue::kHealth)) {
            return true;
        }
        return false;
    }

    [[nodiscard]] bool HasHostileHealthDamageEffect(RE::Actor* a_player, bool a_pendingOnly = false)
    {
        if (!a_player) return false;
        auto* magicTarget = a_player->AsMagicTarget();
        auto* effects = magicTarget ? magicTarget->GetActiveEffectList() : nullptr;
        if (!effects) return false;

        for (auto* effect : *effects) {
            if (!effect || effect->flags.any(RE::ActiveEffect::Flag::kInactive, RE::ActiveEffect::Flag::kDispelled)) {
                continue;
            }
            if (a_pendingOnly && effect->elapsedSeconds > 0.0f) {
                continue;
            }
            const auto* base = effect->GetBaseObject();
            if (!base) continue;

            const auto caster = effect->GetCasterActor();
            if (caster && (caster.get() == a_player || IsPlayerAllyOrSummon(caster.get()))) {
                continue;
            }

            const bool hostileSource = base->IsHostile() || (caster && caster->IsHostileToActor(a_player));
            if (!hostileSource) continue;

            // Skip passive environmental constant effects unless a hostile actor owns them
            if (base->data.castingType == RE::MagicSystem::CastingType::kConstantEffect && !caster) {
                continue;
            }

            if (effect->IsCausingHealthDamage() || IsHealthDamagingEffectSetting(base)) {
                return true;
            }
        }
        return false;
    }

    void ArmHostileDamageWatch(RE::Actor* a_player)
    {
        auto* owner = a_player ? a_player->AsActorValueOwner() : nullptr;
        if (!owner) return;

        const float curHealth = owner->GetActorValue(RE::ActorValue::kHealth);
        float baseline = curHealth;
        if (g_trackingCombatHealth) {
            baseline = std::max(baseline, g_lastCombatHealth);
        }
        if (g_hostileWatchRemaining > 0.0f) {
            baseline = std::max(baseline, g_preHitHealth);
        }
        g_preHitHealth = baseline;
        g_hostileWatchRemaining = HOSTILE_WATCH_WINDOW;
        if (!a_player->IsInCombat()) {
            Hub::WakeOutOfCombat();
        }
    }

    // 360-degree Havok LOS raycast avoids PlayerCharacter::HasLineOfSight's camera frustum cull (CommonLibSSE-NG/include/RE/B/bhkWorld.h:41,46, CommonLibSSE-NG/include/RE/B/bhkPickData.h:14-19)
    [[nodiscard]] bool HasRadialLineOfSight(RE::Actor* a_player, RE::Actor* a_target)
    {
        auto* cell = a_player ? a_player->GetParentCell() : nullptr;
        auto* world = cell ? cell->GetbhkWorld() : nullptr;
        if (!world || !a_target) return true;

        const auto from = a_player->GetPosition() + RE::NiPoint3{ 0.0f, 0.0f, 52.0f };
        const auto to = a_target->GetPosition() + RE::NiPoint3{ 0.0f, 0.0f, 44.0f };
        const float worldScale = RE::bhkWorld::GetWorldScale();

        RE::bhkPickData pick{};
        pick.rayInput.from = RE::hkVector4(from * worldScale);
        pick.rayInput.to = RE::hkVector4(to * worldScale);
        pick.rayInput.enableShapeCollectionFilter = false;

        RE::CFilter filter{};
        a_player->GetCollisionFilterInfo(filter);
        filter.SetCollisionLayer(RE::COL_LAYER::kLOS);
        pick.rayInput.filterInfo = filter;
        pick.rayOutput.Reset();
        world->PickObject(pick);

        if (!pick.rayOutput.HasHit() || !std::isfinite(pick.rayOutput.hitFraction)) {
            return true;
        }
        auto* hitRef = pick.rayOutput.rootCollidable
                           ? RE::TESHavokUtilities::FindCollidableRef(*pick.rayOutput.rootCollidable)
                           : nullptr;
        return hitRef && hitRef->As<RE::Actor>() != nullptr;
    }

    void DispelPriorPyreEffects(RE::Actor* a_victim)
    {
        auto* magicTarget = a_victim ? a_victim->AsMagicTarget() : nullptr;
        auto* effects = magicTarget ? magicTarget->GetActiveEffectList() : nullptr;
        if (!effects) return;

        std::vector<RE::ActiveEffect*> toDispel;
        for (auto* effect : *effects) {
            if (!effect || effect->flags.any(RE::ActiveEffect::Flag::kDispelled)) continue;
            const auto* spell = effect->spell;
            if (!spell) continue;
            if (spell == g_forms.onryoDreadSpell || spell == g_forms.pyreTerrorSpell ||
                spell == g_forms.pyreDamageSpells[0] || spell == g_forms.pyreDamageSpells[1] ||
                spell == g_forms.pyreDamageSpells[2]) {
                toDispel.push_back(effect);
            }
        }
        for (auto* effect : toDispel) {
            effect->Dispel(true);
        }
    }

    void DetonatePyreShockwave(RE::Actor* a_player, std::int32_t a_stokedStacks)
    {
        if (!a_player || a_player->IsDead() || a_player->IsDisabled() || !a_player->Is3DLoaded()) return;

        auto* lists = RE::ProcessLists::GetSingleton();
        if (!lists) return;

        const std::int32_t stacks = std::clamp(a_stokedStacks, 0, PYRE_MAX_STACKS);
        const float stacksF = static_cast<float>(stacks);
        const float radius = PYRE_RADIUS_BASE + PYRE_RADIUS_PER_STACK * stacksF;
        const float radiusSq = radius * radius;
        const float dreadDuration = PYRE_DREAD_DURATION_BASE + PYRE_DREAD_DURATION_PER_STACK * stacksF;
        const float burnDps = PYRE_BURN_DPS_BASE + PYRE_BURN_DPS_PER_STACK * stacksF;
        const float havokSpeed = PYRE_PUSH_HAVOK_BASE + PYRE_PUSH_HAVOK_PER_STACK * stacksF;
        auto* dmgSpell = g_forms.pyreDamageSpells[0];
        const auto origin = a_player->GetPosition();

        // Walk high-process actors into a local list before casting or applying physics (ItzIvy05/IvysAltDeathMod/src/CalmSystem.cpp:54-61)
        std::vector<RE::NiPointer<RE::Actor>> struck;
        for (auto& handle : lists->highActorHandles) {
            auto actor = handle.get();
            if (!actor || actor.get() == a_player || actor->IsDead() || actor->IsDisabled() || !actor->Is3DLoaded() ||
                actor->IsInKillMove()) {
                continue;
            }
            const auto pos = actor->GetPosition();
            if (std::abs(pos.z - origin.z) > PYRE_MAX_Z_DELTA) continue;
            if (pos.GetSquaredDistance(origin) > radiusSq) continue;
            if (!actor->IsHostileToActor(a_player) || IsPlayerAllyOrSummon(actor.get())) continue;

            if (!HasRadialLineOfSight(a_player, actor.get())) continue;
            struck.push_back(std::move(actor));
        }

        std::size_t pushedCount = 0;
        const float playerYaw = a_player->GetAngleZ();
        const float fearLevelCap = static_cast<float>(a_player->GetLevel()) + PYRE_FEAR_LEVEL_MARGIN;

        for (const auto& actorPtr : struck) {
            auto* victim = actorPtr.get();
            if (!victim || victim->IsDead() || victim->IsDisabled() || !victim->Is3DLoaded() ||
                victim->IsInKillMove()) {
                continue;
            }
            const auto pos = victim->GetPosition();
            const float dist = pos.GetDistance(origin);
            const float prox = std::clamp(1.0f - dist / radius, 0.0f, 1.0f);

            DispelPriorPyreEffects(victim);

            if (dmgSpell) {
                DunmerDetail::ScopedOwnCast guard;
                Hub::CastOnWithMagnitude(dmgSpell, a_player, victim, burnDps);
            }

            if (victim->IsDead()) continue;

            if (g_forms.onryoDreadSpell) {
                DunmerDetail::ScopedOwnCast guard;
                Hub::CastOnWithOverrides(g_forms.onryoDreadSpell, a_player, victim, 0.0f, dreadDuration);
                TargetOverlay::Track(victim, TargetOverlay::Kind::kOnryoDread, g_forms.onryoDreadSpell, dreadDuration,
                                     static_cast<std::uint8_t>(stacks));
                Vfx::PlayOnryoDreadVictim(victim, false, dreadDuration);
            }

            if (g_forms.pyreTerrorSpell) {
                DunmerDetail::ScopedOwnCast guard;
                Hub::CastOnWithOverrides(g_forms.pyreTerrorSpell, a_player, victim, fearLevelCap, dreadDuration);
            }

            if (!IsPushImmune(victim)) {
                // Native directional stagger breaks melee wind-ups (CommonLibSSE-NG/include/RE/A/Actor.h:775, CommonLibSSE-NG/src/RE/A/Actor.cpp:1351-1356)
                victim->Stagger(PYRE_STAGGER_MIN + (PYRE_STAGGER_MAX - PYRE_STAGGER_MIN) * prox, a_player);

                // Horizontal ApplyCurrent shoves standing targets out of swing reach in Havok m/s without ragdolling
                if (auto* ctrl = victim->GetCharController();
                    ctrl && !ctrl->flags.any(RE::CHARACTER_FLAGS::kNotPushable,
                                             RE::CHARACTER_FLAGS::kNotPushablePermanent)) {
                    float dx = pos.x - origin.x;
                    float dy = pos.y - origin.y;
                    const float len = std::hypot(dx, dy);
                    if (len > 1.0e-3f) {
                        dx /= len;
                        dy /= len;
                    } else {
                        dx = std::sin(playerYaw);
                        dy = std::cos(playerYaw);
                    }
                    victim->ApplyCurrent(PYRE_PUSH_TIME, RE::hkVector4{ dx * havokSpeed, dy * havokSpeed, 0.0f, 0.0f });
                }
                ++pushedCount;
            }
        }

        logger::debug(
            "power: Veloth's Pyre (+{} Cinder-Edge, r={:.0f}u, {:.1f}s dread/fear, {:.1f} Fire/s, {:.1f} m/s) hit {} "
            "hostile(s) (pushed {}, fear cap lv {:.0f})",
            stacks, radius, dreadDuration, burnDps, havokSpeed, struck.size(), pushedCount, fearLevelCap);
    }

    void QueuePyreShockwave(RE::Actor* a_player, std::int32_t a_stokedStacks)
    {
        if (!a_player) return;
        const auto handle = a_player->GetHandle();
        const auto gen = g_pyreGen.load(std::memory_order_acquire);
        if (auto* tasks = SKSE::GetTaskInterface()) {
            tasks->AddTask([handle, a_stokedStacks, gen]() {
                if (g_pyreGen.load(std::memory_order_acquire) != gen) return;
                const auto refr = handle.get();
                if (auto* player = refr ? refr->As<RE::Actor>() : nullptr) {
                    DetonatePyreShockwave(player, a_stokedStacks);
                }
            });
        }
    }

    // Strictly damage-triggered once per fight while in combat, never on passive aggro entry
    void OnPlayerDamagedInCombat(RE::Actor* a_player, const char* a_why)
    {
        if (g_pyreUsedThisFight || !a_player || !g_forms.pyreSpells[0]) return;
        if (!a_player->IsInCombat() || a_player->IsDead()) return;

        auto* owner = a_player->AsActorValueOwner();
        if (!owner || owner->GetActorValue(RE::ActorValue::kHealth) <= 0.0f) return;

        const float threshold = Menu::PyreHealthThreshold();
        if (threshold <= 0.0f) return;
        if (Hub::GetActorValuePercentage(a_player, RE::ActorValue::kHealth) > threshold) return;
        if (!DunmerDetail::HasDunmerPerk(a_player)) return;

        const std::int32_t consumed = DunmerDetail::ConsumeCinderEdge(a_player, "stoked Veloth's Pyre");
        const float dreadDuration = PYRE_DREAD_DURATION_BASE + PYRE_DREAD_DURATION_PER_STACK * static_cast<float>(consumed);

        g_pyreUsedThisFight = true;
        Hub::RecordCrisisSurge();
        g_pyreStokedStacks = consumed;
        g_terrorGuardRemaining = dreadDuration + PYRE_TERROR_GUARD_BUFFER;
        g_peaceAfterGuard = 0.0f;
        g_trackingCombatHealth = false;
        g_hostileWatchRemaining = 0.0f;
        g_preHitHealth = 0.0f;
        Hub::WakeOutOfCombat();

        for (auto* pyreSpell : g_forms.pyreSpells) {
            if (pyreSpell && Hub::HasActiveEffectFrom(a_player, pyreSpell)) {
                Hub::DispelEffectsFrom(a_player, pyreSpell);
            }
        }
        {
            DunmerDetail::ScopedOwnCast guard;
            Hub::CastOn(g_forms.pyreSpells[0], a_player, a_player);
        }

        const bool ashIgnited = consumed > 0 && DunmerDetail::GrantAshBrandFromPyre(a_player, consumed);
        QueuePyreShockwave(a_player, consumed);
        Vfx::PlayVelothsPyreWave(a_player, consumed, true, false);
        Hub::MarkHudDirty();
        Notify::Show(PYRE_IGNITED_MESSAGE);

        logger::debug(
            "power: Veloth's Pyre answered on {} (health <= {:.0f}%, consumed {} Cinder-Edge, guard {:.1f}s, "
            "ashBrand={})",
            a_why, threshold * 100.0f, consumed, g_terrorGuardRemaining, ashIgnited);
    }
}

namespace Racials::Dunmer::Detail::Pyre
{
    void LoadForms()
    {
        g_forms = {};
        g_forms.actorTypeDragon = Hub::Resolve<RE::BGSKeyword>("ActorTypeDragon", 0x35D59, Hub::SKYRIM_ESM);
        g_forms.actorTypeGiant = Hub::Resolve<RE::BGSKeyword>("ActorTypeGiant", 0x10E984, Hub::SKYRIM_ESM);
        g_forms.actorTypeDwarven = Hub::Resolve<RE::BGSKeyword>("ActorTypeDwarven", 0x1397A, Hub::SKYRIM_ESM);
        g_forms.immuneParalysis = Hub::Resolve<RE::BGSKeyword>("ImmuneParalysis", 0xF23C5, Hub::SKYRIM_ESM);
        g_forms.mammothRace = Hub::Resolve<RE::TESRace>("MammothRace", 0x131FF, Hub::SKYRIM_ESM);

        g_forms.onryoDreadSpell = Hub::Resolve<RE::SpellItem>("Apo_Prov_Core_OnryoDreadSpell", 0x805, Hub::AB_PLUGIN);
        g_forms.pyreTerrorSpell =
            Hub::Resolve<RE::SpellItem>("Apo_Prov_Dunmer_PyreTerrorSpell", 0xA1E, Hub::AB_PLUGIN);
        g_forms.pyreSpells[0] = Hub::Resolve<RE::SpellItem>("Apo_Prov_Dunmer_PyreSpell1", 0xA0C, Hub::AB_PLUGIN);
        g_forms.pyreSpells[1] = Hub::Resolve<RE::SpellItem>("Apo_Prov_Dunmer_PyreSpell2", 0xA0D, Hub::AB_PLUGIN);
        g_forms.pyreSpells[2] = Hub::Resolve<RE::SpellItem>("Apo_Prov_Dunmer_PyreSpell3", 0xA0E, Hub::AB_PLUGIN);
        g_forms.pyreDamageSpells[0] =
            Hub::Resolve<RE::SpellItem>("Apo_Prov_Dunmer_PyreDamageSpell1", 0xA13, Hub::AB_PLUGIN);
        g_forms.pyreDamageSpells[1] =
            Hub::Resolve<RE::SpellItem>("Apo_Prov_Dunmer_PyreDamageSpell2", 0xA14, Hub::AB_PLUGIN);
        g_forms.pyreDamageSpells[2] =
            Hub::Resolve<RE::SpellItem>("Apo_Prov_Dunmer_PyreDamageSpell3", 0xA15, Hub::AB_PLUGIN);
    }

    void OnPreLoadGame()
    {
        g_pyreGen.fetch_add(1, std::memory_order_acq_rel);
    }

    void OnGameLoaded()
    {
        g_pyreGen.fetch_add(1, std::memory_order_acq_rel);
        g_pyreUsedThisFight = false;
        g_pyreStokedStacks = 0;
        g_terrorGuardRemaining = 0.0f;
        g_peaceAfterGuard = 0.0f;
        g_trackingCombatHealth = false;
        g_lastCombatHealth = 0.0f;
        g_hostileWatchRemaining = 0.0f;
        g_preHitHealth = 0.0f;

        if (auto* player = Hub::Player()) {
            SyncLoadedState(player);
        }
    }

    void SyncLoadedState(RE::Actor* a_player)
    {
        if (ActiveSpell(a_player)) {
            g_pyreUsedThisFight = true;
            g_terrorGuardRemaining = 0.0f;
            g_peaceAfterGuard = 0.0f;
            Hub::WakeOutOfCombat();
        }
    }

    void OnCombatTick(RE::Actor* a_player, float a_delta)
    {
        if (!a_player) return;

        g_peaceAfterGuard = 0.0f;
        if (g_pyreUsedThisFight) {
            g_trackingCombatHealth = false;
            g_hostileWatchRemaining = 0.0f;
            if (g_terrorGuardRemaining > 0.0f) {
                g_terrorGuardRemaining = std::max(0.0f, g_terrorGuardRemaining - UnpausedDelta(a_delta));
            }
            return;
        }

        if (!g_forms.pyreSpells[0] || Menu::PyreHealthThreshold() <= 0.0f) {
            g_trackingCombatHealth = false;
            g_hostileWatchRemaining = 0.0f;
            return;
        }

        auto* owner = a_player->AsActorValueOwner();
        if (!owner) return;

        const float curHealth = owner->GetActorValue(RE::ActorValue::kHealth);
        if (a_player->IsDead() || curHealth <= 0.0f) {
            g_trackingCombatHealth = true;
            g_lastCombatHealth = curHealth;
            g_hostileWatchRemaining = 0.0f;
            return;
        }

        const bool watchArmed = g_hostileWatchRemaining > 0.0f;
        const float dt = UnpausedDelta(a_delta);
        if (watchArmed) {
            g_hostileWatchRemaining = std::max(0.0f, g_hostileWatchRemaining - dt);
        }

        if (!g_trackingCombatHealth) {
            g_trackingCombatHealth = true;
            g_lastCombatHealth = curHealth;
            // Only an opening hostile hit that armed the watch immediately before aggro can trigger on combat entry
            if (watchArmed && curHealth < g_preHitHealth - HEALTH_DROP_EPSILON) {
                if (HasHostileHealthDamageEffect(a_player, true)) {
                    g_preHitHealth = curHealth;
                } else {
                    g_hostileWatchRemaining = 0.0f;
                    g_preHitHealth = 0.0f;
                }
                OnPlayerDamagedInCombat(a_player, "opening hostile hit");
            } else if (g_hostileWatchRemaining <= 0.0f) {
                g_preHitHealth = 0.0f;
            }
            return;
        }

        const float refHealth = watchArmed ? std::max(g_lastCombatHealth, g_preHitHealth) : g_lastCombatHealth;
        if (curHealth >= refHealth) {
            g_lastCombatHealth = curHealth;
            if (g_hostileWatchRemaining <= 0.0f) {
                g_preHitHealth = 0.0f;
            }
            return;
        }

        const float drop = refHealth - curHealth;
        if (watchArmed) {
            if (drop >= HEALTH_DROP_EPSILON) {
                // Consume the watch once this hit settles, keeping it only if an unstarted hostile instant effect is still queued
                g_lastCombatHealth = curHealth;
                if (HasHostileHealthDamageEffect(a_player, true)) {
                    g_preHitHealth = curHealth;
                } else {
                    g_hostileWatchRemaining = 0.0f;
                    g_preHitHealth = 0.0f;
                }
                OnPlayerDamagedInCombat(a_player, "hostile hit");
            } else if (g_hostileWatchRemaining <= 0.0f) {
                g_preHitHealth = 0.0f;
            }
            return;
        }

        // Only walk active effects when Health is actually decreasing so idle combat frames stay lock- and walk-free
        if (!HasHostileHealthDamageEffect(a_player)) {
            g_lastCombatHealth = curHealth;
            return;
        }

        if (drop >= HEALTH_DROP_EPSILON) {
            g_lastCombatHealth = curHealth;
            OnPlayerDamagedInCombat(a_player, "hostile magic damage");
        }
    }

    void OnOutOfCombatTick(RE::Actor*, float a_delta)
    {
        g_trackingCombatHealth = false;
        g_lastCombatHealth = 0.0f;

        if (g_hostileWatchRemaining <= 0.0f && !g_pyreUsedThisFight) return;

        const float dt = UnpausedDelta(a_delta);
        if (dt <= 0.0f) return;

        if (g_hostileWatchRemaining > 0.0f) {
            g_hostileWatchRemaining = std::max(0.0f, g_hostileWatchRemaining - dt);
            if (g_hostileWatchRemaining <= 0.0f) {
                g_preHitHealth = 0.0f;
            }
        }

        if (!g_pyreUsedThisFight) return;

        float rem = dt;
        if (g_terrorGuardRemaining > 0.0f) {
            const float spent = std::min(g_terrorGuardRemaining, rem);
            g_terrorGuardRemaining -= spent;
            rem -= spent;
        }
        if (g_terrorGuardRemaining > 0.0f || rem <= 0.0f) return;

        g_peaceAfterGuard += rem;
        if (g_peaceAfterGuard >= PYRE_OOC_REARM_DELAY) {
            // Keep g_pyreStokedStacks intact while the 20s Pyre state finishes; ReadHud and FillSnapshot gate on ActiveSpell
            g_pyreUsedThisFight = false;
            g_peaceAfterGuard = 0.0f;
            Hub::MarkHudDirty();
            logger::debug("power: Veloth's Pyre re-armed after {:.0f}s continuous out-of-combat peace",
                          PYRE_OOC_REARM_DELAY);
        }
    }

    bool NeedsOutOfCombatTick()
    {
        return g_pyreUsedThisFight || g_hostileWatchRemaining > 0.0f;
    }

    void OnHitTaken(const Internal::IncomingHitContext& a_hit)
    {
        if (g_pyreUsedThisFight || !g_forms.pyreSpells[0] || Menu::PyreHealthThreshold() <= 0.0f) return;
        if (!a_hit.isPlayer || !a_hit.victim || a_hit.victim->IsDead()) return;
        if (a_hit.cause == a_hit.victim || !DunmerDetail::HasDunmerPerk(a_hit.victim)) return;

        auto* causeActor = a_hit.cause ? a_hit.cause->As<RE::Actor>() : nullptr;
        if (causeActor) {
            if (IsPlayerAllyOrSummon(causeActor) || !causeActor->IsHostileToActor(a_hit.victim)) {
                return;
            }
        } else if (!a_hit.victim->IsInCombat()) {
            // Non-actor hazards such as traps out of combat never arm Veloth's Pyre for a later encounter
            return;
        }

        ArmHostileDamageWatch(a_hit.victim);
    }

    void OnMagicEffectApply(const Internal::MagicEffectApplyContext& a_apply)
    {
        if (g_pyreUsedThisFight || !g_forms.pyreSpells[0] || Menu::PyreHealthThreshold() <= 0.0f) return;
        if (a_apply.casterIsPlayer || !a_apply.target || !a_apply.effect) return;
        auto* player = Hub::Player();
        if (!player || a_apply.target != player || player->IsDead()) return;
        if (!a_apply.caster || a_apply.caster == player || IsPlayerAllyOrSummon(a_apply.caster)) return;
        if (!DunmerDetail::HasDunmerPerk(player)) return;

        const bool hostileSource = a_apply.caster->IsHostileToActor(player) ||
                                   (player->IsInCombat() && a_apply.effect->IsHostile());
        if (!hostileSource) return;

        const bool mayDamageHealth =
            IsHealthDamagingEffectSetting(a_apply.effect) ||
            (a_apply.effect->IsHostile() && a_apply.effect->GetArchetype() == RE::EffectSetting::Archetype::kScript);
        if (!mayDamageHealth) return;

        ArmHostileDamageWatch(player);
    }

    bool IsOwnMagic(const RE::MagicItem* a_magic)
    {
        if (!a_magic) return false;
        if (a_magic == g_forms.onryoDreadSpell || a_magic == g_forms.pyreTerrorSpell) return true;
        for (const auto* s : g_forms.pyreSpells) {
            if (a_magic == s) return true;
        }
        for (const auto* s : g_forms.pyreDamageSpells) {
            if (a_magic == s) return true;
        }
        return false;
    }

    RE::SpellItem* ActiveSpell(RE::Actor* a_player)
    {
        if (!a_player) return nullptr;
        auto* magicTarget = a_player->AsMagicTarget();
        auto* effects = magicTarget ? magicTarget->GetActiveEffectList() : nullptr;
        if (!effects) return nullptr;

        for (const auto* effect : *effects) {
            if (!effect || effect->flags.any(RE::ActiveEffect::Flag::kInactive, RE::ActiveEffect::Flag::kDispelled)) {
                continue;
            }
            for (auto* spell : g_forms.pyreSpells) {
                if (spell && effect->spell == spell) {
                    return spell;
                }
            }
        }
        return nullptr;
    }

    Hub::EffectTiming ActiveTiming(RE::Actor* a_player)
    {
        Hub::EffectTiming best;
        if (!a_player) return best;
        auto* magicTarget = a_player->AsMagicTarget();
        auto* effects = magicTarget ? magicTarget->GetActiveEffectList() : nullptr;
        if (!effects) return best;

        for (const auto* effect : *effects) {
            if (!effect || effect->flags.any(RE::ActiveEffect::Flag::kInactive, RE::ActiveEffect::Flag::kDispelled) ||
                effect->duration <= 0.0f || effect->elapsedSeconds >= effect->duration) {
                continue;
            }
            bool matched = false;
            for (const auto* spell : g_forms.pyreSpells) {
                if (spell && effect->spell == spell) {
                    matched = true;
                    break;
                }
            }
            if (!matched) continue;
            const float remaining = std::max(0.0f, effect->duration - effect->elapsedSeconds);
            const float frac = std::clamp(remaining / effect->duration, 0.0f, 1.0f);
            if (frac > best.fraction) {
                best.fraction = frac;
                best.remaining = remaining;
            }
        }
        return best;
    }

    std::int32_t StokedStacks()
    {
        return g_pyreStokedStacks;
    }

    void FillSnapshot(RE::Actor* a_player, Snapshot& a_out)
    {
        const bool active = ActiveSpell(a_player) != nullptr;
        a_out.pyreActive = active;
        a_out.pyreStokedStacks = active ? g_pyreStokedStacks : 0;
        a_out.pyreUsedThisFight = g_pyreUsedThisFight;
    }
}
