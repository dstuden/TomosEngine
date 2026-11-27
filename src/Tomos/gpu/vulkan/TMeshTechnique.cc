#include "Tomos/gpu/vulkan/TMeshTechnique.hh"

#include <format>
#include <stdexcept>
#include <string>
#include <string_view>

#include "Tomos/gpu/vulkan/TVkUtil.hh"

namespace Tomos
{
    namespace
    {
        void applyAlphaBlend( VkPipelineColorBlendAttachmentState& p_att )
        {
            p_att.blendEnable         = VK_TRUE;
            p_att.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
            p_att.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
            p_att.colorBlendOp        = VK_BLEND_OP_ADD;
            p_att.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
            p_att.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
            p_att.alphaBlendOp        = VK_BLEND_OP_ADD;
            p_att.colorWriteMask      = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
        }

        void createVariant( const TMeshTechniqueCreateCtx& p_ctx, const std::string& p_vertPath, const std::string& p_fragPath, bool p_skinned, bool p_blend,
                            bool p_depthWrite, std::string_view p_label, VkPipeline& p_out )
        {
            const VkDevice device = p_ctx.m_device;

            VkShaderModule vertMod = VkUtil::loadSpv( device, p_vertPath.c_str() );
            VkShaderModule fragMod = VkUtil::loadSpv( device, p_fragPath.c_str() );

            VkPipelineShaderStageCreateInfo stages[ 2 ]{};
            stages[ 0 ].sType  = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
            stages[ 0 ].stage  = VK_SHADER_STAGE_VERTEX_BIT;
            stages[ 0 ].module = vertMod;
            stages[ 0 ].pName  = "main";
            stages[ 1 ].sType  = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
            stages[ 1 ].stage  = VK_SHADER_STAGE_FRAGMENT_BIT;
            stages[ 1 ].module = fragMod;
            stages[ 1 ].pName  = "main";

            const VkVertexInputBindingDescription staticBindings[] = {
                    { 0, sizeof( float ) * 3, VK_VERTEX_INPUT_RATE_VERTEX },
                    { 1, sizeof( float ) * 2, VK_VERTEX_INPUT_RATE_VERTEX },
                    { 2, sizeof( float ) * 3, VK_VERTEX_INPUT_RATE_VERTEX },
                    { 3, sizeof( float ) * 4, VK_VERTEX_INPUT_RATE_VERTEX },
            };
            const VkVertexInputAttributeDescription staticAttrs[] = {
                    { 0, 0, VK_FORMAT_R32G32B32_SFLOAT, 0 },
                    { 1, 1, VK_FORMAT_R32G32_SFLOAT, 0 },
                    { 2, 2, VK_FORMAT_R32G32B32_SFLOAT, 0 },
                    { 3, 3, VK_FORMAT_R32G32B32A32_SFLOAT, 0 },
            };

            const VkVertexInputBindingDescription skinnedBindings[] = {
                    { 0, sizeof( float ) * 3, VK_VERTEX_INPUT_RATE_VERTEX },    { 1, sizeof( float ) * 2, VK_VERTEX_INPUT_RATE_VERTEX },
                    { 2, sizeof( float ) * 3, VK_VERTEX_INPUT_RATE_VERTEX },    { 3, sizeof( float ) * 4, VK_VERTEX_INPUT_RATE_VERTEX },
                    { 4, sizeof( uint32_t ) * 4, VK_VERTEX_INPUT_RATE_VERTEX }, { 5, sizeof( float ) * 4, VK_VERTEX_INPUT_RATE_VERTEX },
            };
            const VkVertexInputAttributeDescription skinnedAttrs[] = {
                    { 0, 0, VK_FORMAT_R32G32B32_SFLOAT, 0 },    { 1, 1, VK_FORMAT_R32G32_SFLOAT, 0 },     { 2, 2, VK_FORMAT_R32G32B32_SFLOAT, 0 },
                    { 3, 3, VK_FORMAT_R32G32B32A32_SFLOAT, 0 }, { 4, 4, VK_FORMAT_R32G32B32A32_UINT, 0 }, { 5, 5, VK_FORMAT_R32G32B32A32_SFLOAT, 0 },
            };

            VkPipelineVertexInputStateCreateInfo vertexInput{};
            vertexInput.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
            if ( p_skinned )
            {
                vertexInput.vertexBindingDescriptionCount   = 6;
                vertexInput.pVertexBindingDescriptions      = skinnedBindings;
                vertexInput.vertexAttributeDescriptionCount = 6;
                vertexInput.pVertexAttributeDescriptions    = skinnedAttrs;
            }
            else
            {
                vertexInput.vertexBindingDescriptionCount   = 4;
                vertexInput.pVertexBindingDescriptions      = staticBindings;
                vertexInput.vertexAttributeDescriptionCount = 4;
                vertexInput.pVertexAttributeDescriptions    = staticAttrs;
            }

            const VkUtil::TPipelineFixedState fixed = VkUtil::pipelineFixedState( p_ctx.m_samples );

            VkPipelineRasterizationStateCreateInfo raster{};
            raster.sType       = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
            raster.polygonMode = VK_POLYGON_MODE_FILL;
            // Cull mode is dynamic - set per draw from material->doubleSided().
            raster.cullMode  = VK_CULL_MODE_BACK_BIT;
            raster.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
            raster.lineWidth = 1.0f;

            VkPipelineDepthStencilStateCreateInfo depthStencil{};
            depthStencil.sType            = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
            depthStencil.depthTestEnable  = VK_TRUE;
            depthStencil.depthWriteEnable = p_depthWrite ? VK_TRUE : VK_FALSE;
            depthStencil.depthCompareOp   = VK_COMPARE_OP_LESS;

            VkPipelineColorBlendAttachmentState blendAtt{};
            blendAtt.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
            if ( p_blend ) applyAlphaBlend( blendAtt );

            VkPipelineColorBlendStateCreateInfo blend{};
            blend.sType           = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
            blend.attachmentCount = 1;
            blend.pAttachments    = &blendAtt;

            VkPipelineRenderingCreateInfo renderingInfo{};
            renderingInfo.sType                   = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO;
            renderingInfo.colorAttachmentCount    = 1;
            renderingInfo.pColorAttachmentFormats = &g_kHdrFormat;
            renderingInfo.depthAttachmentFormat   = g_kDepthFormat;

            VkGraphicsPipelineCreateInfo pi{};
            pi.sType               = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
            pi.pNext               = &renderingInfo;
            pi.stageCount          = 2;
            pi.pStages             = stages;
            pi.pVertexInputState   = &vertexInput;
            pi.pRasterizationState = &raster;
            pi.pDepthStencilState  = &depthStencil;
            pi.pColorBlendState    = &blend;
            pi.layout              = p_ctx.m_layout;
            fixed.applyTo( pi );

            if ( vkCreateGraphicsPipelines( device, VK_NULL_HANDLE, 1, &pi, nullptr, &p_out ) != VK_SUCCESS )
                throw std::runtime_error( std::format( "[TMeshTechnique] Failed to create {} pipeline", p_label ) );

            vkDestroyShaderModule( device, vertMod, nullptr );
            vkDestroyShaderModule( device, fragMod, nullptr );
        }
    }  // namespace

    void createMeshTechniquePipelines( const TMeshTechniqueCreateCtx& p_ctx, const TMeshTechniqueDesc& p_desc, TMeshTechniquePipelines& p_out )
    {
        const std::string vert     = VkUtil::resolveShaderPath( p_desc.m_vertSpv );
        const std::string frag     = VkUtil::resolveShaderPath( p_desc.m_fragSpv );
        const bool        skinned  = !p_desc.m_skinnedVertSpv.empty();
        const std::string skinVert = skinned ? VkUtil::resolveShaderPath( p_desc.m_skinnedVertSpv ) : std::string{};

        if ( p_desc.m_opaque )
        {
            createVariant( p_ctx, vert, frag, false, false, true, p_desc.m_name, p_out.m_opaque );
            if ( skinned ) createVariant( p_ctx, skinVert, frag, true, false, true, p_desc.m_name, p_out.m_skinnedOpaque );
        }
        if ( p_desc.m_blend )
        {
            createVariant( p_ctx, vert, frag, false, true, false, p_desc.m_name, p_out.m_blend );
            if ( skinned ) createVariant( p_ctx, skinVert, frag, true, true, false, p_desc.m_name, p_out.m_skinnedBlend );
        }
    }
}  // namespace Tomos
