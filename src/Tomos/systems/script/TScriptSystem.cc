#include "Tomos/systems/script/TScriptSystem.hh"

#include <utility>

#include "Tomos/core/events/TEvent.hh"

namespace Tomos
{
    void TScriptSystem::componentCreated( TSceneNode& p_node, TComponent& p_component )
    {
        auto& sc     = dynamic_cast<TScriptComponent&>( p_component );
        auto& script = sc.script();

        script.m_node  = &p_node;
        script.m_scene = m_scene;
        script.onAttach();

        script.m_slot         = m_pendingStart.size();
        script.m_pendingStart = true;
        m_pendingStart.push_back( &sc );
    }

    void TScriptSystem::componentDestroyed( TSceneNode& /*p_node*/, TComponent& p_component )
    {
        auto& sc     = dynamic_cast<TScriptComponent&>( p_component );
        auto& script = sc.script();

        script.onDetach();
        script.m_node  = nullptr;
        script.m_scene = nullptr;

        if ( script.m_pendingStart )
        {
            m_pendingStart[ script.m_slot ] = nullptr;
            return;
        }
        m_order[ script.m_slot ] = nullptr;
        m_dirty                  = true;
    }

    void TScriptSystem::startPending()
    {
        size_t next = 0;
        while ( next < m_pendingStart.size() )
        {
            TScriptComponent* sc = std::exchange( m_pendingStart[ next++ ], nullptr );
            if ( sc == nullptr ) continue;

            TScript& script       = sc->script();
            script.m_slot         = m_order.size();
            script.m_pendingStart = false;
            m_order.push_back( sc );
            if ( !std::exchange( script.m_started, true ) ) script.onStart();
        }
        m_pendingStart.clear();
    }

    void TScriptSystem::compact()
    {
        size_t live = 0;
        for ( TScriptComponent* sc : m_order )
        {
            if ( sc == nullptr ) continue;
            sc->script().m_slot = live;
            m_order[ live++ ]   = sc;
        }
        m_order.resize( live );
        m_dirty = false;
    }

    template<std::predicate<TScript&> Fn>
    void TScriptSystem::runUntil( Fn&& p_fn )
    {
        ++m_phaseDepth;
        const size_t count = m_order.size();
        for ( size_t i = 0; i < count; ++i )
        {
            TScriptComponent* sc = m_order[ i ];
            if ( sc != nullptr && !p_fn( sc->script() ) ) break;
        }
        if ( --m_phaseDepth == 0 && m_dirty ) compact();
    }

    void TScriptSystem::runPhase( void ( TScript::*p_fn )( float ), float p_dt )
    {
        runUntil(
                [ & ]( TScript& p_script )
                {
                    ( p_script.*p_fn )( p_dt );
                    return true;
                } );
    }

    void TScriptSystem::earlyUpdate( float p_dt )
    {
        startPending();
        runPhase( &TScript::earlyUpdate, p_dt );
    }

    void TScriptSystem::update( float p_dt ) { runPhase( &TScript::update, p_dt ); }

    void TScriptSystem::lateUpdate( float p_dt ) { runPhase( &TScript::lateUpdate, p_dt ); }

    void TScriptSystem::fixedUpdate( float p_dt ) { runPhase( &TScript::fixedUpdate, p_dt ); }

    void TScriptSystem::onEvent( TEvent& p_event )
    {
        runUntil(
                [ &p_event ]( TScript& p_script )
                {
                    p_script.onEvent( p_event );
                    return !p_event.isHandled();
                } );
    }
}  // namespace Tomos
