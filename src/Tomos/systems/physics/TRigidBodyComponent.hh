#pragma once

#include <algorithm>
#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include "Tomos/systems/TComponent.hh"
#include "Tomos/util/reflect/TReflectAttr.hh"

namespace Tomos
{
    // Do not drive dynamic body transforms from scripts - use forces or teleportTo().
    class TOMOS_ANN( Reflect::ComponentMeta{ "rigidBody", "Rigid Body" } ) TRigidBodyComponent : public TComponent
    {
    public:
        TOMOS_ANN( Reflect::UiLabel{ "Velocity" } ) glm::vec3 m_linearVelocity { 0.0f };
        TOMOS_ANN( Reflect::UiLabel{ "Angular velocity" } ) glm::vec3 m_angularVelocity { 0.0f };
        TOMOS_ANN( Reflect::Skip{} ) glm::vec3 m_force { 0.0f };
        TOMOS_ANN( Reflect::Skip{} ) glm::vec3 m_torque { 0.0f };

        TOMOS_ANN( Reflect::UiSkip{} ) float m_mass  = 1.0f;
        TOMOS_ANN( Reflect::Skip{} ) float m_invMass = 1.0f;
        // Body-space inverse inertia diagonal. Zero = infinite inertia.
        TOMOS_ANN( Reflect::Skip{} ) glm::vec3 m_invInertia { 1.0f, 1.0f, 1.0f };

        TOMOS_ANN( Reflect::UiLabel{ "Gravity scale" } ) TOMOS_ANN( Reflect::UiRange{ 0.0f, 10.0f } ) float m_gravityScale    = 1.0f;
        TOMOS_ANN( Reflect::UiLabel{ "Linear damping" } ) TOMOS_ANN( Reflect::UiRange{ 0.0f, 1.0f } ) float m_linearDamping   = 0.05f;
        TOMOS_ANN( Reflect::UiLabel{ "Angular damping" } ) TOMOS_ANN( Reflect::UiRange{ 0.0f, 1.0f } ) float m_angularDamping = 0.05f;
        TOMOS_ANN( Reflect::UiRange{ 0.0f, 1.0f } ) float m_restitution                                                       = 0.0f;

        TOMOS_ANN( Reflect::UiLabel{ "Use gravity" } ) bool m_useGravity     = true;
        bool m_kinematic                                                     = false;
        TOMOS_ANN( Reflect::UiLabel{ "Lock rotation" } ) bool m_lockRotation = false;

        void setMass( float p_mass )
        {
            m_mass    = std::max( p_mass, 0.0f );
            m_invMass = m_mass > 0.0f ? 1.0f / m_mass : 0.0f;
        }
        void onLoaded() { setMass( m_mass ); }

        void addForce( const glm::vec3& p_force ) { m_force += p_force; }

        void addTorque( const glm::vec3& p_torque ) { m_torque += p_torque; }

        void addForceAtPoint( const glm::vec3& p_force, const glm::vec3& p_worldPoint, const glm::vec3& p_com )
        {
            m_force += p_force;
            m_torque += glm::cross( p_worldPoint - p_com, p_force );
        }

        void clearForces()
        {
            m_force  = glm::vec3( 0.0f );
            m_torque = glm::vec3( 0.0f );
        }

        void stop()
        {
            m_linearVelocity  = glm::vec3( 0.0f );
            m_angularVelocity = glm::vec3( 0.0f );
        }

        void teleportTo( const glm::vec3& p_position )
        {
            m_pendingTeleport    = p_position;
            m_hasPendingTeleport = true;
            m_hasPendingOrient   = false;
        }

        void teleportTo( const glm::vec3& p_position, const glm::quat& p_orientation )
        {
            m_pendingTeleport    = p_position;
            m_pendingOrientation = glm::normalize( p_orientation );
            m_hasPendingTeleport = true;
            m_hasPendingOrient   = true;
        }

        [[nodiscard]] bool isDynamic() const { return !m_kinematic && m_invMass > 0.0f; }

        [[nodiscard]] bool hasPendingTeleport() const { return m_hasPendingTeleport; }

        [[nodiscard]] bool hasPendingOrientation() const { return m_hasPendingOrient; }

        [[nodiscard]] glm::vec3 takePendingTeleport()
        {
            m_hasPendingTeleport = false;
            return m_pendingTeleport;
        }

        [[nodiscard]] glm::quat takePendingOrientation()
        {
            m_hasPendingOrient = false;
            return m_pendingOrientation;
        }

    private:
        glm::vec3 m_pendingTeleport{ 0.0f };
        glm::quat m_pendingOrientation{ 1.0f, 0.0f, 0.0f, 0.0f };
        bool      m_hasPendingTeleport = false;
        bool      m_hasPendingOrient   = false;
    };
}  // namespace Tomos
