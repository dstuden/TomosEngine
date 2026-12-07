#version 450

// Sprite / billboard pass without vertex buffers: gl_VertexIndex picks the quad corner,
// gl_InstanceIndex the sprite in the SSBO.

layout( set = 0, binding = 0 ) uniform SceneUBO
{
#include "common/scene_ubo.glsl"
} scene;

#include "common/quad.glsl"

const uint k_billboardSpherical   = 0u;
const uint k_billboardCylindrical = 1u;
const uint k_billboardMask        = 3u;
const uint k_spriteLit            = 4u;

struct Sprite
{
    vec3  position;
    float rotation;
    vec2  size;
    vec2  partOffset;
    vec2  uvMin;
    vec2  uvMax;
    vec4  color;
    uint  flags;
    float alphaCutoff;
    uint  textureIndex;
    float layerBias;
};

layout( set = 0, binding = 7 ) readonly buffer SpriteSSBO
{
    Sprite sprites[];
};

layout( location = 0 ) out vec2 vUV;
layout( location = 1 ) out vec4 vColor;
layout( location = 2 ) flat out float vAlphaCutoff;
layout( location = 3 ) flat out uint  vTex;
layout( location = 4 ) out vec3 vWorldPos;
layout( location = 5 ) out float vViewZ;
layout( location = 6 ) flat out vec3 vNormal;
layout( location = 7 ) flat out uint vLit;

void main()
{
    const Sprite spr = sprites[ gl_InstanceIndex ];

    const float c      = cos( spr.rotation );
    const float s      = sin( spr.rotation );
    const vec2  k      = k_corners[ gl_VertexIndex ];
    const vec2  q      = k * spr.size;
    const vec2  corner = vec2( q.x * c - q.y * s, q.x * s + q.y * c ) + spr.partOffset;

    vec3       right = vec3( 1.0, 0.0, 0.0 );
    vec3       up    = vec3( 0.0, 1.0, 0.0 );
    const uint mode  = spr.flags & k_billboardMask;
    if ( mode == k_billboardSpherical )
    {
        right = normalize( vec3( scene.viewInv[ 0 ] ) );
        up    = normalize( vec3( scene.viewInv[ 1 ] ) );
    }
    else if ( mode == k_billboardCylindrical )
    {
        right = normalize( vec3( scene.viewInv[ 0 ].x, 0.0, scene.viewInv[ 0 ].z ) );
    }

    const vec3 worldPos = spr.position + corner.x * right + corner.y * up + normalize( vec3( scene.viewInv[ 2 ] ) ) * spr.layerBias;
    const vec2 t        = k + 0.5;

    vUV          = mix( spr.uvMin, spr.uvMax, vec2( t.x, 1.0 - t.y ) );
    vColor       = spr.color;
    vAlphaCutoff = spr.alphaCutoff;
    vTex         = spr.textureIndex;
    vWorldPos    = worldPos;
    vViewZ       = -( scene.view * vec4( worldPos, 1.0 ) ).z;
    vNormal      = cross( right, up );
    vLit         = spr.flags & k_spriteLit;

    gl_Position = scene.viewProj * vec4( worldPos, 1.0 );
}
