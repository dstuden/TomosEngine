#pragma once

#include <algorithm>
#include <cmath>
#include <glm/glm.hpp>
#include <limits>
#include <optional>
#include <utility>

namespace Tomos
{
    struct TRay
    {
        glm::vec3 m_origin{ 0.0f };
        glm::vec3 m_dir{ 0.0f, 0.0f, -1.0f };

        [[nodiscard]] glm::vec3 at( float p_t ) const { return m_origin + m_dir * p_t; }
    };

    [[nodiscard]] inline TRay screenToWorldRay( const glm::mat4& p_viewProjInv, glm::vec2 p_ndc )
    {
        const glm::vec4 nearH = p_viewProjInv * glm::vec4( p_ndc, 0.0f, 1.0f );
        const glm::vec4 farH  = p_viewProjInv * glm::vec4( p_ndc, 1.0f, 1.0f );
        const glm::vec3 nearP = glm::vec3( nearH ) / nearH.w;
        const glm::vec3 farP  = glm::vec3( farH ) / farH.w;
        return { nearP, glm::normalize( farP - nearP ) };
    }

    [[nodiscard]] inline std::optional<glm::vec2> rayAabb( const TRay& p_ray, glm::vec3 p_min, glm::vec3 p_max )
    {
        float t0 = -std::numeric_limits<float>::infinity();
        float t1 = std::numeric_limits<float>::infinity();
        for ( int axis = 0; axis < 3; ++axis )
        {
            const float o = p_ray.m_origin[ axis ];
            const float d = p_ray.m_dir[ axis ];
            if ( std::abs( d ) < 1e-6f )
            {
                if ( o < p_min[ axis ] || o > p_max[ axis ] ) return std::nullopt;
                continue;
            }
            float ta = ( p_min[ axis ] - o ) / d;
            float tb = ( p_max[ axis ] - o ) / d;
            if ( ta > tb ) std::swap( ta, tb );
            t0 = std::max( t0, ta );
            t1 = std::min( t1, tb );
            if ( t0 > t1 ) return std::nullopt;
        }
        if ( t1 < 0.0f ) return std::nullopt;
        return glm::vec2( t0, t1 );
    }

    [[nodiscard]] inline std::optional<glm::vec3> worldToNdc( const glm::mat4& p_viewProj, const glm::vec3& p_world )
    {
        const glm::vec4 clip = p_viewProj * glm::vec4( p_world, 1.0f );
        if ( clip.w <= 1e-5f ) return std::nullopt;
        return glm::vec3( clip ) / clip.w;
    }
}  // namespace Tomos
