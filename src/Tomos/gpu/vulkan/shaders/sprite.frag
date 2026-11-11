#version 450
#extension GL_EXT_nonuniform_qualifier : require

// Cutout (alpha-to-coverage) and blend sprites. Lit by ambient + clustered lights;
// no shadow maps (sprites would self-shadow through their own casters).

layout( constant_id = 0 ) const int kAlphaToCoverage = 0;

#include "common/lighting.glsl"

// bindless textures
layout( set = 1, binding = 0 ) uniform sampler2D tTextures[];

layout( location = 0 ) in vec2  vUV;
layout( location = 1 ) in vec4  vColor;
layout( location = 2 ) flat in float vAlphaCutoff;
layout( location = 3 ) flat in uint  vTex;
layout( location = 4 ) in vec3  vWorldPos;
layout( location = 5 ) in float vViewZ;
layout( location = 6 ) flat in float vEmissive;

layout( location = 0 ) out vec4 outColor;

const float k_normalLift   = 0.6;   // tilts the fake normal up so overhead light reaches the art
const float k_directional = 0.35;  // 0 = omnidirectional, 1 = half-lambert

vec3 shadeSprite( vec3 p_albedo )
{
    const vec3 back = vec3( scene.viewInv[ 2 ] );  // toward the camera
    const vec3 n    = normalize( normalize( vec3( back.x, 0.0, back.z ) + vec3( 1e-4, 0.0, 0.0 ) ) + vec3( 0.0, k_normalLift, 0.0 ) );

    uvec3           coord;
    const LightCell cell  = clusterAt( gl_FragCoord.xy, vViewZ, coord );
    vec3            light = scene.ambient.rgb;

    for ( uint i = 0u; i < cell.count; ++i )
    {
        const Light l = lights[ indices[ cell.offset + i ] ];
        vec3        dir;
        float       atten;
        if ( !lightIncidence( l, vWorldPos, dir, atten ) ) continue;

        const float wrap   = dot( n, dir ) * 0.5 + 0.5;  // half-lambert
        const float facing = mix( 1.0, wrap * wrap, k_directional );
        light += l.color * l.intensity * ( facing / PI ) * atten;
    }

    return applyDebugView( p_albedo * light, cell, coord );
}

void main()
{
    vec4 texel = texture( tTextures[ nonuniformEXT( vTex ) ], vUV ) * vColor;

    if ( kAlphaToCoverage != 0 )
    {
        const float cov = ( texel.a - vAlphaCutoff ) / max( fwidth( texel.a ), 1e-4 ) + 0.5;
        if ( cov <= 0.0 ) discard;
        texel.a = clamp( cov, 0.0, 1.0 );
    }
    else if ( texel.a < vAlphaCutoff )
        discard;

    outColor = vec4( mix( shadeSprite( texel.rgb ), texel.rgb, vEmissive ), texel.a );
}
