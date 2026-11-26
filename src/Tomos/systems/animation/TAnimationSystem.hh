#pragma once

#include <glm/gtc/quaternion.hpp>
#include <unordered_map>
#include <vector>

#include "Tomos/systems/TSystem.hh"
#include "Tomos/systems/animation/TAnimatorComponent.hh"

namespace Tomos
{
    class TAssetSystem;
    class TSceneNode;

    // Runs in update() before computeTransforms.
    class TAnimationSystem : public TTypedSystem<TAnimatorComponent>
    {
    public:
        void bind( const TSystemContext& p_ctx ) override { m_assets = p_ctx.m_assets; }

        void componentCreated( TSceneNode& p_node, TComponent& p_component ) override;
        void componentDestroyed( TSceneNode& p_node, TComponent& p_component ) override;

        void update( float p_dt ) override;

        [[nodiscard]] TSystemPhaseMask pausedPhases() const override { return phaseMask( TSystemPhase::Update ); }

        // Nested pose type used by .cc sampling helpers (anonymous namespace).
        struct TJointPose
        {
            bool      m_hasT = false;
            bool      m_hasR = false;
            bool      m_hasS = false;
            glm::vec3 m_t{ 0.0f };
            glm::quat m_r{ 1.0f, 0.0f, 0.0f, 0.0f };
            glm::vec3 m_s{ 1.0f };
        };

    private:
        TAssetSystem*                                        m_assets = nullptr;
        std::unordered_map<TAnimatorComponent*, TSceneNode*> m_animators;
        std::vector<TJointPose>                              m_fromPose;
        std::vector<TJointPose>                              m_toPose;
    };
}  // namespace Tomos
