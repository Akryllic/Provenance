#include "PCH.h"
#include "EmblemAtlas.h"

#include <FUCK_API.h>

namespace EmblemAtlas
{
    namespace
    {
        constexpr const char* ATLAS_PATH = "Data/Interface/Provenance/emblem_atlas.png";
        constexpr std::uint32_t GRID_COLS = 8;
        constexpr std::uint32_t GRID_ROWS = 2;

        // Draw-thread-only cache; keep a raw handle so shutdown never calls into an unloaded FUCK.dll
        void* g_handle{ nullptr };
        bool g_requested{ false };
        bool g_logged{ false };

        [[nodiscard]] void* EnsureTexture()
        {
            if (!g_requested) {
                g_requested = true;
                FUCK::ImageRequest req{};
                req.path = ATLAS_PATH;
                req.scale = 1.0f;
                req.background = true;
                req.urgent = true;
                g_handle = FUCK::RequestImage(req);
                if (!g_handle) {
                    g_logged = true;
                    logger::warn("EmblemAtlas: texture request returned null ({}), falling back to game-icons font.",
                                 ATLAS_PATH);
                    return nullptr;
                }
            }
            if (!g_handle) return nullptr;

            const auto state = FUCK::GetImageState(g_handle);
            if (state == FUCK::ImageState::kReady) {
                if (!g_logged) {
                    g_logged = true;
                    logger::info("EmblemAtlas: icon atlas ready ({}).", ATLAS_PATH);
                }
                return g_handle;
            }
            if (state == FUCK::ImageState::kFailed && !g_logged) {
                g_logged = true;
                logger::warn("EmblemAtlas: icon atlas failed to load ({}), falling back to game-icons font.",
                             ATLAS_PATH);
            }
            return nullptr;
        }
    }

    bool Draw(Icon a_icon, const ImVec2& a_center, float a_radius, const ImVec4& a_color, float a_shadowAlpha,
              float a_shadowOffset)
    {
        const auto idx = static_cast<std::uint32_t>(a_icon);
        if (idx >= static_cast<std::uint32_t>(Icon::kCount) || a_radius <= 0.0f || a_color.w <= 0.0f) return false;

        void* texPtr = EnsureTexture();
        if (!texPtr) return false;

        const auto tex = reinterpret_cast<ImTextureID>(texPtr);
        const std::uint32_t col = idx % GRID_COLS;
        const std::uint32_t row = idx / GRID_COLS;
        const ImVec2 uv0{ static_cast<float>(col) / static_cast<float>(GRID_COLS),
                          static_cast<float>(row) / static_cast<float>(GRID_ROWS) };
        const ImVec2 uv1{ static_cast<float>(col + 1) / static_cast<float>(GRID_COLS),
                          static_cast<float>(row + 1) / static_cast<float>(GRID_ROWS) };

        const ImVec2 p0{ a_center.x - a_radius, a_center.y - a_radius };
        const ImVec2 p1{ a_center.x + a_radius, a_center.y + a_radius };
        if (a_shadowAlpha > 0.0f && a_shadowOffset > 0.0f) {
            const ImVec2 s0{ p0.x + a_shadowOffset, p0.y + a_shadowOffset };
            const ImVec2 s1{ p1.x + a_shadowOffset, p1.y + a_shadowOffset };
            FUCK::AddImage(tex, s0, s1, uv0, uv1, ImVec4(0.0f, 0.0f, 0.0f, a_shadowAlpha));
        }
        FUCK::AddImage(tex, p0, p1, uv0, uv1, a_color);
        return true;
    }
}
