#define GLFW_INCLUDE_VULKAN
#include "Tomos/gpu/vulkan/TVkGpu.hh"

#include <algorithm>
#include <stdexcept>
#include <vector>

#include "Tomos/gpu/TGpuEnums.hh"
#include "Tomos/gpu/TRenderLimits.hh"
#include "Tomos/gpu/vulkan/TVkPass.hh"
#include "Tomos/gpu/vulkan/TVkUtil.hh"
#include "Tomos/gpu/vulkan/renderer/TVkClusteredRenderer.hh"

namespace Tomos
{
    namespace
    {
        constexpr size_t g_kStagingRingSize = 4u * 1024u * 1024u;  // 4 MiB fixed per slot
        constexpr size_t g_kStagingAlign = 16u;

        size_t alignUp( size_t p_value, size_t p_align )
        {
            return ( p_value + p_align - 1u ) & ~( p_align - 1u );
        }
    }  // namespace

    void TVkGpu::createUploadRing()
    {
        VkCommandBufferAllocateInfo allocInfo{};
        allocInfo.sType              = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
        allocInfo.commandPool        = m_uploadPool;
        allocInfo.level              = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        allocInfo.commandBufferCount = 1;

        VkFenceCreateInfo     fenceInfo{ VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
        VkSemaphoreCreateInfo semInfo{ VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO };

        for ( auto& slot : m_uploadSlots )
        {
            if ( vkAllocateCommandBuffers( m_device, &allocInfo, &slot.m_cmd ) != VK_SUCCESS )
                throw std::runtime_error( "[TVkGpu] Failed to allocate upload command buffer" );
            if ( vkCreateFence( m_device, &fenceInfo, nullptr, &slot.m_fence ) != VK_SUCCESS )
                throw std::runtime_error( "[TVkGpu] Failed to create upload fence" );
            if ( vkCreateSemaphore( m_device, &semInfo, nullptr, &slot.m_signal ) != VK_SUCCESS )
                throw std::runtime_error( "[TVkGpu] Failed to create upload semaphore" );
            slot.m_ring         = TVkBuffer( m_device, m_physDevice, g_kStagingRingSize, TBufUsage::CopySrc | TBufUsage::Staging );
            slot.m_bump         = 0;
            slot.m_semSignaled  = false;
        }
    }

    void TVkGpu::destroyUploadRing()
    {
        for ( auto& slot : m_uploadSlots )
        {
            if ( slot.m_inFlight && slot.m_fence != VK_NULL_HANDLE ) vkWaitForFences( m_device, 1, &slot.m_fence, VK_TRUE, UINT64_MAX );
            slot.m_overflow.clear();
            slot.m_ring         = {};
            slot.m_bump         = 0;
            slot.m_inFlight     = false;
            slot.m_semSignaled  = false;
            if ( slot.m_fence != VK_NULL_HANDLE ) vkDestroyFence( m_device, slot.m_fence, nullptr );
            slot.m_fence = VK_NULL_HANDLE;
            if ( slot.m_signal != VK_NULL_HANDLE ) vkDestroySemaphore( m_device, slot.m_signal, nullptr );
            slot.m_signal = VK_NULL_HANDLE;
            slot.m_cmd    = VK_NULL_HANDLE;  // freed with m_uploadPool
        }
    }

    void TVkGpu::waitUploadSlot( TVkUploadSlot& p_slot )
    {
        if ( p_slot.m_inFlight )
        {
            vkWaitForFences( m_device, 1, &p_slot.m_fence, VK_TRUE, UINT64_MAX );
            p_slot.m_inFlight = false;
        }
        vkResetFences( m_device, 1, &p_slot.m_fence );
        p_slot.m_overflow.clear();
        p_slot.m_bump = 0;
    }

    void TVkGpu::reclaimUploadSlots()
    {
        for ( auto& slot : m_uploadSlots )
        {
            if ( !slot.m_inFlight || slot.m_overflow.empty() ) continue;
            if ( vkGetFenceStatus( m_device, slot.m_fence ) == VK_SUCCESS ) slot.m_overflow.clear();
        }
    }

    std::pair<VkBuffer, VkDeviceSize> TVkGpu::writeStaging( const void* p_data, size_t p_size )
    {
        if ( p_data == nullptr ) throw std::runtime_error( "[TVkGpu] writeStaging: data is null" );
        if ( p_size == 0 ) throw std::runtime_error( "[TVkGpu] writeStaging: size is 0" );
        if ( !m_batchOpen ) throw std::runtime_error( "[TVkGpu] writeStaging: upload batch is not open" );

        TVkUploadSlot& slot   = m_uploadSlots[ m_uploadSlotIndex ];
        const size_t   offset = alignUp( slot.m_bump, g_kStagingAlign );

        if ( slot.m_ring.valid() && offset + p_size <= slot.m_ring.size() )
        {
            slot.m_ring.upload( p_data, offset, p_size );
            slot.m_bump    = offset + p_size;
            m_batchHasWork = true;
            return { slot.m_ring.handle(), static_cast<VkDeviceSize>( offset ) };
        }

        // Does not fit in the remaining ring - one-shot staging. Keeps the
        // persistent 4 MiB ring from permanently growing after a large asset load.
        TVkBuffer oneshot( m_device, m_physDevice, p_size, TBufUsage::CopySrc | TBufUsage::Staging );
        oneshot.upload( p_data, 0, p_size );
        const VkBuffer handle = oneshot.handle();
        slot.m_overflow.push_back( std::move( oneshot ) );
        m_batchHasWork = true;
        return { handle, 0 };
    }

    void TVkGpu::beginUploadBatch()
    {
        if ( m_batchOpen ) throw std::runtime_error( "[TVkGpu] Upload batch already open" );

        TVkUploadSlot& slot = m_uploadSlots[ m_uploadSlotIndex ];
        waitUploadSlot( slot );

        vkResetCommandBuffer( slot.m_cmd, 0 );

        VkCommandBufferBeginInfo beginInfo{};
        beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        vkBeginCommandBuffer( slot.m_cmd, &beginInfo );

        m_batchCmd           = slot.m_cmd;
        m_batchOpen          = true;
        m_batchHasWork       = false;
        m_batchHasBufferCopy = false;
    }

    void TVkGpu::endUploadBatch()
    {
        if ( !m_batchOpen ) return;

        TVkUploadSlot& slot = m_uploadSlots[ m_uploadSlotIndex ];

        if ( !m_batchHasWork )
        {
            vkEndCommandBuffer( slot.m_cmd );
            m_batchCmd           = VK_NULL_HANDLE;
            m_batchOpen          = false;
            m_batchHasBufferCopy = false;
            return;
        }

        if ( m_batchHasBufferCopy )
        {
            VkUtil::memoryBarrier( slot.m_cmd, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                                   VK_PIPELINE_STAGE_2_VERTEX_INPUT_BIT | VK_PIPELINE_STAGE_2_INDEX_INPUT_BIT | VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT
                                       | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                                   VK_ACCESS_2_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_2_INDEX_READ_BIT | VK_ACCESS_2_SHADER_READ_BIT
                                       | VK_ACCESS_2_SHADER_STORAGE_READ_BIT );
        }

        vkEndCommandBuffer( slot.m_cmd );

        const VkPipelineStageFlags waitStage = VK_PIPELINE_STAGE_TRANSFER_BIT;
        VkSubmitInfo               submitInfo{};
        submitInfo.sType              = VK_STRUCTURE_TYPE_SUBMIT_INFO;
        submitInfo.commandBufferCount = 1;
        submitInfo.pCommandBuffers    = &slot.m_cmd;
        if ( slot.m_semSignaled )
        {
            submitInfo.waitSemaphoreCount = 1;
            submitInfo.pWaitSemaphores    = &slot.m_signal;
            submitInfo.pWaitDstStageMask  = &waitStage;
        }
        submitInfo.signalSemaphoreCount = 1;
        submitInfo.pSignalSemaphores    = &slot.m_signal;

        if ( vkQueueSubmit( m_graphicsQueue, 1, &submitInfo, slot.m_fence ) != VK_SUCCESS )
            throw std::runtime_error( "[TVkGpu] Upload batch submit failed" );
        m_deviceIdle = false;

        slot.m_inFlight    = true;
        slot.m_semSignaled = true;

        m_uploadSlotIndex    = ( m_uploadSlotIndex + 1 ) % g_kFramesInFlight;
        m_batchCmd           = VK_NULL_HANDLE;
        m_batchOpen          = false;
        m_batchHasWork       = false;
        m_batchHasBufferCopy = false;
    }

    void TVkGpu::uploadBuffer( TVkBuffer& p_dst, const void* p_data, size_t p_size )
    {
        const bool ownedBatch = !m_batchOpen;
        if ( ownedBatch ) beginUploadBatch();

        const auto [ stagingBuf, stagingOff ] = writeStaging( p_data, p_size );

        VkBufferCopy region{};
        region.srcOffset = stagingOff;
        region.size      = p_size;
        vkCmdCopyBuffer( m_batchCmd, stagingBuf, p_dst.handle(), 1, &region );
        m_batchHasBufferCopy = true;

        if ( ownedBatch ) endUploadBatch();
    }

    void TVkGpu::uploadImage( TVkImage& p_dst, const void* p_pixels, uint32_t p_width, uint32_t p_height )
    {
        const bool ownedBatch = !m_batchOpen;
        if ( ownedBatch ) beginUploadBatch();

        const size_t   bpp       = bytesPerPixel( p_dst.imgFormat() );
        const size_t   byteSize  = static_cast<size_t>( p_width ) * p_height * bpp;
        const uint32_t mipLevels = std::max( 1u, p_dst.mipLevels() );

        const auto [ stagingBuf, stagingOff ] = writeStaging( p_pixels, byteSize );

        VkCommandBuffer p_cmd = m_batchCmd;

        // Transition only mip 0 for the buffer copy; remaining levels stay UNDEFINED until blit.
        VkUtil::imageBarrier( p_cmd, p_dst.handle(), VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_2_NONE,
                              VK_ACCESS_2_NONE, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_IMAGE_ASPECT_COLOR_BIT, p_dst.layers(), 1 );

        VkBufferImageCopy region{};
        region.bufferOffset                = stagingOff;
        region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        region.imageSubresource.layerCount = 1;
        region.imageExtent                 = { p_width, p_height, 1 };
        vkCmdCopyBufferToImage( p_cmd, stagingBuf, p_dst.handle(), VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region );

        if ( mipLevels == 1 )
        {
            VkUtil::imageBarrier( p_cmd, p_dst.handle(), VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                  VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                                  VK_ACCESS_2_SHADER_READ_BIT );
        }
        else
        {
            // Generate the rest of the chain with linear blits (requires CopySrc|CopyDst usage).
            auto mipBarrier = [ & ]( uint32_t p_mip, VkImageLayout p_old, VkImageLayout p_new, VkPipelineStageFlags2 p_srcStage, VkAccessFlags2 p_srcAccess,
                                     VkPipelineStageFlags2 p_dstStage, VkAccessFlags2 p_dstAccess )
            {
                VkImageMemoryBarrier2 barrier{};
                barrier.sType                           = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
                barrier.srcStageMask                    = p_srcStage;
                barrier.srcAccessMask                   = p_srcAccess;
                barrier.dstStageMask                    = p_dstStage;
                barrier.dstAccessMask                   = p_dstAccess;
                barrier.oldLayout                       = p_old;
                barrier.newLayout                       = p_new;
                barrier.image                           = p_dst.handle();
                barrier.subresourceRange.aspectMask     = VK_IMAGE_ASPECT_COLOR_BIT;
                barrier.subresourceRange.baseMipLevel   = p_mip;
                barrier.subresourceRange.levelCount     = 1;
                barrier.subresourceRange.baseArrayLayer = 0;
                barrier.subresourceRange.layerCount     = 1;

                VkDependencyInfo dep{};
                dep.sType                   = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
                dep.imageMemoryBarrierCount = 1;
                dep.pImageMemoryBarriers    = &barrier;
                vkCmdPipelineBarrier2( p_cmd, &dep );
            };

            auto mipW = static_cast<int32_t>( p_width );
            auto mipH = static_cast<int32_t>( p_height );

            for ( uint32_t level = 1; level < mipLevels; ++level )
            {
                const VkPipelineStageFlags2 srcWriteStage = ( level == 1 ) ? VK_PIPELINE_STAGE_2_COPY_BIT : VK_PIPELINE_STAGE_2_BLIT_BIT;

                mipBarrier( level - 1, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, srcWriteStage,
                            VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_BLIT_BIT, VK_ACCESS_2_TRANSFER_READ_BIT );

                // Destination mip starts UNDEFINED -> TRANSFER_DST.
                mipBarrier( level, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_2_NONE, VK_ACCESS_2_NONE,
                            VK_PIPELINE_STAGE_2_BLIT_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT );

                const int32_t nextW = mipW > 1 ? mipW / 2 : 1;
                const int32_t nextH = mipH > 1 ? mipH / 2 : 1;

                VkImageBlit blit{};
                blit.srcOffsets[ 0 ]               = { 0, 0, 0 };
                blit.srcOffsets[ 1 ]               = { mipW, mipH, 1 };
                blit.srcSubresource.aspectMask     = VK_IMAGE_ASPECT_COLOR_BIT;
                blit.srcSubresource.mipLevel       = level - 1;
                blit.srcSubresource.baseArrayLayer = 0;
                blit.srcSubresource.layerCount     = 1;
                blit.dstOffsets[ 0 ]               = { 0, 0, 0 };
                blit.dstOffsets[ 1 ]               = { nextW, nextH, 1 };
                blit.dstSubresource.aspectMask     = VK_IMAGE_ASPECT_COLOR_BIT;
                blit.dstSubresource.mipLevel       = level;
                blit.dstSubresource.baseArrayLayer = 0;
                blit.dstSubresource.layerCount     = 1;

                vkCmdBlitImage( p_cmd, p_dst.handle(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, p_dst.handle(), VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit,
                                VK_FILTER_LINEAR );

                mipBarrier( level - 1, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_BLIT_BIT,
                            VK_ACCESS_2_TRANSFER_READ_BIT, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_READ_BIT );

                mipW = nextW;
                mipH = nextH;
            }

            mipBarrier( mipLevels - 1, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_BLIT_BIT,
                        VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_READ_BIT );
        }

        if ( ownedBatch ) endUploadBatch();
    }

    void TVkGpu::updateImage( TVkImage& p_dst, const void* p_pixels, uint32_t p_width, uint32_t p_height )
    {
        if ( !p_dst.valid() ) throw std::runtime_error( "[TVkGpu] updateImage: destination image is invalid" );
        if ( p_pixels == nullptr ) throw std::runtime_error( "[TVkGpu] updateImage: pixels is null" );
        if ( p_dst.mipLevels() != 1 ) throw std::runtime_error( "[TVkGpu] updateImage: requires mipLevels == 1" );
        if ( p_width != p_dst.width() || p_height != p_dst.height() )
            throw std::runtime_error( "[TVkGpu] updateImage: size mismatch with destination image" );

        const bool ownedBatch = !m_batchOpen;
        if ( ownedBatch ) beginUploadBatch();

        const size_t byteSize                 = static_cast<size_t>( p_width ) * p_height * bytesPerPixel( p_dst.imgFormat() );
        const auto [ stagingBuf, stagingOff ] = writeStaging( p_pixels, byteSize );

        VkCommandBuffer p_cmd = m_batchCmd;

        VkUtil::imageBarrier( p_cmd, p_dst.handle(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                              VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_READ_BIT, VK_PIPELINE_STAGE_2_COPY_BIT,
                              VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_IMAGE_ASPECT_COLOR_BIT, p_dst.layers(), 1 );

        VkBufferImageCopy region{};
        region.bufferOffset                = stagingOff;
        region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        region.imageSubresource.layerCount = 1;
        region.imageExtent                 = { p_width, p_height, 1 };
        vkCmdCopyBufferToImage( p_cmd, stagingBuf, p_dst.handle(), VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region );

        VkUtil::imageBarrier( p_cmd, p_dst.handle(), VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                              VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                              VK_ACCESS_2_SHADER_READ_BIT, VK_IMAGE_ASPECT_COLOR_BIT, p_dst.layers(), 1 );

        if ( ownedBatch ) endUploadBatch();
    }

    void TVkGpu::uploadFrameState( TVkFrameData& p_frame )
    {
        TSceneUBO sceneUbo{};
        sceneUbo.m_viewProj      = m_frameState.m_viewProj;
        sceneUbo.m_view          = m_frameState.m_view;
        sceneUbo.m_viewInv       = m_frameState.m_viewInv;
        sceneUbo.m_projInv       = m_frameState.m_projInv;
        sceneUbo.m_cameraPosNear = glm::vec4( glm::vec3( m_frameState.m_viewInv[ 3 ] ), m_frameState.m_near );
        sceneUbo.m_screenFar     = glm::vec4( static_cast<float>( m_renderExtent.width ), static_cast<float>( m_renderExtent.height ), m_frameState.m_far,
                                              static_cast<float>( m_frameState.m_lights.size() ) );
        sceneUbo.m_clusterGrid   = glm::uvec4( g_kClusterX, g_kClusterY, g_kClusterZ, g_kMaxLightsPerCluster );
        sceneUbo.m_debug         = glm::uvec4( static_cast<uint32_t>( m_frameState.m_debugMode ), 0u, 0u, 0u );
        sceneUbo.m_time          = m_frameState.m_time;
        sceneUbo.m_ambient       = glm::vec4( m_frameState.m_ambient, 0.0f );

        p_frame.m_sceneUBO.upload( &sceneUbo, 0, sizeof( TSceneUBO ) );

        if ( !m_frameState.m_instances.empty() )
            p_frame.m_instanceBuf.upload( m_frameState.m_instances.data(), 0, m_frameState.m_instances.size() * sizeof( TInstanceData ) );

        if ( !m_frameState.m_lights.empty() ) p_frame.m_lightBuf.upload( m_frameState.m_lights.data(), 0, m_frameState.m_lights.size() * sizeof( TLightData ) );

        if ( !m_frameState.m_sprites.empty() )
            p_frame.m_spriteBuf.upload( m_frameState.m_sprites.data(), 0, m_frameState.m_sprites.size() * sizeof( TSpriteData ) );

        if ( !m_frameState.m_bones.empty() ) p_frame.m_boneBuf.upload( m_frameState.m_bones.data(), 0, m_frameState.m_bones.size() * sizeof( glm::mat4 ) );

        m_renderer->uploadParticles( m_frameIndex, m_frameState );
    }

}  // namespace Tomos
