// Shared shadow sampling for the mesh techniques (common/mesh_shading.glsl).
// Requires: sampler2DArrayShadow tShadow, common/point_shadow.glsl, Light from light.glsl.
// Keep in sync with Tomos::g_kDirShadowCascades.
#ifndef TOMOS_DIR_SHADOW_CASCADES
#define TOMOS_DIR_SHADOW_CASCADES 4
#endif

const vec2 k_poissonDisk[ 8 ] = vec2[](
    vec2( -0.7071,  0.7071 ),
    vec2( -0.0000, -0.8750 ),
    vec2(  0.5303,  0.5303 ),
    vec2( -0.6250, -0.1250 ),
    vec2(  0.1250, -0.7500 ),
    vec2(  0.7500,  0.2500 ),
    vec2( -0.3750,  0.5000 ),
    vec2(  0.3750, -0.3750 )
);

float sampleShadowMap( vec2 p_uv, float p_layer, float p_refDepth, float p_bias, float p_radiusTexels )
{
    if ( any( lessThan( p_uv, vec2( 0.0 ) ) ) || any( greaterThan( p_uv, vec2( 1.0 ) ) ) || p_refDepth > 1.0 )
        return 1.0;

    const vec2 texel = 1.0 / vec2( textureSize( tShadow, 0 ).xy );
    float      sum   = 0.0;
    for ( int i = 0; i < 8; ++i )
        sum += texture( tShadow, vec4( p_uv + k_poissonDisk[ i ] * texel * p_radiusTexels, p_layer, p_refDepth - p_bias ) );
    return sum / 8.0;
}

float sampleCascade( Light p_light, int p_cascade, vec3 p_worldPos, float p_bias, float p_radiusTexels )
{
    vec4 lp = p_light.cascadeVP[ p_cascade ] * vec4( p_worldPos, 1.0 );
    lp.xyz /= lp.w;

    const vec2  uv       = lp.xy * 0.5 + 0.5;
    const float refDepth = lp.z;
    const float layer    = float( p_light.shadowMap + p_cascade );
    return sampleShadowMap( uv, layer, refDepth, p_bias, p_radiusTexels );
}

// p_viewZ: positive view-space distance (matches vViewZ from the vertex stage).
float shadowFactor( Light p_light, vec3 p_worldPos, float p_ndotl, float p_viewZ )
{
    if ( p_light.shadowMap < 0 ) return 1.0;

    // Keep NDC bias tiny - large ranges pack receivers near z~1 where 0.01 eats the occluder delta.
    const float bias = clamp( 0.0005 * ( 1.0 - clamp( p_ndotl, 0.0, 1.0 ) ), 0.0001, 0.002 );

    if ( p_light.type == 0u )  // point - cubemap faces in consecutive array layers
    {
        const vec3 toFrag = p_worldPos - p_light.position;
        const int  face   = pointShadowFaceIndex( toFrag );
        const mat4 vp     = pointShadowFaceVP( p_light.position, p_light.maxRange, face );
        vec4       lp     = vp * vec4( p_worldPos, 1.0 );
        lp.xyz /= lp.w;

        const vec2  uv       = lp.xy * 0.5 + 0.5;
        const float refDepth = lp.z;
        const float layer    = float( p_light.shadowMap + face );
        return sampleShadowMap( uv, layer, refDepth, bias, 1.0 );
    }

    if ( p_light.cascadeCount <= 1 )
        return sampleCascade( p_light, 0, p_worldPos, bias, 1.0 );

    // Directional CSM - pick cascade by view depth; blend near the far edge.
    const int cascades = clamp( p_light.cascadeCount, 1, TOMOS_DIR_SHADOW_CASCADES );
    int       cascade  = 0;
    for ( int i = 0; i < cascades - 1; ++i )
    {
        if ( p_viewZ > p_light.cascadeSplits[ i ] )
            cascade = i + 1;
    }

    const float radius = 1.5;
    float       shadow = sampleCascade( p_light, cascade, p_worldPos, bias, radius );

    if ( cascade < cascades - 1 )
    {
        const float split     = p_light.cascadeSplits[ cascade ];
        const float prevSplit = cascade == 0 ? 0.0 : p_light.cascadeSplits[ cascade - 1 ];
        const float extent    = max( split - prevSplit, 1e-3 );
        const float blendBand = extent * 0.1;
        const float edge      = split - p_viewZ;
        if ( edge < blendBand )
        {
            const float nextShadow = sampleCascade( p_light, cascade + 1, p_worldPos, bias, radius );
            shadow = mix( nextShadow, shadow, clamp( edge / blendBand, 0.0, 1.0 ) );
        }
    }

    return shadow;
}
