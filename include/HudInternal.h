#pragma once

#include <cstdint>

#include <FUCK_API.h>

#include "Hud.h"

namespace Hud::Internal
{
    struct Unpacked
    {
        Hud::Counter counter{ Hud::Counter::kNone };
        std::int32_t value{ 0 };
        std::int32_t max{ 0 };
        std::int32_t notch{ 0 };
        std::int32_t crisisPower{ 0 };
        bool lit{ false };
        bool wanted{ false };
        bool crisis{ false };
        bool ticking{ false };
        float timerFrac{ 0.0f };
        std::uint16_t timerTenths{ 0 };
    };

    [[nodiscard]] Unpacked ReadState() noexcept;
    [[nodiscard]] float Alpha(const Unpacked& a_reading);
    [[nodiscard]] std::uint32_t Generation() noexcept;
    [[nodiscard]] FUCK::IWindow* CounterWidgetWindow() noexcept;
}
