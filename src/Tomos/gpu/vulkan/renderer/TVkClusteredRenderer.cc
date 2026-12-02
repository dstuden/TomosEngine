#include "Tomos/gpu/vulkan/renderer/TVkClusteredRenderer.hh"

#include <algorithm>
#include <array>
#include <cassert>
#include <stdexcept>
#include <vector>

#include "Tomos/gpu/TGpuEnums.hh"
#include "Tomos/gpu/vulkan/TVkGpu.hh"
#include "Tomos/gpu/vulkan/TVkUtil.hh"
#include "Tomos/gpu/vulkan/post/TPostBloom.hh"
#include "Tomos/gpu/vulkan/post/TPostFog.hh"
#include "Tomos/gpu/vulkan/post/TPostTonemap.hh"
#include "Tomos/util/logger/TLogger.hh"

namespace Tomos
{
    TVkClusteredRenderer::TVkClusteredRenderer( TVkGpu& p_gpu ) : m_gpu( p_gpu )
    {
        m_renderExtent = m_gpu.extent();
        resolveMsaaSampleCount();
        createDepth();
        createHdr();
        createSceneColor();
        createShadowResources();
        createLayouts();
        m_textureTable.create( m_gpu.device(), m_gpu.defaultTexture(), g_kMaxSpriteTextures, g_kFramesInFlight );
        createParticleResources();
        createFrameResources();
        createPipelines();
        initPostStack();
    }

    TVkClusteredRenderer::~TVkClusteredRenderer()
    {
        const VkDevice device = m_gpu.device();
        if ( device == VK_NULL_HANDLE ) return;

#if TOMOS_DEBUG
        m_gpuTimestamps.destroy( device );
#endif

        m_post.clear();
        for ( THookEntry& entry : m_hooks ) entry.m_hook->destroy();
        m_hooks.clear();

        destroyGraphicsPipelines();

        vkDestroyPipelineLayout( device, m_shadowPipeLayout, nullptr );
        vkDestroyPipelineLayout( device, m_cullPipeLayout, nullptr );
        vkDestroyPipelineLayout( device, m_forwardPipeLayout, nullptr );
        vkDestroyPipelineLayout( device, m_spritePipeLayout, nullptr );
        vkDestroyPipelineLayout( device, m_shadowSpritePipeLayout, nullptr );
        vkDestroyPipelineLayout( device, m_particleSimPipeLayout, nullptr );
        vkDestroyPipelineLayout( device, m_particleDrawPipeLayout, nullptr );

        vkDestroyDescriptorSetLayout( device, m_sceneLayout, nullptr );
        vkDestroyDescriptorSetLayout( device, m_cullLayout, nullptr );
        vkDestroyDescriptorSetLayout( device, m_spriteSetLayout, nullptr );
        vkDestroyDescriptorSetLayout( device, m_spriteTexLayout, nullptr );
        m_textureTable.destroy();
        vkDestroyDescriptorSetLayout( device, m_particleSimLayout, nullptr );
        vkDestroyDescriptorSetLayout( device, m_particleDrawLayout, nullptr );

        for ( uint32_t fi = 0; fi < g_kFramesInFlight; ++fi )
        {
            for ( VkImageView view : m_shadowLayerViews[ fi ] )
                if ( view != VK_NULL_HANDLE ) vkDestroyImageView( device, view, nullptr );
        }

        for ( auto& frame : m_frames )
        {
            frame.m_lightGrid           = TVkBuffer{};
            frame.m_lightIndices        = TVkBuffer{};
            frame.m_counter             = TVkBuffer{};
            frame.m_emitterBuf          = TVkBuffer{};
            frame.m_particleSimUBO      = TVkBuffer{};
            frame.m_particleBuf         = TVkBuffer{};
            frame.m_freeListBuf         = TVkBuffer{};
            frame.m_drawIndexBuf        = TVkBuffer{};
            frame.m_particleCounters    = TVkBuffer{};
            frame.m_texBucketBuf        = TVkBuffer{};
            frame.m_compactDrawIndexBuf = TVkBuffer{};
            frame.m_texDrawCmdBuf       = TVkBuffer{};
        }

        for ( uint32_t i = 0; i < g_kFramesInFlight; ++i )
        {
            m_depth[ i ]      = TVkImage{};
            m_hdrA[ i ]       = TVkImage{};
            m_hdrB[ i ]       = TVkImage{};
            m_sceneColor[ i ] = TVkImage{};
            m_shadowMaps[ i ] = TVkImage{};
        }
    }

    VkImageView TVkClusteredRenderer::sceneColorView() const
    {
        const TVkImage& img = m_sceneColor[ m_gpu.lastCompletedFrameIndex() % g_kFramesInFlight ];
        return img.valid() ? img.view() : VK_NULL_HANDLE;
    }

    VkSampler TVkClusteredRenderer::sceneColorSampler() const
    {
        const TVkImage& img = m_sceneColor[ m_gpu.lastCompletedFrameIndex() % g_kFramesInFlight ];
        return img.valid() ? img.sampler() : VK_NULL_HANDLE;
    }

    TVkImage& TVkClusteredRenderer::sceneColor( uint32_t p_frameIndex )
    {
        return m_sceneColor[ p_frameIndex % g_kFramesInFlight ];
    }

    const TVkImage& TVkClusteredRenderer::sceneColor( uint32_t p_frameIndex ) const
    {
        return m_sceneColor[ p_frameIndex % g_kFramesInFlight ];
    }

    TPostContext TVkClusteredRenderer::makePostContext()
    {
        TPostContext ctx{};
        ctx.m_gpu          = &m_gpu;
        ctx.m_extent       = m_renderExtent;
        ctx.m_hdr          = &m_hdrA[ 0 ];
        ctx.m_hdrOther     = &m_hdrB[ 0 ];
        ctx.m_depth        = &m_depth[ 0 ];
        ctx.m_outputFormat = m_gpu.swapFormat();
        return ctx;
    }

    void TVkClusteredRenderer::onResize()
    {
        if ( !m_gpu.tonemapTargetsSwapchain() )
        {
            if ( m_renderExtent.width == 0 || m_renderExtent.height == 0 )
            {
                m_renderExtent = m_gpu.extent();
                onRenderExtentChanged( m_renderExtent );
            }
            m_post.onResize( makePostContext() );
            return;
        }

        m_renderExtent = m_gpu.extent();
        onRenderExtentChanged( m_renderExtent );
    }

    void TVkClusteredRenderer::onRenderExtentChanged( VkExtent2D p_extent )
    {
        if ( p_extent.width == 0 || p_extent.height == 0 ) return;
        if ( m_sceneColor[ 0 ].valid() && m_hdrA[ 0 ].valid() && m_depth[ 0 ].valid() && m_sceneColor[ 0 ].width() == p_extent.width &&
             m_sceneColor[ 0 ].height() == p_extent.height )
        {
            m_renderExtent = p_extent;
            return;
        }

        m_renderExtent = p_extent;

        releaseSizedTargets();
        if ( m_gpu.deviceIdle() ) m_gpu.flushRetire();

        createDepth();
        createHdr();
        createSceneColor();

        m_post.onResize( makePostContext() );
        notifyRenderHooks( false );
    }

    TRenderTargetInfo TVkClusteredRenderer::renderTargetInfo() const
    {
        return { .m_colorFormat    = g_kHdrFormat,
                 .m_depthFormat    = g_kDepthFormat,
                 .m_samples        = m_msaaSamples,
                 .m_extent         = m_renderExtent,
                 .m_forwardLayout  = m_forwardPipeLayout,
                 .m_sceneSetLayout = m_sceneLayout };
    }

    void TVkClusteredRenderer::addHook( TRenderStage p_stage, std::unique_ptr<TRenderHook> p_hook )
    {
        TRenderHook& hook = *p_hook;
        m_hooks.push_back( { p_stage, std::move( p_hook ) } );
        hook.onTargetsChanged( renderTargetInfo(), true );
    }

    void TVkClusteredRenderer::removeRenderHook( TRenderHook& p_hook )
    {
        assert( !m_gpu.frameOpen() && "removeRenderHook must run outside an open frame" );
        const auto it = std::ranges::find( m_hooks, &p_hook, []( const THookEntry& p_e ) { return p_e.m_hook.get(); } );
        if ( it == m_hooks.end() ) return;
        m_gpu.waitIdle();
        it->m_hook->destroy();
        m_hooks.erase( it );
    }

    void TVkClusteredRenderer::notifyRenderHooks( bool p_pipelinesChanged )
    {
        const TRenderTargetInfo info = renderTargetInfo();
        for ( const THookEntry& entry : m_hooks ) entry.m_hook->onTargetsChanged( info, p_pipelinesChanged );
    }

    void TVkClusteredRenderer::releaseSizedTargets()
    {
        const auto release = [ this ]( TVkImage& p_img )
        {
            if ( p_img.valid() ) m_gpu.retire( std::move( p_img ) );
        };
        for ( uint32_t i = 0; i < g_kFramesInFlight; ++i )
        {
            release( m_depth[ i ] );
            release( m_depthMsaa[ i ] );
            release( m_hdrA[ i ] );
            release( m_hdrB[ i ] );
            release( m_hdrMsaa[ i ] );
            release( m_sceneColor[ i ] );
        }
        m_post.releaseTargets( m_gpu );
    }

    void TVkClusteredRenderer::initPostStack()
    {
        m_post.add( std::make_unique<TPostFog>() );
        m_post.add( std::make_unique<TPostBloom>() );
        m_post.add( std::make_unique<TPostTonemap>() );

        m_post.onResize( makePostContext() );
    }

    TImgFormat TVkClusteredRenderer::imgFormatFromVk( VkFormat p_format )
    {
        switch ( p_format )
        {
            case VK_FORMAT_B8G8R8A8_SRGB:
                return TImgFormat::B8G8R8A8Srgb;
            case VK_FORMAT_B8G8R8A8_UNORM:
                return TImgFormat::B8G8R8A8Unorm;
            case VK_FORMAT_R8G8B8A8_SRGB:
                return TImgFormat::RGBA8Srgb;
            case VK_FORMAT_R8G8B8A8_UNORM:
                return TImgFormat::RGBA8Unorm;
            default:
                return TImgFormat::B8G8R8A8Srgb;
        }
    }

    void TVkClusteredRenderer::resolveMsaaSampleCount()
    {
        VkPhysicalDeviceProperties props{};
        vkGetPhysicalDeviceProperties( m_gpu.physDevice(), &props );
        const VkSampleCountFlags supported = props.limits.framebufferColorSampleCounts & props.limits.framebufferDepthSampleCounts;
        const uint32_t           requested = std::max( m_gpu.requestedMsaaSamples(), 1u );

        m_msaaSamples = VK_SAMPLE_COUNT_1_BIT;
        for ( const VkSampleCountFlagBits count : { VK_SAMPLE_COUNT_8_BIT, VK_SAMPLE_COUNT_4_BIT, VK_SAMPLE_COUNT_2_BIT } )
        {
            if ( static_cast<uint32_t>( count ) <= requested && ( supported & count ) )
            {
                m_msaaSamples = count;
                break;
            }
        }
        TLOG_INFO() << "[TVkClusteredRenderer] MSAA " << static_cast<uint32_t>( m_msaaSamples ) << "x (requested " << requested << "x)";
    }

    void TVkClusteredRenderer::createDepth()
    {
        const VkExtent2D extent = m_renderExtent;

        for ( uint32_t i = 0; i < g_kFramesInFlight; ++i )
        {
            if ( m_depth[ i ].valid() ) m_gpu.retire( std::move( m_depth[ i ] ) );
            if ( m_depthMsaa[ i ].valid() ) m_gpu.retire( std::move( m_depthMsaa[ i ] ) );

            m_depth[ i ] = TVkImage( m_gpu.device(), m_gpu.physDevice(),
                                     { extent.width, extent.height, 1, 1, TImgFormat::D32Float, TImgUsage::DepthAttachment | TImgUsage::Sampled,
                                       TTexFilter::Nearest, TTexAddr::Clamp,
                                       true, false } );

            if ( msaaEnabled() )
            {
                TVkImageDesc msaaDesc{ extent.width,        extent.height,   1,     1,     TImgFormat::D32Float, TImgUsage::DepthAttachment,
                                       TTexFilter::Nearest, TTexAddr::Clamp, false, false, m_msaaSamples };
                m_depthMsaa[ i ] = TVkImage( m_gpu.device(), m_gpu.physDevice(), msaaDesc );
            }
        }
    }

    void TVkClusteredRenderer::createHdr()
    {
        const VkExtent2D extent = m_renderExtent;

        const TVkImageDesc desc{ extent.width,       extent.height,   1,    1,    TImgFormat::RGBA16Float, TImgUsage::ColorAttachment | TImgUsage::Sampled,
                                 TTexFilter::Linear, TTexAddr::Clamp, true, false };
        for ( uint32_t i = 0; i < g_kFramesInFlight; ++i )
        {
            if ( m_hdrA[ i ].valid() ) m_gpu.retire( std::move( m_hdrA[ i ] ) );
            if ( m_hdrB[ i ].valid() ) m_gpu.retire( std::move( m_hdrB[ i ] ) );
            if ( m_hdrMsaa[ i ].valid() ) m_gpu.retire( std::move( m_hdrMsaa[ i ] ) );
            m_hdrA[ i ] = TVkImage( m_gpu.device(), m_gpu.physDevice(), desc );
            m_hdrB[ i ] = TVkImage( m_gpu.device(), m_gpu.physDevice(), desc );

            if ( msaaEnabled() )
            {
                TVkImageDesc msaaDesc{
                        extent.width, extent.height, 1, 1, TImgFormat::RGBA16Float, TImgUsage::ColorAttachment, TTexFilter::Linear, TTexAddr::Clamp, false,
                        false,        m_msaaSamples };
                m_hdrMsaa[ i ] = TVkImage( m_gpu.device(), m_gpu.physDevice(), msaaDesc );
            }
        }
    }

    void TVkClusteredRenderer::createSceneColor()
    {
        const VkExtent2D   extent = m_renderExtent;
        const TVkImageDesc desc{
                extent.width,       extent.height,   1,    1,    imgFormatFromVk( m_gpu.swapFormat() ), TImgUsage::ColorAttachment | TImgUsage::Sampled,
                TTexFilter::Linear, TTexAddr::Clamp, true, false };
        for ( uint32_t i = 0; i < g_kFramesInFlight; ++i )
        {
            if ( m_sceneColor[ i ].valid() ) m_gpu.retire( std::move( m_sceneColor[ i ] ) );
            m_sceneColor[ i ] = TVkImage( m_gpu.device(), m_gpu.physDevice(), desc );
        }
        ++m_sceneColorGeneration;
    }

    void TVkClusteredRenderer::createShadowResources()
    {
        const VkDevice device = m_gpu.device();
        for ( uint32_t fi = 0; fi < g_kFramesInFlight; ++fi )
        {
            for ( VkImageView& view : m_shadowLayerViews[ fi ] )
            {
                if ( view != VK_NULL_HANDLE )
                {
                    vkDestroyImageView( device, view, nullptr );
                    view = VK_NULL_HANDLE;
                }
            }
            if ( m_shadowMaps[ fi ].valid() ) m_gpu.retire( std::move( m_shadowMaps[ fi ] ) );

            m_shadowMaps[ fi ] = TVkImage( device, m_gpu.physDevice(),
                                           { g_kShadowMapSize, g_kShadowMapSize, g_kMaxShadowMaps, 1, TImgFormat::D32Float,
                                             TImgUsage::DepthAttachment | TImgUsage::Sampled, TTexFilter::Linear, TTexAddr::Clamp,
                                             true, true } );

            for ( uint32_t i = 0; i < g_kMaxShadowMaps; ++i )
            {
                VkImageViewCreateInfo viewInfo{};
                viewInfo.sType                           = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
                viewInfo.image                           = m_shadowMaps[ fi ].handle();
                viewInfo.viewType                        = VK_IMAGE_VIEW_TYPE_2D;
                viewInfo.format                          = VK_FORMAT_D32_SFLOAT;
                viewInfo.subresourceRange.aspectMask     = VK_IMAGE_ASPECT_DEPTH_BIT;
                viewInfo.subresourceRange.baseMipLevel   = 0;
                viewInfo.subresourceRange.levelCount     = 1;
                viewInfo.subresourceRange.baseArrayLayer = i;
                viewInfo.subresourceRange.layerCount     = 1;

                if ( vkCreateImageView( device, &viewInfo, nullptr, &m_shadowLayerViews[ fi ][ i ] ) != VK_SUCCESS )
                    throw std::runtime_error( "[TVkClusteredRenderer] Failed to create shadow layer view" );
            }
        }
    }

    void TVkClusteredRenderer::createLayouts()
    {
        auto makeLayout = [ & ]( const std::vector<VkDescriptorSetLayoutBinding>& p_bindings ) -> VkDescriptorSetLayout
        {
            VkDescriptorSetLayoutCreateInfo ci{};
            ci.sType        = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
            ci.bindingCount = static_cast<uint32_t>( p_bindings.size() );
            ci.pBindings    = p_bindings.data();
            VkDescriptorSetLayout layout{};
            if ( vkCreateDescriptorSetLayout( m_gpu.device(), &ci, nullptr, &layout ) != VK_SUCCESS )
                throw std::runtime_error( "[TVkClusteredRenderer] Failed to create descriptor set layout" );
            return layout;
        };

        m_sceneLayout = makeLayout( {
                { 0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, nullptr },
                { 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_VERTEX_BIT, nullptr },
                { 2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr },
                { 3, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr },
                { 4, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr },
                { 5, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr },
                { 6, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_VERTEX_BIT, nullptr },
                { 7, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr },
                { 8, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr },
        } );

        m_cullLayout = makeLayout( {
                { 0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr },
                { 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr },
                { 2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr },
                { 3, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr },
                { 4, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr },
        } );

        m_spriteSetLayout = makeLayout( {
                { 0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_VERTEX_BIT, nullptr },
                { 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_VERTEX_BIT, nullptr },
        } );

        m_spriteTexLayout = makeLayout( {
                { 0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr },
        } );

        m_particleSimLayout = makeLayout( {
                { 0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr },
                { 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr },
                { 2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr },
                { 3, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr },
                { 4, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr },
                { 5, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr },
                { 6, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr },
                { 7, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr },
                { 8, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr },
        } );

        m_particleDrawLayout = makeLayout( {
                { 0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_VERTEX_BIT, nullptr },
                { 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_VERTEX_BIT, nullptr },
                { 2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_VERTEX_BIT, nullptr },
                { 3, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_VERTEX_BIT, nullptr },
        } );
    }

    void TVkClusteredRenderer::createParticleResources() {}

    void TVkClusteredRenderer::createFrameResources()
    {
        const VkDevice         device     = m_gpu.device();
        const VkPhysicalDevice physDevice = m_gpu.physDevice();

        constexpr TBufUsage kParticleState = TBufUsage::Storage | TBufUsage::CopySrc | TBufUsage::CopyDst;

        std::vector<uint32_t> freeList( g_kMaxParticles );
        for ( uint32_t i = 0; i < g_kMaxParticles; ++i ) freeList[ i ] = i;

        std::vector<TParticleData> zeros( g_kMaxParticles );

        TParticleCounters counters{};
        counters.m_freeCount     = g_kMaxParticles;
        counters.m_aliveCount    = 0;
        counters.m_vertexCount   = 6;
        counters.m_instanceCount = 0;

        const TParticleTexBuckets                               buckets{};
        std::array<TParticleTexDrawCmd, g_kMaxParticleTextures> texCmds{};

        m_frames.resize( g_kFramesInFlight );
        m_gpu.beginUploadBatch();
        for ( uint32_t i = 0; i < g_kFramesInFlight; ++i )
        {
            TFrameResources& frame    = m_frames[ i ];
            TVkFrameData&    gpuFrame = m_gpu.frameData( i );

            frame.m_lightGrid      = TVkBuffer( device, physDevice, g_kClusterCount * sizeof( TLightCell ), TBufUsage::Storage );
            frame.m_lightIndices   = TVkBuffer( device, physDevice, g_kClusterCount * g_kMaxLightsPerCluster * sizeof( uint32_t ), TBufUsage::Storage );
            frame.m_counter        = TVkBuffer( device, physDevice, sizeof( uint32_t ), TBufUsage::Storage | TBufUsage::CopyDst );
            frame.m_emitterBuf     = TVkBuffer( device, physDevice, g_kMaxEmitters * sizeof( TEmitterData ), TBufUsage::Storage | TBufUsage::HostVisible );
            frame.m_particleSimUBO = TVkBuffer( device, physDevice, sizeof( TParticleSimUBO ), TBufUsage::Uniform );

            frame.m_particleBuf         = TVkBuffer( device, physDevice, g_kMaxParticles * sizeof( TParticleData ), kParticleState );
            frame.m_freeListBuf         = TVkBuffer( device, physDevice, g_kMaxParticles * sizeof( uint32_t ), kParticleState );
            frame.m_drawIndexBuf        = TVkBuffer( device, physDevice, g_kMaxParticles * sizeof( uint32_t ), TBufUsage::Storage );
            frame.m_particleCounters    = TVkBuffer( device, physDevice, sizeof( TParticleCounters ),
                                                     TBufUsage::Storage | TBufUsage::Indirect | TBufUsage::CopySrc | TBufUsage::CopyDst );
            frame.m_texBucketBuf        = TVkBuffer( device, physDevice, sizeof( TParticleTexBuckets ), TBufUsage::Storage | TBufUsage::CopyDst );
            frame.m_compactDrawIndexBuf = TVkBuffer( device, physDevice, g_kMaxParticles * sizeof( uint32_t ), TBufUsage::Storage );
            frame.m_texDrawCmdBuf       = TVkBuffer( device, physDevice, g_kMaxParticleTextures * sizeof( TParticleTexDrawCmd ),
                                                     TBufUsage::Storage | TBufUsage::Indirect | TBufUsage::CopyDst );

            m_gpu.uploadBuffer( frame.m_freeListBuf, freeList.data(), freeList.size() * sizeof( uint32_t ) );
            m_gpu.uploadBuffer( frame.m_particleBuf, zeros.data(), zeros.size() * sizeof( TParticleData ) );
            m_gpu.uploadBuffer( frame.m_particleCounters, &counters, sizeof( counters ) );
            m_gpu.uploadBuffer( frame.m_texBucketBuf, &buckets, sizeof( buckets ) );
            m_gpu.uploadBuffer( frame.m_texDrawCmdBuf, texCmds.data(), texCmds.size() * sizeof( TParticleTexDrawCmd ) );

            const VkDescriptorSetLayout layouts[] = { m_sceneLayout, m_cullLayout, m_spriteSetLayout, m_particleSimLayout, m_particleDrawLayout };
            VkDescriptorSet             sets[ 5 ]{};

            VkDescriptorSetAllocateInfo ai{};
            ai.sType              = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
            ai.descriptorPool     = m_gpu.descPool();
            ai.descriptorSetCount = 5;
            ai.pSetLayouts        = layouts;
            if ( vkAllocateDescriptorSets( device, &ai, sets ) != VK_SUCCESS )
                throw std::runtime_error( "[TVkClusteredRenderer] Failed to allocate descriptor sets" );

            frame.m_sceneSet        = sets[ 0 ];
            frame.m_cullSet         = sets[ 1 ];
            frame.m_spriteSet       = sets[ 2 ];
            frame.m_particleSimSet  = sets[ 3 ];
            frame.m_particleDrawSet = sets[ 4 ];

            VkDescriptorBufferInfo sceneB{ gpuFrame.m_sceneUBO.handle(), 0, sizeof( TSceneUBO ) };
            VkDescriptorBufferInfo instB{ gpuFrame.m_instanceBuf.handle(), 0, gpuFrame.m_instanceBuf.size() };
            VkDescriptorBufferInfo lightB{ gpuFrame.m_lightBuf.handle(), 0, gpuFrame.m_lightBuf.size() };
            VkDescriptorBufferInfo gridB{ frame.m_lightGrid.handle(), 0, frame.m_lightGrid.size() };
            VkDescriptorBufferInfo idxB{ frame.m_lightIndices.handle(), 0, frame.m_lightIndices.size() };
            VkDescriptorBufferInfo cntB{ frame.m_counter.handle(), 0, frame.m_counter.size() };
            VkDescriptorBufferInfo sprB{ gpuFrame.m_spriteBuf.handle(), 0, gpuFrame.m_spriteBuf.size() };
            VkDescriptorBufferInfo boneB{ gpuFrame.m_boneBuf.handle(), 0, gpuFrame.m_boneBuf.size() };
            VkDescriptorBufferInfo blobB{ gpuFrame.m_blobBuf.handle(), 0, gpuFrame.m_blobBuf.size() };
            VkDescriptorBufferInfo blobGridB{ gpuFrame.m_blobGridBuf.handle(), 0, gpuFrame.m_blobGridBuf.size() };
            VkDescriptorImageInfo  shadowI{ m_shadowMaps[ i ].sampler(), m_shadowMaps[ i ].view(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };

            VkDescriptorBufferInfo simUboB{ frame.m_particleSimUBO.handle(), 0, sizeof( TParticleSimUBO ) };
            VkDescriptorBufferInfo partB{ frame.m_particleBuf.handle(), 0, frame.m_particleBuf.size() };
            VkDescriptorBufferInfo freeB{ frame.m_freeListBuf.handle(), 0, frame.m_freeListBuf.size() };
            VkDescriptorBufferInfo pcntB{ frame.m_particleCounters.handle(), 0, frame.m_particleCounters.size() };
            VkDescriptorBufferInfo drawB{ frame.m_drawIndexBuf.handle(), 0, frame.m_drawIndexBuf.size() };
            VkDescriptorBufferInfo emitB{ frame.m_emitterBuf.handle(), 0, frame.m_emitterBuf.size() };
            VkDescriptorBufferInfo bucketB{ frame.m_texBucketBuf.handle(), 0, frame.m_texBucketBuf.size() };
            VkDescriptorBufferInfo compactB{ frame.m_compactDrawIndexBuf.handle(), 0, frame.m_compactDrawIndexBuf.size() };
            VkDescriptorBufferInfo texCmdB{ frame.m_texDrawCmdBuf.handle(), 0, frame.m_texDrawCmdBuf.size() };

            const std::array<VkWriteDescriptorSet, 29> writes{ {
                    { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, frame.m_sceneSet, 0, 0, 1, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, nullptr, &sceneB,
                      nullptr },
                    { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, frame.m_sceneSet, 1, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr, &instB, nullptr },
                    { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, frame.m_sceneSet, 2, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr, &lightB,
                      nullptr },
                    { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, frame.m_sceneSet, 3, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr, &gridB, nullptr },
                    { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, frame.m_sceneSet, 4, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr, &idxB, nullptr },
                    { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, frame.m_sceneSet, 5, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &shadowI, nullptr,
                      nullptr },
                    { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, frame.m_sceneSet, 6, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr, &boneB, nullptr },
                    { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, frame.m_sceneSet, 7, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr, &blobB, nullptr },
                    { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, frame.m_sceneSet, 8, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr, &blobGridB,
                      nullptr },
                    { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, frame.m_cullSet, 0, 0, 1, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, nullptr, &sceneB, nullptr },
                    { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, frame.m_cullSet, 1, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr, &lightB, nullptr },
                    { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, frame.m_cullSet, 2, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr, &gridB, nullptr },
                    { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, frame.m_cullSet, 3, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr, &idxB, nullptr },
                    { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, frame.m_cullSet, 4, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr, &cntB, nullptr },
                    { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, frame.m_spriteSet, 0, 0, 1, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, nullptr, &sceneB,
                      nullptr },
                    { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, frame.m_spriteSet, 1, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr, &sprB, nullptr },
                    { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, frame.m_particleSimSet, 0, 0, 1, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, nullptr, &simUboB,
                      nullptr },
                    { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, frame.m_particleSimSet, 1, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr, &partB,
                      nullptr },
                    { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, frame.m_particleSimSet, 2, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr, &freeB,
                      nullptr },
                    { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, frame.m_particleSimSet, 3, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr, &pcntB,
                      nullptr },
                    { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, frame.m_particleSimSet, 4, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr, &drawB,
                      nullptr },
                    { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, frame.m_particleSimSet, 5, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr, &emitB,
                      nullptr },
                    { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, frame.m_particleSimSet, 6, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr, &bucketB,
                      nullptr },
                    { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, frame.m_particleSimSet, 7, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr, &compactB,
                      nullptr },
                    { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, frame.m_particleSimSet, 8, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr, &texCmdB,
                      nullptr },
                    { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, frame.m_particleDrawSet, 0, 0, 1, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, nullptr, &sceneB,
                      nullptr },
                    { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, frame.m_particleDrawSet, 1, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr, &partB,
                      nullptr },
                    { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, frame.m_particleDrawSet, 2, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr, &compactB,
                      nullptr },
                    { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, frame.m_particleDrawSet, 3, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr, &bucketB,
                      nullptr },
            } };
            vkUpdateDescriptorSets( device, static_cast<uint32_t>( writes.size() ), writes.data(), 0, nullptr );
        }
        m_gpu.endUploadBatch();
    }
}
