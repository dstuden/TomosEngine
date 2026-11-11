// Shared vertex stage for mesh techniques: instance transform plus the outputs at
// locations 0-3 that common/mesh_shading.glsl reads. Techniques add inputs from location 3
// and outputs from location 4.

layout( set = 0, binding = 0 ) uniform SceneUBO
{
#include "common/scene_ubo.glsl"
} scene;

#include "common/instance.glsl"

layout( set = 0, binding = 1 ) readonly buffer InstanceSSBO
{
    Instance instances[];
};

layout( location = 0 ) in vec3 inPosition;
layout( location = 1 ) in vec2 inUV;
layout( location = 2 ) in vec3 inNormal;

layout( location = 0 ) out vec2 vUV;
layout( location = 1 ) out vec3 vWorldPos;
layout( location = 2 ) out vec3 vNormal;
layout( location = 3 ) out float vViewZ;

// Writes vUV/vWorldPos/vNormal/vViewZ and returns the clip position; p_normalMatrix is for extra vectors.
vec4 transformMeshVertex( out mat3 p_normalMatrix )
{
    const Instance inst     = instances[ gl_InstanceIndex ];
    const vec4     worldPos = inst.transform * vec4( inPosition, 1.0 );

    // normalMatrix = transpose(inverse(mat3(model))) == transpose(mat3(modelInv))
    p_normalMatrix = transpose( mat3( inst.invTransform ) );
    vNormal        = normalize( p_normalMatrix * inNormal );
    vWorldPos      = worldPos.xyz;
    vUV            = inUV;
    vViewZ         = -( scene.view * worldPos ).z;  // positive distance along view dir

    return scene.viewProj * worldPos;
}
