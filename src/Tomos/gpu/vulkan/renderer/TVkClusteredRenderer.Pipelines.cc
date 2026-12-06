#include "Tomos/gpu/vulkan/renderer/TVkClusteredRenderer.hh"

#include <array>
#include <cassert>
#include <cstddef>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>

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

        auto makeLayout = [ & ]( std::span<const VkDescriptorSetLayout> p_sets, std::optional<VkPushConstantRange> p_push, const char* p_what )
        {
            VkPipelineLayoutCreateInfo li{};
            li.sType                  = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
            li.setLayoutCount         = static_cast<uint32_t>( p_sets.size() );
            li.pSetLayouts            = p_sets.data();
            li.pushConstantRangeCount = p_push ? 1u : 0u;
            li.pPushConstantRanges    = p_push ? &*p_push : nullptr;

            VkPipelineLayout layout = VK_NULL_HANDLE;
            if ( vkCreatePipelineLayout( device, &li, nullptr, &layout ) != VK_SUCCESS )
                throw std::runtime_error( std::string( "[TVkClusteredRenderer] Failed to create " ) + p_what + " pipeline layout" );
            return layout;
        };

        const std::array geometrySets{ m_sceneLayout, m_gpu.layouts().m_material, m_textureTable.layout() };

        m_forwardPipeLayout = makeLayout( geometrySets, std::nullopt, "forward" );
        m_shadowPipeLayout  = makeLayout( std::span( &m_sceneLayout, 1 ), VkPushConstantRange{ VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof( glm::mat4 ) }, "shadow" );
        m_cullPipeLayout    = makeLayout( std::span( &m_cullLayout, 1 ), std::nullopt, "cull" );
        m_particleSimPipeLayout =
                makeLayout( std::span( &m_particleSimLayout, 1 ), VkPushConstantRange{ VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof( uint32_t ) }, "particle sim" );
        m_particleDrawPipeLayout = makeLayout( std::array{ m_particleDrawLayout, m_spriteTexLayout },
                                               VkPushConstantRange{ VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof( uint32_t ) }, "particle draw" );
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

            struct TSpriteSpec
            {
                VkBool32 m_alphaToCoverage;
                VkBool32 m_blend;
            };
            const std::array     specEntries{ VkSpecializationMapEntry{ 0, offsetof( TSpriteSpec, m_alphaToCoverage ), sizeof( VkBool32 ) },
                                              VkSpecializationMapEntry{ 1, offsetof( TSpriteSpec, m_blend ), sizeof( VkBool32 ) } };
            const TSpriteSpec    cutoutSpec{ msaaEnabled() ? VK_TRUE : VK_FALSE, VK_FALSE };
            const TSpriteSpec    blendSpec{ VK_FALSE, VK_TRUE };
            VkSpecializationInfo spec{ static_cast<uint32_t>( specEntries.size() ), specEntries.data(), sizeof( TSpriteSpec ), &cutoutSpec };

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
            pi.layout              = m_forwardPipeLayout;

            spriteDepth.depthWriteEnable    = VK_TRUE;
            blend.pAttachments              = &opaqueAtt;
            stages[ 1 ].pSpecializationInfo = &spec;
            if ( vkCreateGraphicsPipelines( device, VK_NULL_HANDLE, 1, &pi, nullptr, &m_spriteCutoutPipeline ) != VK_SUCCESS )
                throw std::runtime_error( "[TVkClusteredRenderer] Failed to create sprite cutout pipeline" );

            spriteDepth.depthWriteEnable = VK_FALSE;
            blend.pAttachments           = &blendAtt;
            pi.pMultisampleState         = &fixed.m_multisample;
            spec.pData                   = &blendSpec;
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

        auto makeShadowPipeline = [ & ]( const char* p_vertSpv, std::span<const VkVertexInputBindingDescription> p_bindings,
                                         std::span<const VkVertexInputAttributeDescription> p_attrs, VkPipeline& p_out )
        {
            const VkShaderModule vertMod = VkUtil::loadSpv( device, VkUtil::resolveShaderPath( p_vertSpv ).c_str() );

            VkPipelineShaderStageCreateInfo stage{};
            stage.sType  = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
            stage.stage  = VK_SHADER_STAGE_VERTEX_BIT;
            stage.module = vertMod;
            stage.pName  = "main";

            VkPipelineVertexInputStateCreateInfo vertexInput{};
            vertexInput.sType                           = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
            vertexInput.vertexBindingDescriptionCount   = static_cast<uint32_t>( p_bindings.size() );
            vertexInput.pVertexBindingDescriptions      = p_bindings.data();
            vertexInput.vertexAttributeDescriptionCount = static_cast<uint32_t>( p_attrs.size() );
            vertexInput.pVertexAttributeDescriptions    = p_attrs.data();

            VkGraphicsPipelineCreateInfo pi{};
            pi.sType      = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
            pi.pNext      = &shadowRenderingInfo;
            pi.stageCount = 1;
            pi.pStages    = &stage;
            shadowFixed.applyTo( pi );
            pi.pVertexInputState   = &vertexInput;
            pi.pRasterizationState = &shadowRaster;
            pi.pDepthStencilState  = &depthStencil;
            pi.layout              = m_shadowPipeLayout;

            const VkResult result = vkCreateGraphicsPipelines( device, VK_NULL_HANDLE, 1, &pi, nullptr, &p_out );
            vkDestroyShaderModule( device, vertMod, nullptr );
            if ( result != VK_SUCCESS ) throw std::runtime_error( std::string( "[TVkClusteredRenderer] Failed to create pipeline for " ) + p_vertSpv );
        };

        const VkVertexInputBindingDescription shadowBindings[] = {
                { 0, sizeof( float ) * 3, VK_VERTEX_INPUT_RATE_VERTEX },
                { 1, sizeof( uint32_t ) * 4, VK_VERTEX_INPUT_RATE_VERTEX },
                { 2, sizeof( float ) * 4, VK_VERTEX_INPUT_RATE_VERTEX },
        };
        const VkVertexInputAttributeDescription shadowAttrs[] = {
                { 0, 0, VK_FORMAT_R32G32B32_SFLOAT, 0 },
                { 1, 1, VK_FORMAT_R32G32B32A32_UINT, 0 },
                { 2, 2, VK_FORMAT_R32G32B32A32_SFLOAT, 0 },
        };
        makeShadowPipeline( "shadow.vert.spv", std::span( shadowBindings, 1 ), std::span( shadowAttrs, 1 ), m_shadowPipeline );
        makeShadowPipeline( "skinned_shadow.vert.spv", shadowBindings, shadowAttrs, m_skinnedShadowPipeline );

        notifyRenderHooks( true );
    }

}  // namespace Tomos
