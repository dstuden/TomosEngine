#version 450
#extension GL_EXT_nonuniform_qualifier : require

layout( set = 1, binding = 0 ) uniform sampler2D tTextures[];

layout( location = 0 ) in vec2 vUV;
layout( location = 1 ) in float vAlpha;
layout( location = 2 ) flat in float vAlphaCutoff;
layout( location = 3 ) flat in uint  vTex;

void main()
{
    if ( texture( tTextures[ nonuniformEXT( vTex ) ], vUV ).a * vAlpha < vAlphaCutoff ) discard;
}
