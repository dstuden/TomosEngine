#pragma once

#include <unordered_map>

#include "Tomos/systems/TSystem.hh"
#include "Tomos/systems/asset/TAssetHandles.hh"
#include "Tomos/systems/sprite/TSpriteComponent.hh"

namespace Tomos
{
    class TAnimatedTextureSystem;
    class TScene;
    class TSceneNode;
    class TVkGpu;
    struct TFrameState;

    class TSpriteSystem : public TTypedSystem<TSpriteComponent>
    {
        friend class TAnimatedTextureSystem;

    public:
        void setScene( TScene* p_scene ) { m_scene = p_scene; }
        void setGpu( TVkGpu* p_gpu ) { m_gpu = p_gpu; }

        void componentCreated( TSceneNode& p_node, TComponent& p_component ) override;
        void componentDestroyed( TSceneNode& p_node, TComponent& p_component ) override;

        void populate( TFrameState& p_state ) const;

    private:
        void syncBagGeneration() const;

        TScene* m_scene = nullptr;
        TVkGpu* m_gpu   = nullptr;

        mutable TResourceGeneration                                m_bagGen = 0;
        std::unordered_map<TSpriteComponent*, TSceneNode*> m_sprites;
    };
}  // namespace Tomos
