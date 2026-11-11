#version 450

// Sprite / billboard pass without vertex buffers: gl_VertexIndex picks the quad corner,
// gl_InstanceIndex the sprite in the SSBO.

layout( set = 0, binding = 0 ) uniform SceneUBO
{
#include "common/scene_ubo.glsl"
} scene;

#include "common/quad.glsl"
#include "common/sprite.glsl"

layout( set = 2, binding = 1 ) readonly buffer SpriteSSBO
{
    Sprite sprites[];
};

layout( location = 0 ) out vec2 vUV;
layout( location = 1 ) out vec4 vColor;
layout( location = 2 ) flat out float vAlphaCutoff;
layout( location = 3 ) flat out uint  vTex;
layout( location = 4 ) out vec3 vWorldPos;
layout( location = 5 ) out float vViewZ;
layout( location = 6 ) flat out float vEmissive;

void main()
{
    const Sprite spr    = sprites[ gl_InstanceIndex ];
    const vec2   corner = spriteCorner( spr, gl_VertexIndex );

    vec3 right;
    vec3 up;
    spriteBasis( spr, scene.viewInv, right, up );

    // layerBias pushes rig parts toward the camera
    const vec3 worldPos = spr.position + corner.x * right + corner.y * up + normalize( vec3( scene.viewInv[ 2 ] ) ) * spr.layerBias;

    vUV          = spriteUV( spr, gl_VertexIndex );
    vColor       = spr.color;
    vAlphaCutoff = spr.alphaCutoff;
    vTex         = spr.textureIndex;
    vWorldPos    = worldPos;
    vViewZ       = -( scene.view * vec4( worldPos, 1.0 ) ).z;
    vEmissive    = spr.emissive;

    gl_Position = scene.viewProj * vec4( worldPos, 1.0 );
}
