#pragma once

#include <cstdint>
#include <glm/glm.hpp>
#include <optional>
#include <unordered_map>

#include "Tomos/systems/TSystem.hh"
#include "Tomos/systems/camera/TCameraComponent.hh"
#include "Tomos/util/math/TRay.hh"

namespace Tomos
{
    class TCameraSystem : public TTypedSystem<TCameraComponent>
    {
    public:
        void componentCreated( TSceneNode& p_node, TComponent& p_component ) override;
        void componentDestroyed( TSceneNode& p_node, TComponent& p_component ) override;

        void lateUpdate( float p_dt ) override;

        void populate( TFrameState& p_state, const TPopulateCtx& p_ctx ) override;

        [[nodiscard]] TSystemPhaseMask pausedPhases() const override { return phaseMask( TSystemPhase::Late ); }

        [[nodiscard]] bool              hasActiveCamera() const { return m_active != nullptr; }
        [[nodiscard]] TCameraComponent* activeCamera() const { return m_active; }
        [[nodiscard]] TSceneNode*       activeCameraNode() const { return m_activeNode; }

        [[nodiscard]] std::optional<TRay>      screenRay( glm::vec2 p_pixel, glm::vec2 p_viewport ) const;
        [[nodiscard]] std::optional<glm::vec2> worldToScreen( const glm::vec3& p_world, glm::vec2 p_viewport ) const;

    private:
        std::unordered_map<TCameraComponent*, TSceneNode*> m_cameras;
        TCameraComponent*                                  m_active     = nullptr;
        TSceneNode*                                        m_activeNode = nullptr;
    };
}  // namespace Tomos
