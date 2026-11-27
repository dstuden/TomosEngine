#pragma once

#include <cstdint>
#include <vulkan/vulkan.h>

namespace Tomos
{
    struct TFrameState;

    enum class TRenderStage
    {
        AfterOpaque,
        AfterTransparent,
    };

    struct TRenderTargetInfo
    {
        VkFormat              m_colorFormat = VK_FORMAT_UNDEFINED;
        VkFormat              m_depthFormat = VK_FORMAT_UNDEFINED;
        VkSampleCountFlagBits m_samples     = VK_SAMPLE_COUNT_1_BIT;
        VkExtent2D            m_extent{};
        VkPipelineLayout      m_forwardLayout  = VK_NULL_HANDLE;
        VkDescriptorSetLayout m_sceneSetLayout = VK_NULL_HANDLE;
    };

    struct TRenderHookCtx
    {
        uint32_t           m_frameIndex = 0;
        const TFrameState& m_state;
        VkDescriptorSet    m_sceneSet = VK_NULL_HANDLE;
        VkExtent2D         m_extent{};
    };

    class TRenderHook
    {
    public:
        virtual ~TRenderHook() = default;

        virtual void onTargetsChanged( const TRenderTargetInfo& /*p_info*/, bool /*p_pipelinesChanged*/ ) {}

        virtual void record( VkCommandBuffer p_cmd, const TRenderHookCtx& p_ctx ) = 0;

        virtual void destroy() {}
    };
}  // namespace Tomos
