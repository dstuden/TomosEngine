#include "Tomos/core/ecs/TECS.hh"

#include <algorithm>
#include <type_traits>
#include <typeinfo>
#include <utility>

#include "Tomos/core/events/TEvent.hh"
#include "Tomos/core/scene/TScene.hh"
#include "Tomos/util/profile/TProfile.hh"

#if TOMOS_DEBUG
#include <typeindex>
#include <unordered_set>

#include "Tomos/util/logger/TLogger.hh"
#endif

namespace Tomos
{
#if TOMOS_DEBUG
    namespace
    {
        void noteUnmatched( const TComponent& p_component )
        {
            static std::unordered_set<std::type_index> sSeen;
            if ( sSeen.insert( typeid( p_component ) ).second ) TLOG_WARN() << "[TECS] No system handles " << typeid( p_component ).name();
        }
    }  // namespace
#endif

    template<std::invocable<TSystem&> Fn>
    void TECS::forEachSystem( Fn&& p_fn )
    {
        for ( size_t i = 0; i < m_systems.size(); ++i )
        {
            TSystem* sys = m_systems[ i ].m_system.get();
            if constexpr ( std::same_as<std::invoke_result_t<Fn&, TSystem&>, bool> )
            {
                if ( !p_fn( *sys ) ) return;
            }
            else
            {
                p_fn( *sys );
            }
            if ( m_systems[ i ].m_system.get() != sys )
            {
                const auto at = std::ranges::find( m_systems, sys, []( const TSystemEntry& p_e ) { return p_e.m_system.get(); } );
                i             = static_cast<size_t>( at - m_systems.begin() );
            }
        }
    }

    void TECS::addSystem( std::unique_ptr<TSystem> p_system, int32_t p_order )
    {
        TSystemEntry entry{ std::move( p_system ), p_order };
        if ( m_deferDepth > 0 )
            m_pending.push_back( std::move( entry ) );
        else
            insertSystem( std::move( entry ) );
    }

    void TECS::insertSystem( TSystemEntry p_entry )
    {
        TSystem&   sys = *p_entry.m_system;
        const auto at  = std::ranges::upper_bound( m_systems, p_entry.m_order, {}, &TSystemEntry::m_order );
        m_systems.insert( at, std::move( p_entry ) );

        if ( !m_bound ) return;
        sys.bind( m_ctx );
        replayComponents( sys );
    }

    void TECS::flushPending()
    {
        while ( !m_pending.empty() )
        {
            std::vector<TSystemEntry> joining = std::exchange( m_pending, {} );
            for ( TSystemEntry& entry : joining ) insertSystem( std::move( entry ) );
        }
    }

    void TECS::endAttach()
    {
        if ( --m_deferDepth == 0 ) flushPending();
    }

    void TECS::bind( const TSystemContext& p_ctx )
    {
        m_ctx = p_ctx;
        beginAttach();
        forEachSystem( [ & ]( TSystem& p_sys ) { p_sys.bind( m_ctx ); } );
        m_bound = true;
        endAttach();
    }

    void TECS::replayComponents( TSystem& p_system ) const
    {
        if ( m_ctx.m_scene == nullptr || !m_ctx.m_scene->isActive() ) return;
        m_ctx.m_scene->visitSubtree(
                [ & ]( TSceneNode& p_node )
                {
                    if ( !p_node.attachedTo( *this ) ) return false;
                    for ( TComponent* c : p_node.getComponents() )
                        if ( p_system.matches( *c ) ) p_system.componentCreated( p_node, *c );
                    return true;
                } );
    }

    void TECS::registerComponent( TSceneNode& p_node, TComponent& p_component )
    {
        beginAttach();
        [[maybe_unused]] bool matched = false;
        forEachSystem(
                [ & ]( TSystem& p_sys )
                {
                    if ( !p_sys.matches( p_component ) ) return;
                    p_sys.componentCreated( p_node, p_component );
                    matched = true;
                } );
#if TOMOS_DEBUG
        if ( !matched ) noteUnmatched( p_component );
#endif
        endAttach();
    }

    void TECS::destroyComponent( TSceneNode& p_node, TComponent& p_component )
    {
        forEachSystem(
                [ & ]( TSystem& p_sys )
                {
                    if ( p_sys.matches( p_component ) ) p_sys.componentDestroyed( p_node, p_component );
                } );
    }

    void TECS::runPhase( TSystemPhase p_phase, bool p_simulating, void ( TSystem::*p_fn )( float ), float p_dt )
    {
        forEachSystem(
                [ & ]( TSystem& p_sys )
                {
                    if ( !p_simulating && ( p_sys.pausedPhases() & phaseMask( p_phase ) ) == 0 ) return;
                    TOMOS_PROFILE_SCOPE( typeid( p_sys ).name() );
                    ( p_sys.*p_fn )( p_dt );
                } );
    }

    void TECS::earlyUpdate( float p_dt, bool p_simulating )
    {
        TOMOS_PROFILE_SCOPE( "ECS.Early" );
        runPhase( TSystemPhase::Early, p_simulating, &TSystem::earlyUpdate, p_dt );
    }

    void TECS::update( float p_dt, bool p_simulating )
    {
        TOMOS_PROFILE_SCOPE( "ECS.Update" );
        runPhase( TSystemPhase::Update, p_simulating, &TSystem::update, p_dt );
    }

    void TECS::lateUpdate( float p_dt, bool p_simulating )
    {
        TOMOS_PROFILE_SCOPE( "ECS.Late" );
        runPhase( TSystemPhase::Late, p_simulating, &TSystem::lateUpdate, p_dt );
    }

    void TECS::populate( TFrameState& p_state, const TPopulateCtx& p_ctx )
    {
        TOMOS_PROFILE_SCOPE( "ECS.Populate" );
        forEachSystem(
                [ & ]( TSystem& p_sys )
                {
                    TOMOS_PROFILE_SCOPE( typeid( p_sys ).name() );
                    p_sys.populate( p_state, p_ctx );
                } );
    }

    void TECS::fixedUpdate( float p_dt )
    {
        TOMOS_PROFILE_SCOPE( "ECS.Fixed" );
        forEachSystem( [ & ]( TSystem& p_sys ) { p_sys.fixedUpdate( p_dt ); } );
    }

    void TECS::dispatchEvent( TEvent& p_event )
    {
        if ( p_event.isHandled() ) return;
        forEachSystem(
                [ & ]( TSystem& p_sys )
                {
                    p_sys.onEvent( p_event );
                    return !p_event.isHandled();
                } );
    }
}  // namespace Tomos
