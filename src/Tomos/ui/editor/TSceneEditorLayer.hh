#pragma once

#include <array>
#include <memory>
#include <string>

#include "Tomos/gpu/vulkan/TVkGpu.hh"
#include "Tomos/ui/TUiLayer.hh"
#include "Tomos/ui/editor/TSceneEditorContext.hh"

namespace Tomos
{
    class TSceneEditorLayer : public TUiLayer
    {
    public:
        explicit TSceneEditorLayer( TScene& p_scene, std::string p_scenePath );
        ~TSceneEditorLayer() override;

        [[nodiscard]] TSceneEditorContext&       context() { return m_ctx; }
        [[nodiscard]] const TSceneEditorContext& context() const { return m_ctx; }

    protected:
        void onAttach() override;
        void onDetach() override;
        void onUi( float p_dt ) override;

    private:
        void drawMenuBar();
        void drawDockspace();
        void syncSceneFromManager();
        void syncSceneTexture();
        void syncRenderExtent();
        void clearRegisteredTextures();
        void saveScene();
        void loadScene();
        void handleCursorToggle();

        TSceneEditorContext m_ctx;
        // One ImGui descriptor per FIF scene-color slot - switch, don't free/realloc each frame.
        std::array<void*, g_kFramesInFlight> m_slotTex{};
        uint32_t                             m_texWidth           = 0;
        uint32_t                             m_texHeight          = 0;
        uint32_t                             m_texGeneration      = 0;
        uint64_t                             m_texValidAfterFrame = 0;  // bind sceneColor only after the rebuild frame
        bool                                 m_tabWasDown         = false;
        uint32_t                             m_pendingWidth       = 0;
        uint32_t                             m_pendingHeight      = 0;
        int                                  m_pendingStable      = 0;
        // After requestRenderExtent, skip rebinding until startFrame applies it.
        uint32_t m_awaitExtentW = 0;
        uint32_t m_awaitExtentH = 0;
        bool     m_layoutBuilt  = false;
    };
}  // namespace Tomos
