// Shared by sprite.vert and shadow_sprite.vert. Must match C++ TSpriteData (TVkPass.hh).

const uint k_billboardSpherical   = 0u;
const uint k_billboardCylindrical = 1u;
const uint k_billboardFixed       = 2u;

const uint k_shadowNone       = 0u;
const uint k_shadowUpright    = 1u;
const uint k_shadowAsRendered = 2u;
const uint k_shadowContact    = 3u;

struct Sprite
{
    vec3  position;
    float rotation;
    vec2  size;
    vec2  uvMin;
    vec2  uvMax;
    uint  mode;
    float alphaCutoff;
    vec4  color;
    uint  shadowMode;
    float shadowContactRadius;
    float shadowAlphaCutoff;
    uint  textureIndex;
    vec2  partOffset;
    float layerBias;
    float emissive;
};

vec2 spriteCorner( Sprite p_spr, int p_vertex )
{
    vec2        corner = k_corners[ p_vertex ];
    const float c      = cos( p_spr.rotation );
    const float s      = sin( p_spr.rotation );
    corner             = vec2( corner.x * c - corner.y * s, corner.x * s + corner.y * c );
    return corner * p_spr.size + p_spr.partOffset;
}

vec2 spriteUV( Sprite p_spr, int p_vertex )
{
    const vec2 t = k_corners[ p_vertex ] + 0.5;
    return mix( p_spr.uvMin, p_spr.uvMax, vec2( t.x, 1.0 - t.y ) );
}

void spriteBasis( Sprite p_spr, mat4 p_viewInv, out vec3 p_right, out vec3 p_up )
{
    if ( p_spr.mode == k_billboardSpherical )
    {
        p_right = normalize( vec3( p_viewInv[ 0 ] ) );
        p_up    = normalize( vec3( p_viewInv[ 1 ] ) );
    }
    else if ( p_spr.mode == k_billboardCylindrical )
    {
        const vec3 camRight = vec3( p_viewInv[ 0 ] );
        p_right             = normalize( vec3( camRight.x, 0.0, camRight.z ) );
        p_up                = vec3( 0.0, 1.0, 0.0 );
    }
    else
    {
        p_right = vec3( 1.0, 0.0, 0.0 );
        p_up    = vec3( 0.0, 1.0, 0.0 );
    }
}
