#pragma once

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

namespace Tomos
{
    struct TTRS
    {
        glm::vec3 m_translation{ 0.0f };
        glm::quat m_rotation{ 1.0f, 0.0f, 0.0f, 0.0f };
        glm::vec3 m_scale{ 1.0f };
    };

    // Translation, scale-stripped rotation and per-axis scale of an affine matrix (no shear).
    [[nodiscard]] inline TTRS decomposeTRS( const glm::mat4& p_m )
    {
        constexpr float kEps = 1e-6f;

        TTRS      out{ .m_translation = glm::vec3( p_m[ 3 ] ) };
        glm::vec3 axes[ 3 ] = { glm::vec3( p_m[ 0 ] ), glm::vec3( p_m[ 1 ] ), glm::vec3( p_m[ 2 ] ) };
        for ( int i = 0; i < 3; ++i )
        {
            out.m_scale[ i ] = glm::length( axes[ i ] );
            if ( out.m_scale[ i ] > kEps ) axes[ i ] /= out.m_scale[ i ];
        }
        out.m_rotation = glm::normalize( glm::quat_cast( glm::mat3( axes[ 0 ], axes[ 1 ], axes[ 2 ] ) ) );
        return out;
    }
}  // namespace Tomos
