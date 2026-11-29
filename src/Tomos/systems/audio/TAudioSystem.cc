#include "Tomos/systems/audio/TAudioSystem.hh"

#include "Tomos/core/ecs/TECS.hh"
#include "Tomos/core/scene/TSceneNode.hh"
#include "Tomos/systems/camera/TCameraSystem.hh"

namespace Tomos
{
    void TAudioSystem::bind( const TSystemContext& p_ctx )
    {
        m_audio   = p_ctx.m_audio;
        m_cameras = p_ctx.m_ecs != nullptr ? p_ctx.m_ecs->maybeGetSystem<TCameraSystem>() : nullptr;
    }

    void TAudioSystem::componentCreated( TSceneNode& p_node, TComponent& p_component )
    {
        auto&     ac      = dynamic_cast<TAudioComponent&>( p_component );
        TEmitter& emitter = m_emitters[ &ac ];
        emitter           = { .m_node = &p_node };
        if ( m_audio == nullptr ) return;

        if ( !ac.m_bus.empty() ) emitter.m_bus = m_audio->findBus( ac.m_bus ).value_or( g_kMasterBus );
        if ( ac.m_clip != nullptr ) ( void ) m_audio->preload( ac.m_clip->m_path );
        if ( ac.m_playOnStart && ac.m_clip != nullptr ) ac.play( true );
    }

    void TAudioSystem::componentDestroyed( TSceneNode& /*p_node*/, TComponent& p_component )
    {
        const auto it = m_emitters.find( &dynamic_cast<TAudioComponent&>( p_component ) );
        if ( it == m_emitters.end() ) return;
        stopVoice( it->second );
        m_emitters.erase( it );
    }

    void TAudioSystem::stopVoice( TEmitter& p_emitter )
    {
        if ( m_audio != nullptr ) m_audio->stop( p_emitter.m_voice );
        p_emitter.m_voice   = {};
        p_emitter.m_started = false;
    }

    bool TAudioSystem::ensureVoice( const TAudioComponent& p_comp, TEmitter& p_emitter )
    {
        if ( m_audio == nullptr || p_comp.m_clip == nullptr ) return false;

        // Spatialization is a create-time flag - recreate the voice on live toggle.
        if ( p_emitter.m_voice && p_emitter.m_spatialized != p_comp.m_spatial ) stopVoice( p_emitter );
        if ( p_emitter.m_voice ) return true;

        p_emitter.m_voice       = m_audio->createVoice( p_comp.m_clip->m_path, p_comp.m_spatial, p_emitter.m_bus );
        p_emitter.m_spatialized = p_comp.m_spatial;
        p_emitter.m_started     = false;
        return static_cast<bool>( p_emitter.m_voice );
    }

    void TAudioSystem::lateUpdate( float /*p_dt*/ )
    {
        if ( m_audio == nullptr || !m_audio->isReady() ) return;

        syncListenerFromCamera();

        for ( auto& [ ac, emitter ] : m_emitters )
        {
            if ( ac->m_stop )
            {
                stopVoice( emitter );
                ac->m_stop    = false;
                ac->m_restart = false;
                ac->m_playing = false;
                continue;
            }

            if ( !ac->m_playing || ac->m_clip == nullptr )
            {
                if ( emitter.m_voice && !m_audio->isPlaying( emitter.m_voice ) ) stopVoice( emitter );
                continue;
            }

            if ( ac->m_volume <= 0.0f )
            {
                stopVoice( emitter );
                // One-shots must not restart from 0 when volume returns.
                if ( !ac->m_looping ) ac->m_playing = false;
                continue;
            }

            const glm::vec3 emitterPos = glm::vec3( emitter.m_node->m_transform.getGlobalMatrix()[ 3 ] );
            if ( ac->m_spatial && m_hasListener )
            {
                const float distance = glm::length( emitterPos - m_listenerPos );
                if ( distance > ac->m_maxDistance )
                {
                    stopVoice( emitter );
                    // One-shots must not restart from 0 when re-entering range.
                    if ( !ac->m_looping ) ac->m_playing = false;
                    continue;
                }
                if ( distance > ac->m_maxDistance * 0.9f ) continue;
            }

            if ( ac->m_restart )
            {
                stopVoice( emitter );
                ac->m_restart = false;
            }

            if ( !ensureVoice( *ac, emitter ) )
            {
                ac->m_playing = false;
                continue;
            }

            m_audio->setParams( emitter.m_voice, { .m_volume      = ac->m_volume,
                                                   .m_pitch       = ac->m_pitch,
                                                   .m_looping     = ac->m_looping,
                                                   .m_position    = emitterPos,
                                                   .m_minDistance = ac->m_minDistance,
                                                   .m_maxDistance = ac->m_maxDistance } );

            if ( !emitter.m_started )
            {
                if ( !m_audio->start( emitter.m_voice ) )
                {
                    ac->m_playing = false;
                    stopVoice( emitter );
                    continue;
                }
                emitter.m_started = true;
            }
            else if ( !ac->m_looping && !m_audio->isPlaying( emitter.m_voice ) )
            {
                ac->m_playing = false;
                stopVoice( emitter );
            }
        }
    }

    void TAudioSystem::syncListenerFromCamera()
    {
        if ( m_cameras == nullptr ) return;

        TSceneNode* camNode = m_cameras->activeCameraNode();
        if ( camNode == nullptr ) return;

        // scripts may move the camera in lateUpdate
        const glm::mat4 world = camNode->worldMatrix();
        m_listenerPos         = glm::vec3( world[ 3 ] );
        m_hasListener         = true;
        m_audio->updateListener( m_listenerPos, -glm::vec3( world[ 2 ] ), glm::vec3( world[ 1 ] ) );
    }
}  // namespace Tomos
