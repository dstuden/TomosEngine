// Must stay in sync with Tomos::TLightData (TVkPass.hh), std430.

struct Light
{
    vec3  position;
    float _pad0;
    vec3  direction;
    float _pad1;
    vec3  color;
    uint  type;  // 0 point, 1 directional, 2 spot
    float intensity;
    float maxRange;
    float innerCone;  // cos(inner half-angle)
    float outerCone;  // cos(outer half-angle)
    int   shadowMap;  // base layer, or -1 (point: base..base+5, dir: base..base+cascades-1)
    int   cascadeCount;  // 0 none/point, 1 spot, N directional CSM
    float _pad3;
    float _pad4;
    vec4  cascadeSplits;  // positive view-space far of each cascade
    mat4  cascadeVP[ 4 ];  // spot uses [0]; directional fills [0..count)
};

struct LightCell
{
    uint offset;
    uint count;
};
