#pragma once

#include <concepts>
#include <cstdint>
#include <memory>
#include <stdexcept>
#include <vector>

#include "Tomos/systems/TSystem.hh"
#include "Tomos/systems/TSystemOrder.hh"

namespace Tomos
{
    class TSceneNode;

    class TECS
    {
    public:
        void addSystem( std::unique_ptr<TSystem> p_system, int32_t p_order = TSystemOrder::g_game );

        void bind( const TSystemContext& p_ctx );

        void beginAttach() { ++m_deferDepth; }
        void endAttach();

        void registerComponent( TSceneNode& p_node, TComponent& p_component );
        void destroyComponent( TSceneNode& p_node, TComponent& p_component );

        void earlyUpdate( float p_dt, bool p_simulating );
        void update( float p_dt, bool p_simulating );
        void lateUpdate( float p_dt, bool p_simulating );

        void populate( TFrameState& p_state, const TPopulateCtx& p_ctx );
        void fixedUpdate( float p_dt );
        void dispatchEvent( TEvent& p_event );

        template<typename T>
        T& getSystem()
        {
            if ( T* sys = maybeGetSystem<T>() ) return *sys;
            throw std::runtime_error( "System not found in ECS" );
        }

        template<typename T>
        T* maybeGetSystem()
        {
            for ( const auto* list : { &m_systems, &m_pending } )
                for ( const TSystemEntry& entry : *list )
                    if ( auto* ptr = dynamic_cast<T*>( entry.m_system.get() ) ) return ptr;
            return nullptr;
        }

    private:
        struct TSystemEntry
        {
            std::unique_ptr<TSystem> m_system;
            int32_t                  m_order = TSystemOrder::g_game;
        };

        template<std::invocable<TSystem&> Fn>
        void forEachSystem( Fn&& p_fn );
        void runPhase( TSystemPhase p_phase, bool p_simulating, void ( TSystem::*p_fn )( float ), float p_dt );
        void insertSystem( TSystemEntry p_entry );
        void flushPending();
        void replayComponents( TSystem& p_system ) const;

        std::vector<TSystemEntry> m_systems;
        std::vector<TSystemEntry> m_pending;
        TSystemContext            m_ctx{};
        uint32_t                  m_deferDepth = 0;
        bool                      m_bound      = false;
    };
}  // namespace Tomos
