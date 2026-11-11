#version 450
#extension GL_EXT_nonuniform_qualifier : require

// Alpha-tested depth for sprite shadow casters. No colour attachment.

// Bindless texture table (TVkTextureTable); indexed per sprite.
layout( set = 1, binding = 0 ) uniform sampler2D tTextures[];

layout( location = 0 ) in vec2 vUV;
layout( location = 1 ) in float vAlpha;
layout( location = 2 ) flat in float vAlphaCutoff;
layout( location = 3 ) flat in float vBlob;
layout( location = 4 ) flat in uint  vTex;

void main()
{
    if ( vBlob > 0.5 )
    {
        // Contact disc: round it off, no texture.
        if ( length( vUV - 0.5 ) > 0.5 ) discard;
        return;
    }
    if ( texture( tTextures[ nonuniformEXT( vTex ) ], vUV ).a * vAlpha < vAlphaCutoff ) discard;
}
