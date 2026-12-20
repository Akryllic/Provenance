#pragma once

#include <cstdint>

namespace Racials::Sinks
{
    void Register();
    void OnPreLoadGame();
    void OnGameLoaded();
    void TryAttachDodgeSink();

    void StartHitLog(std::int32_t a_hits);
    void StartAnimTagLog(std::int32_t a_tags);

    [[nodiscard]] std::int32_t HitLogRemaining();
    [[nodiscard]] std::int32_t AnimTagLogRemaining();
}
