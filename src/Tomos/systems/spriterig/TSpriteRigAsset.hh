#pragma once

#include <array>
#include <filesystem>
#include <glm/glm.hpp>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "Tomos/gpu/TSpriteShadowMode.hh"
#include "Tomos/systems/spriterig/TSpriteRigComponent.hh"

namespace Tomos
{
    class TSceneResourceBag;
    class TVkGpu;
    class TVkImage;

    // One part as drawn in one facing.
    struct TRigPartPose
    {
        const TVkImage* m_image = nullptr;  // null -> part hidden in this facing
        glm::vec2       m_size{ 1.0f };  // world units (image pixels / pixelsPerUnit)
        glm::vec2       m_pivot{ 0.5f };  // rotation/placement point in the quad, (0,0) = bottom-left
        glm::vec2       m_offset{ 0.0f };  // rest position of the pivot, relative to the feet
        int             m_layer = 0;  // higher draws in front
    };

    // Keyframe of one part's pose, in billboard space relative to the rig's feet.
    struct TRigKey
    {
        float     m_t = 0.0f;
        glm::vec2 m_offset{ 0.0f };  // added to the facing's rest offset
        float     m_rotation = 0.0f;  // radians, counter-clockwise
        glm::vec2 m_scale{ 1.0f };
    };

    struct TRigClip
    {
        float                             m_length = 1.0f;
        bool                              m_loop   = true;
        std::vector<std::vector<TRigKey>> m_tracks;  // per part index; empty -> rest pose
    };

    // JSON description, loaded with Reflect::loadFields (keys = member names without m_).

    struct TRigPoseDesc
    {
        std::string m_image;  // empty -> part hidden in this facing
        glm::vec2   m_pivot{ 0.5f };
        glm::vec2   m_offset{ 0.0f };
        int         m_layer = 0;
    };

    struct TRigPartDesc
    {
        TRigPoseDesc m_down;
        TRigPoseDesc m_side;
        TRigPoseDesc m_up;
    };

    struct TRigKeyDesc
    {
        float     m_t = 0.0f;
        glm::vec2 m_offset{ 0.0f };
        float     m_rot = 0.0f;
        glm::vec2 m_scale{ 1.0f };
    };

    struct TRigClipDesc
    {
        float                                                     m_length = 1.0f;
        bool                                                      m_loop   = true;
        std::unordered_map<std::string, std::vector<TRigKeyDesc>> m_tracks;  // by part name
    };

    struct TRigShadowDesc
    {
        TSpriteShadowMode m_mode   = TSpriteShadowMode::Contact;
        float             m_radius = 0.35f;  // world units
    };

    struct TRigDesc
    {
        float                                         m_pixelsPerUnit = 100.0f;
        float                                         m_groundOffset  = 0.0f;
        std::unordered_map<std::string, TRigPartDesc> m_parts;
        std::unordered_map<std::string, TRigClipDesc> m_clips;
        TRigShadowDesc                                m_shadow;
    };

    // JSON rig (assets/rigs/<name>.json):
    // {
    //   "pixelsPerUnit": 100, "groundOffset": 0.0,
    //   "parts": { "torso": { "down": { "image": "...png", "pivot": [0.5, 0.0], "offset": [0, 0.3], "layer": 1 },
    //                         "side": { ... }, "up": { ... } }, ... },
    //   "clips": { "idle": { "length": 1.0, "loop": true,
    //                        "tracks": { "torso": [ { "t": 0, "offset": [0, 0.4], "rot": 0, "scale": [1, 1] } ] } } },
    //   "shadow": { "mode": "contact", "radius": 0.35 }
    // }
    // groundOffset: how far the feet are below the node origin (e.g. a physics body centre).
    // Rest offsets and layers are per facing; clip tracks are shared and add to them.
    class TSpriteRigAsset
    {
    public:
        // Null (and a warning) if the file is missing or malformed.
        static std::unique_ptr<TSpriteRigAsset> load( const std::filesystem::path& p_path, TSceneResourceBag& p_bag, TVkGpu& p_gpu );

        [[nodiscard]] const TRigClip* clip( const std::string& p_name ) const;

        // Pose of part p_part at time p_time of p_clip (rest pose if the track is empty).
        [[nodiscard]] TRigKey sample( const TRigClip& p_clip, size_t p_part, float p_time ) const;

        std::vector<std::string>                  m_partNames;
        std::vector<std::array<TRigPartPose, 3>>  m_parts;  // [part][TRigFacing]
        std::unordered_map<std::string, TRigClip> m_clips;

        float             m_groundOffset = 0.0f;
        float             m_radius       = 1.0f;  // bounding radius around the feet, for culling
        TSpriteShadowMode m_shadowMode   = TSpriteShadowMode::Contact;
        float             m_shadowRadius = 0.35f;  // world units

        std::filesystem::path           m_path;
        std::filesystem::file_time_type m_writeTime{};
    };
}  // namespace Tomos
