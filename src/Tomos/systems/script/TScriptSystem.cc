#include "Tomos/systems/script/TScriptSystem.hh"

#include <algorithm>

namespace Tomos
{
    void TScriptSystem::componentCreated( TSceneNode& p_node, TComponent& p_component )
    {
        auto& sc     = dynamic_cast<TScriptComponent&>( p_component );
        auto& script = sc.script();

        script.m_node = &p_node;
        script.onAttach();

        m_order.push_back( &sc );
    }

    void TScriptSystem::componentDestroyed( TSceneNode& /*p_node*/, TComponent& p_component )
    {
        auto& sc     = dynamic_cast<TScriptComponent&>( p_component );
        auto& script = sc.script();

        script.onDetach();
        script.m_node = nullptr;

        m_order.erase( std::remove( m_order.begin(), m_order.end(), &sc ), m_order.end() );
    }

    void TScriptSystem::runPhase( void ( TScript::*p_fn )( float ), float p_dt )
    {
        // Snapshot so destroy mid-phase cannot invalidate the live iterator / UAF.
        m_phaseScratch.assign( m_order.begin(), m_order.end() );
        for ( auto* sc : m_phaseScratch )
        {
            if ( std::find( m_order.begin(), m_order.end(), sc ) == m_order.end() ) continue;
            ( sc->script().*p_fn )( p_dt );
        }
    }

    void TScriptSystem::earlyUpdate( float p_dt ) { runPhase( &TScript::earlyUpdate, p_dt ); }

    void TScriptSystem::update( float p_dt ) { runPhase( &TScript::update, p_dt ); }

    void TScriptSystem::lateUpdate( float p_dt ) { runPhase( &TScript::lateUpdate, p_dt ); }
}  // namespace Tomos
