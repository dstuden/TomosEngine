#include "Tomos/gpu/vulkan/post/TPostTonemap.hh"

#include <algorithm>

#include "Tomos/gpu/vulkan/TVkGpu.hh"
#include "Tomos/gpu/vulkan/TVkUtil.hh"
#include "Tomos/gpu/vulkan/post/TPostUtil.hh"

namespace Tomos
{
    namespace
    {
        // Mirrors the push block in tonemap.frag.
        struct TGradePush
        {
            glm::vec4 m_exposureContrastSaturation;  // xyz; w = vignette strength
            glm::vec4 m_lift;
            glm::vec4 m_gamma;
            glm::vec4 m_gain;
            glm::vec4 m_tint;
            glm::vec4 m_vignetteColor;
            glm::vec4 m_vignetteShape;  // x radius, y softness, z aspect (w/h)
        };
        static_assert( sizeof( TGradePush ) <= 128 );
    }  // namespace

    void TPostTonemap::onResize( const TPostContext& p_ctx )
    {
        m_device = p_ctx.m_gpu->device();

        if ( m_pipe == VK_NULL_HANDLE )
        {
            VkDescriptorSetLayoutBinding binding{};
            binding.binding         = 0;
            binding.descriptorType  = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            binding.descriptorCount = 1;
            binding.stageFlags      = VK_SHADER_STAGE_FRAGMENT_BIT;

            VkDescriptorSetLayoutCreateInfo li{};
            li.sType        = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
            li.bindingCount = 1;
            li.pBindings    = &binding;
            vkCreateDescriptorSetLayout( m_device, &li, nullptr, &m_layout );

            const VkPushConstantRange  push{ VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof( TGradePush ) };
            VkPipelineLayoutCreateInfo pl{};
            pl.sType                  = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
            pl.setLayoutCount         = 1;
            pl.pSetLayouts            = &m_layout;
            pl.pushConstantRangeCount = 1;
            pl.pPushConstantRanges    = &push;
            vkCreatePipelineLayout( m_device, &pl, nullptr, &m_pipeLay );

            m_pipe = PostUtil::createFullscreenPipeline( m_device, m_pipeLay, "tonemap.frag.spv", p_ctx.m_outputFormat );
            for ( uint32_t i = 0; i < g_kFrames; ++i ) m_sets[ i ] = PostUtil::allocSet( m_device, p_ctx.m_gpu->descPool(), m_layout );
        }
        else
        {
            vkDestroyPipeline( m_device, m_pipe, nullptr );
            m_pipe = PostUtil::createFullscreenPipeline( m_device, m_pipeLay, "tonemap.frag.spv", p_ctx.m_outputFormat );
        }
    }

    void TPostTonemap::record( VkCommandBuffer p_cmd, TPostContext& p_ctx )
    {
        const uint32_t fi = p_ctx.m_frameIndex % g_kFrames;

        // Editor scene-color: prior frame sampled (SHADER_READ). Swapchain: prior
        // color write (+ acquire semaphore). Cover both before discarding.
        VkUtil::imageBarrier( p_cmd, p_ctx.m_outputImage, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                              VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                              VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
                              VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT );

        PostUtil::writeCombinedImage( m_device, m_sets[ fi ], 0, *p_ctx.m_hdr );

        PostUtil::beginColorPass( p_cmd, p_ctx.m_outputView, p_ctx.m_extent, VK_ATTACHMENT_LOAD_OP_DONT_CARE );
        vkCmdBindPipeline( p_cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_pipe );
        vkCmdBindDescriptorSets( p_cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_pipeLay, 0, 1, &m_sets[ fi ], 0, nullptr );

        const float        aspect = static_cast<float>( p_ctx.m_extent.width ) / static_cast<float>( std::max( p_ctx.m_extent.height, 1u ) );
        const TColorGrade& g      = p_ctx.m_grade != nullptr ? *p_ctx.m_grade : static_cast<const TColorGrade&>( *this );
        const TGradePush   push{
                { g.m_exposure, g.m_contrast, g.m_saturation, g.m_vignette },
                glm::vec4( g.m_lift, 0.0f ),
                glm::vec4( glm::max( g.m_gamma, glm::vec3( 0.01f ) ), 0.0f ),
                glm::vec4( g.m_gain, 0.0f ),
                glm::vec4( m_tint, 0.0f ),
                glm::vec4( m_vignetteColor, 0.0f ),
                { m_vignetteRadius, glm::max( m_vignetteSoftness, 0.01f ), aspect, 0.0f },
        };
        vkCmdPushConstants( p_cmd, m_pipeLay, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof( push ), &push );
        vkCmdDraw( p_cmd, 3, 1, 0, 0 );
        vkCmdEndRendering( p_cmd );
    }

    void TPostTonemap::destroy()
    {
        if ( m_device == VK_NULL_HANDLE ) return;
        vkDestroyPipeline( m_device, m_pipe, nullptr );
        vkDestroyPipelineLayout( m_device, m_pipeLay, nullptr );
        vkDestroyDescriptorSetLayout( m_device, m_layout, nullptr );
        m_pipe    = VK_NULL_HANDLE;
        m_pipeLay = VK_NULL_HANDLE;
        m_layout  = VK_NULL_HANDLE;
        m_sets    = {};
        m_device  = VK_NULL_HANDLE;
    }
}  // namespace Tomos
