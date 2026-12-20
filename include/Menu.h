#pragma once

namespace Menu
{
    void LoadForms();
    void Register();
    void ApplyDefaults();

    [[nodiscard]] bool RacialNegativesEnabled();
    [[nodiscard]] bool DrawbackMasteryEnabled();

    // Returns the Momentum Mode in [0, 2]: 0 Signature Triggers, 1 Any Weapon, 2 Any Source.
    // Reads the save-stored global, or the INI value when the record is missing; call on the game thread.
    [[nodiscard]] std::int32_t MomentumMode();
    [[nodiscard]] float PyreHealthThreshold();
    [[nodiscard]] float ThuumCutFraction();
    [[nodiscard]] float BloodthirstFraction();
}
