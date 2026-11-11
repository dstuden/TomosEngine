#version 450

#include "common/mesh_vert.glsl"

layout( location = 3 ) in vec4 inTangent;  // xyz = tangent, w = bitangent sign
layout( location = 4 ) out vec4 vTangent;  // world-space tangent.xyz + sign.w

void main()
{
    mat3 normalMatrix;
    gl_Position = transformMeshVertex( normalMatrix );
    vTangent    = vec4( normalize( normalMatrix * inTangent.xyz ), inTangent.w );
}
