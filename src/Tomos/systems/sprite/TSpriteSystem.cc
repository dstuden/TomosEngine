#include "Tomos/systems/sprite/TSpriteSystem.hh"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <ranges>

#include "Tomos/core/scene/TScene.hh"
#include "Tomos/core/scene/TSceneNode.hh"
#include "Tomos/core/scene/TSceneResourceBag.hh"
#include "Tomos/gpu/vulkan/TVkGpu.hh"
#include "Tomos/gpu/vulkan/TVkPass.hh"
#include "Tomos/gpu/vulkan/renderer/TVkClusteredRenderer.hh"
#include "Tomos/systems/sprite/TSpriteBatching.hh"
#include "Tomos/systems/sprite/TSpriteInstancesComponent.hh"
#include "Tomos/util/logger/TLogger.hh"
#include "Tomos/util/math/TFrustum.hh"
#include "Tomos/util/memory/TArenaAllocator.hh"
#include "Tomos/util/memory/TFrameAllocator.hh"

namespace Tomos
{
    void TSpriteSystem::componentCreated( TSceneNode& p_node, TComponent& p_component )
    {
        auto& sc = dynamic_cast<TSpriteComponent&>( p_component );
        if ( auto* instances = dynamic_cast<TSpriteInstancesComponent*>( &sc ) )
            m_instanced[ instances ] = { &p_node };
        else
            m_sprites[ &sc ] = &p_node;
    }

    void TSpriteSystem::componentDestroyed( TSceneNode& , TComponent& p_component )
    {
        auto& sc = dynamic_cast<TSpriteComponent&>( p_component );

        if ( m_scene != nullptr && m_gpu != nullptr && sc.m_texture != nullptr )
        {
            m_scene->resources().releaseTexture( *m_gpu, sc.m_texture );
            sc.m_texture = nullptr;
        }

        m_sprites.erase( &sc );
        if ( auto* instances = dynamic_cast<TSpriteInstancesComponent*>( &sc ) ) m_instanced.erase( instances );
    }

    void TSpriteSystem::syncBagGeneration()
    {
        if ( m_scene == nullptr ) return;

        const TResourceGeneration bagGen = m_scene->resources().generation();
        if ( m_bagGen == 0 )
        {
            m_bagGen = bagGen;
            return;
        }
        if ( bagGen == m_bagGen ) return;

        const TSceneResourceBag& bag   = m_scene->resources();
        auto                     check = [ & ]( TSpriteComponent* p_sc )
        {
            const TVkImage* tex  = p_sc->m_texture;
            const bool      live = tex == nullptr || ( m_gpu != nullptr && tex == &m_gpu->defaultTexture() ) || bag.findImagePath( tex ) != nullptr ||
                                   bag.findAnimatedTexture( tex ) != nullptr;
            if ( !live ) p_sc->m_texture = nullptr;
        };
        for ( TSpriteComponent* sc : std::views::keys( m_sprites ) ) check( sc );
        for ( TSpriteInstancesComponent* sc : std::views::keys( m_instanced ) ) check( sc );
        m_bagGen = bagGen;
    }

    namespace
    {
        constexpr float g_kMinAlphaCutoff = 1.0f / 255.0f;

        glm::vec2 pivotToCentre( const TSpriteComponent& p_sprite )
        {
            const glm::vec2 d = ( glm::vec2( 0.5f ) - p_sprite.m_pivot ) * p_sprite.m_size;
            const float     c = std::cos( p_sprite.m_rotation );
            const float     s = std::sin( p_sprite.m_rotation );
            return { d.x * c - d.y * s, d.x * s + d.y * c };
        }

        float spriteReach( const TSpriteComponent& p_sprite )
        {
            return 0.5f * glm::max( p_sprite.m_size.x, p_sprite.m_size.y ) + glm::length( pivotToCentre( p_sprite ) );
        }

        bool isBlend( const TSpriteComponent& p_sprite ) { return p_sprite.m_alphaMode == TSpriteAlphaMode::Blend; }

        struct TUvRect
        {
            glm::vec2 m_min;
            glm::vec2 m_max;
        };

        TUvRect frameUv( const TSpriteComponent& p_sprite, float p_time )
        {
            const TSpriteFlipbook& fb = p_sprite.m_flipbook;
            if ( fb.m_frameCount == 0 ) return { p_sprite.m_uvMin, p_sprite.m_uvMax };

            const int64_t  count   = fb.m_frameCount;
            const int64_t  tick    = fb.m_fps > 0.0f ? static_cast<int64_t>( std::floor( ( p_time + fb.m_phase ) * fb.m_fps ) ) : 0;
            const auto     frame   = static_cast<uint32_t>( fb.m_loop ? ( tick % count + count ) % count : std::clamp<int64_t>( tick, 0, count - 1 ) );
            const uint32_t columns = std::max<uint32_t>( fb.m_columns, 1u );
            const uint32_t rows    = std::max<uint32_t>( fb.m_rows, 1u );

            const glm::vec2 cell   = ( p_sprite.m_uvMax - p_sprite.m_uvMin ) / glm::vec2( static_cast<float>( columns ), static_cast<float>( rows ) );
            const glm::vec2 corner = p_sprite.m_uvMin + cell * glm::vec2( static_cast<float>( frame % columns ), static_cast<float>( frame / columns % rows ) );
            return { corner, corner + cell };
        }

        TSpriteData makeSpriteData( const TSpriteComponent& p_sprite, const glm::vec3& p_worldPos, uint32_t p_textureIndex, const TUvRect& p_uv )
        {
            return { .m_position     = p_worldPos,
                     .m_rotation     = p_sprite.m_rotation,
                     .m_size         = p_sprite.m_size,
                     .m_partOffset   = pivotToCentre( p_sprite ),
                     .m_uvMin        = p_uv.m_min,
                     .m_uvMax        = p_uv.m_max,
                     .m_color        = p_sprite.m_color,
                     .m_flags        = spriteFlags( p_sprite.m_mode, p_sprite.m_lit ),
                     .m_alphaCutoff  = glm::clamp( p_sprite.m_alphaCutoff, g_kMinAlphaCutoff, 1.0f ),
                     .m_textureIndex = p_textureIndex };
        }
    }  // namespace

    void TSpriteSystem::populate( TFrameState& p_state, const TPopulateCtx& )
    {
        TOMOS_HEAP_PROBE( "sprite.populate" );

        syncBagGeneration();
        if ( ( m_sprites.empty() && m_instanced.empty() ) || m_scene == nullptr ) return;

        struct TEntry
        {
            const TSpriteComponent* m_sprite;
            glm::vec3               m_worldPos;
            float                   m_distSq;
            TUvRect                 m_uv;
        };

        TArena&              arena = TFrameAllocator::get().arena();
        TArenaVector<TEntry> entries{ TArenaAllocator<TEntry>( arena ) };

        const glm::vec3 camPos = glm::vec3( p_state.m_viewInv[ 3 ] );

        glm::vec4 camPlanes[ 6 ];
        extractFrustumPlanes( p_state.m_viewProj, camPlanes );

        auto consider = [ & ]( const TSpriteComponent& p_sc, const glm::vec3& p_worldPos, const TUvRect& p_uv )
        {
            if ( !p_sc.m_visible || p_sc.m_color.a <= 0.0f ) return;
            if ( p_sc.m_texture == nullptr && !p_sc.m_animRef.empty() ) return;

            const float reach = spriteReach( p_sc );
            if ( !aabbIntersectsFrustum( { p_worldPos - glm::vec3( reach ), p_worldPos + glm::vec3( reach ) }, camPlanes ) ) return;

            const glm::vec3 toCam = p_worldPos - camPos;
            entries.push_back( { &p_sc, p_worldPos, glm::dot( toCam, toCam ), p_uv } );
        };

        for ( const auto& [ sc, node ] : m_sprites ) consider( *sc, glm::vec3( node->m_transform.getGlobalMatrix()[ 3 ] ), frameUv( *sc, p_state.m_time ) );

        for ( auto& [ sc, inst ] : m_instanced )
        {
            const std::span<const glm::vec3> positions = sc->positions();
            if ( !sc->m_visible || positions.empty() ) continue;

            if ( inst.m_revision != sc->revision() )
            {
                inst.m_localBounds = { positions.front(), positions.front() };
                for ( const glm::vec3& p : positions ) inst.m_localBounds.expand( { p, p } );
                inst.m_revision = sc->revision();
            }

            const glm::mat4& world = inst.m_node->m_transform.getGlobalMatrix();
            const float      reach = spriteReach( *sc );
            TAABB            box   = inst.m_localBounds.transformed( world );
            box.m_min -= glm::vec3( reach );
            box.m_max += glm::vec3( reach );
            if ( !aabbIntersectsFrustum( box, camPlanes ) ) continue;

            const TUvRect uv = frameUv( *sc, p_state.m_time );
            for ( const glm::vec3& p : positions ) consider( *sc, glm::vec3( world * glm::vec4( p, 1.0f ) ), uv );
        }

        const auto blendBegin = std::partition( entries.begin(), entries.end(), []( const TEntry& p_e ) { return !isBlend( *p_e.m_sprite ); } );
        std::sort( blendBegin, entries.end(), []( const TEntry& p_a, const TEntry& p_b ) { return p_a.m_distSq > p_b.m_distSq; } );

        TVkClusteredRenderer* renderer = m_gpu != nullptr ? m_gpu->renderer() : nullptr;
        TSceneResourceBag&    bag      = m_scene->resources();
        for ( const TEntry& e : entries )
        {
            const TSpriteComponent& sc = *e.m_sprite;
            bag.markTextureUsed( sc.m_texture );
            const uint32_t slot = renderer != nullptr ? renderer->textureSlot( sc.m_texture ) : 0u;
            if ( !emitSprite( p_state, makeSpriteData( sc, e.m_worldPos, slot, e.m_uv ), isBlend( sc ) ) )
            {
                TLOG_WARN_ONCE() << "[TSpriteSystem] Sprite cap reached (" << g_kMaxSprites << ") - dropping remaining sprites";
                break;
            }
        }
    }
}  // namespace Tomos
