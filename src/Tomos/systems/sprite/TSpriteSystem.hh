#pragma once

#include <cstdint>
#include <unordered_map>

#include "Tomos/systems/TSystem.hh"
#include "Tomos/systems/asset/TAssetHandles.hh"
#include "Tomos/systems/sprite/TSpriteComponent.hh"
#include "Tomos/util/math/TFrustum.hh"

namespace Tomos
{
    class TScene;
    class TSceneNode;
    class TSpriteInstancesComponent;
    class TVkGpu;

    class TSpriteSystem : public TTypedSystem<TSpriteComponent>
    {
    public:
        void bind( const TSystemContext& p_ctx ) override
        {
            m_scene = p_ctx.m_scene;
            m_gpu   = p_ctx.m_gpu;
        }

        void componentCreated( TSceneNode& p_node, TComponent& p_component ) override;
        void componentDestroyed( TSceneNode& p_node, TComponent& p_component ) override;

        void populate( TFrameState& p_state, const TPopulateCtx& p_ctx ) override;

    private:
        void syncBagGeneration();

        struct TInstanced
        {
            TSceneNode* m_node     = nullptr;
            uint32_t    m_revision = UINT32_MAX;
            TAABB       m_localBounds{};
        };

        TScene* m_scene = nullptr;
        TVkGpu* m_gpu   = nullptr;

        TResourceGeneration                                        m_bagGen = 0;
        std::unordered_map<TSpriteComponent*, TSceneNode*>         m_sprites;
        std::unordered_map<TSpriteInstancesComponent*, TInstanced> m_instanced;
    };
}  // namespace Tomos
