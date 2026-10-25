#pragma once

#include <vector>

#include "Tomos/systems/TSystem.hh"
#include "Tomos/systems/script/TScriptComponent.hh"

namespace Tomos
{
    class TScriptSystem : public TTypedSystem<TScriptComponent>
    {
    public:
        void componentCreated( TSceneNode& p_node, TComponent& p_component ) override;
        void componentDestroyed( TSceneNode& p_node, TComponent& p_component ) override;

        void earlyUpdate( float p_dt ) override;
        void update( float p_dt ) override;
        void lateUpdate( float p_dt ) override;

    private:
        void runPhase( void ( TScript::*p_fn )( float ), float p_dt );

        std::vector<TScriptComponent*> m_order;
        // Capacity-retained snapshot for mid-phase destroy (no per-frame heap).
        std::vector<TScriptComponent*> m_phaseScratch;
    };
}  // namespace Tomos
