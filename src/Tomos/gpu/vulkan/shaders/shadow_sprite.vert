#version 450

// Sprite shadow casters (depth-only), per TSpriteShadowMode. Upright cards turn to the
// light and stretch by 1/cos(elevation) so they stay upright. Vertices 0-5 are the card,
// 6-11 the contact disc; anything not cast emits a degenerate triangle.

layout( push_constant ) uniform Push
{
    mat4 lightVP;
    vec4 light;  // w = 0: xyz = travel direction (directional); w = 1: xyz = position (point / spot)
} pc;

layout( set = 0, binding = 0 ) uniform SceneUBO
{
#include "common/scene_ubo.glsl"
} scene;

#include "common/quad.glsl"
#include "common/sprite.glsl"

// Same per-frame sprite SSBO as sprite.vert.
layout( set = 0, binding = 1 ) readonly buffer SpriteSSBO
{
    Sprite sprites[];
};

layout( location = 0 ) out vec2 vUV;
layout( location = 1 ) out float vAlpha;
layout( location = 2 ) flat out float vAlphaCutoff;
layout( location = 3 ) flat out float vBlob;  // 1 = contact disc, 0 = sprite card
layout( location = 4 ) flat out uint  vTex;

// Sun kept off the horizon/zenith so shadows stay bounded; must match g_kMaxShadowStretch.
const float kMinSunSin = 0.1;
const float kMinSunCos = 0.15;

const float kContactDist = 0.8;

const float kMaxPointShadowLen = 2.0;
const float kMinPointLightH    = 0.05;

void emit( vec3 p_worldPos )
{
    gl_Position = pc.lightVP * vec4( p_worldPos, 1.0 );
}

void main()
{
    const Sprite spr    = sprites[ gl_InstanceIndex ];
    const bool   blob   = gl_VertexIndex >= 6;
    const int    vertex = blob ? gl_VertexIndex - 6 : gl_VertexIndex;

    const bool upright  = spr.shadowMode == k_shadowUpright;
    const bool contact  = spr.shadowMode == k_shadowContact;
    const bool castCard = upright || spr.shadowMode == k_shadowAsRendered;
    const bool castDisc = ( upright || contact ) && spr.shadowContactRadius > 0.0 && pc.light.w < 0.5;
    if ( blob ? !castDisc : !castCard )
    {
        gl_Position = vec4( 0.0 );  // degenerate: not cast
        return;
    }

    vBlob        = blob ? 1.0 : 0.0;
    vUV          = blob ? k_corners[ vertex ] + 0.5 : spriteUV( spr, vertex );
    vAlpha       = spr.color.a;
    vAlphaCutoff = spr.shadowAlphaCutoff;
    vTex         = spr.textureIndex;

    if ( spr.shadowMode == k_shadowAsRendered )
    {
        vec3 right;
        vec3 up;
        spriteBasis( spr, scene.viewInv, right, up );
        const vec2 corner = spriteCorner( spr, vertex );
        emit( spr.position + corner.x * right + corner.y * up );
        return;
    }

    // Upright / Contact: unit vector toward the light, kept off the horizon.
    vec3 toLight = normalize( pc.light.w > 0.5 ? pc.light.xyz - spr.position : -pc.light.xyz );
    toLight.y    = max( toLight.y, kMinSunSin );
    toLight      = normalize( toLight );

    // horizontal axis across the light
    const vec3 side  = cross( vec3( 0.0, 1.0, 0.0 ), toLight );
    const vec3 right = dot( side, side ) > 1e-6 ? normalize( side ) : vec3( 1.0, 0.0, 0.0 );

    // Base of the quad: the node position shifted by the pivot (partOffset), minus half the height.
    const float bottom = spr.partOffset.y - 0.5 * spr.size.y;
    const vec3  base   = spr.position + vec3( 0.0, bottom, 0.0 );

    if ( blob )
    {
        const float r       = spr.shadowContactRadius * spr.size.x;
        const vec2  k       = k_corners[ vertex ];  // +/-0.5
        const vec3  forward = cross( right, vec3( 0.0, 1.0, 0.0 ) );
        emit( base + toLight * kContactDist + ( k.x * 2.0 * r ) * right + ( k.y * 2.0 * r ) * forward );
        return;
    }

    float heightScale;
    if ( pc.light.w > 0.5 )
    {
        const float lightH = pc.light.y - base.y;
        if ( lightH < kMinPointLightH )
        {
            gl_Position = vec4( 0.0 );
            return;
        }
        const float h       = spr.size.y;
        const float d       = length( pc.light.xz - base.xz );
        const float maxLen  = kMaxPointShadowLen * h;
        const float trueLen = h < lightH ? h * d / ( lightH - h ) : maxLen;
        const float len     = min( trueLen, maxLen );
        heightScale         = lightH * len / ( ( d + len ) * h );
    }
    else
    {
        heightScale = 1.0 / max( length( toLight.xz ), kMinSunCos );
    }
    const vec2 corner = spriteCorner( spr, vertex );
    emit( base + corner.x * right + vec3( 0.0, ( corner.y - bottom ) * heightScale, 0.0 ) );
}
