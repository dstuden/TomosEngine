#include "Tomos/systems/animation/TAnimatorComponent.hh"

#include "Tomos/systems/asset/TAssetSystem.hh"

namespace Tomos
{
    bool TAnimatorComponent::rebind( const TAssetSystem& p_assets )
    {
        const TResourceGeneration gen      = p_assets.generation();
        const bool                genMatch = m_boundGeneration == gen && m_clip != nullptr;

        bool statesOk = true;
        for ( TAnimState& state : m_stateMachine.m_states )
        {
            if ( state.m_clipRef.empty() )
            {
                if ( state.m_clip != nullptr ) ( void ) p_assets.resolveClip( state.m_clip, state.m_clipRef );
                continue;
            }
            if ( !genMatch || state.m_clip == nullptr )
            {
                state.m_clip = p_assets.tryResolve( state.m_clipRef );
                if ( state.m_clip == nullptr ) statesOk = false;
            }
        }

        if ( m_clipRef.empty() )
        {
            if ( !statesOk )
            {
                m_boundGeneration = 0;
                return false;
            }
            // State-only refs still need a generation stamp so the next bump rebinds.
            if ( m_boundGeneration != gen )
            {
                for ( const TAnimState& s : m_stateMachine.m_states )
                {
                    if ( s.m_clipRef.empty() ) continue;
                    m_boundGeneration = gen;
                    clearCrossfade();
                    invalidateJointCache();
                    break;
                }
            }
            return statesOk;
        }

        if ( genMatch ) return statesOk;

        m_clip = p_assets.tryResolve( m_clipRef );
        if ( m_clip == nullptr || !statesOk )
        {
            m_boundGeneration = 0;
            clearCrossfade();
            invalidateJointCache();
            return false;
        }

        m_boundGeneration = gen;
        clearCrossfade();
        invalidateJointCache();
        return true;
    }

    void TAnimatorComponent::syncSaveRefs( const TAssetSystem& p_assets )
    {
        if ( m_clipRef.empty() && m_clip != nullptr ) ( void ) p_assets.resolveClip( m_clip, m_clipRef );
        for ( TAnimState& state : m_stateMachine.m_states )
        {
            if ( state.m_clipRef.empty() && state.m_clip != nullptr ) ( void ) p_assets.resolveClip( state.m_clip, state.m_clipRef );
        }
    }
}  // namespace Tomos
