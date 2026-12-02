struct BlobShadow
{
    vec3  position;
    float radius;
    float strength;
    float softness;
    float _pad0;
    float _pad1;
};

layout( set = 0, binding = 7 ) readonly buffer BlobShadowSSBO
{
    BlobShadow blobs[];
};

layout( set = 0, binding = 8 ) readonly buffer BlobGridSSBO
{
    uint blobGrid[];
};

const float k_blobRise = 0.35;
const float k_blobDrop = 6.0;

float blobVisibility( vec3 p_worldPos )
{
    const float dim = scene.blobGrid.w;
    if ( dim <= 0.0 ) return 1.0;

    const vec2 cell = floor( ( p_worldPos.xz - scene.blobGrid.xy ) / scene.blobGrid.z );
    if ( any( lessThan( cell, vec2( 0.0 ) ) ) || any( greaterThanEqual( cell, vec2( dim ) ) ) ) return 1.0;

    const uint index  = ( uint( cell.x ) + uint( cell.y ) * uint( dim ) ) * 2u;
    const uint offset = blobGrid[ index ];
    const uint count  = blobGrid[ index + 1u ];

    float visibility = 1.0;
    for ( uint i = 0u; i < count; ++i )
    {
        const BlobShadow b = blobs[ blobGrid[ offset + i ] ];

        const float d = length( p_worldPos.xz - b.position.xz ) / b.radius;
        if ( d >= 1.0 ) continue;

        const float rise   = ( p_worldPos.y - b.position.y ) / b.radius;
        const float height = rise >= 0.0 ? 1.0 - smoothstep( 0.0, k_blobRise, rise ) : 1.0 - smoothstep( 0.0, k_blobDrop, -rise );
        const float disc   = 1.0 - smoothstep( 1.0 - max( b.softness, 1e-3 ), 1.0, d );
        visibility         = min( visibility, 1.0 - b.strength * disc * height );
    }
    return visibility;
}
