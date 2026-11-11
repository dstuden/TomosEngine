#pragma once

#include "Tomos/systems/TSystem.hh"

namespace Tomos
{
    class TScene;
    class TVkGpu;

    // Advances scene-bag animated textures each frame (before render populate).
    class TAnimatedTextureSystem : public TSystem
    {
    public:
        void bind( const TSystemContext& p_ctx ) override
        {
            m_scene = p_ctx.m_scene;
            m_gpu   = p_ctx.m_gpu;
        }

        [[nodiscard]] bool matches( const TComponent& /*p_component*/ ) const override { return false; }

        void update( float p_dt ) override;

    private:
        TScene* m_scene = nullptr;
        TVkGpu* m_gpu   = nullptr;
    };
}  // namespace Tomos
