#pragma once

#include <cstdint>

namespace Tomos
{
    // Must match common/sprite.glsl k_billboard*.
    enum class TBillboardMode : uint32_t
    {
        Spherical   = 0,
        Cylindrical = 1,
        Fixed       = 2,
    };
}  // namespace Tomos
