#pragma once

#include <cstdint>
#include <limits>
#include <unordered_map>
#include <utility>
#include <vector>

#include "Tomos/systems/TSystem.hh"
#include "Tomos/systems/asset/TAssetHandles.hh"
#include "Tomos/systems/sprite/TSpriteComponent.hh"
#include "Tomos/util/math/TFrustum.hh"

namespace Tomos
{
    class TScene;
    class TSceneNode;
    class TSpriteInstancesComponent;
    class TVkGpu;

    class TSpriteSystem : public TTypedSystem<TSpriteComponent>
    {
    public:
        void bind( const TSystemContext& p_ctx ) override
        {
            m_scene = p_ctx.m_scene;
            m_gpu   = p_ctx.m_gpu;
        }

        void componentCreated( TSceneNode& p_node, TComponent& p_component ) override;
        void componentDestroyed( TSceneNode& p_node, TComponent& p_component ) override;

        // Grid upkeep; also runs while the simulation is paused (editor).
        void lateUpdate( float p_dt ) override;

        void populate( TFrameState& p_state, const TPopulateCtx& p_ctx ) override;

        [[nodiscard]] TSystemPhaseMask pausedPhases() const override { return phaseMask( TSystemPhase::Late ); }

    private:
        using TSpriteRef = std::pair<TSpriteComponent*, TSceneNode*>;

        void syncBagGeneration();

        // Static sprites live in a uniform XZ grid; populate() visits only cells near the camera.
        void addToGrid( TSpriteComponent* p_sprite, TSceneNode* p_node );
        // p_shrinkBounds: recompute the band/max size later (false when re-filing right away).
        void removeFromGrid( TSpriteComponent* p_sprite, bool p_shrinkBounds = true );
        void growBounds( const TSpriteComponent& p_sprite, const TSceneNode& p_node );

        struct TGridCell
        {
            TSceneNode* m_node    = nullptr;
            int64_t     m_key     = 0;
            uint32_t    m_version = 0;  // node globalVersion when filed
        };

        // Instance batches: local bounds of the positions, recomputed when the revision changes.
        struct TInstanced
        {
            TSceneNode* m_node     = nullptr;
            uint32_t    m_revision = UINT32_MAX;
            TAABB       m_localBounds{};
        };

        TScene* m_scene = nullptr;
        TVkGpu* m_gpu   = nullptr;

        TResourceGeneration                                m_bagGen = 0;
        std::unordered_map<TSpriteComponent*, TSceneNode*> m_sprites;  // all sprites

        std::unordered_map<TSpriteComponent*, TSceneNode*>         m_dynamic;  // not in the grid
        std::unordered_map<TSpriteInstancesComponent*, TInstanced> m_instanced;  // not in the grid either
        std::unordered_map<TSpriteComponent*, TGridCell>           m_gridCell;  // static sprite -> cell
        std::unordered_map<int64_t, std::vector<TSpriteRef>>       m_grid;
        float                                                      m_maxStaticSize = 0.0f;
        float                                                      m_bandMin       = std::numeric_limits<float>::max();  // Y span of static sprites
        float                                                      m_bandMax       = std::numeric_limits<float>::lowest();
        bool                                                       m_boundsDirty   = false;

        std::vector<uint32_t> m_slotMarks;
        uint32_t              m_markEpoch = 0;
    };
}  // namespace Tomos
