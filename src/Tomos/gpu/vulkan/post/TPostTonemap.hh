#pragma once

#include <array>

#include "Tomos/gpu/TColorGrade.hh"
#include "Tomos/gpu/vulkan/TVkGpu.hh"
#include "Tomos/gpu/vulkan/post/TPostEffect.hh"
#include "Tomos/util/reflect/TReflectAttr.hh"

namespace Tomos
{
    class TPostTonemap : public TPostEffect, public TColorGrade
    {
    public:
        TPostTonemap() { m_enabled = true; }
        ~TPostTonemap() override { destroy(); }

        [[nodiscard]] const char* name() const override { return "Tonemap"; }

        void onResize( const TPostContext& p_ctx ) override;
        void record( VkCommandBuffer p_cmd, TPostContext& p_ctx ) override;
        void destroy() override;

        // Base TColorGrade is the default grade; a scene TColorGradeComponent overrides it.
        TOMOS_ANN( Reflect::UiColor{} ) glm::vec3 m_tint                      = glm::vec3( 1.0f );
        TOMOS_ANN( Reflect::UiRange{ 0.0f, 1.5f } ) float m_vignetteRadius    = 0.45f;  // aspect-corrected distance from centre
        TOMOS_ANN( Reflect::UiRange{ 0.01f, 1.5f } ) float m_vignetteSoftness = 0.6f;
        TOMOS_ANN( Reflect::UiColor{} ) glm::vec3 m_vignetteColor             = glm::vec3( 0.0f );

    private:
        static constexpr uint32_t g_kFrames = g_kFramesInFlight;

        VkDevice                               m_device  = VK_NULL_HANDLE;
        VkDescriptorSetLayout                  m_layout  = VK_NULL_HANDLE;
        VkPipelineLayout                       m_pipeLay = VK_NULL_HANDLE;
        VkPipeline                             m_pipe    = VK_NULL_HANDLE;
        std::array<VkDescriptorSet, g_kFrames> m_sets{};
    };
}  // namespace Tomos
