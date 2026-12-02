#pragma once

#include <cstdint>

namespace Tomos
{
    enum class TSpriteShadowMode : uint32_t
    {
        None = 0,
        Upright = 1,
        AsRendered = 2,
    };
}
