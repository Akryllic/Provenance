#include "PCH.h"
#include "Vfx.h"
#include "VfxInternal.h"

#include "IniText.h"
#include "Settings.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <cmath>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

#include <Windows.h>

namespace Vfx
{
    namespace
    {
        using Internal::CueId;
        using Internal::MeshSlot;
        using Internal::ResolvedForms;

        constexpr const char* PROVENANCE_PLUGIN = "Provenance.esp";
        constexpr const char* SKYRIM_ESM = "Skyrim.esm";
        constexpr const char* DAWNGUARD_ESM = "Dawnguard.esm";
        constexpr const char* DRAGONBORN_ESM = "Dragonborn.esm";
        constexpr const char* SIDECAR_INI_PATH = "Data/SKSE/Plugins/Provenance_VFX.ini";
        constexpr const char* PYRE_RING_MESH = "Provenance\\vfx\\veloths_pyre_ring.nif";

        std::atomic<std::int32_t> g_mode{ static_cast<std::int32_t>(DEFAULT_MODE) };
        std::atomic<bool> g_audioEnabled{ DEFAULT_AUDIO_ENABLED };
        std::atomic<float> g_audioVolume{ DEFAULT_AUDIO_VOLUME };
        std::atomic<std::uint64_t> g_sessionGen{ 1 };

        ResolvedForms g_forms;
        std::array<MeshSlot, static_cast<std::size_t>(CueId::kCount)> g_meshSlots;
        bool g_velothsPyreUsesCustomRing = false;
        bool g_velothsPyreOverriddenByIni = false;
        bool g_cifInstalled = false;

        [[nodiscard]] std::string StripQuotes(std::string_view a_text)
        {
            std::string out = IniText::Trim(std::string(a_text));
            if (out.size() >= 2 &&
                ((out.front() == '"' && out.back() == '"') || (out.front() == '\'' && out.back() == '\''))) {
                out = IniText::Trim(out.substr(1, out.size() - 2));
            }
            return out;
        }

        [[nodiscard]] bool TryParseFiniteFloat(std::string_view a_text, float& a_out)
        {
            const std::string trimmed = IniText::Trim(std::string(a_text));
            if (trimmed.empty()) {
                return false;
            }
            float val = 0.0f;
            const char* begin = trimmed.data();
            const char* end = begin + trimmed.size();
            const auto [ptr, ec] = std::from_chars(begin, end, val);
            if (ec != std::errc{} || ptr != end || !std::isfinite(val)) {
                return false;
            }
            a_out = val;
            return true;
        }

        // Normalizes a mesh path to the Data\Meshes\-relative format expected by BSTempEffectParticle::Spawn (alandtse/HelmetOverlaysNG/src/OverlayResolver.cpp:17-22)
        [[nodiscard]] std::string NormalizeMeshPath(std::string_view a_raw)
        {
            std::string path = StripQuotes(a_raw);
            for (char& ch : path) {
                if (ch == '/') {
                    ch = '\\';
                }
            }
            while (!path.empty() && path.front() == '\\') {
                path.erase(path.begin());
            }

            auto stripPrefix = [&](std::string_view a_prefix) {
                if (path.size() >= a_prefix.size() &&
                    IniText::ToLower(path.substr(0, a_prefix.size())) == a_prefix) {
                    path.erase(0, a_prefix.size());
                }
            };
            stripPrefix("data\\");
            stripPrefix("meshes\\");

            if (path.empty() || path.find("..") != std::string::npos) {
                return {};
            }
            return path;
        }

        // BSResourceNiBinaryStream resolves paths relative to Data\, so prefix Meshes\ before probing the VFS (Seb263/SkyrimSE_DynamicBloodpoolFramework/src/JSONHandler.cpp:190)
        [[nodiscard]] bool MeshExistsInVfs(std::string_view a_canonicalPath)
        {
            if (a_canonicalPath.empty()) {
                return false;
            }
            const std::string dataRelative = std::string("Meshes\\") + std::string(a_canonicalPath);
            RE::BSResourceNiBinaryStream stream(dataRelative);
            return stream.good();
        }

        [[nodiscard]] bool IsPluginLoaded(RE::TESDataHandler* a_dh, std::string_view a_plugin)
        {
            if (!a_dh || a_plugin.empty()) {
                return false;
            }
            return a_dh->LookupLoadedModByName(a_plugin) != nullptr ||
                   a_dh->LookupLoadedLightModByName(a_plugin) != nullptr;
        }

        [[nodiscard]] bool TryParseCueSection(std::string_view a_section, CueId& a_out)
        {
            const auto lower = IniText::ToLower(std::string(a_section));
            if (lower == "onryodread" || lower == "onryodreadwave") {
                a_out = CueId::kOnryoDreadWave;
                return true;
            }
            if (lower == "nordcrisis") {
                a_out = CueId::kNordCrisis;
                return true;
            }
            if (lower == "thuumrekindled") {
                a_out = CueId::kThuumRekindled;
                return true;
            }
            if (lower == "corrosivevenom") {
                a_out = CueId::kCorrosiveVenom;
                return true;
            }
            if (lower == "histcrisispurge" || lower == "histpurge") {
                a_out = CueId::kHistCrisisPurge;
                return true;
            }
            if (lower == "aetherialconvergence") {
                a_out = CueId::kAetherialConvergence;
                return true;
            }
            if (lower == "ashbrandignition") {
                a_out = CueId::kAshBrandIgnition;
                return true;
            }
            if (lower == "velothspyre" || lower == "velothspyrewave") {
                a_out = CueId::kVelothsPyre;
                return true;
            }
            if (lower == "imperialshatter" || lower == "commandingriposte") {
                a_out = CueId::kImperialShatter;
                return true;
            }
            if (lower == "imperialrally" || lower == "imperialrallywave") {
                a_out = CueId::kImperialRallyWave;
                return true;
            }
            if (lower == "khajiitbleed" || lower == "tickingbleeding") {
                a_out = CueId::kKhajiitBleed;
                return true;
            }
            if (lower == "arteryrend") {
                a_out = CueId::kArteryRend;
                return true;
            }
            if (lower == "jonespounce") {
                a_out = CueId::kJonesPounce;
                return true;
            }
            if (lower == "bretoncounterseal" || lower == "lionscounterseal") {
                a_out = CueId::kBretonCounterSeal;
                return true;
            }
            if (lower == "orsimerbloodthirst" || lower == "bloodthirstspend") {
                a_out = CueId::kOrsimerBloodthirst;
                return true;
            }
            if (lower == "redguardshehai" || lower == "shehai") {
                a_out = CueId::kRedguardShehai;
                return true;
            }
            if (lower == "bosmermark" || lower == "markofthehorn") {
                a_out = CueId::kBosmerMark;
                return true;
            }
            if (lower == "bosmerpactshot" || lower == "pactshot") {
                a_out = CueId::kBosmerPactShot;
                return true;
            }
            if (lower == "bosmerpounce" || lower == "hunterspounce") {
                a_out = CueId::kBosmerPounce;
                return true;
            }
            return false;
        }

        void InitDefaultMeshSlots()
        {
            auto setSlot = [](CueId a_id, std::string_view a_path, float a_scale, float a_lifetime) {
                g_meshSlots[static_cast<std::size_t>(a_id)] = { NormalizeMeshPath(a_path), a_scale, a_lifetime };
            };

            setSlot(CueId::kOnryoDreadWave, "Magic\\ShoutAreaExplosionSmall01.nif", 0.85f, 1.5f);
            setSlot(CueId::kNordCrisis, "Magic\\ShoutSelfAreaEffect01.nif", 0.90f, 2.0f);
            setSlot(CueId::kThuumRekindled, "Magic\\VoicePushProjectile01.nif", 0.65f, 1.2f);
            setSlot(CueId::kCorrosiveVenom, "DLC02\\Effects\\PoisonGasExplosion.nif", 0.55f, 1.4f);
            setSlot(CueId::kHistCrisisPurge, "Magic\\AbsorbGreenImpact01.nif", 0.85f, 1.5f);
            setSlot(CueId::kAetherialConvergence, "Magic\\ImpactShock02.nif", 0.70f, 1.2f);
            setSlot(CueId::kAshBrandIgnition, "Magic\\VoicePushProjectileRed01.nif", 0.50f, 1.0f);
            setSlot(CueId::kVelothsPyre, "DLC01\\Magic\\DLC1SEBossBlastBackFX.nif", 0.85f, 1.8f);
            setSlot(CueId::kImperialShatter, "Magic\\DisArmShoutTargetFX.nif", 0.75f, 1.4f);
            setSlot(CueId::kImperialRallyWave, "Magic\\ShoutAreaExplosionSmall01.nif", 0.75f, 1.4f);
            setSlot(CueId::kKhajiitBleed, "Effects\\ImpactEffects\\BloodSpraySmallImpact01.nif", 0.65f, 1.0f);
            setSlot(CueId::kArteryRend, "DLC01\\Effects\\DLC1BloodExplosion500.nif", 0.45f, 1.6f);
            setSlot(CueId::kJonesPounce, "Magic\\MuffleHitFX.nif", 0.70f, 1.0f);
            setSlot(CueId::kBretonCounterSeal, "Magic\\ImpactMG07StaffOfMagnus.nif", 0.70f, 1.3f);
            setSlot(CueId::kOrsimerBloodthirst, "DLC01\\Magic\\DLC1VampireDrainImpact.nif", 0.75f, 1.4f);
            setSlot(CueId::kRedguardShehai, "Magic\\AbsorbBlueImpact01.nif", 0.60f, 1.2f);
            setSlot(CueId::kBosmerMark, "Magic\\ParalyzeImpact01.nif", 0.50f, 1.0f);
            setSlot(CueId::kBosmerPactShot, "Magic\\AbsorbGreenImpact01.nif", 0.45f, 1.0f);
            setSlot(CueId::kBosmerPounce, "Effects\\ImpactEffects\\BloodSprayLargeImpact01.nif", 0.80f, 1.2f);
        }

        void LoadSidecarOverrides(RE::TESDataHandler* a_dh)
        {
            g_velothsPyreOverriddenByIni = false;

            std::ifstream file(SIDECAR_INI_PATH);
            if (!file.is_open()) {
                return;
            }

            struct PendingOverride
            {
                std::string sectionName;
                CueId cue = CueId::kCount;
                std::string requiredPlugin;
                bool hasMesh = false;
                std::string rawMesh;
                std::string mesh;
                bool hasScale = false;
                float scale = 1.0f;
                bool hasLifetime = false;
                float lifetime = 1.5f;
            };

            std::vector<PendingOverride> entries;
            PendingOverride* current = nullptr;

            std::string rawLine;
            bool firstLine = true;
            while (std::getline(file, rawLine)) {
                if (firstLine) {
                    firstLine = false;
                    if (rawLine.size() >= 3 && static_cast<unsigned char>(rawLine[0]) == 0xEF &&
                        static_cast<unsigned char>(rawLine[1]) == 0xBB &&
                        static_cast<unsigned char>(rawLine[2]) == 0xBF) {
                        rawLine.erase(0, 3);
                    }
                }
                const auto line = IniText::StripComment(std::move(rawLine));
                if (line.empty()) {
                    continue;
                }
                if (line.front() == '[' && line.back() == ']') {
                    const auto sec = IniText::Trim(line.substr(1, line.size() - 2));
                    CueId parsedCue = CueId::kCount;
                    if (TryParseCueSection(sec, parsedCue)) {
                        entries.push_back(PendingOverride{ sec, parsedCue });
                        current = &entries.back();
                    } else {
                        logger::warn("Vfx: ignoring unknown [{}] section in {}.", sec, SIDECAR_INI_PATH);
                        current = nullptr;
                    }
                    continue;
                }
                if (!current) {
                    continue;
                }

                const auto eq = line.find('=');
                if (eq == std::string::npos) {
                    continue;
                }
                const auto key = IniText::ToLower(IniText::Trim(line.substr(0, eq)));
                const auto val = IniText::Trim(line.substr(eq + 1));

                if (key == "requiredplugin") {
                    current->requiredPlugin = StripQuotes(val);
                } else if (key == "mesh" || key == "meshpath") {
                    current->hasMesh = true;
                    current->rawMesh = val;
                    current->mesh = NormalizeMeshPath(val);
                } else if (key == "scale") {
                    float parsed = 0.0f;
                    if (TryParseFiniteFloat(val, parsed)) {
                        current->scale = std::clamp(parsed, 0.10f, 5.0f);
                        current->hasScale = true;
                    } else {
                        logger::warn("Vfx: invalid Scale '{}' in [{}] of {}.", val, current->sectionName,
                                     SIDECAR_INI_PATH);
                    }
                } else if (key == "lifetime") {
                    float parsed = 0.0f;
                    if (TryParseFiniteFloat(val, parsed)) {
                        current->lifetime = std::clamp(parsed, 0.20f, 10.0f);
                        current->hasLifetime = true;
                    } else {
                        logger::warn("Vfx: invalid Lifetime '{}' in [{}] of {}.", val, current->sectionName,
                                     SIDECAR_INI_PATH);
                    }
                }
            }

            std::size_t applied = 0;
            for (const auto& entry : entries) {
                if (!entry.requiredPlugin.empty() && !IsPluginLoaded(a_dh, entry.requiredPlugin)) {
                    logger::info("Vfx: skipping [{}] override because {} is not loaded.", entry.sectionName,
                                 entry.requiredPlugin);
                    continue;
                }
                if (entry.hasMesh) {
                    if (entry.mesh.empty()) {
                        logger::warn("Vfx: skipping [{}] override because Mesh '{}' is invalid.", entry.sectionName,
                                     entry.rawMesh);
                        continue;
                    }
                    if (!MeshExistsInVfs(entry.mesh)) {
                        logger::warn("Vfx: skipping [{}] override because Meshes\\{} was not found in VFS.",
                                     entry.sectionName, entry.mesh);
                        continue;
                    }
                }

                auto& slot = g_meshSlots[static_cast<std::size_t>(entry.cue)];
                if (entry.hasMesh) {
                    slot.path = entry.mesh;
                    if (entry.cue == CueId::kVelothsPyre) {
                        g_velothsPyreOverriddenByIni = true;
                        g_velothsPyreUsesCustomRing = false;
                    }
                }
                if (entry.hasScale) {
                    slot.scale = entry.scale;
                }
                if (entry.hasLifetime) {
                    slot.lifetime = entry.lifetime;
                }
                ++applied;
                logger::info("Vfx: applied [{}] override -> '{}' (scale {:.2f}, lifetime {:.2f}s).",
                             entry.sectionName, slot.path, slot.scale, slot.lifetime);
            }

            if (applied > 0) {
                logger::info("Vfx: loaded {} sidecar overrides from {}.", applied, SIDECAR_INI_PATH);
            }
        }
    }

    namespace Internal
    {
        const ResolvedForms& Forms() noexcept
        {
            return g_forms;
        }

        const MeshSlot& Slot(CueId a_cue) noexcept
        {
            return g_meshSlots[static_cast<std::size_t>(a_cue)];
        }

        bool ModeAllows(Mode a_required) noexcept
        {
            return g_mode.load(std::memory_order_relaxed) >= static_cast<std::int32_t>(a_required);
        }

        std::uint64_t SessionGen() noexcept
        {
            return g_sessionGen.load(std::memory_order_acquire);
        }

        bool VelothsPyreUsesCustomRing() noexcept
        {
            return g_velothsPyreUsesCustomRing;
        }

        bool VelothsPyreOverriddenByIni() noexcept
        {
            return g_velothsPyreOverriddenByIni;
        }

        bool IsCifInstalled() noexcept
        {
            return g_cifInstalled;
        }
    }

    void LoadSettings()
    {
        const float rawModeFloat = Settings::GetSetting("CombatVfx", static_cast<float>(DEFAULT_MODE));
        const auto rawMode = std::isfinite(rawModeFloat) ? static_cast<std::int32_t>(std::lround(rawModeFloat))
                                                         : static_cast<std::int32_t>(DEFAULT_MODE);
        const auto clampedMode = std::clamp(rawMode, static_cast<std::int32_t>(Mode::kOff),
                                            static_cast<std::int32_t>(Mode::kStandard));
        g_mode.store(clampedMode, std::memory_order_relaxed);

        const float rawAudio = Settings::GetSetting("CombatVfxAudio", DEFAULT_AUDIO_ENABLED ? 1.0f : 0.0f);
        const bool audioOn = std::isfinite(rawAudio) ? (rawAudio != 0.0f) : DEFAULT_AUDIO_ENABLED;
        g_audioEnabled.store(audioOn, std::memory_order_relaxed);

        const float rawVol = Settings::GetSetting("CombatVfxVolume", DEFAULT_AUDIO_VOLUME);
        const float vol =
            std::isfinite(rawVol) ? std::clamp(rawVol, MIN_AUDIO_VOLUME, MAX_AUDIO_VOLUME) : DEFAULT_AUDIO_VOLUME;
        g_audioVolume.store(vol, std::memory_order_relaxed);

        logger::info("Vfx: settings loaded (CombatVfx={}, CombatVfxAudio={}, CombatVfxVolume={:.2f}).", clampedMode,
                     audioOn ? 1 : 0, vol);
    }

    void LoadForms()
    {
        InitDefaultMeshSlots();
        g_velothsPyreUsesCustomRing = false;

        auto* dh = RE::TESDataHandler::GetSingleton();
        if (!dh) {
            logger::error("Vfx: TESDataHandler unavailable at kDataLoaded.");
            return;
        }

        auto findShader = [&](RE::FormID a_id, std::string_view a_mod) -> RE::TESEffectShader* {
            return dh->LookupForm<RE::TESEffectShader>(a_id, a_mod);
        };
        auto findSound = [&](RE::FormID a_id, std::string_view a_mod) -> RE::BGSSoundDescriptorForm* {
            return dh->LookupForm<RE::BGSSoundDescriptorForm>(a_id, a_mod);
        };

        g_forms.dismayFxs = findShader(0x07B6B9, SKYRIM_ESM);
        g_forms.damageHealthFxs = findShader(0x0B93D8, SKYRIM_ESM);
        g_forms.vampireGoreFxs = findShader(0x00E7B3, DAWNGUARD_ESM);
        g_forms.absorbHealthFxs = findShader(0x0ABEFF, SKYRIM_ESM);
        g_forms.wardFxs = findShader(0x01C858, SKYRIM_ESM);
        g_forms.shieldSpellFxs = findShader(0x056AC9, SKYRIM_ESM);
        g_forms.paralyzeFxs = findShader(0x06DE84, SKYRIM_ESM);
        g_forms.absorbGreenFxs = findShader(0x0ABF07, SKYRIM_ESM);
        g_forms.enchFireFxs = findShader(0x04E810, SKYRIM_ESM);
        g_forms.ashSpawnFxs = findShader(0x02C29C, DRAGONBORN_ESM);
        g_forms.healMysticFxs = findShader(0x04E220, SKYRIM_ESM);
        g_forms.elementalFuryFxs = findShader(0x0510D3, SKYRIM_ESM);
        g_forms.ghostEtherealFxs = findShader(0x064D67, SKYRIM_ESM);
        g_forms.whirlwindCloakFxs = findShader(0x02502A, DRAGONBORN_ESM);

        g_forms.dismaySnd = findSound(0x000F88, SKYRIM_ESM);
        g_forms.battleCrySnd = findSound(0x0FF86A, SKYRIM_ESM);
        g_forms.elementalFurySnd = findSound(0x0A28C4, SKYRIM_ESM);
        g_forms.serpentImpactSnd = findSound(0x000DFF, SKYRIM_ESM);
        g_forms.morasGraspSnd = findSound(0x01E14D, DRAGONBORN_ESM);
        g_forms.aetherialImpactSnd = findSound(0x011CDD, DAWNGUARD_ESM);
        g_forms.fireFlameStartSnd = findSound(0x013F0D, DAWNGUARD_ESM);
        g_forms.ashShellFreezeSnd = findSound(0x01E2A0, DRAGONBORN_ESM);
        g_forms.shieldBashPowerSnd = findSound(0x03E5C8, SKYRIM_ESM);
        g_forms.disarmImpactSnd = findSound(0x0A7246, SKYRIM_ESM);
        g_forms.imperialHornSnd = findSound(0x0F5FFD, SKYRIM_ESM);
        g_forms.bladeFleshSnd = findSound(0x03C74D, SKYRIM_ESM);
        g_forms.largeMetalFleshSnd = findSound(0x092C90, SKYRIM_ESM);
        g_forms.goreSnd = findSound(0x000C08, PROVENANCE_PLUGIN);
        g_forms.invisOutSnd = findSound(0x06A165, SKYRIM_ESM);
        g_forms.wardBreakSnd = findSound(0x03D11A, SKYRIM_ESM);
        g_forms.wardAbsorbSnd = findSound(0x03D119, SKYRIM_ESM);
        g_forms.vampireDrainHitSnd = findSound(0x010E06, DAWNGUARD_ESM);
        g_forms.unsheatheShockSnd = findSound(0x1037D9, SKYRIM_ESM);
        g_forms.miraakBladeSnd = findSound(0x01E297, DRAGONBORN_ESM);
        g_forms.arrowFleshSnd = findSound(0x0EA9F8, SKYRIM_ESM);
        g_forms.axeLargeFleshSnd = findSound(0x03EDDA, SKYRIM_ESM);

        // HM_Bloodthirst.json plays Provenance.esp:0xC08 through CoreImpactFramework when loaded (Seb263/SkyrimSE_CoreImpactFramework/xmake.lua:21)
        g_cifInstalled = GetModuleHandleW(L"CoreImpactFramework.dll") != nullptr;
        logger::info("Vfx: CoreImpactFramework {}.",
                     g_cifInstalled ? "detected" : "not loaded, 0xC08 audio fallback active");

        if (MeshExistsInVfs(PYRE_RING_MESH)) {
            auto& pyreSlot = g_meshSlots[static_cast<std::size_t>(CueId::kVelothsPyre)];
            pyreSlot.path = PYRE_RING_MESH;
            pyreSlot.scale = 1.00f;
            pyreSlot.lifetime = 1.65f;
            g_velothsPyreUsesCustomRing = true;
            logger::info("Vfx: detected custom Veloth's Pyre ring mesh Meshes\\{}.", PYRE_RING_MESH);
        } else {
            logger::info("Vfx: custom Veloth's Pyre ring not present; using vanilla crimson-ember wave fallback.");
        }

        LoadSidecarOverrides(dh);
    }

    void OnPreLoadGame()
    {
        g_sessionGen.fetch_add(1, std::memory_order_acq_rel);
        Internal::ClearShaderCooldowns();
    }

    void OnGameLoaded()
    {
        g_sessionGen.fetch_add(1, std::memory_order_acq_rel);
        Internal::ClearShaderCooldowns();
    }

    Mode CurrentMode() noexcept
    {
        return static_cast<Mode>(g_mode.load(std::memory_order_relaxed));
    }

    void SetMode(Mode a_mode, bool a_persist)
    {
        const auto clamped = std::clamp(static_cast<std::int32_t>(a_mode), static_cast<std::int32_t>(Mode::kOff),
                                        static_cast<std::int32_t>(Mode::kStandard));
        g_mode.store(clamped, std::memory_order_relaxed);
        if (a_persist) {
            Settings::SaveSetting("CombatVfx", static_cast<float>(clamped));
        }
    }

    bool AudioEnabled() noexcept
    {
        return g_audioEnabled.load(std::memory_order_relaxed);
    }

    void SetAudioEnabled(bool a_enabled, bool a_persist)
    {
        g_audioEnabled.store(a_enabled, std::memory_order_relaxed);
        if (a_persist) {
            Settings::SaveSetting("CombatVfxAudio", a_enabled ? 1.0f : 0.0f);
        }
    }

    float AudioVolume() noexcept
    {
        return g_audioVolume.load(std::memory_order_relaxed);
    }

    void SetAudioVolume(float a_volume, bool a_persist)
    {
        const float clamped =
            std::isfinite(a_volume) ? std::clamp(a_volume, MIN_AUDIO_VOLUME, MAX_AUDIO_VOLUME) : DEFAULT_AUDIO_VOLUME;
        g_audioVolume.store(clamped, std::memory_order_relaxed);
        if (a_persist) {
            Settings::SaveSetting("CombatVfxVolume", clamped);
        }
    }

    void ResetDefaults()
    {
        SetMode(DEFAULT_MODE, true);
        SetAudioEnabled(DEFAULT_AUDIO_ENABLED, true);
        SetAudioVolume(DEFAULT_AUDIO_VOLUME, true);
    }
}
