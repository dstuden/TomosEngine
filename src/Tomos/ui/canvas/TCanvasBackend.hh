#pragma once

#include <array>
#include <vector>

#include "Tomos/gpu/vulkan/TVkBuffer.hh"
#include "Tomos/gpu/vulkan/TVkGpu.hh"
#include "Tomos/ui/TUiBackend.hh"
#include "Tomos/ui/canvas/TCanvas.hh"

struct GLFWwindow;

namespace Tomos
{
    class TVkGpu;
    class TVkImage;

    // Screen-space textured UI drawn after tonemap.
    class TCanvasBackend : public TUiBackend
    {
    public:
        TCanvasBackend()           = default;
        ~TCanvasBackend() override = default;

        void init( TVkGpu& p_gpu, GLFWwindow* p_window ) override;
        void shutdown() override;
        void newFrame() override;
        void render( VkCommandBuffer p_cmd ) override;
        void abandonFrame() override;

        [[nodiscard]] bool wantsMouse() const override { return m_wantsMouse; }
        [[nodiscard]] bool wantsKeyboard() const override { return m_wantsKeyboard; }

        void setWantsMouse( bool p_v ) { m_wantsMouse = p_v; }
        void setWantsKeyboard( bool p_v ) { m_wantsKeyboard = p_v; }

        [[nodiscard]] TCanvas&       canvas() { return m_canvas; }
        [[nodiscard]] const TCanvas& canvas() const { return m_canvas; }

        [[nodiscard]] TVkGpu* gpu() const { return m_gpu; }

    private:
        void       destroyPipeline();
        void       createPipeline();
        TVkBuffer& vertexBuffer( size_t p_bytes );

        TVkGpu* m_gpu           = nullptr;
        bool    m_initialized   = false;
        bool    m_frameOpen     = false;
        bool    m_wantsMouse    = false;
        bool    m_wantsKeyboard = false;

        TCanvas m_canvas;

        VkPipelineLayout m_pipeLayout = VK_NULL_HANDLE;
        VkPipeline       m_pipeline   = VK_NULL_HANDLE;

        // per frame in flight
        struct TVertexSlot
        {
            TVkBuffer m_buffer;
            size_t    m_capacity = 0;
        };
        std::array<TVertexSlot, g_kFramesInFlight> m_vertexSlots;
    };
}  // namespace Tomos
