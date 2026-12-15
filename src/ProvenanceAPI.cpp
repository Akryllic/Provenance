#include "PCH.h"

#define PROVENANCE_API_EXPORT
#include "ProvenanceAPI.h"

#include "MenuInternal.h"
#include "RacialsInternal.h"

#include <algorithm>
#include <atomic>
#include <chrono>

namespace
{
    // Lock-free cross-DLL state backing ProvenanceAPI.h v1 queries from any thread
    std::atomic<std::uint32_t> g_mainThreadId{ 0 };
    std::atomic<float> g_cachedMomentumRatio{ 0.0f };
    std::atomic<float> g_decayPauseRemaining{ 0.0f };
    std::atomic<float> g_decayMultiplier{ 1.0f };
    bool g_pauseConsumedThisFrame{ false };
    std::atomic<std::uint64_t> g_lastWindUpCounterMs{ 0 };
    std::atomic<std::uint64_t> g_lastCrisisSurgeMs{ 0 };

    [[nodiscard]] std::uint64_t MonotonicNowMs() noexcept
    {
        return static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
                .count());
    }
}

namespace Racials::Internal
{
    void SetMainThreadId(std::uint32_t a_id) noexcept
    {
        g_mainThreadId.store(a_id, std::memory_order_release);
    }

    void StoreCachedMomentumRatio(float a_ratio) noexcept
    {
        g_cachedMomentumRatio.store(a_ratio, std::memory_order_release);
    }

    void ResetDecayPauseFrame() noexcept
    {
        g_pauseConsumedThisFrame = false;
    }

    void ResetApiState(bool a_resetDecayMultiplier) noexcept
    {
        g_cachedMomentumRatio.store(0.0f, std::memory_order_release);
        g_decayPauseRemaining.store(0.0f, std::memory_order_release);
        // Only reset the decay multiplier on pre-load so plugins loaded before Provenance keep their kPostLoadGame overrides
        if (a_resetDecayMultiplier) {
            g_decayMultiplier.store(1.0f, std::memory_order_release);
        }
        g_lastWindUpCounterMs.store(0, std::memory_order_release);
        g_lastCrisisSurgeMs.store(0, std::memory_order_release);
    }

    void RecordWindUpCounter() noexcept
    {
        g_lastWindUpCounterMs.store(MonotonicNowMs(), std::memory_order_release);
    }

    void RecordCrisisSurge() noexcept
    {
        g_lastCrisisSurgeMs.store(MonotonicNowMs(), std::memory_order_release);
    }

    std::uint64_t LastWindUpCounterMs() noexcept
    {
        return g_lastWindUpCounterMs.load(std::memory_order_acquire);
    }

    std::uint64_t LastCrisisSurgeMs() noexcept
    {
        return g_lastCrisisSurgeMs.load(std::memory_order_acquire);
    }

    void PauseDecay(float a_seconds) noexcept
    {
        if (a_seconds <= 0.0f) return;
        const float clamped = std::clamp(a_seconds, 0.0f, 60.0f);
        float cur = g_decayPauseRemaining.load(std::memory_order_relaxed);
        while (cur < clamped &&
               !g_decayPauseRemaining.compare_exchange_weak(cur, clamped, std::memory_order_acq_rel)) {
        }
    }

    void SetDecayMultiplier(float a_mult) noexcept
    {
        const float clamped = (a_mult > 0.0f) ? std::clamp(a_mult, 0.1f, 5.0f) : 1.0f;
        g_decayMultiplier.store(clamped, std::memory_order_release);
    }

    float ConsumeDecayDelta(float a_delta) noexcept
    {
        if (a_delta <= 0.0f) return 0.0f;
        // Consume a pause window at most once per frame so per-race ticks cannot double-decrement it
        if (g_pauseConsumedThisFrame) return 0.0f;
        float pause = g_decayPauseRemaining.load(std::memory_order_acquire);
        while (pause > 0.0f) {
            const float next = std::max(0.0f, pause - a_delta);
            if (g_decayPauseRemaining.compare_exchange_weak(pause, next, std::memory_order_acq_rel)) {
                g_pauseConsumedThisFrame = true;
                return 0.0f;
            }
        }
        return a_delta * g_decayMultiplier.load(std::memory_order_acquire);
    }

    bool OnMainThread() noexcept
    {
        const auto mainId = g_mainThreadId.load(std::memory_order_acquire);
        return mainId != 0 && REX::W32::GetCurrentThreadId() == mainId;
    }

    float GetMomentumRatio() noexcept
    {
        if (!InActiveGame()) {
            return 0.0f;
        }
        if (!OnMainThread()) {
            return g_cachedMomentumRatio.load(std::memory_order_acquire);
        }
        auto* player = Player();
        if (!player) {
            g_cachedMomentumRatio.store(0.0f, std::memory_order_release);
            return 0.0f;
        }
        const auto r = ReadHud(player);
        const float ratio = (r.counter != Hud::Counter::kNone && r.max > 0)
                                ? std::clamp(static_cast<float>(r.value) / static_cast<float>(r.max), 0.0f, 1.0f)
                                : 0.0f;
        g_cachedMomentumRatio.store(ratio, std::memory_order_release);
        return ratio;
    }

    bool AddMomentum(std::int32_t a_stacks) noexcept
    {
        if (!InActiveGame() || a_stacks <= 0) {
            return false;
        }
        const auto apply = [a_stacks]() -> bool {
            auto* player = Player();
            if (!player) return false;
            return Racials::Nord::AddMomentum(player, a_stacks) ||
                   Racials::Argonian::AddMomentum(player, a_stacks) ||
                   Racials::Altmer::AddMomentum(player, a_stacks) ||
                   Racials::Dunmer::AddMomentum(player, a_stacks) ||
                   Racials::Imperial::AddMomentum(player, a_stacks) ||
                   Racials::Khajiit::AddMomentum(player, a_stacks) ||
                   Racials::Breton::AddMomentum(player, a_stacks) ||
                   Racials::Orsimer::AddMomentum(player, a_stacks) ||
                   Racials::Redguard::AddMomentum(player, a_stacks) ||
                   Racials::Bosmer::AddMomentum(player, a_stacks);
        };
        if (OnMainThread()) {
            return apply();
        }
        // Off-thread callers enqueue onto the game thread and re-check active game state before mutating actor values
        if (auto* tasks = SKSE::GetTaskInterface()) {
            try {
                tasks->AddTask([apply]() {
                    if (!InActiveGame()) return;
                    (void)apply();
                });
                return true;
            } catch (...) {
                return false;
            }
        }
        return false;
    }
}

extern "C" __declspec(dllexport) std::uint32_t __cdecl Provenance_GetAPIVersion() noexcept
{
    return ProvenanceAPI::kVersion;
}

extern "C" __declspec(dllexport) float __cdecl Provenance_GetMomentumRatio() noexcept
{
    return Racials::Internal::GetMomentumRatio();
}

extern "C" __declspec(dllexport) bool __cdecl Provenance_AddMomentum(std::int32_t a_stacks) noexcept
{
    return Racials::Internal::AddMomentum(a_stacks);
}

extern "C" __declspec(dllexport) void __cdecl Provenance_PauseDecay(float a_seconds) noexcept
{
    Racials::Internal::PauseDecay(a_seconds);
}

extern "C" __declspec(dllexport) void __cdecl Provenance_SetDecayMultiplier(float a_mult) noexcept
{
    Racials::Internal::SetDecayMultiplier(a_mult);
}

extern "C" __declspec(dllexport) std::int32_t __cdecl Provenance_GetRawDrawbackStage() noexcept
{
    return MenuDetail::GetRawDrawbackStage();
}

extern "C" __declspec(dllexport) std::uint64_t __cdecl Provenance_GetLastWindUpCounterMs() noexcept
{
    return Racials::Internal::LastWindUpCounterMs();
}

extern "C" __declspec(dllexport) std::uint64_t __cdecl Provenance_GetLastCrisisSurgeMs() noexcept
{
    return Racials::Internal::LastCrisisSurgeMs();
}
