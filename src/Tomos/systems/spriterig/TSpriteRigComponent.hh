#pragma once

#include <cstdint>
#include <glm/glm.hpp>
#include <string>
#include <string_view>

#include "Tomos/gpu/TBillboardMode.hh"
#include "Tomos/systems/TComponent.hh"
#include "Tomos/util/hash/TStringHash.hh"
#include "Tomos/util/reflect/TReflectAttr.hh"

namespace Tomos
{
    class TVkImage;

    struct TRigPartSkin
    {
        const TVkImage* m_image = nullptr;
        glm::vec2       m_uvMin{ 0.0f };
        glm::vec2       m_uvMax{ 1.0f };
        bool            m_visible = true;
    };

    // Drawn direction of the rig's parts, picked each frame from m_heading and the camera.
    // Left/right both use Side, mirrored for one of them.
    enum class TRigFacing : uint32_t
    {
        Down = 0,  // toward the camera
        Side = 1,
        Up   = 2,  // away from the camera
    };

    // Cut-out sprite animation from a JSON rig (TSpriteRigAsset); parts are billboards
    // (m_mode) around the node position.
    class TOMOS_ANN( Reflect::ComponentMeta{ "spriteRig", "Sprite Rig" } ) TSpriteRigComponent : public TComponent
    {
    public:
        std::string m_rigPath;  // rig JSON
        std::string m_clip    = "idle";
        float       m_time    = 0.0f;  // seconds into m_clip
        float       m_speed   = 1.0f;
        bool        m_playing = true;
        bool        m_visible = true;
        bool        m_lit     = false;

        TOMOS_ANN( Reflect::Skip{} ) glm::vec4 m_tint { 1.0f };

        TBillboardMode m_mode = TBillboardMode::Cylindrical;

        TOMOS_ANN( Reflect::Skip{} ) TStringMap<TRigPartSkin> m_skins;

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
