#pragma once

#include <cstdint>

// C-ABI v1 bridge exported by Provenance.dll for soft GetProcAddress resolution without link-time coupling.
// All query and tuning functions are safe to call from any thread; game-thread state mutations marshal through SKSE::GetTaskInterface()->AddTask when invoked off-thread.

#if defined(PROVENANCE_API_EXPORT)
#define PROVENANCE_API_DECL extern "C" __declspec(dllexport)
#else
#define PROVENANCE_API_DECL extern "C"
#endif

PROVENANCE_API_DECL std::uint32_t __cdecl Provenance_GetAPIVersion() noexcept;
PROVENANCE_API_DECL float __cdecl Provenance_GetMomentumRatio() noexcept;
PROVENANCE_API_DECL bool __cdecl Provenance_AddMomentum(std::int32_t a_stacks) noexcept;
PROVENANCE_API_DECL void __cdecl Provenance_PauseDecay(float a_seconds) noexcept;
PROVENANCE_API_DECL void __cdecl Provenance_SetDecayMultiplier(float a_mult) noexcept;
PROVENANCE_API_DECL std::int32_t __cdecl Provenance_GetRawDrawbackStage() noexcept;
PROVENANCE_API_DECL std::uint64_t __cdecl Provenance_GetLastWindUpCounterMs() noexcept;
PROVENANCE_API_DECL std::uint64_t __cdecl Provenance_GetLastCrisisSurgeMs() noexcept;
PROVENANCE_API_DECL bool __cdecl Provenance_IsGreenPactActive() noexcept;

namespace ProvenanceAPI
{
    inline constexpr std::uint32_t kVersion = 1;

    using GetAPIVersionFn = std::uint32_t(__cdecl*)() noexcept;
    using GetMomentumRatioFn = float(__cdecl*)() noexcept;
    using AddMomentumFn = bool(__cdecl*)(std::int32_t) noexcept;
    using PauseDecayFn = void(__cdecl*)(float) noexcept;
    using SetDecayMultiplierFn = void(__cdecl*)(float) noexcept;
    using GetRawDrawbackStageFn = std::int32_t(__cdecl*)() noexcept;
    using GetLastWindUpCounterMsFn = std::uint64_t(__cdecl*)() noexcept;
    using GetLastCrisisSurgeMsFn = std::uint64_t(__cdecl*)() noexcept;
    using IsGreenPactActiveFn = bool(__cdecl*)() noexcept;

    struct InterfaceV1
    {
        GetAPIVersionFn getAPIVersion{ nullptr };
        GetMomentumRatioFn getMomentumRatio{ nullptr };
        AddMomentumFn addMomentum{ nullptr };
        PauseDecayFn pauseDecay{ nullptr };
        SetDecayMultiplierFn setDecayMultiplier{ nullptr };
        GetRawDrawbackStageFn getRawDrawbackStage{ nullptr };
        GetLastWindUpCounterMsFn getLastWindUpCounterMs{ nullptr };
        GetLastCrisisSurgeMsFn getLastCrisisSurgeMs{ nullptr };

        [[nodiscard]] bool Valid() const noexcept
        {
            return getAPIVersion != nullptr && getAPIVersion() >= kVersion && getMomentumRatio != nullptr &&
                   addMomentum != nullptr && pauseDecay != nullptr && setDecayMultiplier != nullptr &&
                   getRawDrawbackStage != nullptr && getLastWindUpCounterMs != nullptr &&
                   getLastCrisisSurgeMs != nullptr;
        }
    };
}
