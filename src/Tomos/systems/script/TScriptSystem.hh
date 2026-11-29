#pragma once

#include <concepts>
#include <vector>

#include "Tomos/systems/TSystem.hh"
#include "Tomos/systems/script/TScriptComponent.hh"

namespace Tomos
{
    class TScriptSystem : public TTypedSystem<TScriptComponent>
    {
    public:
        void bind( const TSystemContext& p_ctx ) override { m_scene = p_ctx.m_scene; }

        void componentCreated( TSceneNode& p_node, TComponent& p_component ) override;
        void componentDestroyed( TSceneNode& p_node, TComponent& p_component ) override;

        void earlyUpdate( float p_dt ) override;
        void update( float p_dt ) override;
        void lateUpdate( float p_dt ) override;
        void fixedUpdate( float p_dt ) override;
        void onEvent( TEvent& p_event ) override;

    private:
        void startPending();
        void runPhase( void ( TScript::*p_fn )( float ), float p_dt );
        template<std::predicate<TScript&> Fn>
        void runUntil( Fn&& p_fn );
        void compact();

        TScene*                        m_scene = nullptr;
        std::vector<TScriptComponent*> m_order;
        std::vector<TScriptComponent*> m_pendingStart;
        int                            m_phaseDepth = 0;
        bool                           m_dirty      = false;
    };
}  // namespace Tomos
