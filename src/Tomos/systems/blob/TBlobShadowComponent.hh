#pragma once

#include <glm/glm.hpp>

#include "Tomos/systems/TComponent.hh"
#include "Tomos/util/reflect/TReflectAttr.hh"

namespace Tomos
{
    class TOMOS_ANN( Reflect::ComponentMeta{ "blobShadow", "Blob Shadow" } ) TBlobShadowComponent : public TComponent
    {
    public:
        TOMOS_ANN( Reflect::UiRange{ 0.0f, 10.0f } ) float m_radius   = 0.5f;
        TOMOS_ANN( Reflect::UiRange{ 0.0f, 1.0f } ) float  m_strength = 0.8f;
        TOMOS_ANN( Reflect::UiRange{ 0.0f, 1.0f } ) float  m_softness = 0.6f;
        glm::vec3                                          m_offset{ 0.0f };
    };
}
