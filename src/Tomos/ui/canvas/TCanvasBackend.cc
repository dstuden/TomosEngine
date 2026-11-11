#include "Tomos/ui/canvas/TCanvasBackend.hh"

#include <algorithm>
#include <cstddef>
#include <stdexcept>

#include "Tomos/gpu/vulkan/TVkGpu.hh"
#include "Tomos/gpu/vulkan/TVkImage.hh"
#include "Tomos/gpu/vulkan/TVkUtil.hh"
#include "Tomos/gpu/vulkan/renderer/TVkClusteredRenderer.hh"

namespace Tomos
{
    namespace
    {
        constexpr size_t kInitialVertexBytes = 64u * 1024u;

        struct PushConstants
        {
            float m_screenW;
            float m_screenH;
        };
    }  // namespace

    void TCanvasBackend::init( TVkGpu& p_gpu, GLFWwindow* /*p_window*/ )
    {
        m_gpu = &p_gpu;
        createPipeline();
        m_canvas.setWhiteTexture( &p_gpu.defaultTexture() );
        m_initialized = true;
    }

    void TCanvasBackend::shutdown()
    {
        if ( !m_initialized ) return;

        destroyPipeline();
        for ( TVertexSlot& slot : m_vertexSlots )
        {
            m_gpu->retire( std::move( slot.m_buffer ) );
            slot = {};
        }
        m_canvas.clear();
        m_gpu         = nullptr;
        m_initialized = false;
        m_frameOpen   = false;
    }

    void TCanvasBackend::destroyPipeline()
    {
        if ( m_gpu == nullptr ) return;
        const VkDevice device = m_gpu->device();

        if ( m_pipeline != VK_NULL_HANDLE )
        {
            vkDestroyPipeline( device, m_pipeline, nullptr );
            m_pipeline = VK_NULL_HANDLE;
        }
        if ( m_pipeLayout != VK_NULL_HANDLE )
        {
            vkDestroyPipelineLayout( device, m_pipeLayout, nullptr );
            m_pipeLayout = VK_NULL_HANDLE;
        }
    }

    void TCanvasBackend::createPipeline()
    {
        const VkDevice device = m_gpu->device();

        const VkDescriptorSetLayout texLayout = m_gpu->renderer()->textureTableLayout();

        VkPushConstantRange push{};
        push.stageFlags = VK_SHADER_STAGE_VERTEX_BIT;
        push.offset     = 0;
        push.size       = sizeof( PushConstants );

        VkPipelineLayoutCreateInfo pipeLayoutInfo{};
        pipeLayoutInfo.sType                  = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
        pipeLayoutInfo.setLayoutCount         = 1;
        pipeLayoutInfo.pSetLayouts            = &texLayout;
        pipeLayoutInfo.pushConstantRangeCount = 1;
        pipeLayoutInfo.pPushConstantRanges    = &push;
        if ( vkCreatePipelineLayout( device, &pipeLayoutInfo, nullptr, &m_pipeLayout ) != VK_SUCCESS )
            throw std::runtime_error( "[TCanvasBackend] failed to create pipeline layout" );

        const VkShaderModule vertMod = VkUtil::loadSpv( device, VkUtil::resolveShaderPath( "canvas.vert.spv" ).c_str() );
        const VkShaderModule fragMod = VkUtil::loadSpv( device, VkUtil::resolveShaderPath( "canvas.frag.spv" ).c_str() );

        VkPipelineShaderStageCreateInfo stages[ 2 ]{};
        stages[ 0 ].sType  = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        stages[ 0 ].stage  = VK_SHADER_STAGE_VERTEX_BIT;
        stages[ 0 ].module = vertMod;
        stages[ 0 ].pName  = "main";
        stages[ 1 ].sType  = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        stages[ 1 ].stage  = VK_SHADER_STAGE_FRAGMENT_BIT;
        stages[ 1 ].module = fragMod;
        stages[ 1 ].pName  = "main";

        VkVertexInputBindingDescription bindingDesc{};
        bindingDesc.binding   = 0;
        bindingDesc.stride    = sizeof( TCanvasVertex );
        bindingDesc.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;

        VkVertexInputAttributeDescription attrs[ 4 ]{};
        attrs[ 0 ].location = 0;
        attrs[ 0 ].binding  = 0;
        attrs[ 0 ].format   = VK_FORMAT_R32G32_SFLOAT;
        attrs[ 0 ].offset   = offsetof( TCanvasVertex, m_x );
        attrs[ 1 ].location = 1;
        attrs[ 1 ].binding  = 0;
        attrs[ 1 ].format   = VK_FORMAT_R32G32_SFLOAT;
        attrs[ 1 ].offset   = offsetof( TCanvasVertex, m_u );
        attrs[ 2 ].location = 2;
        attrs[ 2 ].binding  = 0;
        attrs[ 2 ].format   = VK_FORMAT_R32G32B32A32_SFLOAT;
        attrs[ 2 ].offset   = offsetof( TCanvasVertex, m_r );
        attrs[ 3 ].location = 3;
        attrs[ 3 ].binding  = 0;
        attrs[ 3 ].format   = VK_FORMAT_R32_UINT;
        attrs[ 3 ].offset   = offsetof( TCanvasVertex, m_tex );

        VkPipelineVertexInputStateCreateInfo vertexInput{};
        vertexInput.sType                           = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
        vertexInput.vertexBindingDescriptionCount   = 1;
        vertexInput.pVertexBindingDescriptions      = &bindingDesc;
        vertexInput.vertexAttributeDescriptionCount = 4;
        vertexInput.pVertexAttributeDescriptions    = attrs;

        VkPipelineInputAssemblyStateCreateInfo inputAsm{};
        inputAsm.sType    = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
        inputAsm.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;

        VkPipelineViewportStateCreateInfo viewportState{};
        viewportState.sType         = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
        viewportState.viewportCount = 1;
        viewportState.scissorCount  = 1;

        VkPipelineRasterizationStateCreateInfo raster{};
        raster.sType       = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
        raster.polygonMode = VK_POLYGON_MODE_FILL;
        raster.cullMode    = VK_CULL_MODE_NONE;
        raster.frontFace   = VK_FRONT_FACE_COUNTER_CLOCKWISE;
        raster.lineWidth   = 1.0f;

        VkPipelineMultisampleStateCreateInfo multisample{};
        multisample.sType                = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
        multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

        VkPipelineDepthStencilStateCreateInfo depth{};
        depth.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;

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
        blend.pAttachments    = &blendAtt;

        const VkDynamicState             dynStates[] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
        VkPipelineDynamicStateCreateInfo dynamicState{};
        dynamicState.sType             = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
        dynamicState.dynamicStateCount = 2;
        dynamicState.pDynamicStates    = dynStates;

        const VkFormat                swapFormat = m_gpu->swapFormat();
        VkPipelineRenderingCreateInfo renderingInfo{};
        renderingInfo.sType                   = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO;
        renderingInfo.colorAttachmentCount    = 1;
        renderingInfo.pColorAttachmentFormats = &swapFormat;

        VkGraphicsPipelineCreateInfo pi{};
        pi.sType               = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
        pi.pNext               = &renderingInfo;
        pi.stageCount          = 2;
        pi.pStages             = stages;
        pi.pVertexInputState   = &vertexInput;
        pi.pInputAssemblyState = &inputAsm;
        pi.pViewportState      = &viewportState;
        pi.pRasterizationState = &raster;
        pi.pMultisampleState   = &multisample;
        pi.pDepthStencilState  = &depth;
        pi.pColorBlendState    = &blend;
        pi.pDynamicState       = &dynamicState;
        pi.layout              = m_pipeLayout;

        if ( vkCreateGraphicsPipelines( device, VK_NULL_HANDLE, 1, &pi, nullptr, &m_pipeline ) != VK_SUCCESS )
            throw std::runtime_error( "[TCanvasBackend] failed to create graphics pipeline" );

        vkDestroyShaderModule( device, vertMod, nullptr );
        vkDestroyShaderModule( device, fragMod, nullptr );
    }

    TVkBuffer& TCanvasBackend::vertexBuffer( size_t p_bytes )
    {
        TVertexSlot& slot = m_vertexSlots[ m_gpu->currentFrameIndex() ];
        if ( slot.m_buffer.valid() && slot.m_capacity >= p_bytes ) return slot.m_buffer;

        const size_t cap = std::max( { p_bytes, kInitialVertexBytes, slot.m_capacity * 2 } );
        m_gpu->retire( std::move( slot.m_buffer ) );
        slot.m_buffer   = TVkBuffer( m_gpu->device(), m_gpu->physDevice(), cap, TBufUsage::Vertex | TBufUsage::HostVisible );
        slot.m_capacity = cap;
        return slot.m_buffer;
    }

    void TCanvasBackend::newFrame()
    {
        if ( !m_initialized || m_gpu == nullptr ) return;

        const VkExtent2D extent = m_gpu->extent();
        m_canvas.begin( static_cast<float>( extent.width ), static_cast<float>( extent.height ) );
        m_frameOpen = true;
    }

    void TCanvasBackend::abandonFrame()
    {
        if ( !m_frameOpen ) return;
        m_canvas.end();
        m_canvas.clear();
        m_frameOpen = false;
    }

    void TCanvasBackend::render( VkCommandBuffer p_cmd )
    {
        if ( !m_initialized || !m_frameOpen || m_gpu == nullptr ) return;

        m_canvas.end();
        m_frameOpen = false;

        if ( m_canvas.vertices().empty() ) return;

        TVkClusteredRenderer* renderer = m_gpu->renderer();
        m_canvas.assignTextureSlots( [ & ]( const TVkImage* p_tex ) { return renderer->textureSlot( p_tex ); } );
        const auto& verts = m_canvas.vertices();

        const size_t bytes = verts.size() * sizeof( TCanvasVertex );
        TVkBuffer&   vbuf  = vertexBuffer( bytes );
        vbuf.upload( verts.data(), 0, bytes );

        const VkExtent2D extent = m_gpu->extent();
        VkViewport       vp{};
        vp.x        = 0.0f;
        vp.y        = 0.0f;
        vp.width    = static_cast<float>( extent.width );
        vp.height   = static_cast<float>( extent.height );
        vp.minDepth = 0.0f;
        vp.maxDepth = 1.0f;
        vkCmdSetViewport( p_cmd, 0, 1, &vp );

        VkRect2D scissor{};
        scissor.extent = extent;
        vkCmdSetScissor( p_cmd, 0, 1, &scissor );

        vkCmdBindPipeline( p_cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_pipeline );

        const VkBuffer     vb     = vbuf.handle();
        const VkDeviceSize offset = 0;
        vkCmdBindVertexBuffers( p_cmd, 0, 1, &vb, &offset );

        PushConstants push{ static_cast<float>( extent.width ), static_cast<float>( extent.height ) };
        vkCmdPushConstants( p_cmd, m_pipeLayout, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof( push ), &push );

        const VkDescriptorSet texTable = renderer->textureTableSet();
        vkCmdBindDescriptorSets( p_cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_pipeLayout, 0, 1, &texTable, 0, nullptr );
        vkCmdDraw( p_cmd, static_cast<uint32_t>( verts.size() ), 1, 0, 0 );
    }
}  // namespace Tomos
