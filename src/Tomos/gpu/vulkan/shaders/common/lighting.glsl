// Clustered lighting shared by every lit pass (mesh techniques via common/mesh_shading.glsl,
// sprites): scene UBO, light buffers, shadows, BRDF, cluster lookup and debug views.
// Bindings live in set 0 (the renderer's scene set).

layout( set = 0, binding = 0 ) uniform SceneUBO
{
#include "common/scene_ubo.glsl"
} scene;

#include "common/light.glsl"

layout( set = 0, binding = 2 ) readonly buffer LightSSBO
{
    Light lights[];
};

layout( set = 0, binding = 3 ) readonly buffer LightGrid
{
    LightCell cells[];
};

layout( set = 0, binding = 4 ) readonly buffer LightIndices
{
    uint indices[];
};

layout( set = 0, binding = 5 ) uniform sampler2DArrayShadow tShadow;

#include "common/point_shadow.glsl"
#include "common/shadow.glsl"

const float PI             = 3.14159265359;
const float k_dielectricF0 = 0.04;
const float k_debugBlend   = 0.65;

float distributionGGX( float p_ndoth, float p_rough )
{
    float a  = p_rough * p_rough;
    float a2 = a * a;
    float d  = p_ndoth * p_ndoth * ( a2 - 1.0 ) + 1.0;
    return a2 / max( PI * d * d, 1e-6 );
}

float geometrySmith( float p_ndotv, float p_ndotl, float p_rough )
{
    float r = p_rough + 1.0;
    float k = r * r / 8.0;
    float gv = p_ndotv / ( p_ndotv * ( 1.0 - k ) + k );
    float gl = p_ndotl / ( p_ndotl * ( 1.0 - k ) + k );
    return gv * gl;
}

vec3 fresnelSchlick( float p_vdoth, vec3 p_f0 )
{
    return p_f0 + ( 1.0 - p_f0 ) * pow( 1.0 - p_vdoth, 5.0 );
}

vec3 hashColor( uint p_seed )
{
    uint h = p_seed * 747796405u + 2891336453u;
    h      = ( ( h >> ( ( h >> 28u ) + 4u ) ) ^ h ) * 277803737u;
    h      = ( h >> 22u ) ^ h;
    return vec3( float( ( h >> 0u ) & 255u ), float( ( h >> 8u ) & 255u ), float( ( h >> 16u ) & 255u ) ) / 255.0;
}

// Blue (cold) -> green -> red (hot).
vec3 heatColor( float p_t )
{
    p_t = clamp( p_t, 0.0, 1.0 );
    return p_t < 0.5 ? mix( vec3( 0.0, 0.0, 1.0 ), vec3( 0.0, 1.0, 0.0 ), p_t * 2.0 )
                     : mix( vec3( 0.0, 1.0, 0.0 ), vec3( 1.0, 0.0, 0.0 ), p_t * 2.0 - 1.0 );
}

// Direction to the light and distance/cone attenuation at p_worldPos. False when out of range.
bool lightIncidence( Light p_light, vec3 p_worldPos, out vec3 p_l, out float p_atten )
{
    p_atten = 1.0;
    if ( p_light.type == 1u )  // directional - stored direction is the light's forward
    {
        p_l = normalize( -p_light.direction );
        return true;
    }

    const vec3  toLight = p_light.position - p_worldPos;
    const float dist    = length( toLight );
    p_l                 = toLight / max( dist, 1e-4 );

    const float range = max( p_light.maxRange, 1e-3 );
    p_atten           = clamp( 1.0 - dist / range, 0.0, 1.0 );
    p_atten *= p_atten;

    if ( p_light.type == 2u )  // spot cone falloff
    {
        const float cosTheta = dot( -p_l, normalize( p_light.direction ) );
        p_atten *= smoothstep( p_light.outerCone, p_light.innerCone, cosTheta );
    }
    return p_atten > 0.0;
}

// Cook-Torrance GGX with shadow lookup.
vec3 shadeLight( Light p_light, vec3 p_n, vec3 p_v, vec3 p_albedo, float p_metal, float p_rough, vec3 p_worldPos, float p_viewZ )
{
    vec3  l;
    float atten;
    if ( !lightIncidence( p_light, p_worldPos, l, atten ) ) return vec3( 0.0 );

    const float ndotl = max( dot( p_n, l ), 0.0 );
    if ( ndotl <= 0.0 ) return vec3( 0.0 );

    const vec3  h     = normalize( l + p_v );
    const float ndotv = max( dot( p_n, p_v ), 1e-4 );
    const float ndoth = max( dot( p_n, h ), 0.0 );
    const float vdoth = max( dot( p_v, h ), 0.0 );

    const vec3 f0 = mix( vec3( k_dielectricF0 ), p_albedo, p_metal );
    const vec3 f  = fresnelSchlick( vdoth, f0 );

    const float d = distributionGGX( ndoth, p_rough );
    const float g = geometrySmith( ndotv, ndotl, p_rough );

    const vec3 specular = ( d * g * f ) / max( 4.0 * ndotv * ndotl, 1e-4 );
    const vec3 diffuse  = ( 1.0 - f ) * ( 1.0 - p_metal ) * p_albedo / PI;

    const float shadow = shadowFactor( p_light, p_worldPos, ndotl, p_viewZ );

    return ( diffuse + specular ) * p_light.color * p_light.intensity * ndotl * atten * shadow;
}

// Froxel for this fragment; p_coord receives its (x, y, slice) coordinates.
LightCell clusterAt( vec2 p_fragCoord, float p_viewZ, out uvec3 p_coord )
{
    const uvec3 grid = scene.clusterGrid.xyz;
    const float near = scene.cameraPosNear.w;
    const float far  = scene.screenFar.z;

    p_coord.x = min( uint( p_fragCoord.x / scene.screenFar.x * float( grid.x ) ), grid.x - 1u );
    p_coord.y = min( uint( p_fragCoord.y / scene.screenFar.y * float( grid.y ) ), grid.y - 1u );
    p_coord.z = clamp( uint( log( max( p_viewZ, near ) / near ) / log( far / near ) * float( grid.z ) ), 0u, grid.z - 1u );
    return cells[ p_coord.x + p_coord.y * grid.x + p_coord.z * grid.x * grid.y ];
}

// Renderer debug views (TDebugView) blended over the shaded color.
vec3 applyDebugView( vec3 p_color, LightCell p_cell, uvec3 p_coord )
{
    const uvec3 grid      = scene.clusterGrid.xyz;
    const uint  debugMode = scene.debug.x;
    if ( debugMode == 1u )  // cluster grid
        return mix( p_color, hashColor( p_coord.x + p_coord.y * grid.x + p_coord.z * grid.x * grid.y ), k_debugBlend );
    if ( debugMode == 2u )  // light heatmap
        return mix( p_color, heatColor( float( p_cell.count ) / float( scene.clusterGrid.w ) ), k_debugBlend );
    if ( debugMode == 3u )  // depth slices
        return mix( p_color, hashColor( p_coord.z ), k_debugBlend );
    return p_color;
}
