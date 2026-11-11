#pragma once

#include <cstdint>

namespace Tomos
{
    // How a sprite casts into shadow maps. Must match common/sprite.glsl k_shadow*.
    enum class TSpriteShadowMode : uint32_t
    {
        None = 0,
        // ground-standing card turned to the light (+ optional contact disc)
        Upright = 1,
        // the quad exactly as drawn
        AsRendered = 2,
        // round contact shadow at the base only
        Contact = 3,
    };
}  // namespace Tomos
