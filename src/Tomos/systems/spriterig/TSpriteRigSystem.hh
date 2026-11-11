#pragma once

#include <filesystem>
#include <glm/glm.hpp>
#include <memory>
#include <string>
#include <unordered_map>

#include "Tomos/systems/TSystem.hh"
#include "Tomos/systems/spriterig/TSpriteRigAsset.hh"
#include "Tomos/systems/spriterig/TSpriteRigComponent.hh"

namespace Tomos
{
    class TScene;
    class TSceneNode;
    class TVkGpu;
    struct TFrameState;

    // Plays sprite rigs into the frame's sprite buffer (one record per part, plus a body
    // shadow), facing the camera-relative direction of each rig's heading. Rig JSON files hot-reload.
    class TSpriteRigSystem : public TTypedSystem<TSpriteRigComponent>
    {
    public:
        void bind( const TSystemContext& p_ctx ) override
        {
            m_scene = p_ctx.m_scene;
            m_gpu   = p_ctx.m_gpu;
        }

        void componentCreated( TSceneNode& p_node, TComponent& p_component ) override;
        void componentDestroyed( TSceneNode& p_node, TComponent& p_component ) override;

        void update( float p_dt ) override;

        // Must run after TSpriteSystem::populate (appends to its buffer and batches).
        void populate( TFrameState& p_state ) const;

        // Loaded rig for p_path (loaded on first use), or null.
        const TSpriteRigAsset* rig( const std::string& p_path ) const;

    private:
        void hotReload();
        // Drop rig assets (they hold bag images) when the resource bag is cleared.
        void syncBagGeneration() const;

        TScene* m_scene = nullptr;
        TVkGpu* m_gpu   = nullptr;

        struct TRigEntry
        {
            TSceneNode* m_node = nullptr;
            glm::vec3   m_lastPos{ 0.0f };  // for m_faceMovement
            bool        m_hasLastPos = false;
        };

        std::unordered_map<TSpriteRigComponent*, TRigEntry>                       m_rigs;
        mutable std::unordered_map<std::string, std::unique_ptr<TSpriteRigAsset>> m_assets;  // by m_rigPath; null = failed
        mutable std::unordered_map<std::string, std::filesystem::file_time_type>  m_failedWriteTimes;
        mutable uint64_t                                                          m_bagGen      = 0;
        float                                                                     m_reloadTimer = 0.0f;
    };
}  // namespace Tomos
