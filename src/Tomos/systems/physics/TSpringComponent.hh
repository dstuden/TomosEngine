#pragma once

#include <glm/glm.hpp>

#include "Tomos/systems/TComponent.hh"
#include "Tomos/util/memory/THandle.hh"
#include "Tomos/util/reflect/TReflectAttr.hh"

namespace Tomos
{
    // Owner node is endpoint A. Endpoint B is m_other, or m_worldAnchor when m_useWorldAnchor.
    class TOMOS_ANN( Reflect::ComponentMeta{ "spring", "Spring" } ) TSpringComponent : public TComponent
    {
    public:
        TOMOS_ANN( Reflect::UiLabel{ "Other" } ) TNodeHandle m_other {};
        TOMOS_ANN( Reflect::UiLabel{ "World anchor" } ) bool m_useWorldAnchor = false;
        TOMOS_ANN( Reflect::UiLabel{ "Anchor" } ) glm::vec3 m_worldAnchor { 0.0f };

        // Local attachment (x node world scale), ignored for B when using world anchor.
        TOMOS_ANN( Reflect::UiLabel{ "Offset A" } ) glm::vec3 m_localOffsetA { 0.0f };
        TOMOS_ANN( Reflect::UiLabel{ "Offset B" } ) glm::vec3 m_localOffsetB { 0.0f };

        // Negative = capture current distance on first fixed step.
        TOMOS_ANN( Reflect::UiLabel{ "Rest length" } ) float m_restLength                                             = -1.0f;
        TOMOS_ANN( Reflect::UiLabel{ "Stiffness" } ) TOMOS_ANN( Reflect::UiRange{ 0.0f, 5000.0f } ) float m_stiffness = 100.0f;
        TOMOS_ANN( Reflect::UiLabel{ "Damping" } ) TOMOS_ANN( Reflect::UiRange{ 0.0f, 100.0f } ) float m_damping      = 5.0f;

        bool m_enabled = true;
    };
}  // namespace Tomos
