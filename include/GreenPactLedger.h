#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace GreenPact
{
    enum class Mode : int
    {
        kBlock = 0,
        kPenaltyOnly = 1,
        kOff = 2,
    };

    enum class OathState : std::uint8_t
    {
        kKept = 0,
        kBroken,
        kSuspended,
    };

    enum class LogOutcome : std::uint8_t
    {
        kNourished = 0,
        kBrokeOath,
        kZeroedFood,
        kBlockedHarvest,
    };

    struct LedgerEntry
    {
        std::string itemName;
        LogOutcome outcome{ LogOutcome::kNourished };
        std::uint32_t repeatCount{ 1 };
        std::int32_t secondsAgo{ 0 };
    };

    // Immutable main-thread snapshot copied into the FLICK My Bloodline card so Draw never touches game state.
    struct LedgerSnapshot
    {
        bool isBosmer{ false };
        OathState oathState{ OathState::kKept };
        float remainingSeconds{ 0.0f };
        std::string activeCauseLabel;
        Mode mode{ Mode::kBlock };
        bool penaltyOnBlocked{ false };
        std::vector<LedgerEntry> recent;
    };
}
