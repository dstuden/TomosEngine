#pragma once

#include <cstdint>
#include <functional>
#include <glm/glm.hpp>

#include "Tomos/systems/TComponent.hh"
#include "Tomos/systems/physics/TPhysicsLayers.hh"
#include "Tomos/util/reflect/TReflectAttr.hh"

namespace Tomos
{
    class TSceneNode;

    enum class TColliderShape : int
    {
        Sphere   = 0,
        Box      = 1,  // OBB
        Capsule  = 2,
        Cylinder = 3,
    };

    enum class TCollisionPhase : int
    {
        Enter = 0,
        Stay  = 1,
        Exit  = 2,
    };

    struct TCollisionEvent
    {
        TSceneNode&     m_self;
        TSceneNode&     m_other;
        TCollisionPhase m_phase   = TCollisionPhase::Enter;
        bool            m_trigger = false;
        glm::vec3       m_normal{ 0.0f };
        glm::vec3       m_point{ 0.0f };
    };

    using TCollisionCallback = std::function<void( const TCollisionEvent& p_event )>;

    // World pose from node transform. Sizes are local (x scale).
    // Capsule/Cylinder: m_radius (XZ) + m_halfHeight (Y shaft); tip-to-tip capsule ~ 2*(halfHeight+radius).
    class TOMOS_ANN( Reflect::ComponentMeta{ "collider", "Collider" } ) TColliderComponent : public TComponent
    {
    public:
        TColliderShape m_shape = TColliderShape::Box;

        float     m_radius      = 0.5f;
        TOMOS_ANN( Reflect::UiLabel{ "Half height" } ) float m_halfHeight       = 0.5f;
        TOMOS_ANN( Reflect::UiLabel{ "Half extents" } ) glm::vec3 m_halfExtents = { 0.5f, 0.5f, 0.5f };

        TOMOS_ANN( Reflect::UiLabel{ "Trigger" } ) bool m_isTrigger = false;
        TOMOS_ANN( Reflect::UiLabel{ "Report contacts" } ) bool m_reportContacts = false;
        bool m_enabled                                                           = true;

        TOMOS_ANN( Reflect::UiSkip{} ) uint32_t m_layer = TPhysicsLayer::g_default;
        TOMOS_ANN( Reflect::UiSkip{} ) uint32_t m_mask  = TPhysicsLayer::g_all;

        TOMOS_ANN( Reflect::Skip{} ) TCollisionCallback m_onCollision;

        [[nodiscard]] bool interactsWith( const TColliderComponent& p_other ) const
        {
            return ( m_layer & p_other.m_mask ) != 0 && ( p_other.m_layer & m_mask ) != 0;
        }
    };
}  // namespace Tomos
