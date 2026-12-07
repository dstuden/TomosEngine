#version 450

// Screen-space UI quads. Pixel coords, top-left origin, Y down.

#include "common/color.glsl"

layout( push_constant ) uniform Push
{
    vec2 screenSize;
} pc;

layout( location = 0 ) in vec2 inPos;
layout( location = 1 ) in vec2 inUV;
layout( location = 2 ) in vec4 inColor;
layout( location = 3 ) in uint inTex;

layout( location = 0 ) out vec2 vUV;
layout( location = 1 ) out vec4 vColor;
layout( location = 2 ) flat out uint vTex;

void main()
{
    const vec2 ndc = vec2( inPos.x / pc.screenSize.x * 2.0 - 1.0,
                           inPos.y / pc.screenSize.y * 2.0 - 1.0 );
    gl_Position = vec4( ndc, 0.0, 1.0 );
    vUV         = inUV;
    vColor      = vec4( srgbToLinear( inColor.rgb ), inColor.a );
    vTex        = inTex;
}
