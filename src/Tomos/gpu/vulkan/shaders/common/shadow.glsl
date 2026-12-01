#ifndef TOMOS_DIR_SHADOW_CASCADES
#define TOMOS_DIR_SHADOW_CASCADES 4
#endif

const float k_shadowNormalOffset = 1.5;
const float k_shadowLightOffset  = 1.0;
const float k_cascadeBlend       = 0.12;

float sampleShadowPcf( vec2 p_uv, float p_layer, float p_ref )
{
    if ( p_ref >= 1.0 ) return 1.0;

    const vec2 texel = 1.0 / vec2( textureSize( tShadow, 0 ).xy );
    const vec2 uv    = clamp( p_uv, texel * 1.5, 1.0 - texel * 1.5 );

    float sum = 0.0;
    for ( int y = -1; y <= 1; ++y )
        for ( int x = -1; x <= 1; ++x ) sum += texture( tShadow, vec4( uv + vec2( x, y ) * texel, p_layer, p_ref ) );
    return sum / 9.0;
}

vec3 shadowReceiver( vec3 p_worldPos, vec3 p_n, vec3 p_l, float p_texel )
{
    return p_worldPos + p_n * ( p_texel * k_shadowNormalOffset ) + p_l * ( p_texel * k_shadowLightOffset );
}

float sampleProjected( mat4 p_vp, vec3 p_pos, float p_layer )
{
    vec4 lp = p_vp * vec4( p_pos, 1.0 );
    lp.xyz /= lp.w;
    const vec2 uv = lp.xy * 0.5 + 0.5;
    if ( any( lessThan( uv, vec2( 0.0 ) ) ) || any( greaterThan( uv, vec2( 1.0 ) ) ) ) return 1.0;
    return sampleShadowPcf( uv, p_layer, lp.z );
}

float sampleCascade( Light p_light, int p_cascade, vec3 p_worldPos, vec3 p_n, vec3 p_l )
{
    const vec3 pos = shadowReceiver( p_worldPos, p_n, p_l, p_light.cascadeTexel[ p_cascade ] );
    return sampleProjected( p_light.cascadeVP[ p_cascade ], pos, float( p_light.shadowMap + p_cascade ) );
}

float directionalShadow( Light p_light, vec3 p_worldPos, vec3 p_n, vec3 p_l, float p_viewZ )
{
    const int   cascades = clamp( p_light.cascadeCount, 1, TOMOS_DIR_SHADOW_CASCADES );
    const float rangeEnd = p_light.cascadeSplits[ cascades - 1 ];
    if ( p_viewZ >= rangeEnd ) return 1.0;

    int cascade = 0;
    while ( cascade < cascades - 1 && p_viewZ > p_light.cascadeSplits[ cascade ] ) ++cascade;

    float shadow = sampleCascade( p_light, cascade, p_worldPos, p_n, p_l );

    if ( cascade < cascades - 1 )
    {
        const float split = p_light.cascadeSplits[ cascade ];
        const float start = cascade == 0 ? 0.0 : p_light.cascadeSplits[ cascade - 1 ];
        const float band  = ( split - start ) * k_cascadeBlend;
        const float t     = clamp( ( p_viewZ - ( split - band ) ) / max( band, 1e-3 ), 0.0, 1.0 );
        if ( t > 0.0 ) shadow = mix( shadow, sampleCascade( p_light, cascade + 1, p_worldPos, p_n, p_l ), t );
    }

    const float fade = smoothstep( p_light.shadowFadeStart, rangeEnd, p_viewZ );
    return mix( shadow, 1.0, fade );
}

float pointShadow( Light p_light, vec3 p_worldPos, vec3 p_n, vec3 p_l )
{
    const float texel = p_light.shadowTexelSlope * length( p_worldPos - p_light.position );
    const vec3  pos   = shadowReceiver( p_worldPos, p_n, p_l, texel );
    const int   face  = pointShadowFaceIndex( pos - p_light.position );
    return sampleProjected( pointShadowFaceVP( p_light.position, p_light.maxRange, face ), pos, float( p_light.shadowMap + face ) );
}

float spotShadow( Light p_light, vec3 p_worldPos, vec3 p_n, vec3 p_l )
{
    const float texel = p_light.shadowTexelSlope * length( p_worldPos - p_light.position );
    return sampleProjected( p_light.cascadeVP[ 0 ], shadowReceiver( p_worldPos, p_n, p_l, texel ), float( p_light.shadowMap ) );
}

int directionalCascade( Light p_light, float p_viewZ )
{
    const int cascades = clamp( p_light.cascadeCount, 1, TOMOS_DIR_SHADOW_CASCADES );
    if ( p_viewZ >= p_light.cascadeSplits[ cascades - 1 ] ) return -1;
    int cascade = 0;
    while ( cascade < cascades - 1 && p_viewZ > p_light.cascadeSplits[ cascade ] ) ++cascade;
    return cascade;
}

float shadowFactor( Light p_light, vec3 p_worldPos, vec3 p_n, vec3 p_l, float p_viewZ )
{
    if ( p_light.shadowMap < 0 ) return 1.0;
    if ( p_light.type == 0u ) return pointShadow( p_light, p_worldPos, p_n, p_l );
    if ( p_light.type == 1u ) return directionalShadow( p_light, p_worldPos, p_n, p_l, p_viewZ );
    return spotShadow( p_light, p_worldPos, p_n, p_l );
}
