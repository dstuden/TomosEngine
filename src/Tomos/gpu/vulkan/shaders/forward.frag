#version 450

// Clustered forward shading: find this fragment's cluster, loop only the
// lights culled into it, shade with a compact Cook-Torrance GGX BRDF, and
// apply shadow-map lookups for lights that have a shadow layer.

#include "common/mesh_shading.glsl"

layout( location = 4 ) in vec4 vTangent;

void main()
{
    const vec4 base = texture( tBase, vUV ) * material.baseFactor;

    // MASK materials alpha-test; BLEND writes base.a for transparent pipelines.
    if ( material.ignoreAlpha == 0u && base.a < material.alphaCutoff )
        discard;

    const vec4  mr    = texture( tMetRgh, vUV );
    const float metal = mr.b * material.metalFactor;
    const float rough = clamp( mr.g * material.roughFactor, k_dielectricF0, 1.0 );

    vec3 n = normalize( vNormal );
    if ( material.hasNormalMap != 0u )
    {
        const vec3  t      = normalize( vTangent.xyz );
        const vec3  b      = cross( n, t ) * vTangent.w;
        const mat3  tbn    = mat3( t, b, n );
        vec3        nTs    = texture( tNormal, vUV ).xyz * 2.0 - 1.0;
        nTs.xy            *= material.normalScale;
        n                  = normalize( tbn * nTs );
    }

    outColor = vec4( shadeSurface( base.rgb, metal, rough, n, material.emissionFactor * texture( tEmission, vUV ).rgb ), base.a );
}
