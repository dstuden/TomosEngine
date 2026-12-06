const float k_shadowNormalOffset = 1.5;
const float k_shadowLightOffset  = 1.0;
const float k_cascadeBlend       = 0.12;

int pointShadowFace( vec3 p_dir )
{
    const vec3 a = abs( p_dir );
    if ( a.x >= a.y && a.x >= a.z ) return p_dir.x > 0.0 ? 0 : 1;
    if ( a.y >= a.z ) return p_dir.y > 0.0 ? 2 : 3;
    return p_dir.z > 0.0 ? 4 : 5;
}

vec3 shadowReceiver( vec3 p_worldPos, vec3 p_n, vec3 p_l, float p_texel )
{
    return p_worldPos + ( p_n * k_shadowNormalOffset + p_l * k_shadowLightOffset ) * p_texel;
}

float sampleShadowLayer( Light p_light, int p_layer, vec3 p_pos )
{
    vec4 lp = p_light.shadowVP[ p_layer ] * vec4( p_pos, 1.0 );
    lp.xyz /= lp.w;
    const vec2 uv = lp.xy * 0.5 + 0.5;
    if ( lp.z >= 1.0 || any( lessThan( uv, vec2( 0.0 ) ) ) || any( greaterThan( uv, vec2( 1.0 ) ) ) ) return 1.0;

    const vec2  texel = 1.0 / vec2( textureSize( tShadow, 0 ).xy );
    const vec2  c     = clamp( uv, texel * 1.5, 1.0 - texel * 1.5 );
    const float layer = float( p_light.shadowLayer + p_layer );

    float sum = 0.0;
    for ( int y = -1; y <= 1; ++y )
        for ( int x = -1; x <= 1; ++x ) sum += texture( tShadow, vec4( c + vec2( x, y ) * texel, layer, lp.z ) );
    return sum / 9.0;
}

float cascadeShadow( Light p_light, int p_cascade, vec3 p_worldPos, vec3 p_n, vec3 p_l )
{
    return sampleShadowLayer( p_light, p_cascade, shadowReceiver( p_worldPos, p_n, p_l, p_light.cascadeTexel[ p_cascade ] ) );
}

float directionalShadow( Light p_light, vec3 p_worldPos, vec3 p_n, vec3 p_l, float p_viewZ )
{
    const int   cascades = clamp( int( p_light.shadowLayerCount ), 1, k_maxCascades );
    const float rangeEnd = p_light.cascadeSplits[ cascades - 1 ];
    if ( p_viewZ >= rangeEnd ) return 1.0;

    int cascade = 0;
    while ( cascade < cascades - 1 && p_viewZ > p_light.cascadeSplits[ cascade ] ) ++cascade;

    float shadow = cascadeShadow( p_light, cascade, p_worldPos, p_n, p_l );

    if ( cascade < cascades - 1 )
    {
        const float split = p_light.cascadeSplits[ cascade ];
        const float start = cascade == 0 ? 0.0 : p_light.cascadeSplits[ cascade - 1 ];
        const float band  = ( split - start ) * k_cascadeBlend;
        const float t     = clamp( ( p_viewZ - ( split - band ) ) / max( band, 1e-3 ), 0.0, 1.0 );
        if ( t > 0.0 ) shadow = mix( shadow, cascadeShadow( p_light, cascade + 1, p_worldPos, p_n, p_l ), t );
    }

    return mix( shadow, 1.0, smoothstep( p_light.shadowFadeStart, rangeEnd, p_viewZ ) );
}

float shadowFactor( Light p_light, vec3 p_worldPos, vec3 p_n, vec3 p_l, float p_viewZ )
{
    if ( p_light.shadowLayer < 0 ) return 1.0;
    if ( p_light.type == k_lightDirectional ) return directionalShadow( p_light, p_worldPos, p_n, p_l, p_viewZ );

    const vec3 pos   = shadowReceiver( p_worldPos, p_n, p_l, p_light.shadowTexelSlope * distance( p_worldPos, p_light.position ) );
    const int  layer = p_light.type == k_lightPoint ? pointShadowFace( pos - p_light.position ) : 0;
    return sampleShadowLayer( p_light, layer, pos );
}
