#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <limits>

#include "Tomos/gpu/TRenderLimits.hh"
#include "Tomos/util/math/TProjection.hh"

namespace Tomos
{
    // Directional CSM in consecutive shadow-map layers; cascades follow the camera frustum.
    inline constexpr uint32_t g_kDirShadowCascades = 4;
    // View depth covered by the cascades (they follow the camera).
    inline constexpr float g_kDirShadowMaxDistance = 280.0f;

    // Far end of the directional shadow range for a camera with far plane p_cameraFar.
    inline float dirShadowFar( float p_cameraFar ) { return std::min( p_cameraFar, g_kDirShadowMaxDistance ); }

    // Can an off-screen caster (sphere p_center/p_radius, shadow reach p_extraReach) still
    // shade the shadow range?
    inline bool withinShadowReach( const glm::vec3& p_cameraPos, const glm::vec3& p_center, float p_radius, float p_extraReach, float p_cameraFar )
    {
        const float     reach = dirShadowFar( p_cameraFar ) + p_radius + p_extraReach;
        const glm::vec3 d     = p_center - p_cameraPos;
        return glm::dot( d, d ) <= reach * reach;
    }
    inline constexpr float g_kDirShadowSplitLambda = 0.75f;

    // Practical / logarithmic mix. outSplits[i] = positive view-space far of cascade i.
    inline void dirShadowComputeSplits( float p_near, float p_far, std::array<float, g_kDirShadowCascades>& p_outSplits )
    {
        const float nearZ = glm::max( p_near, 1e-3f );
        const float farZ  = glm::max( p_far, nearZ + 1e-3f );

        for ( uint32_t i = 0; i < g_kDirShadowCascades; ++i )
        {
            const float p    = static_cast<float>( i + 1 ) / static_cast<float>( g_kDirShadowCascades );
            const float log  = nearZ * std::pow( farZ / nearZ, p );
            const float uni  = nearZ + ( farZ - nearZ ) * p;
            p_outSplits[ i ] = glm::mix( uni, log, g_kDirShadowSplitLambda );
        }
    }

    // Frustum slice corners in world space; p_nearDist/p_farDist are positive view distances.
    inline void dirShadowFrustumSliceCorners( const glm::mat4& p_viewInv, const glm::mat4& p_proj, float p_nearDist, float p_farDist,
                                              std::array<glm::vec3, 8>& p_outCorners )
    {
        const float invX = 1.0f / p_proj[ 0 ][ 0 ];
        const float invY = 1.0f / glm::abs( p_proj[ 1 ][ 1 ] );

        auto corner = [ & ]( float p_nx, float p_ny, float p_dist ) -> glm::vec3
        {
            const glm::vec3 viewPos( p_nx * p_dist * invX, p_ny * p_dist * invY, -p_dist );
            return glm::vec3( p_viewInv * glm::vec4( viewPos, 1.0f ) );
        };

        p_outCorners[ 0 ] = corner( -1.0f, -1.0f, p_nearDist );
        p_outCorners[ 1 ] = corner( 1.0f, -1.0f, p_nearDist );
        p_outCorners[ 2 ] = corner( 1.0f, 1.0f, p_nearDist );
        p_outCorners[ 3 ] = corner( -1.0f, 1.0f, p_nearDist );
        p_outCorners[ 4 ] = corner( -1.0f, -1.0f, p_farDist );
        p_outCorners[ 5 ] = corner( 1.0f, -1.0f, p_farDist );
        p_outCorners[ 6 ] = corner( 1.0f, 1.0f, p_farDist );
        p_outCorners[ 7 ] = corner( -1.0f, 1.0f, p_farDist );
    }

    // Frustum-fitted ortho with the light eye pulled behind the slice center.
    inline glm::mat4 dirShadowCascadeVP( const glm::vec3& p_lightDir, const glm::mat4& p_viewInv, const glm::mat4& p_proj, float p_cascadeNear,
                                         float p_cascadeFar, uint32_t p_mapSize = g_kShadowMapSize )
    {
        std::array<glm::vec3, 8> corners{};
        dirShadowFrustumSliceCorners( p_viewInv, p_proj, p_cascadeNear, p_cascadeFar, corners );

        const glm::vec3 dir = glm::normalize( p_lightDir );
        const glm::vec3 up  = glm::abs( dir.y ) > 0.99f ? glm::vec3( 0.0f, 0.0f, 1.0f ) : glm::vec3( 0.0f, 1.0f, 0.0f );

        glm::vec3 center( 0.0f );
        for ( const glm::vec3& c : corners ) center += c;
        center *= ( 1.0f / 8.0f );

        float radius = 0.0f;
        for ( const glm::vec3& c : corners ) radius = glm::max( radius, glm::length( c - center ) );
        radius = std::ceil( radius * 16.0f ) / 16.0f;

        const float     shallow   = 1.0f / glm::max( glm::abs( dir.y ), 0.18f );
        const float     pullBack  = radius * shallow + 50.0f * shallow;
        const glm::vec3 eye       = center - dir * pullBack;
        const glm::mat4 lightView = glm::lookAt( eye, center, up );

        glm::vec3 minB( std::numeric_limits<float>::max() );
        glm::vec3 maxB( std::numeric_limits<float>::lowest() );
        for ( const glm::vec3& c : corners )
        {
            const glm::vec3 p = glm::vec3( lightView * glm::vec4( c, 1.0f ) );
            minB              = glm::min( minB, p );
            maxB              = glm::max( maxB, p );
        }

        const float zPad = ( maxB.z - minB.z ) * 0.5f * shallow + 40.0f * shallow;
        maxB.z += zPad;

        const float mapSizeF   = static_cast<float>( glm::max( p_mapSize, 1u ) );
        const float halfExtent = glm::max( glm::max( maxB.x - minB.x, maxB.y - minB.y ) * 0.5f, radius );
        {
            glm::vec3   lsCenter = 0.5f * ( minB + maxB );
            const float texel    = ( halfExtent * 2.0f ) / mapSizeF;
            if ( texel > 1e-6f )
            {
                lsCenter.x = std::floor( lsCenter.x / texel ) * texel;
                lsCenter.y = std::floor( lsCenter.y / texel ) * texel;
            }
            minB.x = lsCenter.x - halfExtent;
            maxB.x = lsCenter.x + halfExtent;
            minB.y = lsCenter.y - halfExtent;
            maxB.y = lsCenter.y + halfExtent;
        }

        const float nearZ = glm::max( -maxB.z, 0.05f );
        const float farZ  = glm::max( -minB.z, nearZ + 0.1f );

        const glm::mat4 lightProj = orthoVk( minB.x, maxB.x, minB.y, maxB.y, nearZ, farZ );
        return lightProj * lightView;
    }
}  // namespace Tomos
