#include "Tomos/systems/sprite/TSpriteSystem.hh"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <ranges>
#include <utility>

#include "Tomos/core/scene/TScene.hh"
#include "Tomos/core/scene/TSceneNode.hh"
#include "Tomos/core/scene/TSceneResourceBag.hh"
#include "Tomos/gpu/vulkan/TVkGpu.hh"
#include "Tomos/gpu/vulkan/TVkPass.hh"
#include "Tomos/gpu/vulkan/renderer/TVkClusteredRenderer.hh"
#include "Tomos/systems/sprite/TSpriteBatching.hh"
#include "Tomos/systems/sprite/TSpriteInstancesComponent.hh"
#include "Tomos/util/logger/TLogger.hh"
#include "Tomos/util/math/TDirShadow.hh"
#include "Tomos/util/math/TFrustum.hh"
#include "Tomos/util/memory/TArenaAllocator.hh"
#include "Tomos/util/memory/TFrameAllocator.hh"

namespace Tomos
{
    void TSpriteSystem::componentCreated( TSceneNode& p_node, TComponent& p_component )
    {
        auto& sc         = dynamic_cast<TSpriteComponent&>( p_component );
        m_sprites[ &sc ] = &p_node;
        if ( auto* instances = dynamic_cast<TSpriteInstancesComponent*>( &sc ) )
            m_instanced[ instances ] = { &p_node };
        else
            m_dynamic[ &sc ] = &p_node;  // filed into the grid by lateUpdate once m_static
    }

    void TSpriteSystem::componentDestroyed( TSceneNode& /*p_node*/, TComponent& p_component )
    {
        auto& sc = dynamic_cast<TSpriteComponent&>( p_component );

        if ( m_scene != nullptr && m_gpu != nullptr && sc.m_texture != nullptr )
        {
            m_scene->resources().releaseTexture( *m_gpu, sc.m_texture );
            sc.m_texture = nullptr;
        }

        m_sprites.erase( &sc );
        m_dynamic.erase( &sc );
        if ( auto* instances = dynamic_cast<TSpriteInstancesComponent*>( &sc ) ) m_instanced.erase( instances );
        removeFromGrid( &sc );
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

        // Bag clear retires images: drop borrows the new bag doesn't own (the default texture lives on).
        const TSceneResourceBag& bag = m_scene->resources();
        for ( TSpriteComponent* sc : std::views::keys( m_sprites ) )
        {
            const TVkImage* tex  = sc->m_texture;
            const bool      live = tex == nullptr || ( m_gpu != nullptr && tex == &m_gpu->defaultTexture() ) || bag.findImagePath( tex ) != nullptr ||
                                   bag.findAnimatedTexture( tex ) != nullptr;
            if ( !live ) sc->m_texture = nullptr;
        }
        m_bagGen = bagGen;
    }

    namespace
    {
        constexpr float g_kBlendDiscard = 1.0f / 255.0f;

        // Static sprite grid cell edge, in world units.
        constexpr float g_kGridCell = 32.0f;

        int64_t gridKey( int p_x, int p_z ) { return ( static_cast<int64_t>( p_x ) << 32 ) ^ static_cast<uint32_t>( p_z ); }
        int     gridCoord( float p_v ) { return static_cast<int>( std::floor( p_v / g_kGridCell ) ); }

        // XZ bounds of the camera frustum clipped to the Y band [p_bandMin, p_bandMax]; false if empty.
        bool frustumGroundFootprint( const glm::mat4& p_viewProj, float p_bandMin, float p_bandMax, glm::vec2& p_min, glm::vec2& p_max )
        {
            const glm::mat4 inv = glm::inverse( p_viewProj );
            glm::vec3       c[ 8 ];
            for ( int i = 0; i < 8; ++i )
            {
                const glm::vec4 ndc( ( i & 1 ) ? 1.0f : -1.0f, ( i & 2 ) ? 1.0f : -1.0f, ( i & 4 ) ? 1.0f : 0.0f, 1.0f );  // Vulkan z 0..1
                const glm::vec4 w = inv * ndc;
                c[ i ]            = glm::vec3( w ) / w.w;
            }
            static constexpr int kEdges[ 12 ][ 2 ] = { { 0, 1 }, { 2, 3 }, { 4, 5 }, { 6, 7 }, { 0, 2 }, { 1, 3 },
                                                       { 4, 6 }, { 5, 7 }, { 0, 4 }, { 1, 5 }, { 2, 6 }, { 3, 7 } };
            p_min                                  = glm::vec2( std::numeric_limits<float>::max() );
            p_max                                  = glm::vec2( std::numeric_limits<float>::lowest() );
            bool found                             = false;
            for ( const auto& e : kEdges )
            {
                const glm::vec3 a  = c[ e[ 0 ] ];
                const glm::vec3 d  = c[ e[ 1 ] ] - a;
                float           t0 = 0.0f;
                float           t1 = 1.0f;
                if ( std::abs( d.y ) < 1e-6f )
                {
                    if ( a.y < p_bandMin || a.y > p_bandMax ) continue;
                }
                else
                {
                    float ta = ( p_bandMin - a.y ) / d.y;
                    float tb = ( p_bandMax - a.y ) / d.y;
                    if ( ta > tb ) std::swap( ta, tb );
                    t0 = std::max( t0, ta );
                    t1 = std::min( t1, tb );
                    if ( t0 > t1 ) continue;
                }
                for ( const float t : { t0, t1 } )
                {
                    const glm::vec3 p = a + d * t;
                    p_min             = glm::min( p_min, glm::vec2( p.x, p.z ) );
                    p_max             = glm::max( p_max, glm::vec2( p.x, p.z ) );
                    found             = true;
                }
            }
            return found;
        }
        // longest Upright shadow in sprite heights (1 / kMinSunSin in shadow_sprite.vert)
        constexpr float g_kMaxShadowStretch = 10.0f;
        // Blend sprites cast a hard shadow from their mostly-opaque texels.
        constexpr float g_kBlendShadowCutoff = 0.5f;

        // Quad centre relative to the node position (the pivot), rotated with the quad; billboard space.
        glm::vec2 pivotToCentre( const TSpriteComponent& p_sprite )
        {
            const glm::vec2 d = ( glm::vec2( 0.5f ) - p_sprite.m_pivot ) * p_sprite.m_size;
            const float     c = std::cos( p_sprite.m_rotation );
            const float     s = std::sin( p_sprite.m_rotation );
            return { d.x * c - d.y * s, d.x * s + d.y * c };
        }

        // Radius around the node position that holds the whole quad, whatever the billboard turn.
        float spriteReach( const TSpriteComponent& p_sprite )
        {
            return 0.5f * glm::max( p_sprite.m_size.x, p_sprite.m_size.y ) + glm::length( pivotToCentre( p_sprite ) );
        }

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
            const bool  blend  = p_sprite.m_alphaMode == TSpriteAlphaMode::Blend;
            const float cutout = glm::clamp( p_sprite.m_alphaCutoff, g_kBlendDiscard, 1.0f );

            TSpriteData data{};
            data.m_position            = p_worldPos;
            data.m_rotation            = p_sprite.m_rotation;
            data.m_size                = p_sprite.m_size;
            data.m_uvMin               = p_uv.m_min;
            data.m_uvMax               = p_uv.m_max;
            data.m_mode                = static_cast<uint32_t>( p_sprite.m_mode );
            data.m_alphaCutoff         = blend ? g_kBlendDiscard : cutout;
            data.m_color               = p_sprite.m_color;
            data.m_shadowMode          = static_cast<uint32_t>( p_sprite.m_shadowMode );
            data.m_shadowContactRadius = glm::max( p_sprite.m_shadowContactRadius, 0.0f );
            data.m_shadowAlphaCutoff   = blend ? g_kBlendShadowCutoff : cutout;
            data.m_textureIndex        = p_textureIndex;
            data.m_partOffset          = pivotToCentre( p_sprite );
            data.m_emissive            = glm::clamp( p_sprite.m_emissive, 0.0f, 1.0f );
            return data;
        }

    }  // namespace

    void TSpriteSystem::growBounds( const TSpriteComponent& p_sprite, const TSceneNode& p_node )
    {
        const float size = std::max( p_sprite.m_size.x, p_sprite.m_size.y );
        const float y    = p_node.m_transform.getGlobalMatrix()[ 3 ].y;
        m_maxStaticSize  = std::max( m_maxStaticSize, size );
        m_bandMin        = std::min( m_bandMin, y - size );
        m_bandMax        = std::max( m_bandMax, y + size );
    }

    void TSpriteSystem::addToGrid( TSpriteComponent* p_sprite, TSceneNode* p_node )
    {
        const glm::vec3 pos = glm::vec3( p_node->m_transform.getGlobalMatrix()[ 3 ] );
        const int64_t   key = gridKey( gridCoord( pos.x ), gridCoord( pos.z ) );
        m_grid[ key ].push_back( { p_sprite, p_node } );
        m_gridCell[ p_sprite ] = { p_node, key, p_node->m_transform.globalVersion() };
        growBounds( *p_sprite, *p_node );
    }

    void TSpriteSystem::removeFromGrid( TSpriteComponent* p_sprite, bool p_shrinkBounds )
    {
        const auto it = m_gridCell.find( p_sprite );
        if ( it == m_gridCell.end() ) return;
        if ( const auto cell = m_grid.find( it->second.m_key ); cell != m_grid.end() )
        {
            std::erase_if( cell->second, [ & ]( const TSpriteRef& p_r ) { return p_r.first == p_sprite; } );
            if ( cell->second.empty() ) m_grid.erase( cell );
        }
        m_gridCell.erase( it );
        m_boundsDirty |= p_shrinkBounds;
    }

    void TSpriteSystem::lateUpdate( float /*p_dt*/ )
    {
        // File newly static sprites; re-file moved or no-longer-static ones.
        TArena&                  arena = TFrameAllocator::get().arena();
        TArenaVector<TSpriteRef> refile{ TArenaAllocator<TSpriteRef>( arena ) };
        for ( const auto& [ sc, node ] : m_dynamic )
            if ( sc->m_static ) refile.push_back( { sc, node } );
        for ( const auto& [ sc, cell ] : m_gridCell )
            if ( !sc->m_static || cell.m_node->m_transform.globalVersion() != cell.m_version ) refile.push_back( { sc, cell.m_node } );

        for ( const auto& [ sc, node ] : refile )
        {
            removeFromGrid( sc, !sc->m_static );
            m_dynamic.erase( sc );
            if ( sc->m_static )
                addToGrid( sc, node );
            else
                m_dynamic[ sc ] = node;
        }

        if ( !m_boundsDirty ) return;
        m_boundsDirty   = false;
        m_maxStaticSize = 0.0f;
        m_bandMin       = std::numeric_limits<float>::max();
        m_bandMax       = std::numeric_limits<float>::lowest();
        for ( const auto& refs : std::views::values( m_grid ) )
            for ( const auto& [ sc, node ] : refs ) growBounds( *sc, *node );
    }

    void TSpriteSystem::populate( TFrameState& p_state, const TPopulateCtx& /*p_ctx*/ )
    {
        TOMOS_HEAP_PROBE( "sprite.populate" );

        syncBagGeneration();
        if ( m_sprites.empty() || m_scene == nullptr ) return;

        struct TEntry
        {
            const TSpriteComponent* m_sprite;
            glm::vec3               m_worldPos;
            float                   m_distSq;  // to camera - for back-to-front order
            TUvRect                 m_uv;
        };

        TArena&              arena = TFrameAllocator::get().arena();
        TArenaVector<TEntry> visible{ TArenaAllocator<TEntry>( arena ) };
        TArenaVector<TEntry> offscreenCasters{ TArenaAllocator<TEntry>( arena ) };

        const glm::vec3 camPos = glm::vec3( p_state.m_viewInv[ 3 ] );

        glm::vec4 camPlanes[ 6 ];
        extractFrustumPlanes( p_state.m_viewProj, camPlanes );

        auto consider = [ & ]( TSpriteComponent* p_sc, const glm::vec3& p_worldPos, const TUvRect& p_uv )
        {
            if ( !p_sc->m_visible || p_sc->m_color.a <= 0.0f ) return;
            // skip sprites still loading; untextured ones use the default texture
            if ( p_sc->m_texture == nullptr && !p_sc->m_animRef.empty() ) return;

            const float     maxSide = glm::max( p_sc->m_size.x, p_sc->m_size.y );
            const float     reach   = spriteReach( *p_sc );
            const glm::vec3 toCam   = p_worldPos - camPos;
            const float     distSq  = glm::dot( toCam, toCam );
            const bool      casts   = p_sc->m_shadowMode != TSpriteShadowMode::None;

            const TAABB bounds{ p_worldPos - glm::vec3( reach ), p_worldPos + glm::vec3( reach ) };
            if ( aabbIntersectsFrustum( bounds, camPlanes ) )
            {
                visible.push_back( { p_sc, p_worldPos, distSq, p_uv } );
                return;
            }
            // Off-screen sprites can still throw shadows into view.
            if ( casts && withinShadowReach( camPos, p_worldPos, reach, g_kMaxShadowStretch * maxSide, p_state.m_far ) )
                offscreenCasters.push_back( { p_sc, p_worldPos, distSq, p_uv } );
        };

        // dynamic sprites
        for ( const auto& [ sc, node ] : m_dynamic ) consider( sc, glm::vec3( node->m_transform.getGlobalMatrix()[ 3 ] ), frameUv( *sc, p_state.m_time ) );

        // instance batches: reject whole batches by bounds, then cull each copy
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

            const bool  casts   = sc->m_shadowMode != TSpriteShadowMode::None;
            const float maxSide = glm::max( sc->m_size.x, sc->m_size.y );
            const float radius  = 0.5f * glm::length( box.m_max - box.m_min );
            if ( !aabbIntersectsFrustum( box, camPlanes ) &&
                 !( casts && withinShadowReach( camPos, box.center(), radius, g_kMaxShadowStretch * maxSide, p_state.m_far ) ) )
                continue;

            const TUvRect uv = frameUv( *sc, p_state.m_time );
            for ( const glm::vec3& p : positions ) consider( sc, glm::vec3( world * glm::vec4( p, 1.0f ) ), uv );
        }

        // static sprites: cells under the camera footprint, grown by the longest possible shadow
        glm::vec2 lo{};
        glm::vec2 hi{};
        if ( !m_grid.empty() && frustumGroundFootprint( p_state.m_viewProj, m_bandMin, m_bandMax, lo, hi ) )
        {
            const float margin = ( g_kMaxShadowStretch + 1.0f ) * m_maxStaticSize;
            const int   x0     = gridCoord( lo.x - margin );
            const int   x1     = gridCoord( hi.x + margin );
            const int   z0     = gridCoord( lo.y - margin );
            const int   z1     = gridCoord( hi.y + margin );

            for ( int z = z0; z <= z1; ++z )
            {
                for ( int x = x0; x <= x1; ++x )
                {
                    const auto cell = m_grid.find( gridKey( x, z ) );
                    if ( cell == m_grid.end() ) continue;
                    for ( const auto& [ sc, node ] : cell->second )
                        consider( sc, glm::vec3( node->m_transform.getGlobalMatrix()[ 3 ] ), frameUv( *sc, p_state.m_time ) );
                }
            }
        }

        // cutout front-to-back, then blend back-to-front
        std::sort( visible.begin(), visible.end(),
                   []( const TEntry& p_a, const TEntry& p_b )
                   {
                       const bool blendA = p_a.m_sprite->m_alphaMode == TSpriteAlphaMode::Blend;
                       const bool blendB = p_b.m_sprite->m_alphaMode == TSpriteAlphaMode::Blend;
                       if ( blendA != blendB ) return !blendA;
                       return blendA ? p_a.m_distSq > p_b.m_distSq : p_a.m_distSq < p_b.m_distSq;
                   } );

        TVkClusteredRenderer* renderer = m_gpu != nullptr ? m_gpu->renderer() : nullptr;
        TSceneResourceBag&    bag      = m_scene->resources();
        ++m_markEpoch;
        auto texSlot = [ & ]( const TSpriteComponent& p_sc )
        {
            if ( renderer == nullptr )
            {
                bag.markTextureUsed( p_sc.m_texture );
                return 0u;
            }
            const uint32_t slot = renderer->textureSlot( p_sc.m_texture );
            if ( slot >= m_slotMarks.size() ) m_slotMarks.resize( slot + 1, 0 );
            if ( m_slotMarks[ slot ] != m_markEpoch )
            {
                m_slotMarks[ slot ] = m_markEpoch;
                bag.markTextureUsed( p_sc.m_texture );
            }
            return slot;
        };

        // Shadow batches reuse the visible casters' records, then off-screen casters follow.
        const auto firstOwn  = static_cast<uint32_t>( p_state.m_sprites.size() );
        const bool truncated = firstOwn + visible.size() + offscreenCasters.size() > g_kMaxSprites;
        for ( const TEntry& e : visible )
        {
            if ( p_state.m_sprites.size() >= g_kMaxSprites ) break;
            const auto index = static_cast<uint32_t>( p_state.m_sprites.size() );
            appendSpriteBatched( p_state.m_sprites, p_state.m_spriteBatches, firstOwn,
                                 makeSpriteData( *e.m_sprite, e.m_worldPos, texSlot( *e.m_sprite ), e.m_uv ),
                                 e.m_sprite->m_alphaMode == TSpriteAlphaMode::Blend );
            if ( e.m_sprite->m_shadowMode != TSpriteShadowMode::None ) addToBatch( p_state.m_shadowSpriteBatches, firstOwn, index );
        }
        for ( const TEntry& e : offscreenCasters )
        {
            if ( p_state.m_sprites.size() >= g_kMaxSprites ) break;
            appendSpriteBatched( p_state.m_sprites, p_state.m_shadowSpriteBatches, firstOwn,
                                 makeSpriteData( *e.m_sprite, e.m_worldPos, texSlot( *e.m_sprite ), e.m_uv ) );
        }

        if ( truncated ) TLOG_WARN_ONCE() << "[TSpriteSystem] Sprite cap reached (" << g_kMaxSprites << ") - dropping remaining sprites/shadow casters";
    }
}  // namespace Tomos
