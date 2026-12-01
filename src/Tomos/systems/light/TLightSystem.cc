#include "Tomos/systems/light/TLightSystem.hh"

#include <algorithm>
#include <array>
#include <cmath>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <utility>

#include "Tomos/core/scene/TSceneNode.hh"
#include "Tomos/gpu/vulkan/TVkGpu.hh"
#include "Tomos/gpu/vulkan/TVkPass.hh"
#include "Tomos/util/logger/TLogger.hh"
#include "Tomos/util/math/TDirShadow.hh"
#include "Tomos/util/math/TPointShadow.hh"
#include "Tomos/util/math/TProjection.hh"
#include "Tomos/util/memory/TArenaAllocator.hh"
#include "Tomos/util/memory/TFrameAllocator.hh"

namespace Tomos
{
    void TLightSystem::componentCreated( TSceneNode& p_node, TComponent& p_component )
    {
        auto& lc        = dynamic_cast<TLightComponent&>( p_component );
        m_lights[ &lc ] = &p_node;
    }

    void TLightSystem::componentDestroyed( TSceneNode& p_node, TComponent& p_component ) { m_lights.erase( &dynamic_cast<TLightComponent&>( p_component ) ); }

    void TLightSystem::populate( TFrameState& p_state, const TPopulateCtx&  )
    {
        bool truncatedLights  = false;
        bool truncatedShadows = false;

        using TLightEntry = std::pair<TLightComponent*, TSceneNode*>;
        TArena&                   arena = TFrameAllocator::get().arena();
        TArenaVector<TLightEntry> ordered{ TArenaAllocator<TLightEntry>( arena ) };
        ordered.reserve( m_lights.size() );
        for ( const auto& entry : m_lights ) ordered.push_back( entry );
        std::sort( ordered.begin(), ordered.end(), []( const TLightEntry& p_a, const TLightEntry& p_b ) { return p_a.second->m_id < p_b.second->m_id; } );

        const float shadowFar = dirShadowFar( p_state.m_far );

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
            data.m_position     = glm::vec3( world[ 3 ] );
            data.m_color        = lc->m_color;
            data.m_intensity    = lc->m_intensity;
            data.m_maxRange     = lc->m_maxRange;
            data.m_innerCone    = glm::cos( lc->m_innerCone );
            data.m_outerCone    = glm::cos( lc->m_outerCone );
            data.m_shadowMap    = -1;
            data.m_cascadeCount = 0;

            switch ( lc->m_type )
            {
                case TLightType::Point:
                    data.m_type      = 0;
                    data.m_direction = glm::vec3( 0.0f, -1.0f, 0.0f );
                    break;

                case TLightType::Directional:
                    data.m_type      = 1;
                    data.m_direction = glm::normalize( glm::vec3( world * glm::vec4( 0.0f, 0.0f, -1.0f, 0.0f ) ) );
                    break;

                case TLightType::Spot:
                    data.m_type      = 2;
                    data.m_direction = glm::normalize( glm::vec3( world * glm::vec4( 0.0f, 0.0f, -1.0f, 0.0f ) ) );
                    break;

                case TLightType::Ambient:
                    break;
            }

            if ( lc->m_castShadow )
            {
                uint32_t slotsNeeded = 1u;
                if ( lc->m_type == TLightType::Point )
                    slotsNeeded = g_kPointShadowFaces;
                else if ( lc->m_type == TLightType::Directional )
                    slotsNeeded = g_kDirShadowCascades;

                if ( p_state.m_shadowSlotsUsed + slotsNeeded <= g_kMaxShadowMaps )
                {
                    data.m_shadowMap = static_cast<int32_t>( p_state.m_shadowSlotsUsed );
                    p_state.m_shadowSlotsUsed += slotsNeeded;

                    if ( lc->m_type == TLightType::Point )
                    {
                        data.m_shadowTexelSlope = 2.0f * g_kPointShadowTanHalf / static_cast<float>( g_kShadowMapSize );
                    }
                    else if ( lc->m_type == TLightType::Directional )
                    {
                        std::array<float, g_kDirShadowCascades> splits{};
                        dirShadowComputeSplits( p_state.m_near, shadowFar, splits );

                        data.m_cascadeCount    = static_cast<int32_t>( g_kDirShadowCascades );
                        data.m_cascadeSplits   = glm::vec4( splits[ 0 ], splits[ 1 ], splits[ 2 ], splits[ 3 ] );
                        data.m_shadowFadeStart = shadowFar * ( 1.0f - g_kDirShadowFadeFraction );

                        const glm::mat4 lightView   = dirShadowLightView( data.m_direction );
                        float           cascadeNear = p_state.m_near;
                        for ( uint32_t i = 0; i < g_kDirShadowCascades; ++i )
                        {
                            const TDirShadowSphere  sphere  = dirShadowSliceSphere( p_state.m_viewInv, p_state.m_proj, cascadeNear, splits[ i ] );
                            const TDirShadowCascade cascade = dirShadowCascade( lightView, sphere );
                            const auto              slot    = static_cast<glm::length_t>( i );
                            data.m_cascadeVP[ i ]           = cascade.m_viewProj;
                            data.m_cascadeTexel[ slot ]     = cascade.m_texel;
                            cascadeNear                     = splits[ i ];
                        }
                    }
                    else if ( lc->m_type == TLightType::Spot )
                    {
                        const glm::vec3 up        = glm::abs( data.m_direction.y ) > 0.99f ? glm::vec3( 0.0f, 0.0f, 1.0f ) : glm::vec3( 0.0f, 1.0f, 0.0f );
                        const glm::mat4 lightView = glm::lookAt( data.m_position, data.m_position + data.m_direction, up );

                        const float     farZ      = glm::max( lc->m_maxRange, 1.0f );
                        const float     nearZ     = glm::clamp( farZ / 200.0f, 0.1f, 5.0f );
                        const glm::mat4 lightProj = perspectiveVk( 2.0f * lc->m_outerCone, 1.0f, nearZ, farZ );

                        data.m_cascadeCount     = 1;
                        data.m_cascadeVP[ 0 ]   = lightProj * lightView;
                        data.m_shadowTexelSlope = 2.0f * std::tan( lc->m_outerCone ) / static_cast<float>( g_kShadowMapSize );
                    }
                }
                else
                {
                    truncatedShadows = true;
                }
            }

            p_state.m_lights.push_back( data );
        }

        if ( truncatedLights ) TLOG_WARN_ONCE() << "[TLightSystem] Light cap reached (" << g_kMaxLights << ") - dropping remaining lights";
        if ( truncatedShadows ) TLOG_WARN_ONCE() << "[TLightSystem] Shadow map slots full (" << g_kMaxShadowMaps << ") - extra casters have no shadow";
    }
}
