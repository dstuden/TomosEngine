// Shared clustered forward shading for mesh techniques (forward.frag, ground.frag).
// Declares material bindings, inputs 0-3 and outColor; the includer adds location 4.

#include "common/lighting.glsl"

// Must stay in sync with Tomos::TMaterialUBO (TVkMaterial.hh), std140.
layout( set = 1, binding = 0 ) uniform MaterialUBO
{
    vec4  baseFactor;
    vec3  emissionFactor;
    float metalFactor;
    float roughFactor;
    float normalScale;
    float alphaCutoff;
    uint  ignoreAlpha;
    uint  hasNormalMap;
    uint  _pad0;
    uint  _pad1;
} material;

layout( set = 1, binding = 1 ) uniform sampler2D tBase;
layout( set = 1, binding = 2 ) uniform sampler2D tMetRgh;
layout( set = 1, binding = 3 ) uniform sampler2D tEmission;
layout( set = 1, binding = 4 ) uniform sampler2D tNormal;

layout( location = 0 ) in vec2 vUV;
layout( location = 1 ) in vec3 vWorldPos;
layout( location = 2 ) in vec3 vNormal;
layout( location = 3 ) in float vViewZ;

layout( location = 0 ) out vec4 outColor;

// Ambient + emission + every light in this fragment's cluster, plus the debug views.
vec3 shadeSurface( vec3 p_albedo, float p_metal, float p_rough, vec3 p_n, vec3 p_emission )
{
    const vec3 v = normalize( scene.cameraPosNear.xyz - vWorldPos );

    // Face the camera so single-sided geometry lights correctly with cull off.
    const vec3 n = dot( p_n, v ) < 0.0 ? -p_n : p_n;

    uvec3           coord;
    const LightCell cell  = clusterAt( gl_FragCoord.xy, vViewZ, coord );
    vec3            color = p_albedo * scene.ambient.rgb + p_emission;

    for ( uint i = 0u; i < cell.count; ++i )
        color += shadeLight( lights[ indices[ cell.offset + i ] ], n, v, p_albedo, p_metal, p_rough, vWorldPos, vViewZ );

    return applyDebugView( color, cell, coord );
}
