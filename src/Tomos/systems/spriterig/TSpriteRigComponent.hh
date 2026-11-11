#pragma once

#include <cstdint>
#include <glm/glm.hpp>
#include <string>
#include <string_view>

#include "Tomos/systems/TComponent.hh"
#include "Tomos/util/reflect/TReflectAttr.hh"

namespace Tomos
{
    // Drawn direction of the rig's parts, picked each frame from m_heading and the camera.
    // Left/right both use Side, mirrored for one of them.
    enum class TRigFacing : uint32_t
    {
        Down = 0,  // toward the camera
        Side = 1,
        Up   = 2,  // away from the camera
    };

    // Cut-out sprite animation from a JSON rig (TSpriteRigAsset); parts are cylindrical
    // billboards around the node position.
    class TOMOS_ANN( Reflect::ComponentMeta{ "spriteRig", "Sprite Rig" } ) TSpriteRigComponent : public TComponent
    {
    public:
        std::string m_rigPath;  // rig JSON
        std::string m_clip    = "idle";
        float       m_time    = 0.0f;  // seconds into m_clip
        float       m_speed   = 1.0f;
        bool        m_playing = true;
        bool        m_visible = true;

        // World XZ direction the character faces (x, z). The drawn facing follows from it and the
        // camera, so it stays right while the camera turns.
        glm::vec2 m_heading{ 0.0f, 1.0f };
        // Turn m_heading toward the node's movement whenever it moves.
        bool m_faceMovement = true;

        // Switch clip (restarting it if it is already playing and p_restart is set).
        void play( std::string_view p_clip, bool p_restart = false )
        {
            if ( m_clip != p_clip || p_restart )
            {
                m_clip = std::string( p_clip );
                m_time = 0.0f;
            }
            m_playing = true;
        }
    };
}  // namespace Tomos
