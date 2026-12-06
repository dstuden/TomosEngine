#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include "Tomos/gpu/TRenderLimits.hh"
#include "Tomos/util/math/TProjection.hh"

namespace Tomos
{
    inline constexpr uint32_t g_kDirShadowCascades = 4;
    static_assert( g_kDirShadowCascades <= g_kMaxShadowLayersPerLight );
    inline constexpr float g_kDirShadowMaxDistance = 280.0f;
    inline constexpr float g_kDirShadowFadeFraction = 0.15f;
    inline constexpr float g_kDirShadowCasterReach  = 200.0f;
    inline constexpr float g_kDirShadowSplitLambda  = 0.8f;

    inline float dirShadowFar( float p_cameraFar ) { return std::min( p_cameraFar, g_kDirShadowMaxDistance ); }

    inline bool withinShadowReach( const glm::vec3& p_cameraPos, const glm::vec3& p_center, float p_radius, float p_cameraFar )
    {
        const float     reach = dirShadowFar( p_cameraFar ) + p_radius;
        const glm::vec3 d     = p_center - p_cameraPos;
        return glm::dot( d, d ) <= reach * reach;
    }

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

    struct TDirShadowSphere
    {
        glm::vec3 m_center{};
        float     m_radius = 0.0f;
    };

    inline TDirShadowSphere dirShadowSliceSphere( const glm::mat4& p_viewInv, const glm::mat4& p_proj, float p_near, float p_far )
    {
        const float tanX = 1.0f / p_proj[ 0 ][ 0 ];
        const float tanY = 1.0f / glm::abs( p_proj[ 1 ][ 1 ] );
        const float k2   = tanX * tanX + tanY * tanY;

        float z = 0.5f * ( p_near + p_far ) * ( 1.0f + k2 );
        float r = 0.0f;
        if ( z >= p_far )
        {
            z = p_far;
            r = p_far * std::sqrt( k2 );
        }
        else
        {
            r = std::sqrt( ( p_far - z ) * ( p_far - z ) + p_far * p_far * k2 );
        }

        r = std::ceil( r * 16.0f ) / 16.0f;
        return { glm::vec3( p_viewInv * glm::vec4( 0.0f, 0.0f, -z, 1.0f ) ), r };
    }

    inline glm::mat4 dirShadowLightView( const glm::vec3& p_lightDir )
    {
        const glm::vec3 dir = glm::normalize( p_lightDir );
        const glm::vec3 up  = glm::abs( dir.y ) > 0.99f ? glm::vec3( 0.0f, 0.0f, 1.0f ) : glm::vec3( 0.0f, 1.0f, 0.0f );
        return glm::lookAt( glm::vec3( 0.0f ), dir, up );
    }

    struct TDirShadowCascade
    {
        glm::mat4 m_viewProj{ 1.0f };
        float     m_texel = 0.0f;
    };

    inline TDirShadowCascade dirShadowCascade( const glm::mat4& p_lightView, const TDirShadowSphere& p_sphere, uint32_t p_mapSize = g_kShadowMapSize )
    {
        const float r     = p_sphere.m_radius;
        const float texel = 2.0f * r / static_cast<float>( glm::max( p_mapSize, 1u ) );

        glm::vec3 c = glm::vec3( p_lightView * glm::vec4( p_sphere.m_center, 1.0f ) );
        c.x         = std::floor( c.x / texel ) * texel;
        c.y         = std::floor( c.y / texel ) * texel;

        const float nearZ = -c.z - r - g_kDirShadowCasterReach;
        const float farZ  = -c.z + r;

        const glm::mat4 proj = orthoVk( c.x - r, c.x + r, c.y - r, c.y + r, nearZ, farZ );
        return { proj * p_lightView, texel };
    }
}
