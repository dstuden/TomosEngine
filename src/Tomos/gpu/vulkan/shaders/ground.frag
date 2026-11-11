#version 450
#extension GL_EXT_nonuniform_qualifier : require

// Grid ground: blends the layers of the four cells around a fragment (bilinear, then by
// brightness). UVs are cell coordinates. Layer table and cell ids come from binding 5,
// textures from the bindless table (set 2).

#include "common/mesh_shading.glsl"

const uint k_maxGroundLayers = 32u;  // Tomos::g_kMaxGroundLayers

struct GroundLayer
{
    vec4  tint;
    uint  texSlot;
    float uvScale;
    float roughness;
    uint  blend;  // 0 = never blended into neighbours
};

layout( std430, set = 1, binding = 5 ) readonly buffer GroundData
{
    uint        width;
    uint        height;
    uint        _pad0;
    uint        _pad1;
    GroundLayer layers[ k_maxGroundLayers ];
    uint        ids[];  // four u8 ids per uint, row-major
} ground;

layout( set = 2, binding = 0 ) uniform sampler2D tTextures[];

const float k_heightInfluence = 0.5;   // how much layer brightness breaks up the blend
const float k_blendDepth      = 0.12;  // softness of the transition between layers

uint cellId( ivec2 p_cell )
{
    if ( p_cell.x < 0 || p_cell.y < 0 || p_cell.x >= int( ground.width ) || p_cell.y >= int( ground.height ) ) return 0u;
    const uint i = uint( p_cell.y ) * ground.width + uint( p_cell.x );
    return ( ground.ids[ i >> 2u ] >> ( ( i & 3u ) * 8u ) ) & 0xFFu;
}

void main()
{
    const vec2  p    = vUV - 0.5;
    const ivec2 base = ivec2( floor( p ) );
    const vec2  f    = p - vec2( base );

    // Distinct layers among the four surrounding cells, with summed bilinear weights.
    uint  id[ 4 ];
    float w[ 4 ];
    int   n = 0;
    for ( int k = 0; k < 4; ++k )
    {
        const ivec2 o   = ivec2( k & 1, k >> 1 );
        const uint  cid = cellId( base + o );
        const float cw  = ( o.x == 1 ? f.x : 1.0 - f.x ) * ( o.y == 1 ? f.y : 1.0 - f.y );
        if ( cid >= k_maxGroundLayers || ground.layers[ cid ].blend == 0u || cw <= 0.0 ) continue;

        int j = 0;
        while ( j < n && id[ j ] != cid ) ++j;
        if ( j == n )
        {
            id[ n ] = cid;
            w[ n ]  = 0.0;
            ++n;
        }
        w[ j ] += cw;
    }

    const vec2 dx = dFdx( vUV );
    const vec2 dy = dFdy( vUV );

    vec3  c[ 4 ];
    float s[ 4 ];
    float top = 0.0;
    for ( int j = 0; j < n; ++j )
    {
        const GroundLayer layer = ground.layers[ id[ j ] ];
        const float       uvs   = layer.uvScale;
        c[ j ] = textureGrad( tTextures[ nonuniformEXT( layer.texSlot ) ], vUV * uvs, dx * uvs, dy * uvs ).rgb * layer.tint.rgb;
        s[ j ] = w[ j ] + dot( c[ j ], vec3( 0.299, 0.587, 0.114 ) ) * k_heightInfluence;
        top    = max( top, s[ j ] );
    }

    vec3  albedo = vec3( 0.0 );
    float rough  = 0.0;
    float sum    = 0.0;
    for ( int j = 0; j < n; ++j )
    {
        const float b = max( s[ j ] - ( top - k_blendDepth ), 0.0 );
        albedo += c[ j ] * b;
        rough += ground.layers[ id[ j ] ].roughness * b;
        sum += b;
    }
    if ( sum > 0.0 )
    {
        albedo /= sum;
        rough /= sum;
    }

    const vec3 color = shadeSurface( albedo * material.baseFactor.rgb, 0.0, clamp( rough, k_dielectricF0, 1.0 ), normalize( vNormal ),
                                     material.emissionFactor );
    outColor         = vec4( color, 1.0 );
}
