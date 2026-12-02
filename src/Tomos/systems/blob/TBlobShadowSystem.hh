#pragma once

#include <unordered_map>

#include "Tomos/systems/TSystem.hh"
#include "Tomos/systems/blob/TBlobShadowComponent.hh"

namespace Tomos
{
    class TBlobShadowSystem : public TTypedSystem<TBlobShadowComponent>
    {
    public:
        void componentCreated( TSceneNode& p_node, TComponent& p_component ) override;
        void componentDestroyed( TSceneNode& p_node, TComponent& p_component ) override;

        void populate( TFrameState& p_state, const TPopulateCtx& p_ctx ) override;

    private:
        std::unordered_map<TBlobShadowComponent*, TSceneNode*> m_blobs;
    };

    void binBlobShadows( TFrameState& p_state );
}
