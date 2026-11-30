// Must stay in sync with Tomos::TLightData (TVkPass.hh), std430.

struct Light
{
    vec3  position;
    float _pad0;
    vec3  direction;
    float _pad1;
    vec3  color;
    uint  type;
    float intensity;
    float maxRange;
    float innerCone;
    float outerCone;
    int   shadowMap;
    int   cascadeCount;
    float _pad3;
    float _pad4;
    vec4  cascadeSplits;
    mat4  cascadeVP[ 4 ];
};

struct LightCell
{
    uint offset;
    uint count;
};
