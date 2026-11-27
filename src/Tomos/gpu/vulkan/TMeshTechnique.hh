#pragma once

#include <cstdint>
#include <string>
#include <vulkan/vulkan.h>

namespace Tomos
{
    enum class TMeshTechniqueId : uint32_t
    {
        Forward = 0,
    };

    struct TMeshTechniqueDesc
    {
        std::string m_name;
        std::string m_vertSpv;
        std::string m_fragSpv;
        std::string m_skinnedVertSpv;
        bool        m_opaque = true;
        bool        m_blend  = true;
    };

    // Unsupported slots stay VK_NULL_HANDLE; drawMesh skips.
    struct TMeshTechniquePipelines
    {
        VkPipeline m_opaque        = VK_NULL_HANDLE;
        VkPipeline m_blend         = VK_NULL_HANDLE;
        VkPipeline m_skinnedOpaque = VK_NULL_HANDLE;
        VkPipeline m_skinnedBlend  = VK_NULL_HANDLE;

        [[nodiscard]] VkPipeline pick( bool p_blend, bool p_skinned ) const
        {
            if ( p_skinned ) return p_blend ? m_skinnedBlend : m_skinnedOpaque;
            return p_blend ? m_blend : m_opaque;
        }

        void destroyAll( VkDevice p_device )
        {
            auto destroy = [ & ]( VkPipeline& p_p )
            {
                if ( p_p != VK_NULL_HANDLE )
                {
                    vkDestroyPipeline( p_device, p_p, nullptr );
                    p_p = VK_NULL_HANDLE;
                }
            };
            destroy( m_opaque );
            destroy( m_blend );
            destroy( m_skinnedOpaque );
            destroy( m_skinnedBlend );
        }
    };

    struct TMeshTechniqueCreateCtx
    {
        VkDevice              m_device  = VK_NULL_HANDLE;
        VkPipelineLayout      m_layout  = VK_NULL_HANDLE;
        VkSampleCountFlagBits m_samples = VK_SAMPLE_COUNT_1_BIT;
    };

    void createMeshTechniquePipelines( const TMeshTechniqueCreateCtx& p_ctx, const TMeshTechniqueDesc& p_desc, TMeshTechniquePipelines& p_out );
}  // namespace Tomos
