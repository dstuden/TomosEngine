#include "Tomos/systems/spriterig/TSpriteRigSystem.hh"

#include <cmath>

#include "Tomos/core/scene/TScene.hh"
#include "Tomos/core/scene/TSceneNode.hh"
#include "Tomos/core/scene/TSceneResourceBag.hh"
#include "Tomos/gpu/TBillboardMode.hh"
#include "Tomos/gpu/vulkan/TVkGpu.hh"
#include "Tomos/gpu/vulkan/TVkPass.hh"
#include "Tomos/gpu/vulkan/renderer/TVkClusteredRenderer.hh"
#include "Tomos/systems/sprite/TSpriteBatching.hh"
#include "Tomos/util/math/TDirShadow.hh"
#include "Tomos/util/math/TFrustum.hh"
#include "Tomos/util/memory/TArenaAllocator.hh"
#include "Tomos/util/memory/TFrameAllocator.hh"
#include "Tomos/util/path/TPath.hh"

namespace Tomos
{
    namespace
    {
        // Depth nudge toward the camera per part layer, so coplanar parts draw in order.
        constexpr float g_kLayerStep  = 0.01f;
        constexpr float g_kPartCutoff = 0.5f;
        constexpr float g_kReloadPoll = 0.5f;  // seconds between rig file checks
        constexpr float g_kTurnSpeed  = 0.2f;  // min ground speed that turns m_faceMovement rigs

        struct TDrawnFacing
        {
            TRigFacing m_facing = TRigFacing::Down;
            bool       m_mirror = false;
        };

        // Camera-relative facing of a world heading: mostly away from / toward the camera is Up / Down,
        // otherwise Side (mirrored when heading to screen-left).
        TDrawnFacing drawnFacing( glm::vec2 p_heading, const glm::mat4& p_viewInv )
        {
            const glm::vec2 right( p_viewInv[ 0 ].x, p_viewInv[ 0 ].z );
            const glm::vec2 forward( -p_viewInv[ 2 ].x, -p_viewInv[ 2 ].z );
            const float     r = glm::dot( p_heading, right );
            const float     f = glm::dot( p_heading, forward );
            if ( std::abs( f ) > std::abs( r ) ) return { f > 0.0f ? TRigFacing::Up : TRigFacing::Down, false };
            return { TRigFacing::Side, r < 0.0f };
        }
    }  // namespace

    void TSpriteRigSystem::componentCreated( TSceneNode& p_node, TComponent& p_component )
    {
        m_rigs[ &dynamic_cast<TSpriteRigComponent&>( p_component ) ] = { &p_node };
    }

    void TSpriteRigSystem::componentDestroyed( TSceneNode& /*p_node*/, TComponent& p_component )
    {
        m_rigs.erase( &dynamic_cast<TSpriteRigComponent&>( p_component ) );
    }

    void TSpriteRigSystem::syncBagGeneration() const
    {
        if ( m_scene == nullptr ) return;
        const auto gen = static_cast<uint64_t>( m_scene->resources().generation() );
        if ( gen == m_bagGen ) return;
        m_assets.clear();  // part images belonged to the old bag
        m_failedWriteTimes.clear();
        m_bagGen = gen;
    }

    const TSpriteRigAsset* TSpriteRigSystem::rig( const std::string& p_path ) const
    {
        syncBagGeneration();
        if ( p_path.empty() ) return nullptr;
        if ( const auto it = m_assets.find( p_path ); it != m_assets.end() ) return it->second.get();
        if ( m_scene == nullptr || m_gpu == nullptr ) return nullptr;

        const std::filesystem::path file   = TPath::resolve( p_path );
        auto                        loaded = TSpriteRigAsset::load( file, m_scene->resources(), *m_gpu );
        if ( loaded == nullptr )
        {
            std::error_code ec;
            m_failedWriteTimes[ p_path ] = std::filesystem::last_write_time( file, ec );
        }
        return m_assets.emplace( p_path, std::move( loaded ) ).first->second.get();
    }

    void TSpriteRigSystem::hotReload()
    {
        for ( auto& [ path, asset ] : m_assets )
        {
            // Loaded rigs keep their resolved path; only failed ones are re-resolved.
            const std::filesystem::path file = asset != nullptr ? asset->m_path : TPath::resolve( path );
            std::error_code             ec;
            const auto                  written = std::filesystem::last_write_time( file, ec );
            if ( ec ) continue;

            // reload only on a new write, so a broken file is reported once
            auto& seen = asset != nullptr ? asset->m_writeTime : m_failedWriteTimes[ path ];
            if ( written == seen ) continue;
            seen = written;

            if ( m_scene == nullptr || m_gpu == nullptr ) continue;
            if ( auto reloaded = TSpriteRigAsset::load( file, m_scene->resources(), *m_gpu ) )
            {
                asset = std::move( reloaded );
                m_failedWriteTimes.erase( path );
            }
        }
    }

    void TSpriteRigSystem::update( float p_dt )
    {
        syncBagGeneration();
        m_reloadTimer += p_dt;
        if ( m_reloadTimer >= g_kReloadPoll )
        {
            m_reloadTimer = 0.0f;
            hotReload();
        }

        for ( auto& [ rc, entry ] : m_rigs )
        {
            if ( rc->m_faceMovement && p_dt > 0.0f )
            {
                const glm::vec3 pos = glm::vec3( entry.m_node->m_transform.getGlobalMatrix()[ 3 ] );
                const glm::vec2 moved( pos.x - entry.m_lastPos.x, pos.z - entry.m_lastPos.z );
                const float     minStep = g_kTurnSpeed * p_dt;
                if ( entry.m_hasLastPos && glm::dot( moved, moved ) > minStep * minStep ) rc->m_heading = glm::normalize( moved );
                entry.m_lastPos    = pos;
                entry.m_hasLastPos = true;
            }

            if ( !rc->m_playing ) continue;
            rc->m_time += p_dt * rc->m_speed;
            const TSpriteRigAsset* asset = rig( rc->m_rigPath );
            const TRigClip*        clip  = asset != nullptr ? asset->clip( rc->m_clip ) : nullptr;
            if ( clip == nullptr || clip->m_length <= 0.0f ) continue;
            if ( clip->m_loop )
            {
                rc->m_time = std::fmod( rc->m_time, clip->m_length );
                if ( rc->m_time < 0.0f ) rc->m_time += clip->m_length;
            }
            else if ( rc->m_time >= clip->m_length )
            {
                rc->m_time    = clip->m_length;
                rc->m_playing = false;
            }
        }
    }

    void TSpriteRigSystem::populate( TFrameState& p_state, const TPopulateCtx& /*p_ctx*/ )
    {
        TOMOS_HEAP_PROBE( "spriterig.populate" );
        if ( m_rigs.empty() ) return;

        TVkClusteredRenderer* renderer = m_gpu != nullptr ? m_gpu->renderer() : nullptr;
        const glm::vec3       camPos   = glm::vec3( p_state.m_viewInv[ 3 ] );

        glm::vec4 camPlanes[ 6 ];
        extractFrustumPlanes( p_state.m_viewProj, camPlanes );

        // Body shadows are emitted after all parts so each list stays contiguous.
        TArenaVector<TSpriteData> shadows{ TArenaAllocator<TSpriteData>( TFrameAllocator::get().arena() ) };
        const auto                firstOwn = static_cast<uint32_t>( p_state.m_sprites.size() );

        for ( const auto& [ rc, entry ] : m_rigs )
        {
            const TSceneNode* node = entry.m_node;
            if ( !rc->m_visible ) continue;
            const TSpriteRigAsset* asset = rig( rc->m_rigPath );
            if ( asset == nullptr ) continue;

            const glm::vec3 feet   = glm::vec3( node->m_transform.getGlobalMatrix()[ 3 ] ) - glm::vec3( 0.0f, asset->m_groundOffset, 0.0f );
            const glm::vec3 centre = feet + glm::vec3( 0.0f, asset->m_radius * 0.5f, 0.0f );

            if ( asset->m_shadowMode != TSpriteShadowMode::None && withinShadowReach( camPos, centre, asset->m_radius, 0.0f, p_state.m_far ) )
            {
                // Shadow-only record: base at the feet (size.y = 0), disc radius in world units.
                TSpriteData shadow{};
                shadow.m_position            = feet;
                shadow.m_size                = glm::vec2( 1.0f, 0.0f );
                shadow.m_uvMax               = glm::vec2( 1.0f );
                shadow.m_mode                = static_cast<uint32_t>( TBillboardMode::Cylindrical );
                shadow.m_color               = glm::vec4( 1.0f );
                shadow.m_shadowMode          = static_cast<uint32_t>( asset->m_shadowMode );
                shadow.m_shadowContactRadius = asset->m_shadowRadius;
                shadow.m_shadowAlphaCutoff   = g_kPartCutoff;
                shadows.push_back( shadow );
            }

            const TAABB bounds{ centre - glm::vec3( asset->m_radius ), centre + glm::vec3( asset->m_radius ) };
            if ( !aabbIntersectsFrustum( bounds, camPlanes ) ) continue;

            const TRigClip*    clip   = asset->clip( rc->m_clip );
            const TDrawnFacing drawn  = drawnFacing( rc->m_heading, p_state.m_viewInv );
            const size_t       facing = static_cast<size_t>( drawn.m_facing );
            const float        flip   = drawn.m_mirror ? -1.0f : 1.0f;

            for ( size_t part = 0; part < asset->m_parts.size(); ++part )
            {
                const TRigPartPose& pose = asset->m_parts[ part ][ facing ];
                if ( pose.m_image == nullptr ) continue;
                if ( p_state.m_sprites.size() >= g_kMaxSprites ) break;

                const TRigKey   key  = clip != nullptr ? asset->sample( *clip, part, rc->m_time ) : TRigKey{};
                const glm::vec2 size = pose.m_size * key.m_scale;

                // Rotate the quad about its pivot: centre = pivot + R * (centre - pivot).
                const float     c         = std::cos( key.m_rotation );
                const float     s         = std::sin( key.m_rotation );
                const glm::vec2 fromPivot = ( glm::vec2( 0.5f ) - pose.m_pivot ) * size;
                const glm::vec2 centreOff = pose.m_offset + key.m_offset + glm::vec2( fromPivot.x * c - fromPivot.y * s, fromPivot.x * s + fromPivot.y * c );

                TSpriteData data{};
                data.m_position          = feet;
                data.m_partOffset        = glm::vec2( centreOff.x * flip, centreOff.y );
                data.m_rotation          = key.m_rotation * flip;
                data.m_size              = size;
                data.m_uvMin             = glm::vec2( drawn.m_mirror ? 1.0f : 0.0f, 0.0f );
                data.m_uvMax             = glm::vec2( drawn.m_mirror ? 0.0f : 1.0f, 1.0f );
                data.m_mode              = static_cast<uint32_t>( TBillboardMode::Cylindrical );
                data.m_alphaCutoff       = g_kPartCutoff;
                data.m_color             = glm::vec4( 1.0f );
                data.m_shadowMode        = static_cast<uint32_t>( TSpriteShadowMode::None );  // body shadow is separate
                data.m_shadowAlphaCutoff = g_kPartCutoff;
                data.m_textureIndex      = renderer != nullptr ? renderer->textureSlot( pose.m_image ) : 0u;
                data.m_layerBias         = static_cast<float>( pose.m_layer ) * g_kLayerStep;
                appendSpriteBatched( p_state.m_sprites, p_state.m_spriteBatches, firstOwn, data );
            }
        }

        for ( const TSpriteData& shadow : shadows )
        {
            if ( p_state.m_sprites.size() >= g_kMaxSprites ) break;
            appendSpriteBatched( p_state.m_sprites, p_state.m_shadowSpriteBatches, firstOwn, shadow );
        }
    }
}  // namespace Tomos
