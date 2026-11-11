#version 450

// Ground meshes use cell coordinates as UVs; ground.frag derives the blend from them.

#include "common/mesh_vert.glsl"

void main()
{
    mat3 normalMatrix;
    gl_Position = transformMeshVertex( normalMatrix );
}
