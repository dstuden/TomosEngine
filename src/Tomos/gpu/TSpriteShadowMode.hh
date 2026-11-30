#pragma once

#include <cstdint>

namespace Tomos
{
    // How a sprite casts into shadow maps. Must match common/sprite.glsl k_shadow*.
    enum class TSpriteShadowMode : uint32_t
    {
        None = 0,
        Upright = 1,
        AsRendered = 2,
        Contact = 3,
    };
}
