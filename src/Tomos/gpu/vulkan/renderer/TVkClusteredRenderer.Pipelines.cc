#include "Tomos/gpu/vulkan/renderer/TVkClusteredRenderer.hh"

#include <cassert>
#include <fstream>
#include <stdexcept>
#include <string>
#include <vector>

#include "Tomos/gpu/vulkan/TMeshTechnique.hh"
#include "Tomos/gpu/vulkan/TVkGpu.hh"
#include "Tomos/gpu/vulkan/TVkUtil.hh"

namespace Tomos
{
    void TVkClusteredRenderer::destroyGraphicsPipelines()
    {
        const VkDevice device  = m_gpu.device();
        auto           destroy = [ & ]( VkPipeline& p_p )
        {
            if ( p_p != VK_NULL_HANDLE )
            {
                vkDestroyPipeline( device, p_p, nullptr );
                p_p = VK_NULL_HANDLE;
            }
        };
        destroy( m_shadowPipeline );
        destroy( m_skinnedShadowPipeline );
        destroy( m_shadowSpritePipeline );
        destroy( m_cullPipeline );
        for ( auto& tech : m_meshTechniques ) tech.destroyAll( device );
        destroy( m_spriteCutoutPipeline );
        destroy( m_spriteBlendPipeline );
        destroy( m_particleSimPipeline );
        destroy( m_particlePipeline );
    }

    void TVkClusteredRenderer::createPipelines()
    {
        createPipelineLayouts();
        addTechniqueDesc( { .m_name = "forward", .m_vertSpv = "forward.vert.spv", .m_fragSpv = "forward.frag.spv", .m_skinnedVertSpv = "skinned.vert.spv" } );
        createGraphicsPipelines();
    }

    TMeshTechniqueId TVkClusteredRenderer::addTechniqueDesc( const TMeshTechniqueDesc& p_desc )
    {
        const TMeshTechniqueId id{ static_cast<uint32_t>( m_techniqueDescs.size() ) };
        m_techniqueDescs.push_back( p_desc );
        m_techniqueByName.emplace( p_desc.m_name, id );
        return id;
    }

    TMeshTechniqueCreateCtx TVkClusteredRenderer::techniqueCtx() const
    {
        return { .m_device = m_gpu.device(), .m_layout = m_forwardPipeLayout, .m_samples = m_msaaSamples };
    }

    TMeshTechniqueId TVkClusteredRenderer::registerMeshTechnique( const TMeshTechniqueDesc& p_desc )
    {
        if ( const auto existing = findMeshTechnique( p_desc.m_name ) ) return *existing;
        assert( !m_gpu.frameOpen() && "registerMeshTechnique must run outside an open frame" );

        TMeshTechniquePipelines pipelines;
        createMeshTechniquePipelines( techniqueCtx(), p_desc, pipelines );
        m_meshTechniques.push_back( pipelines );
        return addTechniqueDesc( p_desc );
    }

    std::optional<TMeshTechniqueId> TVkClusteredRenderer::findMeshTechnique( std::string_view p_name ) const
    {
        const auto it = m_techniqueByName.find( p_name );
        if ( it == m_techniqueByName.end() ) return std::nullopt;
        return it->second;
    }

    void TVkClusteredRenderer::createPipelineLayouts()
    {
        const VkDevice device = m_gpu.device();

        {
            const VkDescriptorSetLayout setLayouts[] = { m_sceneLayout, m_gpu.layouts().m_material, m_textureTable.layout() };
            VkPipelineLayoutCreateInfo  li{};
            li.sType          = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
            li.setLayoutCount = 3;
            li.pSetLayouts    = setLayouts;
            if ( vkCreatePipelineLayout( device, &li, nullptr, &m_forwardPipeLayout ) != VK_SUCCESS )
                throw std::runtime_error( "[TVkClusteredRenderer] Failed to create forward pipeline layout" );
        }
        {
            VkPushConstantRange        push{ VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof( glm::mat4 ) };
            VkPipelineLayoutCreateInfo li{};
            li.sType                  = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
            li.setLayoutCount         = 1;
            li.pSetLayouts            = &m_sceneLayout;
            li.pushConstantRangeCount = 1;
            li.pPushConstantRanges    = &push;
            if ( vkCreatePipelineLayout( device, &li, nullptr, &m_shadowPipeLayout ) != VK_SUCCESS )
                throw std::runtime_error( "[TVkClusteredRenderer] Failed to create shadow pipeline layout" );
        }
        {
            VkPipelineLayoutCreateInfo li{};
            li.sType          = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
            li.setLayoutCount = 1;
            li.pSetLayouts    = &m_cullLayout;
            if ( vkCreatePipelineLayout( device, &li, nullptr, &m_cullPipeLayout ) != VK_SUCCESS )
                throw std::runtime_error( "[TVkClusteredRenderer] Failed to create cull pipeline layout" );
        }
        {
            // Sprites: set 0 scene, 1 bindless textures, 2 sprite SSBO.
            const VkDescriptorSetLayout setLayouts[] = { m_sceneLayout, m_textureTable.layout(), m_spriteSetLayout };
            VkPipelineLayoutCreateInfo  li{};
            li.sType          = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
            li.setLayoutCount = 3;
            li.pSetLayouts    = setLayouts;
            if ( vkCreatePipelineLayout( device, &li, nullptr, &m_spritePipeLayout ) != VK_SUCCESS )
                throw std::runtime_error( "[TVkClusteredRenderer] Failed to create sprite pipeline layout" );
        }
        {
            // Sprite shadow casters: the sprite set + bindless texture table; lightVP + light vec pushed.
            const VkDescriptorSetLayout setLayouts[] = { m_spriteSetLayout, m_textureTable.layout() };
            VkPushConstantRange         push{ VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof( glm::mat4 ) + sizeof( glm::vec4 ) };
            VkPipelineLayoutCreateInfo  li{};
            li.sType                  = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
            li.setLayoutCount         = 2;
            li.pSetLayouts            = setLayouts;
            li.pushConstantRangeCount = 1;
            li.pPushConstantRanges    = &push;
            if ( vkCreatePipelineLayout( device, &li, nullptr, &m_shadowSpritePipeLayout ) != VK_SUCCESS )
                throw std::runtime_error( "[TVkClusteredRenderer] Failed to create sprite shadow pipeline layout" );
        }
        {
            VkPushConstantRange        push{ VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof( uint32_t ) };
            VkPipelineLayoutCreateInfo li{};
            li.sType                  = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
            li.setLayoutCount         = 1;
            li.pSetLayouts            = &m_particleSimLayout;
            li.pushConstantRangeCount = 1;
            li.pPushConstantRanges    = &push;
            if ( vkCreatePipelineLayout( device, &li, nullptr, &m_particleSimPipeLayout ) != VK_SUCCESS )
                throw std::runtime_error( "[TVkClusteredRenderer] Failed to create particle sim pipeline layout" );
        }
        {
            const VkDescriptorSetLayout setLayouts[] = { m_particleDrawLayout, m_spriteTexLayout };
            VkPushConstantRange         push{ VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof( uint32_t ) };
            VkPipelineLayoutCreateInfo  li{};
            li.sType                  = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
            li.setLayoutCount         = 2;
            li.pSetLayouts            = setLayouts;
            li.pushConstantRangeCount = 1;
            li.pPushConstantRanges    = &push;
            if ( vkCreatePipelineLayout( device, &li, nullptr, &m_particleDrawPipeLayout ) != VK_SUCCESS )
                throw std::runtime_error( "[TVkClusteredRenderer] Failed to create particle draw pipeline layout" );
        }
    }

    void TVkClusteredRenderer::createGraphicsPipelines()
    {
        const VkDevice device = m_gpu.device();

        {
            const VkShaderModule compMod = VkUtil::loadSpv( device, VkUtil::resolveShaderPath( "cluster_cull.comp.spv" ).c_str() );

            VkComputePipelineCreateInfo ci{};
            ci.sType        = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
            ci.stage.sType  = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
            ci.stage.stage  = VK_SHADER_STAGE_COMPUTE_BIT;
            ci.stage.module = compMod;
            ci.stage.pName  = "main";
            ci.layout       = m_cullPipeLayout;

            if ( vkCreateComputePipelines( device, VK_NULL_HANDLE, 1, &ci, nullptr, &m_cullPipeline ) != VK_SUCCESS )
                throw std::runtime_error( "[TVkClusteredRenderer] Failed to create cull pipeline" );

            vkDestroyShaderModule( device, compMod, nullptr );
        }

        {
            const VkShaderModule compMod = VkUtil::loadSpv( device, VkUtil::resolveShaderPath( "particle_sim.comp.spv" ).c_str() );

            VkComputePipelineCreateInfo ci{};
            ci.sType        = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
            ci.stage.sType  = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
            ci.stage.stage  = VK_SHADER_STAGE_COMPUTE_BIT;
            ci.stage.module = compMod;
            ci.stage.pName  = "main";
            ci.layout       = m_particleSimPipeLayout;

            if ( vkCreateComputePipelines( device, VK_NULL_HANDLE, 1, &ci, nullptr, &m_particleSimPipeline ) != VK_SUCCESS )
                throw std::runtime_error( "[TVkClusteredRenderer] Failed to create particle sim pipeline" );

            vkDestroyShaderModule( device, compMod, nullptr );
        }

        const VkUtil::TPipelineFixedState fixed       = VkUtil::pipelineFixedState( m_msaaSamples );
        const VkUtil::TPipelineFixedState shadowFixed = VkUtil::pipelineFixedState( VK_SAMPLE_COUNT_1_BIT );

        VkPipelineDepthStencilStateCreateInfo depthStencil{};
        depthStencil.sType            = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
        depthStencil.depthTestEnable  = VK_TRUE;
        depthStencil.depthWriteEnable = VK_TRUE;
        depthStencil.depthCompareOp   = VK_COMPARE_OP_LESS;

        // Shared by every shadow-map pipeline (mesh, skinned, sprite): depth-only, two-sided, biased.
        VkPipelineRasterizationStateCreateInfo shadowRaster{};
        shadowRaster.sType                   = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
        shadowRaster.polygonMode             = VK_POLYGON_MODE_FILL;
        shadowRaster.cullMode                = VK_CULL_MODE_NONE;
        shadowRaster.frontFace               = VK_FRONT_FACE_COUNTER_CLOCKWISE;
        shadowRaster.lineWidth               = 1.0f;
        shadowRaster.depthBiasEnable         = VK_TRUE;
        shadowRaster.depthBiasConstantFactor = 0.5f;
        shadowRaster.depthBiasSlopeFactor    = 1.25f;

        VkPipelineRenderingCreateInfo shadowRenderingInfo{};
        shadowRenderingInfo.sType                 = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO;
        shadowRenderingInfo.depthAttachmentFormat = g_kDepthFormat;

        VkPipelineRenderingCreateInfo forwardRenderingInfo{};
        forwardRenderingInfo.sType                   = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO;
        forwardRenderingInfo.colorAttachmentCount    = 1;
        forwardRenderingInfo.pColorAttachmentFormats = &g_kHdrFormat;
        forwardRenderingInfo.depthAttachmentFormat   = g_kDepthFormat;

        m_meshTechniques.resize( m_techniqueDescs.size() );
        for ( size_t i = 0; i < m_techniqueDescs.size(); ++i ) createMeshTechniquePipelines( techniqueCtx(), m_techniqueDescs[ i ], m_meshTechniques[ i ] );

        {
            const VkShaderModule vertMod = VkUtil::loadSpv( device, VkUtil::resolveShaderPath( "sprite.vert.spv" ).c_str() );
            const VkShaderModule fragMod = VkUtil::loadSpv( device, VkUtil::resolveShaderPath( "sprite.frag.spv" ).c_str() );

            // sprite.frag constant_id 0: alpha-to-coverage, on for cutout.
            const int                a2cOn = 1;
            VkSpecializationMapEntry a2cEntry{ 0, 0, sizeof( a2cOn ) };
            VkSpecializationInfo     a2cSpec{ 1, &a2cEntry, sizeof( a2cOn ), &a2cOn };

            VkPipelineShaderStageCreateInfo stages[ 2 ]{};
            stages[ 0 ].sType  = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
            stages[ 0 ].stage  = VK_SHADER_STAGE_VERTEX_BIT;
            stages[ 0 ].module = vertMod;
            stages[ 0 ].pName  = "main";
            stages[ 1 ].sType  = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
            stages[ 1 ].stage  = VK_SHADER_STAGE_FRAGMENT_BIT;
            stages[ 1 ].module = fragMod;
            stages[ 1 ].pName  = "main";

            VkPipelineMultisampleStateCreateInfo cutoutMultisample = fixed.m_multisample;
            cutoutMultisample.alphaToCoverageEnable                = msaaEnabled() ? VK_TRUE : VK_FALSE;

            VkPipelineVertexInputStateCreateInfo vertexInput{};
            vertexInput.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;

            VkPipelineRasterizationStateCreateInfo raster{};
            raster.sType       = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
            raster.polygonMode = VK_POLYGON_MODE_FILL;
            raster.cullMode    = VK_CULL_MODE_NONE;
            raster.frontFace   = VK_FRONT_FACE_COUNTER_CLOCKWISE;
            raster.lineWidth   = 1.0f;

            VkPipelineDepthStencilStateCreateInfo spriteDepth{};
            spriteDepth.sType           = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
            spriteDepth.depthTestEnable = VK_TRUE;
            spriteDepth.depthCompareOp  = VK_COMPARE_OP_LESS;

            VkPipelineColorBlendAttachmentState opaqueAtt{};
            opaqueAtt.blendEnable    = VK_FALSE;
            opaqueAtt.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;

            VkPipelineColorBlendAttachmentState blendAtt{};
            blendAtt.blendEnable         = VK_TRUE;
            blendAtt.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
            blendAtt.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
            blendAtt.colorBlendOp        = VK_BLEND_OP_ADD;
            blendAtt.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
            blendAtt.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
            blendAtt.alphaBlendOp        = VK_BLEND_OP_ADD;
            blendAtt.colorWriteMask      = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;

            VkPipelineColorBlendStateCreateInfo blend{};
            blend.sType           = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
            blend.attachmentCount = 1;
            blend.pAttachments    = &opaqueAtt;

            VkGraphicsPipelineCreateInfo pi{};
            pi.sType      = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
            pi.pNext      = &forwardRenderingInfo;
            pi.stageCount = 2;
            pi.pStages    = stages;
            fixed.applyTo( pi );
            pi.pVertexInputState   = &vertexInput;
            pi.pRasterizationState = &raster;
            pi.pMultisampleState   = &cutoutMultisample;
            pi.pDepthStencilState  = &spriteDepth;
            pi.pColorBlendState    = &blend;
            pi.layout              = m_spritePipeLayout;

            spriteDepth.depthWriteEnable    = VK_TRUE;
            blend.pAttachments              = &opaqueAtt;
            stages[ 1 ].pSpecializationInfo = &a2cSpec;
            if ( vkCreateGraphicsPipelines( device, VK_NULL_HANDLE, 1, &pi, nullptr, &m_spriteCutoutPipeline ) != VK_SUCCESS )
                throw std::runtime_error( "[TVkClusteredRenderer] Failed to create sprite cutout pipeline" );

            spriteDepth.depthWriteEnable    = VK_FALSE;
            blend.pAttachments              = &blendAtt;
            pi.pMultisampleState            = &fixed.m_multisample;
            stages[ 1 ].pSpecializationInfo = nullptr;  // kAlphaToCoverage defaults to 0
            if ( vkCreateGraphicsPipelines( device, VK_NULL_HANDLE, 1, &pi, nullptr, &m_spriteBlendPipeline ) != VK_SUCCESS )
                throw std::runtime_error( "[TVkClusteredRenderer] Failed to create sprite blend pipeline" );

            vkDestroyShaderModule( device, vertMod, nullptr );
            vkDestroyShaderModule( device, fragMod, nullptr );
        }

        {
            const VkShaderModule vertMod = VkUtil::loadSpv( device, VkUtil::resolveShaderPath( "particle.vert.spv" ).c_str() );
            const VkShaderModule fragMod = VkUtil::loadSpv( device, VkUtil::resolveShaderPath( "particle.frag.spv" ).c_str() );

            VkPipelineShaderStageCreateInfo stages[ 2 ]{};
            stages[ 0 ].sType  = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
            stages[ 0 ].stage  = VK_SHADER_STAGE_VERTEX_BIT;
            stages[ 0 ].module = vertMod;
            stages[ 0 ].pName  = "main";
            stages[ 1 ].sType  = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
            stages[ 1 ].stage  = VK_SHADER_STAGE_FRAGMENT_BIT;
            stages[ 1 ].module = fragMod;
            stages[ 1 ].pName  = "main";

            VkPipelineVertexInputStateCreateInfo vertexInput{};
            vertexInput.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;

            VkPipelineRasterizationStateCreateInfo raster{};
            raster.sType       = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
            raster.polygonMode = VK_POLYGON_MODE_FILL;
            raster.cullMode    = VK_CULL_MODE_NONE;
            raster.frontFace   = VK_FRONT_FACE_COUNTER_CLOCKWISE;
            raster.lineWidth   = 1.0f;

            VkPipelineDepthStencilStateCreateInfo particleDepth{};
            particleDepth.sType            = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
            particleDepth.depthTestEnable  = VK_TRUE;
            particleDepth.depthWriteEnable = VK_FALSE;
            particleDepth.depthCompareOp   = VK_COMPARE_OP_LESS;

            VkPipelineColorBlendAttachmentState blendAtt{};
            blendAtt.blendEnable         = VK_TRUE;
            blendAtt.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
            blendAtt.dstColorBlendFactor = VK_BLEND_FACTOR_ONE;
            blendAtt.colorBlendOp        = VK_BLEND_OP_ADD;
            blendAtt.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
            blendAtt.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
            blendAtt.alphaBlendOp        = VK_BLEND_OP_ADD;
            blendAtt.colorWriteMask      = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;

            VkPipelineColorBlendStateCreateInfo blend{};
            blend.sType           = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
            blend.attachmentCount = 1;
            blend.pAttachments    = &blendAtt;

            VkGraphicsPipelineCreateInfo pi{};
            pi.sType      = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
            pi.pNext      = &forwardRenderingInfo;
            pi.stageCount = 2;
            pi.pStages    = stages;
            fixed.applyTo( pi );
            pi.pVertexInputState   = &vertexInput;
            pi.pRasterizationState = &raster;
            pi.pDepthStencilState  = &particleDepth;
            pi.pColorBlendState    = &blend;
            pi.layout              = m_particleDrawPipeLayout;

            if ( vkCreateGraphicsPipelines( device, VK_NULL_HANDLE, 1, &pi, nullptr, &m_particlePipeline ) != VK_SUCCESS )
                throw std::runtime_error( "[TVkClusteredRenderer] Failed to create particle pipeline" );

            vkDestroyShaderModule( device, vertMod, nullptr );
            vkDestroyShaderModule( device, fragMod, nullptr );
        }

        {
            const VkShaderModule vertMod = VkUtil::loadSpv( device, VkUtil::resolveShaderPath( "shadow.vert.spv" ).c_str() );

            VkPipelineShaderStageCreateInfo stage{};
            stage.sType  = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
            stage.stage  = VK_SHADER_STAGE_VERTEX_BIT;
            stage.module = vertMod;
            stage.pName  = "main";

            const VkVertexInputBindingDescription   binding{ 0, sizeof( float ) * 3, VK_VERTEX_INPUT_RATE_VERTEX };
            const VkVertexInputAttributeDescription attr{ 0, 0, VK_FORMAT_R32G32B32_SFLOAT, 0 };

            VkPipelineVertexInputStateCreateInfo vertexInput{};
            vertexInput.sType                           = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
            vertexInput.vertexBindingDescriptionCount   = 1;
            vertexInput.pVertexBindingDescriptions      = &binding;
            vertexInput.vertexAttributeDescriptionCount = 1;
            vertexInput.pVertexAttributeDescriptions    = &attr;

            VkGraphicsPipelineCreateInfo pi{};
            pi.sType               = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
            pi.pNext               = &shadowRenderingInfo;
            pi.stageCount          = 1;
            pi.pStages             = &stage;
            shadowFixed.applyTo( pi );
            pi.pVertexInputState   = &vertexInput;
            pi.pRasterizationState = &shadowRaster;
            pi.pDepthStencilState  = &depthStencil;
            pi.layout              = m_shadowPipeLayout;

            if ( vkCreateGraphicsPipelines( device, VK_NULL_HANDLE, 1, &pi, nullptr, &m_shadowPipeline ) != VK_SUCCESS )
                throw std::runtime_error( "[TVkClusteredRenderer] Failed to create shadow pipeline" );

            vkDestroyShaderModule( device, vertMod, nullptr );
        }

        {
            const VkShaderModule vertMod = VkUtil::loadSpv( device, VkUtil::resolveShaderPath( "skinned_shadow.vert.spv" ).c_str() );

            VkPipelineShaderStageCreateInfo stage{};
            stage.sType  = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
            stage.stage  = VK_SHADER_STAGE_VERTEX_BIT;
            stage.module = vertMod;
            stage.pName  = "main";

            const VkVertexInputBindingDescription bindings[] = {
                    { 0, sizeof( float ) * 3, VK_VERTEX_INPUT_RATE_VERTEX },
                    { 1, sizeof( uint32_t ) * 4, VK_VERTEX_INPUT_RATE_VERTEX },
                    { 2, sizeof( float ) * 4, VK_VERTEX_INPUT_RATE_VERTEX },
            };
            const VkVertexInputAttributeDescription attrs[] = {
                    { 0, 0, VK_FORMAT_R32G32B32_SFLOAT, 0 },
                    { 1, 1, VK_FORMAT_R32G32B32A32_UINT, 0 },
                    { 2, 2, VK_FORMAT_R32G32B32A32_SFLOAT, 0 },
            };

            VkPipelineVertexInputStateCreateInfo vertexInput{};
            vertexInput.sType                           = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
            vertexInput.vertexBindingDescriptionCount   = 3;
            vertexInput.pVertexBindingDescriptions      = bindings;
            vertexInput.vertexAttributeDescriptionCount = 3;
            vertexInput.pVertexAttributeDescriptions    = attrs;

            VkGraphicsPipelineCreateInfo pi{};
            pi.sType               = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
            pi.pNext               = &shadowRenderingInfo;
            pi.stageCount          = 1;
            pi.pStages             = &stage;
            shadowFixed.applyTo( pi );
            pi.pVertexInputState   = &vertexInput;
            pi.pRasterizationState = &shadowRaster;
            pi.pDepthStencilState  = &depthStencil;
            pi.layout              = m_shadowPipeLayout;

            if ( vkCreateGraphicsPipelines( device, VK_NULL_HANDLE, 1, &pi, nullptr, &m_skinnedShadowPipeline ) != VK_SUCCESS )
                throw std::runtime_error( "[TVkClusteredRenderer] Failed to create skinned shadow pipeline" );

            vkDestroyShaderModule( device, vertMod, nullptr );
        }

        {
            // Sprite shadow casters: no vertex buffers (quad from gl_VertexIndex), alpha-tested.
            const VkShaderModule vertMod = VkUtil::loadSpv( device, VkUtil::resolveShaderPath( "shadow_sprite.vert.spv" ).c_str() );
            const VkShaderModule fragMod = VkUtil::loadSpv( device, VkUtil::resolveShaderPath( "shadow_sprite.frag.spv" ).c_str() );

            VkPipelineShaderStageCreateInfo stages[ 2 ]{};
            stages[ 0 ].sType  = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
            stages[ 0 ].stage  = VK_SHADER_STAGE_VERTEX_BIT;
            stages[ 0 ].module = vertMod;
            stages[ 0 ].pName  = "main";
            stages[ 1 ].sType  = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
            stages[ 1 ].stage  = VK_SHADER_STAGE_FRAGMENT_BIT;
            stages[ 1 ].module = fragMod;
            stages[ 1 ].pName  = "main";

            VkPipelineVertexInputStateCreateInfo vertexInput{};
            vertexInput.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;

            VkGraphicsPipelineCreateInfo pi{};
            pi.sType               = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
            pi.pNext               = &shadowRenderingInfo;
            pi.stageCount          = 2;
            pi.pStages             = stages;
            shadowFixed.applyTo( pi );
            pi.pVertexInputState   = &vertexInput;
            pi.pRasterizationState = &shadowRaster;
            pi.pDepthStencilState  = &depthStencil;
            pi.layout              = m_shadowSpritePipeLayout;

            if ( vkCreateGraphicsPipelines( device, VK_NULL_HANDLE, 1, &pi, nullptr, &m_shadowSpritePipeline ) != VK_SUCCESS )
                throw std::runtime_error( "[TVkClusteredRenderer] Failed to create sprite shadow pipeline" );

            vkDestroyShaderModule( device, vertMod, nullptr );
            vkDestroyShaderModule( device, fragMod, nullptr );
        }

        notifyRenderHooks( true );
    }

}  // namespace Tomos
