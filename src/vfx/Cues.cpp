#include "PCH.h"
#include "Vfx.h"
#include "VfxInternal.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <mutex>
#include <unordered_map>
#include <utility>

namespace Vfx
{
    namespace
    {
        using Internal::CueId;
        using Internal::Forms;
        using Internal::IsCifInstalled;
        using Internal::ModeAllows;
        using Internal::SessionGen;
        using Internal::Slot;
        using Internal::VelothsPyreOverriddenByIni;
        using Internal::VelothsPyreUsesCustomRing;

        constexpr std::uint32_t PARTICLE_SPAWN_FLAGS = 7;
        constexpr auto SHADER_DEDUP_WINDOW = std::chrono::milliseconds(750);

        struct ShaderKey
        {
            RE::FormID actorId = 0;
            CueId cue = CueId::kOnryoDreadWave;

            bool operator==(const ShaderKey&) const = default;
        };

        struct ShaderKeyHash
        {
            std::size_t operator()(const ShaderKey& a_key) const noexcept
            {
                return (static_cast<std::size_t>(a_key.actorId) << 8) ^ static_cast<std::size_t>(a_key.cue);
            }
        };

        std::mutex g_cooldownLock;
        std::unordered_map<ShaderKey, std::chrono::steady_clock::time_point, ShaderKeyHash> g_shaderCooldowns;

        [[nodiscard]] RE::NiMatrix3 IdentityMatrix() noexcept
        {
            RE::NiMatrix3 m{};
            m.entry[0][0] = 1.0f;
            m.entry[0][1] = 0.0f;
            m.entry[0][2] = 0.0f;
            m.entry[1][0] = 0.0f;
            m.entry[1][1] = 1.0f;
            m.entry[1][2] = 0.0f;
            m.entry[2][0] = 0.0f;
            m.entry[2][1] = 0.0f;
            m.entry[2][2] = 1.0f;
            return m;
        }

        [[nodiscard]] bool ActorValidForVfx(const RE::Actor* a_actor)
        {
            return a_actor && !a_actor->IsDisabled() && a_actor->Is3DLoaded() && a_actor->GetParentCell() != nullptr;
        }

        template <class Fn>
        void Dispatch(RE::Actor* a_actor, bool a_defer, Fn&& a_fn)
        {
            if (!a_actor) {
                return;
            }
            if (!a_defer) {
                if (ActorValidForVfx(a_actor)) {
                    a_fn(a_actor);
                }
                return;
            }

            const auto handle = a_actor->GetHandle();
            const auto gen = SessionGen();
            if (auto* tasks = SKSE::GetTaskInterface()) {
                tasks->AddTask([handle, gen, fn = std::forward<Fn>(a_fn)]() mutable {
                    if (SessionGen() != gen) {
                        return;
                    }
                    auto refr = handle.get();
                    auto* actor = refr ? refr->As<RE::Actor>() : nullptr;
                    if (ActorValidForVfx(actor)) {
                        fn(actor);
                    }
                });
            }
        }

        template <class Fn>
        void DispatchPair(RE::Actor* a_first, RE::Actor* a_second, bool a_defer, Fn&& a_fn)
        {
            if (!a_first && !a_second) {
                return;
            }
            if (!a_defer) {
                auto* first = ActorValidForVfx(a_first) ? a_first : nullptr;
                auto* second = ActorValidForVfx(a_second) ? a_second : nullptr;
                if (first || second) {
                    a_fn(first, second);
                }
                return;
            }

            const auto h1 = a_first ? a_first->GetHandle() : RE::ObjectRefHandle{};
            const auto h2 = a_second ? a_second->GetHandle() : RE::ObjectRefHandle{};
            const auto gen = SessionGen();
            if (auto* tasks = SKSE::GetTaskInterface()) {
                tasks->AddTask([h1, h2, gen, fn = std::forward<Fn>(a_fn)]() mutable {
                    if (SessionGen() != gen) {
                        return;
                    }
                    auto r1 = h1 ? h1.get() : RE::NiPointer<RE::TESObjectREFR>{};
                    auto r2 = h2 ? h2.get() : RE::NiPointer<RE::TESObjectREFR>{};
                    auto* a1 = r1 ? r1->As<RE::Actor>() : nullptr;
                    auto* a2 = r2 ? r2->As<RE::Actor>() : nullptr;
                    if (!ActorValidForVfx(a1)) {
                        a1 = nullptr;
                    }
                    if (!ActorValidForVfx(a2)) {
                        a2 = nullptr;
                    }
                    if (a1 || a2) {
                        fn(a1, a2);
                    }
                });
            }
        }

        // World-space radial waves pass targetNode = nullptr and an explicit identity matrix so torso pitch never tilts horizontal rings (ersh1/Precision/src/AttackTrail.cpp:52, ersh1/OpenAnimationReplacer/src/Functions.cpp:473)
        void SpawnWorldParticle(RE::Actor* a_actor, const char* a_mesh, float a_scale, float a_lifetime,
                                float a_zOffset)
        {
            if (!a_actor || !a_mesh || !*a_mesh) {
                return;
            }
            auto* cell = a_actor->GetParentCell();
            if (!cell) {
                return;
            }
            RE::NiPoint3 pos = a_actor->GetPosition();
            pos.z += a_zOffset;
            RE::BSTempEffectParticle::Spawn(cell, a_lifetime, a_mesh, IdentityMatrix(), pos, a_scale,
                                            PARTICLE_SPAWN_FLAGS, nullptr);
        }

        // Resolves a bone across active, third-person, and first-person 3D trees and spawns with world-space transform as required by flags = 7 (ersh1/OpenAnimationReplacer/src/Functions.cpp:473, Seb263/SkyrimSE_CoreImpactFramework/src/Features/ImpactEffect.hpp:242)
        void SpawnBoneParticle(RE::Actor* a_actor, const char* a_mesh, float a_scale, float a_lifetime,
                               bool a_preferWeaponHand)
        {
            if (!a_actor || !a_mesh || !*a_mesh) {
                return;
            }
            auto* cell = a_actor->GetParentCell();
            if (!cell) {
                return;
            }

            RE::NiAVObject* node = nullptr;
            if (a_preferWeaponHand) {
                auto findWeaponOrHand = [](RE::NiAVObject* a_tree) -> RE::NiAVObject* {
                    if (!a_tree) {
                        return nullptr;
                    }
                    if (auto* weap = a_tree->GetObjectByName("WEAPON")) {
                        return weap;
                    }
                    return a_tree->GetObjectByName("NPC R Hand [RHand]");
                };
                node = findWeaponOrHand(a_actor->GetCurrent3D());
                if (!node) {
                    node = findWeaponOrHand(a_actor->Get3D(false));
                }
                if (!node) {
                    node = findWeaponOrHand(a_actor->Get3D(true));
                }
            }

            if (!node) {
                RE::NiAVObject* root = a_actor->Get3D();
                if (!root) {
                    root = a_actor->GetCurrent3D();
                }
                if (root) {
                    node = root->GetObjectByName("NPC Spine2 [Spn2]");
                    if (!node) {
                        node = root->GetObjectByName("NPC Root [Root]");
                    }
                }
            }

            if (node) {
                RE::BSTempEffectParticle::Spawn(cell, a_lifetime, a_mesh, node->world.rotate, node->world.translate,
                                                a_scale, PARTICLE_SPAWN_FLAGS, node);
            } else {
                RE::NiPoint3 pos = a_actor->GetPosition();
                pos.z += 80.0f;
                RE::BSTempEffectParticle::Spawn(cell, a_lifetime, a_mesh, IdentityMatrix(), pos, a_scale,
                                                PARTICLE_SPAWN_FLAGS, nullptr);
            }
        }

        void ApplyShaderDedup(RE::Actor* a_actor, RE::TESEffectShader* a_shader, float a_duration, CueId a_cue,
                              bool a_deduplicate)
        {
            if (!a_actor || !a_shader) {
                return;
            }
            if (a_deduplicate) {
                const auto now = std::chrono::steady_clock::now();
                const ShaderKey key{ a_actor->GetFormID(), a_cue };
                std::scoped_lock lock(g_cooldownLock);
                if (const auto it = g_shaderCooldowns.find(key); it != g_shaderCooldowns.end()) {
                    if (now - it->second < SHADER_DEDUP_WINDOW) {
                        return;
                    }
                }
                if (g_shaderCooldowns.size() > 64) {
                    std::erase_if(g_shaderCooldowns, [&](const auto& a_entry) {
                        return now - a_entry.second >= SHADER_DEDUP_WINDOW;
                    });
                }
                g_shaderCooldowns[key] = now;
            }
            a_actor->ApplyEffectShader(a_shader, a_duration);
        }

        // Spatializes a sound descriptor at the actor's 3D node with user-scaled volume (CommonLibSSE-NG/include/RE/B/BSAudioManager.h:45, CommonLibSSE-NG/include/RE/B/BSSoundHandle.h:44-48, ItzIvy05/IvysAltDeathMod/src/DeathSound.cpp:62)
        void PlaySpatialSound(RE::Actor* a_actor, RE::BGSSoundDescriptorForm* a_sound, float a_baseVolume)
        {
            if (!a_actor || !a_sound || !AudioEnabled()) {
                return;
            }
            auto* am = RE::BSAudioManager::GetSingleton();
            if (!am) {
                return;
            }

            RE::BSSoundHandle handle;
            if (!am->GetSoundHandle(handle, a_sound)) {
                return;
            }
            if (auto* node = a_actor->Get3D()) {
                handle.SetObjectToFollow(node);
            } else {
                handle.SetPosition(a_actor->GetPosition());
            }
            const float vol = std::clamp(a_baseVolume * AudioVolume(), 0.0f, 1.0f);
            handle.SetVolume(vol);
            handle.Play();
        }
    }

    namespace Internal
    {
        void ClearShaderCooldowns()
        {
            std::scoped_lock lock(g_cooldownLock);
            g_shaderCooldowns.clear();
        }
    }

    void PlayOnryoDreadWave(RE::Actor* a_source, bool a_defer)
    {
        if (!ModeAllows(Mode::kMinimal)) {
            return;
        }
        Dispatch(a_source, a_defer, [](RE::Actor* a_actor) {
            const auto& slot = Slot(CueId::kOnryoDreadWave);
            SpawnWorldParticle(a_actor, slot.path.c_str(), slot.scale, slot.lifetime, 30.0f);
            PlaySpatialSound(a_actor, Forms().dismaySnd, 0.85f);
        });
    }

    void PlayOnryoDreadVictim(RE::Actor* a_victim, bool a_defer, float a_duration)
    {
        if (!ModeAllows(Mode::kMinimal)) {
            return;
        }
        const float duration = a_duration > 0.0f ? a_duration : 4.0f;
        Dispatch(a_victim, a_defer, [duration](RE::Actor* a_actor) {
            ApplyShaderDedup(a_actor, Forms().dismayFxs, duration, CueId::kOnryoDreadVictim, true);
        });
    }

    void PlayNordCrisis(RE::Actor* a_player, bool a_defer)
    {
        if (!ModeAllows(Mode::kMinimal)) {
            return;
        }
        Dispatch(a_player, a_defer, [](RE::Actor* a_actor) {
            const auto& slot = Slot(CueId::kNordCrisis);
            SpawnWorldParticle(a_actor, slot.path.c_str(), slot.scale, slot.lifetime, 24.0f);
            ApplyShaderDedup(a_actor, Forms().whirlwindCloakFxs, 4.0f, CueId::kNordCrisis, true);
            PlaySpatialSound(a_actor, Forms().battleCrySnd, 0.90f);
        });
    }

    void PlayThuumRekindled(RE::Actor* a_player, bool a_defer)
    {
        if (!ModeAllows(Mode::kStandard)) {
            return;
        }
        Dispatch(a_player, a_defer, [](RE::Actor* a_actor) {
            const auto& slot = Slot(CueId::kThuumRekindled);
            SpawnBoneParticle(a_actor, slot.path.c_str(), slot.scale, slot.lifetime, false);
            PlaySpatialSound(a_actor, Forms().elementalFurySnd, 0.65f);
        });
    }

    void PlayCorrosiveVenom(RE::Actor* a_victim, bool a_defer)
    {
        if (!ModeAllows(Mode::kMinimal)) {
            return;
        }
        Dispatch(a_victim, a_defer, [](RE::Actor* a_actor) {
            const auto& slot = Slot(CueId::kCorrosiveVenom);
            SpawnBoneParticle(a_actor, slot.path.c_str(), slot.scale, slot.lifetime, false);
            ApplyShaderDedup(a_actor, Forms().paralyzeFxs, 6.0f, CueId::kCorrosiveVenom, true);
            PlaySpatialSound(a_actor, Forms().serpentImpactSnd, 0.80f);
        });
    }

    void PlayHistCrisisPurge(RE::Actor* a_player, bool a_defer)
    {
        if (!ModeAllows(Mode::kMinimal)) {
            return;
        }
        Dispatch(a_player, a_defer, [](RE::Actor* a_actor) {
            const auto& slot = Slot(CueId::kHistCrisisPurge);
            SpawnBoneParticle(a_actor, slot.path.c_str(), slot.scale, slot.lifetime, false);
            ApplyShaderDedup(a_actor, Forms().absorbGreenFxs, 3.0f, CueId::kHistCrisisPurge, true);
            PlaySpatialSound(a_actor, Forms().morasGraspSnd, 0.80f);
        });
    }

    void PlayAetherialConvergence(RE::Actor* a_player, bool a_defer)
    {
        if (!ModeAllows(Mode::kMinimal)) {
            return;
        }
        Dispatch(a_player, a_defer, [](RE::Actor* a_actor) {
            const auto& slot = Slot(CueId::kAetherialConvergence);
            SpawnBoneParticle(a_actor, slot.path.c_str(), slot.scale, slot.lifetime, false);
            ApplyShaderDedup(a_actor, Forms().healMysticFxs, 2.5f, CueId::kAetherialConvergence, true);
            PlaySpatialSound(a_actor, Forms().aetherialImpactSnd, 0.85f);
        });
    }

    void PlayAshBrandIgnition(RE::Actor* a_player, bool a_defer)
    {
        if (!ModeAllows(Mode::kStandard)) {
            return;
        }
        Dispatch(a_player, a_defer, [](RE::Actor* a_actor) {
            const auto& slot = Slot(CueId::kAshBrandIgnition);
            SpawnBoneParticle(a_actor, slot.path.c_str(), slot.scale, slot.lifetime, true);
            ApplyShaderDedup(a_actor, Forms().enchFireFxs, 5.0f, CueId::kAshBrandIgnition, true);
            PlaySpatialSound(a_actor, Forms().fireFlameStartSnd, 0.70f);
        });
    }

    void PlayAshBrandSear(RE::Actor* a_victim, bool a_defer)
    {
        if (!ModeAllows(Mode::kStandard)) {
            return;
        }
        Dispatch(a_victim, a_defer, [](RE::Actor* a_actor) {
            ApplyShaderDedup(a_actor, Forms().ashSpawnFxs, 5.0f, CueId::kAshBrandSear, true);
            PlaySpatialSound(a_actor, Forms().ashShellFreezeSnd, 0.70f);
        });
    }

    void PlayVelothsPyreWave(RE::Actor* a_player, std::int32_t a_stokedStacks, bool a_playTierSound, bool a_defer)
    {
        if (!ModeAllows(Mode::kMinimal)) {
            return;
        }
        constexpr std::array<float, 4> STACK_SCALES{ 0.88f, 1.00f, 1.12f, 1.25f };
        const auto stacks = static_cast<std::size_t>(std::clamp(a_stokedStacks, 0, 3));
        const float stackScale = STACK_SCALES[stacks];
        Dispatch(a_player, a_defer, [stackScale, a_playTierSound](RE::Actor* a_actor) {
            const auto& slot = Slot(CueId::kVelothsPyre);
            const float scale = slot.scale * stackScale;
            const float zOffset = VelothsPyreUsesCustomRing() ? 2.0f : 14.0f;
            SpawnWorldParticle(a_actor, slot.path.c_str(), scale, slot.lifetime, zOffset);

            if (!VelothsPyreUsesCustomRing() && !VelothsPyreOverriddenByIni()) {
                SpawnWorldParticle(a_actor, "Magic\\VoicePushProjectileRed01.nif", scale * 0.80f, 1.2f, 20.0f);
            }
            if (a_playTierSound) {
                PlaySpatialSound(a_actor, Forms().fireFlameStartSnd, 0.90f);
            }
        });
    }

    void PlayImperialShatter(RE::Actor* a_victim, bool a_defer)
    {
        if (!ModeAllows(Mode::kMinimal)) {
            return;
        }
        Dispatch(a_victim, a_defer, [](RE::Actor* a_actor) {
            const auto& slot = Slot(CueId::kImperialShatter);
            SpawnBoneParticle(a_actor, slot.path.c_str(), slot.scale, slot.lifetime, false);
            ApplyShaderDedup(a_actor, Forms().shieldSpellFxs, 6.0f, CueId::kImperialShatter, true);
            PlaySpatialSound(a_actor, Forms().shieldBashPowerSnd, 0.85f);
            PlaySpatialSound(a_actor, Forms().disarmImpactSnd, 0.70f);
        });
    }

    void PlayImperialRallyWave(RE::Actor* a_player, bool a_defer)
    {
        if (!ModeAllows(Mode::kMinimal)) {
            return;
        }
        Dispatch(a_player, a_defer, [](RE::Actor* a_actor) {
            const auto& slot = Slot(CueId::kImperialRallyWave);
            SpawnWorldParticle(a_actor, slot.path.c_str(), slot.scale, slot.lifetime, 24.0f);
            PlaySpatialSound(a_actor, Forms().imperialHornSnd, 0.75f);
        });
    }

    void PlayImperialRallyAlly(RE::Actor* a_ally, bool a_defer)
    {
        if (!ModeAllows(Mode::kMinimal)) {
            return;
        }
        Dispatch(a_ally, a_defer, [](RE::Actor* a_actor) {
            ApplyShaderDedup(a_actor, Forms().healMysticFxs, 1.5f, CueId::kImperialRallyAlly, true);
        });
    }

    void PlayKhajiitBleed(RE::Actor* a_victim, bool a_defer)
    {
        if (!ModeAllows(Mode::kStandard)) {
            return;
        }
        Dispatch(a_victim, a_defer, [](RE::Actor* a_actor) {
            const auto& slot = Slot(CueId::kKhajiitBleed);
            SpawnBoneParticle(a_actor, slot.path.c_str(), slot.scale, slot.lifetime, false);
            ApplyShaderDedup(a_actor, Forms().damageHealthFxs, 5.0f, CueId::kKhajiitBleed, true);
            PlaySpatialSound(a_actor, Forms().bladeFleshSnd, 0.60f);
        });
    }

    void PlayArteryRend(RE::Actor* a_victim, bool a_defer)
    {
        if (!ModeAllows(Mode::kMinimal)) {
            return;
        }
        Dispatch(a_victim, a_defer, [](RE::Actor* a_actor) {
            const auto& slot = Slot(CueId::kArteryRend);
            SpawnBoneParticle(a_actor, slot.path.c_str(), slot.scale, slot.lifetime, false);
            SpawnBoneParticle(a_actor, "Effects\\BloodSprayDecap01.nif", 0.75f, 1.2f, false);
            ApplyShaderDedup(a_actor, Forms().vampireGoreFxs, 1.2f, CueId::kArteryRend, true);
            PlaySpatialSound(a_actor, Forms().largeMetalFleshSnd, 0.90f);
            PlaySpatialSound(a_actor, Forms().goreSnd, 0.80f);
        });
    }

    void PlayJonesPounce(RE::Actor* a_player, bool a_defer)
    {
        if (!ModeAllows(Mode::kStandard)) {
            return;
        }
        Dispatch(a_player, a_defer, [](RE::Actor* a_actor) {
            const auto& slot = Slot(CueId::kJonesPounce);
            SpawnWorldParticle(a_actor, slot.path.c_str(), slot.scale, slot.lifetime, 20.0f);
            ApplyShaderDedup(a_actor, Forms().ghostEtherealFxs, 1.5f, CueId::kJonesPounce, true);
            PlaySpatialSound(a_actor, Forms().invisOutSnd, 0.70f);
        });
    }

    void PlayBretonCounterSeal(RE::Actor* a_player, RE::Actor* a_victim, bool a_defer)
    {
        if (!ModeAllows(Mode::kMinimal)) {
            return;
        }
        DispatchPair(a_player, a_victim, a_defer, [](RE::Actor* a_caster, RE::Actor* a_target) {
            if (a_target) {
                const auto& slot = Slot(CueId::kBretonCounterSeal);
                SpawnBoneParticle(a_target, slot.path.c_str(), slot.scale, slot.lifetime, false);
                ApplyShaderDedup(a_target, Forms().wardFxs, 2.0f, CueId::kBretonCounterSeal, true);
                PlaySpatialSound(a_target, Forms().wardBreakSnd, 0.85f);
            }
            if (a_caster) {
                PlaySpatialSound(a_caster, Forms().wardAbsorbSnd, 0.75f);
            }
        });
    }

    void PlayOrsimerBloodthirstSpend(RE::Actor* a_player, RE::Actor* a_victim, bool a_defer)
    {
        if (!ModeAllows(Mode::kMinimal)) {
            return;
        }
        DispatchPair(a_player, a_victim, a_defer, [](RE::Actor* a_orc, RE::Actor* a_target) {
            const auto& slot = Slot(CueId::kOrsimerBloodthirst);
            if (a_target) {
                SpawnBoneParticle(a_target, slot.path.c_str(), slot.scale, slot.lifetime, false);
                SpawnBoneParticle(a_target, "Effects\\ImpactEffects\\BloodSprayLargeImpact01.nif", 0.80f, 1.2f, false);
            }
            if (a_orc) {
                SpawnBoneParticle(a_orc, slot.path.c_str(), slot.scale * 0.85f, slot.lifetime, false);
                ApplyShaderDedup(a_orc, Forms().absorbHealthFxs, 5.0f, CueId::kOrsimerBloodthirst, true);
                PlaySpatialSound(a_orc, Forms().vampireDrainHitSnd, 0.75f);
            }
            if (!IsCifInstalled()) {
                PlaySpatialSound(a_target ? a_target : a_orc, Forms().goreSnd, 0.80f);
            }
        });
    }

    void PlayRedguardShehai(RE::Actor* a_player, bool a_defer)
    {
        if (!ModeAllows(Mode::kMinimal)) {
            return;
        }
        Dispatch(a_player, a_defer, [](RE::Actor* a_actor) {
            const auto& slot = Slot(CueId::kRedguardShehai);
            SpawnBoneParticle(a_actor, slot.path.c_str(), slot.scale, slot.lifetime, true);
            ApplyShaderDedup(a_actor, Forms().elementalFuryFxs, 5.0f, CueId::kRedguardShehai, true);
            PlaySpatialSound(a_actor, Forms().unsheatheShockSnd, 0.80f);
            PlaySpatialSound(a_actor, Forms().miraakBladeSnd, 0.75f);
        });
    }

    void PlayBosmerMark(RE::Actor* a_victim, bool a_defer)
    {
        if (!ModeAllows(Mode::kStandard)) {
            return;
        }
        Dispatch(a_victim, a_defer, [](RE::Actor* a_actor) {
            const auto& slot = Slot(CueId::kBosmerMark);
            SpawnBoneParticle(a_actor, slot.path.c_str(), slot.scale, slot.lifetime, false);
            ApplyShaderDedup(a_actor, Forms().absorbGreenFxs, 6.0f, CueId::kBosmerMark, true);
            PlaySpatialSound(a_actor, Forms().arrowFleshSnd, 0.65f);
        });
    }

    void PlayBosmerPactShot(RE::Actor* a_victim, bool a_defer)
    {
        if (!ModeAllows(Mode::kStandard)) {
            return;
        }
        Dispatch(a_victim, a_defer, [](RE::Actor* a_actor) {
            const auto& slot = Slot(CueId::kBosmerPactShot);
            SpawnBoneParticle(a_actor, slot.path.c_str(), slot.scale, slot.lifetime, false);
        });
    }

    void PlayBosmerPounce(RE::Actor* a_victim, bool a_defer)
    {
        if (!ModeAllows(Mode::kStandard)) {
            return;
        }
        Dispatch(a_victim, a_defer, [](RE::Actor* a_actor) {
            const auto& slot = Slot(CueId::kBosmerPounce);
            SpawnBoneParticle(a_actor, slot.path.c_str(), slot.scale, slot.lifetime, false);
            PlaySpatialSound(a_actor, Forms().axeLargeFleshSnd, 0.85f);
        });
    }

    void PlayBosmerOathBroken(RE::Actor* a_player, bool a_defer)
    {
        if (!ModeAllows(Mode::kMinimal) || !AudioEnabled()) {
            return;
        }
        Dispatch(a_player, a_defer, [](RE::Actor* a_actor) {
            PlaySpatialSound(a_actor, Forms().dismaySnd, 0.50f);
        });
    }
}
