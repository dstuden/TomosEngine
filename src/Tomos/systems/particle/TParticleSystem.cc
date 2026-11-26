#include "Tomos/systems/particle/TParticleSystem.hh"

#include <algorithm>
#include <functional>
#include <unordered_set>
#include <vector>

#include "Tomos/core/scene/TScene.hh"
#include "Tomos/core/scene/TSceneNode.hh"
#include "Tomos/core/scene/TSceneResourceBag.hh"
#include "Tomos/gpu/vulkan/TVkPass.hh"
#include "Tomos/util/logger/TLogger.hh"
#include "Tomos/util/memory/TArenaAllocator.hh"
#include "Tomos/util/memory/TFrameAllocator.hh"

namespace Tomos
{
    TParticleSystem::TParticleSystem()
    {
        m_textures.push_back( nullptr );  // slot 0 = default white
    }

    void TParticleSystem::componentCreated( TSceneNode& p_node, TComponent& p_component )
    {
        auto& emitter          = dynamic_cast<TParticleEmitterComponent&>( p_component );
        m_emitters[ &emitter ] = &p_node;
        m_lastTextureFingerprint.reset();
    }

    void TParticleSystem::componentDestroyed( TSceneNode& /*p_node*/, TComponent& p_component )
    {
        auto& emitter = dynamic_cast<TParticleEmitterComponent&>( p_component );

        if ( m_scene != nullptr && m_gpu != nullptr && emitter.m_texture != nullptr )
        {
            m_scene->resources().releaseTexture( *m_gpu, emitter.m_texture );
            emitter.m_texture = nullptr;
        }

        m_emitters.erase( &emitter );
        m_lastTextureFingerprint.reset();
    }

    void TParticleSystem::wipeTextureTable()
    {
        m_textures.assign( 1, nullptr );  // keep default slot 0
        m_texToIndex.clear();
        m_freeSlots.clear();
        m_lastTextureFingerprint.reset();
        m_overflowWarned = false;
    }

    void TParticleSystem::syncBagGeneration()
    {
        if ( m_scene == nullptr ) return;

        const TResourceGeneration bagGen = m_scene->resources().generation();
        if ( m_bagGen == 0 )
        {
            m_bagGen = bagGen;
            return;
        }
        if ( bagGen == m_bagGen ) return;

        // Bag clear retires images. Null component borrows (do not releaseTexture -
        // the bag already destroyed them) and wipe the slot table so populate cannot UAF.
        for ( const auto& [ emitter, node ] : m_emitters )
        {
            ( void ) node;
            emitter->m_texture = nullptr;
        }
        wipeTextureTable();
        m_bagGen = bagGen;
    }

    size_t TParticleSystem::computeTextureFingerprint() const
    {
        TArenaVector<const TVkImage*> textures{ TArenaAllocator<const TVkImage*>( TFrameAllocator::get().arena() ) };
        textures.reserve( m_emitters.size() );
        for ( const auto& [ emitter, node ] : m_emitters )
        {
            ( void ) node;
            if ( emitter->m_texture != nullptr ) textures.push_back( emitter->m_texture );
        }

        std::sort( textures.begin(), textures.end() );

        size_t hash = 0;
        for ( const TVkImage* tex : textures )
        {
            const size_t h = std::hash<const void*>{}( tex );
            hash ^= h + 0x9e3779b9 + ( hash << 6 ) + ( hash >> 2 );
        }
        return hash;
    }

    void TParticleSystem::syncTextureSlots()
    {
        std::unordered_set<const TVkImage*> live;
        live.reserve( m_emitters.size() );
        for ( const auto& [ emitter, node ] : m_emitters )
        {
            ( void ) node;
            if ( emitter->m_texture != nullptr ) live.insert( emitter->m_texture );
        }

        // Release slots no longer referenced by any emitter. Null the slot pointer so
        // descriptor setup cannot UAF after bag/asset teardown (indices stay reserved
        // for reuse; GPU particles fall back to the default sampler while the slot is free).
        for ( auto it = m_texToIndex.begin(); it != m_texToIndex.end(); )
        {
            if ( live.find( it->first ) == live.end() )
            {
                m_textures[ it->second ] = nullptr;
                m_freeSlots.push_back( it->second );
                it = m_texToIndex.erase( it );
            }
            else
            {
                ++it;
            }
        }

        for ( const TVkImage* tex : live ) ( void ) textureIndex( tex );
    }

    uint32_t TParticleSystem::textureIndex( const TVkImage* p_texture )
    {
        if ( p_texture == nullptr ) return 0;

        const auto it = m_texToIndex.find( p_texture );
        if ( it != m_texToIndex.end() ) return it->second;

        uint32_t idx = 0;
        if ( !m_freeSlots.empty() )
        {
            idx = m_freeSlots.back();
            m_freeSlots.pop_back();
            m_textures[ idx ] = p_texture;
        }
        else if ( m_textures.size() < g_kMaxParticleTextures )
        {
            idx = static_cast<uint32_t>( m_textures.size() );
            m_textures.push_back( p_texture );
        }
        else
        {
            if ( !m_overflowWarned )
            {
                TLOG_WARN() << "[TParticleSystem] Particle texture slots full (" << g_kMaxParticleTextures << ") - falling back to default sampler";
                m_overflowWarned = true;
            }
            return 0;
        }

        m_texToIndex.emplace( p_texture, idx );
        return idx;
    }

    void TParticleSystem::populate( TFrameState& p_state, const TPopulateCtx& p_ctx )
    {
        const float dt       = p_ctx.m_simDt;
        p_state.m_particleDt = dt;
        m_overflowWarned     = false;

        syncBagGeneration();

        const size_t fingerprint = computeTextureFingerprint();
        if ( !m_lastTextureFingerprint || *m_lastTextureFingerprint != fingerprint )
        {
            syncTextureSlots();
            m_lastTextureFingerprint = fingerprint;
        }
        p_state.m_particleTextures = m_textures;
        if ( m_scene != nullptr )
            for ( const TVkImage* tex : m_textures ) m_scene->resources().markTextureUsed( tex );

        if ( m_emitters.empty() ) return;

        bool truncatedEmitters = false;
        for ( const auto& [ emitter, node ] : m_emitters )
        {
            if ( p_state.m_emitters.size() >= g_kMaxEmitters )
            {
                truncatedEmitters = true;
                break;
            }

            const uint32_t spawn = emitter->takeSpawnCount( dt );
            if ( spawn == 0 ) continue;

            TEmitterData data{};
            data.m_position    = glm::vec3( node->m_transform.getGlobalMatrix()[ 3 ] );
            data.m_gravity     = emitter->m_gravity;
            data.m_velocityMin = emitter->m_velocityMin;
            data.m_lifetimeMin = emitter->m_lifetimeMin;
            data.m_velocityMax = emitter->m_velocityMax;
            data.m_lifetimeMax = emitter->m_lifetimeMax;
            data.m_colorStart  = emitter->m_colorStart;
            data.m_colorEnd    = emitter->m_colorEnd;
            data.m_sizeStart   = emitter->m_sizeStart;
            data.m_sizeEnd     = emitter->m_sizeEnd;
            data.m_spawnCount  = spawn;
            data.m_seed        = emitter->m_seed++;
            data.m_texIndex    = textureIndex( emitter->m_texture );
            data.m_uvMin       = emitter->m_uvMin;
            data.m_uvMax       = emitter->m_uvMax;

            p_state.m_emitters.push_back( data );
        }

        if ( truncatedEmitters ) TLOG_WARN() << "[TParticleSystem] Emitter cap reached (" << g_kMaxEmitters << ") - dropping remaining emitters";

        p_state.m_particleTextures = m_textures;
    }
}  // namespace Tomos
