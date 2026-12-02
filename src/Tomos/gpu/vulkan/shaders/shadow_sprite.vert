#version 450

layout( push_constant ) uniform Push
{
    mat4 lightVP;
    vec4 light;
} pc;

layout( set = 0, binding = 0 ) uniform SceneUBO
{
#include "common/scene_ubo.glsl"
} scene;

#include "common/quad.glsl"
#include "common/sprite.glsl"

layout( set = 0, binding = 1 ) readonly buffer SpriteSSBO
{
    Sprite sprites[];
};

layout( location = 0 ) out vec2 vUV;
layout( location = 1 ) out float vAlpha;
layout( location = 2 ) flat out float vAlphaCutoff;
layout( location = 3 ) flat out uint  vTex;

const float k_maxSunShadowLength = 10.0;

void main()
{
    const Sprite spr = sprites[ gl_InstanceIndex ];
    if ( spr.shadowMode == k_shadowNone )
    {
        gl_Position = vec4( 0.0 );
        return;
    }

    const bool directional = pc.light.w < 0.5;
    const vec3 toLight     = directional ? -pc.light.xyz : pc.light.xyz - spr.position;

    vec3  right;
    vec3  up;
    float heightScale = 1.0;
    if ( spr.shadowMode == k_shadowUpright )
    {
        const vec3 side = cross( vec3( 0.0, 1.0, 0.0 ), toLight );
        right           = dot( side, side ) > 1e-8 ? normalize( side ) : vec3( 1.0, 0.0, 0.0 );
        up              = vec3( 0.0, 1.0, 0.0 );

        if ( directional )
        {
            const float tanElevation = toLight.y / max( length( toLight.xz ), 1e-4 );
            heightScale              = min( max( 1.0, spr.sunShadowMinLength * tanElevation ), k_maxSunShadowLength * tanElevation );
            if ( heightScale <= 0.0 )
            {
                gl_Position = vec4( 0.0 );
                return;
            }
        }
    }
    else
    {
        spriteBasis( spr, scene.viewInv, right, up );
    }

    const vec2 corner = spriteCorner( spr, gl_VertexIndex );
    vUV               = spriteUV( spr, gl_VertexIndex );
    vAlpha            = spr.color.a;
    vAlphaCutoff      = spr.shadowAlphaCutoff;
    vTex              = spr.textureIndex;
    gl_Position       = pc.lightVP * vec4( spr.position + corner.x * right + corner.y * heightScale * up, 1.0 );
}
