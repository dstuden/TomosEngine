#pragma once

#include <cstdint>
#include <functional>
#include <imgui.h>
#include <memory>
#include <string>

#include "Tomos/core/app/TApplication.hh"
#include "Tomos/core/scene/TScene.hh"
#include "Tomos/core/scene/TSceneResourceBag.hh"

namespace Tomos
{
    enum class TGizmoMode : int
    {
        Translate = 0,
        Rotate    = 1,
        Scale     = 2,
    };

    // Shared status cell so async onComplete can weak_ptr it and no-op if the editor is gone.
    struct TEditorStatusToken
    {
        std::string m_text;
    };

    struct TSceneEditorContext
    {
        TScene*            m_scene      = nullptr;
        TSceneResourceBag* m_bag        = nullptr;
        uint64_t           m_selectedId = 0;
        std::string        m_scenePath;
        std::shared_ptr<TEditorStatusToken> m_statusToken = std::make_shared<TEditorStatusToken>();

        void setStatus( std::string p_msg ) { m_statusToken->m_text = std::move( p_msg ); }
        [[nodiscard]] const std::string& status() const { return m_statusToken->m_text; }
        [[nodiscard]] std::weak_ptr<TEditorStatusToken> statusWeak() const { return m_statusToken; }

        bool m_showHierarchy = true;
        bool m_showInspector = true;
        bool m_showViewport  = true;
        bool m_showAssets    = true;
        bool m_showRenderer  = true;
        bool m_showPhysics   = true;
        bool m_showConsole   = true;
        bool m_showPerformance = false;

        bool m_perfCapture            = false;
        bool m_perfCaptureInitialized = false;
        bool m_perfFreeze             = false;

        bool m_playing = true;

        ImTextureID m_sceneTexture = 0;
        ImVec2      m_viewportPos{ 0.0f, 0.0f };
        ImVec2      m_viewportSize{ 0.0f, 0.0f };
        uint32_t    m_desiredWidth    = 0;
        uint32_t    m_desiredHeight   = 0;
        bool        m_viewportHovered = false;
        bool        m_viewportFocused = false;

        TGizmoMode m_gizmoMode        = TGizmoMode::Translate;
        bool       m_gizmoLocal       = true;
        bool       m_overlaySelection = true;
        bool       m_overlayColliders = true;
        bool       m_overlayVelocity  = false;
        bool       m_overlayLights    = true;

        std::function<void()> m_afterLoad;

        [[nodiscard]] TSceneNode* selectedNode() const
        {
            if ( m_scene == nullptr || m_selectedId == 0 ) return nullptr;
            return m_scene->findById( m_selectedId );
        }

        void select( uint64_t p_id ) { m_selectedId = p_id; }
        void clearSelection() { m_selectedId = 0; }

        void syncSimulationFlag() const
        {
            TApplication::get().sceneManager().setSimulationPlaying( m_playing );
            // Freeze shader / wall clock with ECS when paused in the editor.
            TApplication::get().time().setPaused( !m_playing );
        }
    };
}  // namespace Tomos
