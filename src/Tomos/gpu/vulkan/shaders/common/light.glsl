// Must stay in sync with Tomos::TLightData (TVkPass.hh), std430.

const uint k_lightPoint       = 0u;
const uint k_lightDirectional = 1u;
const uint k_lightSpot        = 2u;
const int  k_maxCascades      = 4;

struct Light
{
    vec3  position;
    float maxRange;
    vec3  direction;
    uint  type;
    vec3  color;
    float intensity;
    float innerCone;
    float outerCone;
    int   shadowLayer;
    uint  shadowLayerCount;
    float shadowTexelSlope;
    float shadowFadeStart;
    float _pad0;
    float _pad1;
    vec4  cascadeSplits;
    vec4  cascadeTexel;
    mat4  shadowVP[ 6 ];
};

struct LightCell
{
    uint offset;
    uint count;
};
