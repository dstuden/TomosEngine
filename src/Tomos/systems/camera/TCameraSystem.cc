#include "Tomos/systems/camera/TCameraSystem.hh"

#include <cstdint>
#include <glm/gtc/matrix_transform.hpp>

#include "Tomos/core/scene/TSceneNode.hh"
#include "Tomos/gpu/vulkan/TVkPass.hh"
#include "Tomos/util/logger/TLogger.hh"

namespace Tomos
{
    void TCameraSystem::componentCreated( TSceneNode& p_node, TComponent& p_component )
    {
        auto& cc         = dynamic_cast<TCameraComponent&>( p_component );
        m_cameras[ &cc ] = &p_node;
    }

    void TCameraSystem::componentDestroyed( TSceneNode& /*p_node*/, TComponent& p_component )
    {
        auto& cc = dynamic_cast<TCameraComponent&>( p_component );
        m_cameras.erase( &cc );
        if ( m_active == &cc )
        {
            m_active     = nullptr;
            m_activeNode = nullptr;
        }
    }

    void TCameraSystem::lateUpdate( float /*p_dt*/ )
    {
        m_active     = nullptr;
        m_activeNode = nullptr;

        TCameraComponent* bestCc   = nullptr;
        TSceneNode*       bestNode = nullptr;
        uint32_t          tied     = 0;
        for ( auto& [ cc, node ] : m_cameras )
        {
            if ( !cc->m_active || node == nullptr ) continue;
            if ( bestCc == nullptr || cc->m_priority > bestCc->m_priority )
                tied = 1;
            else if ( cc->m_priority == bestCc->m_priority )
                ++tied;
            else
                continue;
            if ( tied > 1 && node->m_id >= bestNode->m_id ) continue;
            bestCc   = cc;
            bestNode = node;
        }

        if ( tied > 1 )
            TLOG_WARN_ONCE() << "[TCameraSystem] " << tied << " active cameras share priority " << bestCc->m_priority << " - using lowest node id "
                             << bestNode->m_id << " ('" << bestNode->m_name << "')";

        m_active     = bestCc;
        m_activeNode = bestNode;
    }

    std::optional<TRay> TCameraSystem::screenRay( glm::vec2 p_pixel, glm::vec2 p_viewport ) const
    {
        if ( m_active == nullptr || m_activeNode == nullptr || p_viewport.x <= 0.0f || p_viewport.y <= 0.0f ) return std::nullopt;
        const glm::mat4 viewProjInv = m_activeNode->worldMatrix() * m_active->projMatrixInv( p_viewport.x / p_viewport.y );
        return screenToWorldRay( viewProjInv, p_pixel / p_viewport * 2.0f - 1.0f );
    }

    std::optional<glm::vec2> TCameraSystem::worldToScreen( const glm::vec3& p_world, glm::vec2 p_viewport ) const
    {
        if ( m_active == nullptr || m_activeNode == nullptr || p_viewport.x <= 0.0f || p_viewport.y <= 0.0f ) return std::nullopt;
        const glm::mat4 viewProj = m_active->projMatrix( p_viewport.x / p_viewport.y ) * m_activeNode->m_transform.getGlobalInvMatrix();
        const auto      ndc      = worldToNdc( viewProj, p_world );
        if ( !ndc ) return std::nullopt;
        return ( glm::vec2( *ndc ) * 0.5f + 0.5f ) * p_viewport;
    }

    void TCameraSystem::populate( TFrameState& p_state, const TPopulateCtx& p_ctx )
    {
        if ( m_active == nullptr || m_activeNode == nullptr ) return;

        p_state.m_view        = m_activeNode->m_transform.getGlobalInvMatrix();
        p_state.m_viewInv     = m_activeNode->m_transform.getGlobalMatrix();
        p_state.m_proj        = m_active->projMatrix( p_ctx.m_aspect );
        p_state.m_projInv     = m_active->projMatrixInv( p_ctx.m_aspect );
        p_state.m_viewProj    = p_state.m_proj * p_state.m_view;
        p_state.m_viewProjInv = glm::inverse( p_state.m_viewProj );
        p_state.m_near        = m_active->m_near;
        p_state.m_far         = m_active->m_far;
    }
}  // namespace Tomos
