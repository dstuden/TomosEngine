#pragma once

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

namespace Tomos
{
    inline glm::mat4 flipClipY( glm::mat4 p_m )
    {
        for ( int c = 0; c < 4; ++c ) p_m[ c ][ 1 ] = -p_m[ c ][ 1 ];
        return p_m;
    }

    inline glm::mat4 perspectiveVk( float p_fovyRadians, float p_aspect, float p_near, float p_far )
    {
        return flipClipY( glm::perspective( p_fovyRadians, p_aspect, p_near, p_far ) );
    }

    inline glm::mat4 orthoVk( float p_left, float p_right, float p_bottom, float p_top, float p_near, float p_far )
    {
        return flipClipY( glm::ortho( p_left, p_right, p_bottom, p_top, p_near, p_far ) );
    }
}
