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

    struct TRigPartPose
    {
        const TVkImage* m_image = nullptr;
        glm::vec2       m_size{ 1.0f };
        glm::vec2       m_pivot{ 0.5f };
        glm::vec2       m_offset{ 0.0f };
        int             m_layer = 0;
    };

    struct TRigKey
    {
        float     m_t = 0.0f;
        glm::vec2 m_offset{ 0.0f };
        float     m_rotation = 0.0f;
        glm::vec2 m_scale{ 1.0f };
    };

    struct TRigClip
    {
        float                             m_length = 1.0f;
        bool                              m_loop   = true;
        std::vector<std::vector<TRigKey>> m_tracks;
    };

    struct TRigPoseDesc
    {
        std::string m_image;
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
        std::unordered_map<std::string, std::vector<TRigKeyDesc>> m_tracks;
    };

    struct TRigShadowDesc
    {
        TSpriteShadowMode m_mode   = TSpriteShadowMode::Contact;
        float             m_radius = 0.35f;
    };

    struct TRigDesc
    {
        float                                         m_pixelsPerUnit = 100.0f;
        float                                         m_groundOffset  = 0.0f;
        std::unordered_map<std::string, TRigPartDesc> m_parts;
        std::unordered_map<std::string, TRigClipDesc> m_clips;
        TRigShadowDesc                                m_shadow;
    };

    class TSpriteRigAsset
    {
    public:
        static std::unique_ptr<TSpriteRigAsset> load( const std::filesystem::path& p_path, TSceneResourceBag& p_bag, TVkGpu& p_gpu );

        [[nodiscard]] const TRigClip* clip( const std::string& p_name ) const;

        [[nodiscard]] TRigKey sample( const TRigClip& p_clip, size_t p_part, float p_time ) const;

        std::vector<std::string>                  m_partNames;
        std::vector<std::array<TRigPartPose, 3>>  m_parts;
        std::unordered_map<std::string, TRigClip> m_clips;

        float             m_groundOffset = 0.0f;
        float             m_radius       = 1.0f;
        TSpriteShadowMode m_shadowMode   = TSpriteShadowMode::Contact;
        float             m_shadowRadius = 0.35f;

        std::filesystem::path           m_path;
        std::filesystem::file_time_type m_writeTime{};
    };
}
