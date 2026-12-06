#version 450
#extension GL_EXT_nonuniform_qualifier : require

layout( constant_id = 0 ) const bool kAlphaToCoverage = false;
layout( constant_id = 1 ) const bool kBlend           = false;

#include "common/lighting.glsl"

layout( set = 2, binding = 0 ) uniform sampler2D tTextures[];

layout( location = 0 ) in vec2  vUV;
layout( location = 1 ) in vec4  vColor;
layout( location = 2 ) flat in float vAlphaCutoff;
layout( location = 3 ) flat in uint  vTex;
layout( location = 4 ) in vec3  vWorldPos;
layout( location = 5 ) in float vViewZ;
layout( location = 6 ) flat in vec3 vNormal;
layout( location = 7 ) flat in uint vLit;

layout( location = 0 ) out vec4 outColor;

const float k_blendDiscard = 1.0 / 255.0;
const float k_spriteRough  = 1.0;

void main()
{
    vec4 texel = texture( tTextures[ nonuniformEXT( vTex ) ], vUV ) * vColor;

    if ( kBlend )
    {
        if ( texel.a < k_blendDiscard ) discard;
    }
    else if ( kAlphaToCoverage )
    {
        const float cov = ( texel.a - vAlphaCutoff ) / max( fwidth( texel.a ), 1e-4 ) + 0.5;
        if ( cov <= 0.0 ) discard;
        texel.a = clamp( cov, 0.0, 1.0 );
    }
    else if ( texel.a < vAlphaCutoff )
        discard;

    const vec3 color = vLit != 0u ? shadeSurface( texel.rgb, 0.0, k_spriteRough, vNormal, vec3( 0.0 ), vWorldPos, vViewZ ) : texel.rgb;
    outColor         = vec4( color, texel.a );
}
