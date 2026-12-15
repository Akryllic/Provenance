#pragma once

#include <cstdint>
#include <imgui.h>

// Pre-baked white-RGB alpha-only icon atlas for HUD and Target Overlay diamond emblems.
// Eliminates FLICK game-font vertical drift and fixed-advance horizontal skew across every UI mod.
namespace EmblemAtlas
{
    enum class Icon : std::uint8_t
    {
        kPolarStar = 0,
        kBattleAxe = 1,
        kDrop = 2,
        kFlame = 3,
        kDragonShield = 4,
        kMoon = 5,
        kWhiteTower = 6,
        kAnvil = 7,
        kCrossedSabres = 8,
        kStagHead = 9,
        kSilenced = 10,
        kChemicalDrop = 11,
        kCrackedShield = 12,
        kBleedingWound = 13,
        kCount = 14,
    };

    // Draws one centred icon from the 8x2 Data/Interface/Provenance/emblem_atlas.png sheet, returning false until the texture is ready.
    // Call only from FLICK's draw thread; a_radius is the half-extent around a_center and zero a_shadowAlpha skips the drop shadow.
    [[nodiscard]] bool Draw(Icon a_icon, const ImVec2& a_center, float a_radius, const ImVec4& a_color,
                            float a_shadowAlpha = 0.0f, float a_shadowOffset = 0.0f);
}
