#include "Tomos/systems/light/TLightSystem.hh"

#include <algorithm>
#include <array>
#include <cmath>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <utility>

#include "Tomos/core/scene/TSceneNode.hh"
#include "Tomos/gpu/vulkan/TVkPass.hh"
#include "Tomos/util/logger/TLogger.hh"
#include "Tomos/util/math/TDirShadow.hh"
#include "Tomos/util/math/TPointShadow.hh"
#include "Tomos/util/math/TProjection.hh"
#include "Tomos/util/memory/TArenaAllocator.hh"
#include "Tomos/util/memory/TFrameAllocator.hh"

namespace Tomos
{
    namespace
    {
        uint32_t shadowLayerCount( TLightType p_type )
        {
            switch ( p_type )
            {
                case TLightType::Point:
                    return g_kPointShadowFaces;
                case TLightType::Directional:
                    return g_kDirShadowCascades;
                case TLightType::Spot:
                    return 1;
                case TLightType::Ambient:
                    break;
            }
            return 0;
        }

        void setupPointShadow( TLightData& p_data )
        {
            for ( uint32_t face = 0; face < g_kPointShadowFaces; ++face )
                p_data.m_shadowVP[ face ] = pointShadowFaceVP( p_data.m_position, p_data.m_maxRange, face );
            p_data.m_shadowTexelSlope = 2.0f * g_kPointShadowTanHalf / static_cast<float>( g_kShadowMapSize );
        }

        void setupSpotShadow( TLightData& p_data, float p_outerCone )
        {
            const glm::vec3 up        = glm::abs( p_data.m_direction.y ) > 0.99f ? glm::vec3( 0.0f, 0.0f, 1.0f ) : glm::vec3( 0.0f, 1.0f, 0.0f );
            const glm::mat4 lightView = glm::lookAt( p_data.m_position, p_data.m_position + p_data.m_direction, up );
            const float     farZ      = glm::max( p_data.m_maxRange, 1.0f );
            const float     nearZ     = glm::clamp( farZ / 200.0f, 0.1f, 5.0f );

            p_data.m_shadowVP[ 0 ]    = perspectiveVk( 2.0f * p_outerCone, 1.0f, nearZ, farZ ) * lightView;
            p_data.m_shadowTexelSlope = 2.0f * std::tan( p_outerCone ) / static_cast<float>( g_kShadowMapSize );
        }

        void setupDirectionalShadow( TLightData& p_data, const TFrameState& p_state )
        {
            const float                             shadowFar = dirShadowFar( p_state.m_far );
            std::array<float, g_kDirShadowCascades> splits{};
            dirShadowComputeSplits( p_state.m_near, shadowFar, splits );

            p_data.m_cascadeSplits   = glm::vec4( splits[ 0 ], splits[ 1 ], splits[ 2 ], splits[ 3 ] );
            p_data.m_shadowFadeStart = shadowFar * ( 1.0f - g_kDirShadowFadeFraction );

            const glm::mat4 lightView   = dirShadowLightView( p_data.m_direction );
            float           cascadeNear = p_state.m_near;
            for ( uint32_t i = 0; i < g_kDirShadowCascades; ++i )
            {
                const TDirShadowCascade cascade =
                        dirShadowCascade( lightView, dirShadowSliceSphere( p_state.m_viewInv, p_state.m_proj, cascadeNear, splits[ i ] ) );
                p_data.m_shadowVP[ i ]                                   = cascade.m_viewProj;
                p_data.m_cascadeTexel[ static_cast<glm::length_t>( i ) ] = cascade.m_texel;
                cascadeNear                                              = splits[ i ];
            }
        }
    }  // namespace

    void TLightSystem::componentCreated( TSceneNode& p_node, TComponent& p_component )
    {
        auto& lc        = dynamic_cast<TLightComponent&>( p_component );
        m_lights[ &lc ] = &p_node;
    }

    void TLightSystem::componentDestroyed( TSceneNode& p_node, TComponent& p_component ) { m_lights.erase( &dynamic_cast<TLightComponent&>( p_component ) ); }

    void TLightSystem::populate( TFrameState& p_state, const TPopulateCtx& )
    {
        bool truncatedLights  = false;
        bool truncatedShadows = false;

        using TLightEntry               = std::pair<TLightComponent*, TSceneNode*>;
        TArena&                   arena = TFrameAllocator::get().arena();
        TArenaVector<TLightEntry> ordered{ TArenaAllocator<TLightEntry>( arena ) };
        ordered.reserve( m_lights.size() );
        for ( const auto& entry : m_lights ) ordered.push_back( entry );
        std::sort( ordered.begin(), ordered.end(), []( const TLightEntry& p_a, const TLightEntry& p_b ) { return p_a.second->m_id < p_b.second->m_id; } );

        for ( const auto& [ lc, node ] : ordered )
        {
            if ( lc->m_intensity <= 0.0f || glm::dot( lc->m_color, lc->m_color ) <= 0.0f ) continue;

            if ( lc->m_type == TLightType::Ambient )
            {
                p_state.m_ambient += lc->m_color * lc->m_intensity;
                continue;
            }

            if ( p_state.m_lights.size() >= g_kMaxLights )
            {
                truncatedLights = true;
                break;
            }

            const glm::mat4& world = node->m_transform.getGlobalMatrix();

            TLightData data{};
            data.m_position  = glm::vec3( world[ 3 ] );
            data.m_maxRange  = lc->m_maxRange;
            data.m_direction = glm::normalize( glm::vec3( world * glm::vec4( 0.0f, 0.0f, -1.0f, 0.0f ) ) );
            data.m_type      = static_cast<uint32_t>( lc->m_type );
            data.m_color     = lc->m_color;
            data.m_intensity = lc->m_intensity;
            data.m_innerCone = glm::cos( lc->m_innerCone );
            data.m_outerCone = glm::cos( lc->m_outerCone );

            const uint32_t layers = lc->m_castShadow ? shadowLayerCount( lc->m_type ) : 0u;
            if ( p_state.m_shadowSlotsUsed + layers > g_kMaxShadowMaps )
            {
                truncatedShadows = true;
            }
            else if ( layers > 0 )
            {
                data.m_shadowLayer      = static_cast<int32_t>( p_state.m_shadowSlotsUsed );
                data.m_shadowLayerCount = layers;
                p_state.m_shadowSlotsUsed += layers;

                if ( lc->m_type == TLightType::Point )
                    setupPointShadow( data );
                else if ( lc->m_type == TLightType::Spot )
                    setupSpotShadow( data, lc->m_outerCone );
                else
                    setupDirectionalShadow( data, p_state );
            }

            p_state.m_lights.push_back( data );
        }

        if ( truncatedLights ) TLOG_WARN_ONCE() << "[TLightSystem] Light cap reached (" << g_kMaxLights << ") - dropping remaining lights";
        if ( truncatedShadows ) TLOG_WARN_ONCE() << "[TLightSystem] Shadow map slots full (" << g_kMaxShadowMaps << ") - extra casters have no shadow";
    }
}  // namespace Tomos
