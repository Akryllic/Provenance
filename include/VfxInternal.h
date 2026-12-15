#pragma once

#include <cstdint>
#include <string>

#include "Vfx.h"

namespace Vfx::Internal
{
    enum class CueId : std::uint8_t
    {
        kOnryoDreadWave = 0,
        kOnryoDreadVictim,
        kNordCrisis,
        kThuumRekindled,
        kCorrosiveVenom,
        kHistCrisisPurge,
        kAetherialConvergence,
        kAshBrandIgnition,
        kAshBrandSear,
        kVelothsPyre,
        kImperialShatter,
        kImperialRallyWave,
        kImperialRallyAlly,
        kKhajiitBleed,
        kArteryRend,
        kJonesPounce,
        kBretonCounterSeal,
        kOrsimerBloodthirst,
        kRedguardShehai,
        kBosmerMark,
        kBosmerPactShot,
        kBosmerPounce,
        kCount
    };

    struct MeshSlot
    {
        std::string path;
        float scale = 1.0f;
        float lifetime = 1.5f;
    };

    struct ResolvedForms
    {
        RE::TESEffectShader* dismayFxs = nullptr;
        RE::TESEffectShader* damageHealthFxs = nullptr;
        RE::TESEffectShader* vampireGoreFxs = nullptr;
        RE::TESEffectShader* absorbHealthFxs = nullptr;
        RE::TESEffectShader* wardFxs = nullptr;
        RE::TESEffectShader* shieldSpellFxs = nullptr;
        RE::TESEffectShader* paralyzeFxs = nullptr;
        RE::TESEffectShader* absorbGreenFxs = nullptr;
        RE::TESEffectShader* enchFireFxs = nullptr;
        RE::TESEffectShader* ashSpawnFxs = nullptr;
        RE::TESEffectShader* healMysticFxs = nullptr;
        RE::TESEffectShader* elementalFuryFxs = nullptr;
        RE::TESEffectShader* ghostEtherealFxs = nullptr;
        RE::TESEffectShader* whirlwindCloakFxs = nullptr;

        RE::BGSSoundDescriptorForm* dismaySnd = nullptr;
        RE::BGSSoundDescriptorForm* battleCrySnd = nullptr;
        RE::BGSSoundDescriptorForm* elementalFurySnd = nullptr;
        RE::BGSSoundDescriptorForm* serpentImpactSnd = nullptr;
        RE::BGSSoundDescriptorForm* morasGraspSnd = nullptr;
        RE::BGSSoundDescriptorForm* aetherialImpactSnd = nullptr;
        RE::BGSSoundDescriptorForm* fireFlameStartSnd = nullptr;
        RE::BGSSoundDescriptorForm* ashShellFreezeSnd = nullptr;
        RE::BGSSoundDescriptorForm* shieldBashPowerSnd = nullptr;
        RE::BGSSoundDescriptorForm* disarmImpactSnd = nullptr;
        RE::BGSSoundDescriptorForm* imperialHornSnd = nullptr;
        RE::BGSSoundDescriptorForm* bladeFleshSnd = nullptr;
        RE::BGSSoundDescriptorForm* largeMetalFleshSnd = nullptr;
        RE::BGSSoundDescriptorForm* goreSnd = nullptr;
        RE::BGSSoundDescriptorForm* invisOutSnd = nullptr;
        RE::BGSSoundDescriptorForm* wardBreakSnd = nullptr;
        RE::BGSSoundDescriptorForm* wardAbsorbSnd = nullptr;
        RE::BGSSoundDescriptorForm* vampireDrainHitSnd = nullptr;
        RE::BGSSoundDescriptorForm* unsheatheShockSnd = nullptr;
        RE::BGSSoundDescriptorForm* miraakBladeSnd = nullptr;
        RE::BGSSoundDescriptorForm* arrowFleshSnd = nullptr;
        RE::BGSSoundDescriptorForm* axeLargeFleshSnd = nullptr;
    };

    [[nodiscard]] const ResolvedForms& Forms() noexcept;
    [[nodiscard]] const MeshSlot& Slot(CueId a_cue) noexcept;
    [[nodiscard]] bool ModeAllows(Mode a_required) noexcept;
    [[nodiscard]] std::uint64_t SessionGen() noexcept;
    [[nodiscard]] bool VelothsPyreUsesCustomRing() noexcept;
    [[nodiscard]] bool VelothsPyreOverriddenByIni() noexcept;
    [[nodiscard]] bool IsCifInstalled() noexcept;

    void ClearShaderCooldowns();
}
