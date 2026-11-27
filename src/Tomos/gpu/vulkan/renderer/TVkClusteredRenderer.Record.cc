#include "Tomos/gpu/vulkan/renderer/TVkClusteredRenderer.hh"

#include <algorithm>
#include <glm/glm.hpp>
#include <stdexcept>
#include <vector>

#include "Tomos/gpu/vulkan/TVkGpu.hh"
#include "Tomos/gpu/vulkan/TVkMaterial.hh"
#include "Tomos/gpu/vulkan/TVkMesh.hh"
#include "Tomos/gpu/vulkan/TVkUtil.hh"
#include "Tomos/util/math/TDirShadow.hh"
#include "Tomos/util/math/TFrustum.hh"
#include "Tomos/util/math/TPointShadow.hh"
#include "Tomos/util/memory/TArenaAllocator.hh"
#include "Tomos/util/memory/TFrameAllocator.hh"
#include "Tomos/util/profile/TProfile.hh"

namespace Tomos
{
    void TVkClusteredRenderer::render( VkCommandBuffer p_cmd, uint32_t p_frameIndex, const TFrameState& p_state )
    {
        TOMOS_PROFILE_SCOPE( "GPU.Record" );

        TFrameResources& frame = m_frames[ p_frameIndex ];
        m_textureTable.beginFrame();

#if TOMOS_DEBUG
        m_tsFrameIndex = p_frameIndex;
        if ( TFrameProfiler::get().isCaptureEnabled() )
        {
            m_gpuTimestamps.ensureCreated( m_gpu.device(), g_kFramesInFlight );
            m_gpuTimestamps.resolvePrevious( m_gpu.device(), p_frameIndex, m_gpu.timestampPeriod() );
            m_gpuTimestamps.beginRecord( p_cmd, p_frameIndex );
        }
#endif

        TOMOS_PROFILE_GPU_BEGIN( m_gpuTimestamps, p_cmd, p_frameIndex, Shadows );
        recordShadowPasses( p_cmd, p_frameIndex, p_state, frame );
        TOMOS_PROFILE_GPU_END( m_gpuTimestamps, p_cmd, p_frameIndex, Shadows );

        TOMOS_PROFILE_GPU_BEGIN( m_gpuTimestamps, p_cmd, p_frameIndex, ClusterCull );
        recordClusterCull( p_cmd, frame );
        TOMOS_PROFILE_GPU_END( m_gpuTimestamps, p_cmd, p_frameIndex, ClusterCull );

        recordForwardPass( p_cmd, p_frameIndex, p_state, frame );

        TOMOS_PROFILE_GPU_BEGIN( m_gpuTimestamps, p_cmd, p_frameIndex, ParticleSim );
        recordParticleSim( p_cmd, p_frameIndex, frame, static_cast<uint32_t>( p_state.m_emitters.size() ) );
        TOMOS_PROFILE_GPU_END( m_gpuTimestamps, p_cmd, p_frameIndex, ParticleSim );

        TOMOS_PROFILE_GPU_BEGIN( m_gpuTimestamps, p_cmd, p_frameIndex, ParticleDraw );
        // Last scene pass: also resolves MSAA, so it always runs.
        recordParticlePass( p_cmd, p_frameIndex, p_state, frame );
        TOMOS_PROFILE_GPU_END( m_gpuTimestamps, p_cmd, p_frameIndex, ParticleDraw );

        recordPost( p_cmd, p_frameIndex, p_state );
    }

    void TVkClusteredRenderer::uploadParticles( uint32_t p_frameIndex, const TFrameState& p_state )
    {
        TFrameResources& frame = m_frames[ p_frameIndex ];

        TParticleSimUBO sim{};
        sim.m_dt           = p_state.m_particleDt;
        sim.m_emitterCount = static_cast<uint32_t>( p_state.m_emitters.size() );
        sim.m_maxParticles = g_kMaxParticles;
        sim.m_frameIndex   = m_particleFrameCounter++;
        frame.m_particleSimUBO.upload( &sim, 0, sizeof( sim ) );

        if ( !p_state.m_emitters.empty() )
        {
            frame.m_emitterBuf.upload( p_state.m_emitters.data(), 0, p_state.m_emitters.size() * sizeof( TEmitterData ) );
        }
    }

    void TVkClusteredRenderer::recordShadowPasses( VkCommandBuffer p_cmd, uint32_t p_frameIndex, const TFrameState& p_state, const TFrameResources& p_frame )
    {
        bool anyShadow = false;
        for ( const TLightData& light : p_state.m_lights )
        {
            if ( light.m_shadowMap >= 0 )
            {
                anyShadow = true;
                break;
            }
        }

        const uint32_t fi         = p_frameIndex % g_kFramesInFlight;
        TVkImage&      shadows    = m_shadowMaps[ fi ];
        auto&          layerViews = m_shadowLayerViews[ fi ];

        // Lit shaders always bind the shadow array, so it must be in the read layout even when unused.
        if ( !anyShadow )
        {
            VkUtil::imageBarrier( p_cmd, shadows.handle(), VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                  VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                                  VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, VK_IMAGE_ASPECT_DEPTH_BIT, g_kMaxShadowMaps );
            return;
        }

        VkUtil::imageBarrier( p_cmd, shadows.handle(), VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
                              VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
                              VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
                              VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, VK_IMAGE_ASPECT_DEPTH_BIT, g_kMaxShadowMaps );

        VkViewport viewport{};
        viewport.width    = static_cast<float>( g_kShadowMapSize );
        viewport.height   = static_cast<float>( g_kShadowMapSize );
        viewport.minDepth = 0.0f;
        viewport.maxDepth = 1.0f;

        VkRect2D scissor{};
        scissor.extent = { g_kShadowMapSize, g_kShadowMapSize };

        auto drawCasters = [ & ]( const glm::mat4& p_lightVP, const TLightData& p_light )
        {
            // Cull casters to this layer's light frustum.
            glm::vec4 planes[ 6 ];
            extractFrustumPlanes( p_lightVP, planes );

            vkCmdBindDescriptorSets( p_cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_shadowPipeLayout, 0, 1, &p_frame.m_sceneSet, 0, nullptr );
            vkCmdPushConstants( p_cmd, m_shadowPipeLayout, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof( glm::mat4 ), &p_lightVP );
            // Shadows stay double-sided to avoid holes in thin foliage / two-sided props.
            vkCmdSetCullMode( p_cmd, VK_CULL_MODE_NONE );

            int            lastSkinned = -1;
            const TVkMesh* lastMesh    = nullptr;
            for ( const TDrawCall& dc : p_state.m_drawCalls )
            {
                if ( !dc.m_castShadow ) continue;
                if ( dc.m_mesh == nullptr || dc.m_mesh->m_position == nullptr ) continue;
                if ( dc.m_bounds.valid() && !aabbIntersectsFrustum( dc.m_bounds, planes ) ) continue;
                if ( dc.m_mesh->m_drawCount == 0 || dc.m_instanceCount == 0 ) continue;

                const bool skinned = dc.m_skinned && dc.m_mesh->m_joints && dc.m_mesh->m_weights;
                if ( static_cast<int>( skinned ) != lastSkinned )
                {
                    lastSkinned = static_cast<int>( skinned );
                    lastMesh    = nullptr;  // vertex layout differs
                    vkCmdBindPipeline( p_cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, skinned ? m_skinnedShadowPipeline : m_shadowPipeline );
                }

                const bool meshBound = dc.m_mesh == lastMesh;
                lastMesh             = dc.m_mesh;
                if ( !meshBound )
                {
                    const VkBuffer     bufs[]       = { dc.m_mesh->m_position->handle(), skinned ? dc.m_mesh->m_joints->handle() : VK_NULL_HANDLE,
                                                        skinned ? dc.m_mesh->m_weights->handle() : VK_NULL_HANDLE };
                    const VkDeviceSize offsets[ 3 ] = {};
                    vkCmdBindVertexBuffers( p_cmd, 0, skinned ? 3u : 1u, bufs, offsets );
                }

                if ( dc.m_mesh->isIndexed() )
                {
                    const VkIndexType indexType = dc.m_mesh->m_is16BitIndex ? VK_INDEX_TYPE_UINT16 : VK_INDEX_TYPE_UINT32;
                    if ( !meshBound ) vkCmdBindIndexBuffer( p_cmd, dc.m_mesh->m_index->handle(), 0, indexType );
                    vkCmdDrawIndexed( p_cmd, dc.m_mesh->m_drawCount, dc.m_instanceCount, 0, 0, dc.m_instanceOffset );
                }
                else
                {
                    vkCmdDraw( p_cmd, dc.m_mesh->m_drawCount, dc.m_instanceCount, 0, dc.m_instanceOffset );
                }
            }

            // Sprite casters: directional lights push their direction, point/spot their position.
            if ( !p_state.m_shadowSpriteBatches.empty() )
            {
                struct
                {
                    glm::mat4 m_lightVP;
                    glm::vec4 m_light;
                } push{ p_lightVP, p_light.m_type == 1u ? glm::vec4( p_light.m_direction, 0.0f ) : glm::vec4( p_light.m_position, 1.0f ) };

                vkCmdBindPipeline( p_cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_shadowSpritePipeline );
                vkCmdBindDescriptorSets( p_cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_shadowSpritePipeLayout, 0, 1, &p_frame.m_spriteSet, 0, nullptr );
                vkCmdPushConstants( p_cmd, m_shadowSpritePipeLayout, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof( push ), &push );

                const VkDescriptorSet texTable = m_textureTable.set();
                vkCmdBindDescriptorSets( p_cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_shadowSpritePipeLayout, 1, 1, &texTable, 0, nullptr );
                for ( const TSpriteBatch& batch : p_state.m_shadowSpriteBatches )
                    vkCmdDraw( p_cmd, 12, batch.m_count, 0, batch.m_offset );  // card + contact disc
            }
        };

        auto renderLayer = [ & ]( int32_t p_layer, const glm::mat4& p_lightVP, const TLightData& p_light )
        {
            if ( p_layer < 0 || p_layer >= static_cast<int32_t>( g_kMaxShadowMaps ) ) return;

            VkRenderingAttachmentInfo depthAtt{};
            depthAtt.sType                   = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
            depthAtt.imageView               = layerViews[ static_cast<size_t>( p_layer ) ];
            depthAtt.imageLayout             = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
            depthAtt.loadOp                  = VK_ATTACHMENT_LOAD_OP_CLEAR;
            depthAtt.storeOp                 = VK_ATTACHMENT_STORE_OP_STORE;
            depthAtt.clearValue.depthStencil = { 1.0f, 0 };

            VkRenderingInfo rendering{};
            rendering.sType             = VK_STRUCTURE_TYPE_RENDERING_INFO;
            rendering.renderArea.extent = { g_kShadowMapSize, g_kShadowMapSize };
            rendering.layerCount        = 1;
            rendering.pDepthAttachment  = &depthAtt;

            vkCmdBeginRendering( p_cmd, &rendering );
            vkCmdSetViewport( p_cmd, 0, 1, &viewport );
            vkCmdSetScissor( p_cmd, 0, 1, &scissor );
            drawCasters( p_lightVP, p_light );
            vkCmdEndRendering( p_cmd );
        };

        for ( const TLightData& light : p_state.m_lights )
        {
            if ( light.m_shadowMap < 0 ) continue;

            if ( light.m_type == 0 )  // point: 6 cube faces
            {
                for ( uint32_t face = 0; face < g_kPointShadowFaces; ++face )
                {
                    const glm::mat4 faceVP = pointShadowFaceVP( light.m_position, light.m_maxRange, face );
                    renderLayer( light.m_shadowMap + static_cast<int32_t>( face ), faceVP, light );
                }
            }
            else if ( light.m_cascadeCount > 1 )  // directional CSM
            {
                const int32_t cascades = glm::clamp( light.m_cascadeCount, 1, static_cast<int32_t>( g_kDirShadowCascades ) );
                for ( int32_t i = 0; i < cascades; ++i ) renderLayer( light.m_shadowMap + i, light.m_cascadeVP[ static_cast<size_t>( i ) ], light );
            }
            else  // spot
            {
                renderLayer( light.m_shadowMap, light.m_cascadeVP[ 0 ], light );
            }
        }

        VkUtil::imageBarrier( p_cmd, shadows.handle(), VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                              VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
                              VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
                              VK_IMAGE_ASPECT_DEPTH_BIT, g_kMaxShadowMaps );
    }

    void TVkClusteredRenderer::recordClusterCull( VkCommandBuffer p_cmd, const TFrameResources& p_frame )
    {
        vkCmdFillBuffer( p_cmd, p_frame.m_counter.handle(), 0, sizeof( uint32_t ), 0 );
        VkUtil::memoryBarrier( p_cmd, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                               VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT );

        vkCmdBindPipeline( p_cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_cullPipeline );
        vkCmdBindDescriptorSets( p_cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_cullPipeLayout, 0, 1, &p_frame.m_cullSet, 0, nullptr );
        vkCmdDispatch( p_cmd, ( g_kClusterCount + 63 ) / 64, 1, 1 );

        VkUtil::memoryBarrier( p_cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                               VK_ACCESS_2_SHADER_STORAGE_READ_BIT );
    }

    void TVkClusteredRenderer::recordForwardPass( VkCommandBuffer p_cmd, uint32_t p_frameIndex, const TFrameState& p_state, const TFrameResources& p_frame )
    {
        TOMOS_PROFILE_GPU_BEGIN( m_gpuTimestamps, p_cmd, m_tsFrameIndex, ForwardOpaque );

        const VkExtent2D extent = m_renderExtent;
        const uint32_t   slot   = p_frameIndex % g_kFramesInFlight;
        TVkImage&        color  = msaaEnabled() ? m_hdrMsaa[ slot ] : m_hdrA[ slot ];
        TVkImage&        depth  = msaaEnabled() ? m_depthMsaa[ slot ] : m_depth[ slot ];

        VkImageMemoryBarrier2 discardBarriers[ 2 ]{};
        discardBarriers[ 0 ].sType                           = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
        discardBarriers[ 0 ].srcStageMask                    = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
        discardBarriers[ 0 ].srcAccessMask                   = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
        discardBarriers[ 0 ].dstStageMask                    = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
        discardBarriers[ 0 ].dstAccessMask                   = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
        discardBarriers[ 0 ].oldLayout                       = VK_IMAGE_LAYOUT_UNDEFINED;
        discardBarriers[ 0 ].newLayout                       = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        discardBarriers[ 0 ].image                           = color.handle();
        discardBarriers[ 0 ].subresourceRange.aspectMask     = VK_IMAGE_ASPECT_COLOR_BIT;
        discardBarriers[ 0 ].subresourceRange.levelCount     = 1;
        discardBarriers[ 0 ].subresourceRange.layerCount     = 1;

        discardBarriers[ 1 ].sType                           = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
        discardBarriers[ 1 ].srcStageMask                    = VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT
                                             | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
        discardBarriers[ 1 ].srcAccessMask                   = VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
        discardBarriers[ 1 ].dstStageMask                    = VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT;
        discardBarriers[ 1 ].dstAccessMask                   = VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        discardBarriers[ 1 ].oldLayout                       = VK_IMAGE_LAYOUT_UNDEFINED;
        discardBarriers[ 1 ].newLayout                       = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
        discardBarriers[ 1 ].image                           = depth.handle();
        discardBarriers[ 1 ].subresourceRange.aspectMask     = VK_IMAGE_ASPECT_DEPTH_BIT;
        discardBarriers[ 1 ].subresourceRange.levelCount     = 1;
        discardBarriers[ 1 ].subresourceRange.layerCount     = 1;
        VkUtil::imageBarriers( p_cmd, discardBarriers, 2 );

        VkRenderingAttachmentInfo colorAtt{};
        colorAtt.sType       = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
        colorAtt.imageView   = color.view();
        colorAtt.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        colorAtt.loadOp      = VK_ATTACHMENT_LOAD_OP_CLEAR;
        colorAtt.storeOp     = VK_ATTACHMENT_STORE_OP_STORE;
        colorAtt.clearValue  = { { { 0.02f, 0.02f, 0.03f, 1.0f } } };

        VkRenderingAttachmentInfo depthAtt{};
        depthAtt.sType                   = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
        depthAtt.imageView               = depth.view();
        depthAtt.imageLayout             = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
        depthAtt.loadOp                  = VK_ATTACHMENT_LOAD_OP_CLEAR;
        depthAtt.storeOp                 = VK_ATTACHMENT_STORE_OP_STORE;
        depthAtt.clearValue.depthStencil = { 1.0f, 0 };

        VkRenderingInfo rendering{};
        rendering.sType                = VK_STRUCTURE_TYPE_RENDERING_INFO;
        rendering.renderArea.extent    = extent;
        rendering.layerCount           = 1;
        rendering.colorAttachmentCount = 1;
        rendering.pColorAttachments    = &colorAtt;
        rendering.pDepthAttachment     = &depthAtt;

        vkCmdBeginRendering( p_cmd, &rendering );

        VkViewport viewport{};
        viewport.width    = static_cast<float>( extent.width );
        viewport.height   = static_cast<float>( extent.height );
        viewport.minDepth = 0.0f;
        viewport.maxDepth = 1.0f;
        vkCmdSetViewport( p_cmd, 0, 1, &viewport );

        VkRect2D scissor{};
        scissor.extent = extent;
        vkCmdSetScissor( p_cmd, 0, 1, &scissor );

        vkCmdBindDescriptorSets( p_cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_forwardPipeLayout, 0, 1, &p_frame.m_sceneSet, 0, nullptr );
        const VkDescriptorSet textureTable = m_textureTable.set();
        vkCmdBindDescriptorSets( p_cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_forwardPipeLayout, 2, 1, &textureTable, 0, nullptr );

        // Last-bound state; draws are sorted by technique/material/mesh, so most binds repeat.
        struct
        {
            VkPipeline      m_pipeline = VK_NULL_HANDLE;
            VkCullModeFlags m_cull     = VK_CULL_MODE_FLAG_BITS_MAX_ENUM;
            VkDescriptorSet m_material = VK_NULL_HANDLE;
            const TVkMesh*  m_mesh     = nullptr;
            bool            m_skinned  = false;
        } bound;

        auto drawMesh = [ & ]( const TDrawCall& p_dc, bool p_blend )
        {
            if ( !p_dc.m_visible ) return;
            if ( p_dc.m_mesh == nullptr || p_dc.m_material == nullptr ) return;
            if ( p_dc.m_mesh->m_position == nullptr || p_dc.m_mesh->m_texCoord == nullptr || p_dc.m_mesh->m_normal == nullptr ||
                 p_dc.m_mesh->m_tangent == nullptr )
                return;
            if ( p_dc.m_mesh->m_drawCount == 0 || p_dc.m_instanceCount == 0 ) return;

            const bool skinned = p_dc.m_skinned && p_dc.m_mesh->m_joints && p_dc.m_mesh->m_weights;

            const auto techIdx = static_cast<size_t>( p_dc.m_material->technique() );
            if ( techIdx >= m_meshTechniques.size() ) return;
            const VkPipeline pipe = m_meshTechniques[ techIdx ].pick( p_blend, skinned );
            if ( pipe == VK_NULL_HANDLE ) return;
            if ( pipe != bound.m_pipeline )
            {
                vkCmdBindPipeline( p_cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe );
                bound.m_pipeline = pipe;
            }

            // Single-sided materials cull back faces; double-sided draw both
            // (forward.frag still flips normals toward the camera for those).
            const VkCullModeFlags cull = p_dc.m_material->doubleSided() ? VK_CULL_MODE_NONE : VK_CULL_MODE_BACK_BIT;
            if ( cull != bound.m_cull )
            {
                vkCmdSetCullMode( p_cmd, cull );
                bound.m_cull = cull;
            }

            const VkDescriptorSet matSet = p_dc.m_material->descriptorSet( p_frameIndex );
            if ( matSet != bound.m_material )
            {
                vkCmdBindDescriptorSets( p_cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_forwardPipeLayout, 1, 1, &matSet, 0, nullptr );
                bound.m_material = matSet;
            }

            const bool meshBound = p_dc.m_mesh == bound.m_mesh && skinned == bound.m_skinned;
            bound.m_mesh         = p_dc.m_mesh;
            bound.m_skinned      = skinned;

            if ( !meshBound )
            {
                const TVkMesh&     m            = *p_dc.m_mesh;
                const VkBuffer     vertexBufs[] = { m.m_position->handle(),
                                                    m.m_texCoord->handle(),
                                                    m.m_normal->handle(),
                                                    m.m_tangent->handle(),
                                                    skinned ? m.m_joints->handle() : VK_NULL_HANDLE,
                                                    skinned ? m.m_weights->handle() : VK_NULL_HANDLE };
                const VkDeviceSize offsets[ 6 ] = {};
                vkCmdBindVertexBuffers( p_cmd, 0, skinned ? 6u : 4u, vertexBufs, offsets );
            }

            if ( p_dc.m_mesh->isIndexed() )
            {
                const VkIndexType indexType = p_dc.m_mesh->m_is16BitIndex ? VK_INDEX_TYPE_UINT16 : VK_INDEX_TYPE_UINT32;
                if ( !meshBound ) vkCmdBindIndexBuffer( p_cmd, p_dc.m_mesh->m_index->handle(), 0, indexType );
                vkCmdDrawIndexed( p_cmd, p_dc.m_mesh->m_drawCount, p_dc.m_instanceCount, 0, 0, p_dc.m_instanceOffset );
            }
            else
            {
                vkCmdDraw( p_cmd, p_dc.m_mesh->m_drawCount, p_dc.m_instanceCount, 0, p_dc.m_instanceOffset );
            }
        };

        for ( const TDrawCall& dc : p_state.m_drawCalls )
        {
            if ( dc.m_material == nullptr || dc.m_material->alphaMode() == TMatAlpha::Blend ) continue;
            drawMesh( dc, false );
        }

        const TRenderHookCtx hookCtx{ .m_frameIndex = p_frameIndex, .m_state = p_state, .m_sceneSet = p_frame.m_sceneSet, .m_extent = extent };

        recordSprites( p_cmd, p_state, p_frame, false );
        recordHooks( p_cmd, TRenderStage::AfterOpaque, hookCtx );
        vkCmdBindDescriptorSets( p_cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_forwardPipeLayout, 0, 1, &p_frame.m_sceneSet, 0, nullptr );
        vkCmdBindDescriptorSets( p_cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_forwardPipeLayout, 2, 1, &textureTable, 0, nullptr );
        bound = {};

        TOMOS_PROFILE_GPU_END( m_gpuTimestamps, p_cmd, m_tsFrameIndex, ForwardOpaque );
        TOMOS_PROFILE_GPU_BEGIN( m_gpuTimestamps, p_cmd, m_tsFrameIndex, ForwardBlend );

        struct TBlendEntry
        {
            const TDrawCall* m_dc;
            float            m_distSq;
        };

        TArena&                   arena = TFrameAllocator::get().arena();
        TArenaVector<TBlendEntry> blendDraws{ TArenaAllocator<TBlendEntry>( arena ) };
        blendDraws.reserve( p_state.m_drawCalls.size() );

        const glm::vec3 camPos = glm::vec3( p_state.m_viewInv[ 3 ] );
        for ( const TDrawCall& dc : p_state.m_drawCalls )
        {
            if ( !dc.m_visible || dc.m_material == nullptr ) continue;
            if ( dc.m_material->alphaMode() != TMatAlpha::Blend ) continue;

            const TInstanceData& inst = p_state.m_instances[ dc.m_instanceOffset ];
            float                distSq;
            if ( dc.m_bounds.valid() )  // blend draws are single-instance, so this is its own box
            {
                distSq = 0.0f;
                for ( const glm::vec3& c : dc.m_bounds.corners() )
                {
                    const glm::vec3 d = c - camPos;
                    distSq            = glm::max( distSq, glm::dot( d, d ) );
                }
            }
            else
            {
                const glm::vec3 p = glm::vec3( inst.m_transform[ 3 ] );
                const glm::vec3 d = p - camPos;
                distSq            = glm::dot( d, d );
            }

            blendDraws.push_back( { &dc, distSq } );
        }

        std::sort( blendDraws.begin(), blendDraws.end(), []( const TBlendEntry& p_a, const TBlendEntry& p_b ) { return p_a.m_distSq > p_b.m_distSq; } );

        for ( const TBlendEntry& e : blendDraws ) drawMesh( *e.m_dc, true );

        recordSprites( p_cmd, p_state, p_frame, true );
        recordHooks( p_cmd, TRenderStage::AfterTransparent, hookCtx );

        vkCmdEndRendering( p_cmd );

        TOMOS_PROFILE_GPU_END( m_gpuTimestamps, p_cmd, m_tsFrameIndex, ForwardBlend );
    }

    void TVkClusteredRenderer::recordPost( VkCommandBuffer p_cmd, uint32_t p_frameIndex, const TFrameState& p_state )
    {
        TVkImage& hdrA  = m_hdrA[ p_frameIndex % g_kFramesInFlight ];
        TVkImage& hdrB  = m_hdrB[ p_frameIndex % g_kFramesInFlight ];
        TVkImage& depth = m_depth[ p_frameIndex % g_kFramesInFlight ];

        VkUtil::imageBarrier( p_cmd, hdrA.handle(), VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                              VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                              VK_ACCESS_2_SHADER_SAMPLED_READ_BIT );

        // 1x depth was written by the MSAA resolve or, without MSAA, by the depth store.
        const VkPipelineStageFlags2 depthSrcStage =
                msaaEnabled() ? VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT : VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
        const VkAccessFlags2 depthSrcAccess = msaaEnabled() ? VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT : VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        VkUtil::imageBarrier( p_cmd, depth.handle(), VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, depthSrcStage,
                              depthSrcAccess, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, VK_IMAGE_ASPECT_DEPTH_BIT );

        const TRenderDestination dest = m_gpu.resolvedRenderDestination();

        TPostContext ctx{};
        ctx.m_gpu          = &m_gpu;
        ctx.m_extent       = dest.m_extent;
        ctx.m_hdr          = &hdrA;
        ctx.m_hdrOther     = &hdrB;
        ctx.m_depth        = &depth;
        ctx.m_near         = p_state.m_near;
        ctx.m_far          = p_state.m_far;
        ctx.m_dt           = p_state.m_dt;
        ctx.m_grade        = p_state.m_grade ? &*p_state.m_grade : nullptr;
        ctx.m_proj         = p_state.m_proj;
        ctx.m_projInv      = p_state.m_projInv;
        ctx.m_view         = p_state.m_view;
        ctx.m_viewInv      = p_state.m_viewInv;
        ctx.m_outputFormat = dest.m_format;
        ctx.m_frameIndex   = p_frameIndex;
        ctx.m_outputImage  = dest.m_image;
        ctx.m_outputView   = dest.m_view;
#if TOMOS_DEBUG
        ctx.m_gpuTimestamps = &m_gpuTimestamps;
#endif

        m_post.execute( p_cmd, ctx );

        if ( dest.m_sampleAfterTonemap && dest.m_image != VK_NULL_HANDLE )
        {
            VkUtil::imageBarrier( p_cmd, dest.m_image, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                  VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                                  VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT );
        }
    }

    void TVkClusteredRenderer::recordHooks( VkCommandBuffer p_cmd, TRenderStage p_stage, const TRenderHookCtx& p_ctx )
    {
        for ( const THookEntry& entry : m_hooks )
            if ( entry.m_stage == p_stage ) entry.m_hook->record( p_cmd, p_ctx );
    }

    void TVkClusteredRenderer::recordSprites( VkCommandBuffer p_cmd, const TFrameState& p_state, const TFrameResources& p_frame, bool p_blend )
    {
        bool any = false;
        for ( const TSpriteBatch& batch : p_state.m_spriteBatches )
            if ( batch.m_blend == p_blend && batch.m_count > 0 ) any = true;
        if ( !any ) return;

        vkCmdBindPipeline( p_cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, p_blend ? m_spriteBlendPipeline : m_spriteCutoutPipeline );
        vkCmdSetCullMode( p_cmd, VK_CULL_MODE_NONE );
        const VkDescriptorSet sets[] = { p_frame.m_sceneSet, m_textureTable.set(), p_frame.m_spriteSet };
        vkCmdBindDescriptorSets( p_cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_spritePipeLayout, 0, 3, sets, 0, nullptr );

        for ( const TSpriteBatch& batch : p_state.m_spriteBatches )
            if ( batch.m_blend == p_blend && batch.m_count > 0 ) vkCmdDraw( p_cmd, 6, batch.m_count, 0, batch.m_offset );
    }

    void TVkClusteredRenderer::recordParticleSim( VkCommandBuffer p_cmd, uint32_t p_frameIndex, TFrameResources& p_frame, uint32_t p_emitterCount )
    {
        const uint32_t         prevIdx = ( p_frameIndex + g_kFramesInFlight - 1 ) % g_kFramesInFlight;
        const TFrameResources& prev    = m_frames[ prevIdx ];

        VkUtil::memoryBarrier( p_cmd, VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                               VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                               VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT );

        auto copyBuf = [ & ]( const TVkBuffer& p_src, TVkBuffer& p_dst )
        {
            if ( !p_src.valid() || !p_dst.valid() || p_src.size() != p_dst.size() ) return;
            VkBufferCopy region{};
            region.size = p_src.size();
            vkCmdCopyBuffer( p_cmd, p_src.handle(), p_dst.handle(), 1, &region );
        };
        copyBuf( prev.m_particleBuf, p_frame.m_particleBuf );
        copyBuf( prev.m_freeListBuf, p_frame.m_freeListBuf );
        copyBuf( prev.m_particleCounters, p_frame.m_particleCounters );

        // Sync2: COPY and CLEAR are separate stages - fill after copy is WAW without this.
        VkUtil::memoryBarrier( p_cmd, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_CLEAR_BIT,
                               VK_ACCESS_2_TRANSFER_WRITE_BIT );

        vkCmdFillBuffer( p_cmd, p_frame.m_particleCounters.handle(), offsetof( TParticleCounters, m_aliveCount ), sizeof( uint32_t ), 0 );
        vkCmdFillBuffer( p_cmd, p_frame.m_texBucketBuf.handle(), offsetof( TParticleTexBuckets, m_counts ), sizeof( TParticleTexBuckets::m_counts ), 0 );

        VkUtil::memoryBarrier( p_cmd, VK_PIPELINE_STAGE_2_COPY_BIT | VK_PIPELINE_STAGE_2_CLEAR_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                               VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT );

        vkCmdBindPipeline( p_cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_particleSimPipeline );
        vkCmdBindDescriptorSets( p_cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_particleSimPipeLayout, 0, 1, &p_frame.m_particleSimSet, 0, nullptr );

        auto dispatchPhase = [ & ]( uint32_t p_phase, uint32_t p_groupCount )
        {
            vkCmdPushConstants( p_cmd, m_particleSimPipeLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof( uint32_t ), &p_phase );
            vkCmdDispatch( p_cmd, p_groupCount, 1, 1 );
            VkUtil::memoryBarrier( p_cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                                   VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT );
        };

        dispatchPhase( 0, ( g_kMaxParticles + 63 ) / 64 );

        if ( p_emitterCount > 0 ) dispatchPhase( 1, ( p_emitterCount + 63 ) / 64 );

        dispatchPhase( 2, 1 );
        dispatchPhase( 3, ( g_kMaxParticles + 63 ) / 64 );
        dispatchPhase( 4, ( g_kMaxParticleTextures + 63 ) / 64 );

        VkUtil::memoryBarrier( p_cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                               VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT,
                               VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT );
    }

    void TVkClusteredRenderer::recordParticlePass( VkCommandBuffer p_cmd, uint32_t p_frameIndex, const TFrameState& p_state, const TFrameResources& p_frame )
    {
        const VkExtent2D extent = m_renderExtent;
        const uint32_t   slot    = p_frameIndex % g_kFramesInFlight;
        TVkImage&        color   = msaaEnabled() ? m_hdrMsaa[ slot ] : m_hdrA[ slot ];
        TVkImage&        depth   = msaaEnabled() ? m_depthMsaa[ slot ] : m_depth[ slot ];
        TVkImage&        hdrA    = m_hdrA[ slot ];
        TVkImage&        depth1x = m_depth[ slot ];

        VkUtil::imageBarrier( p_cmd, color.handle(), VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                              VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                              VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT );
        VkUtil::imageBarrier( p_cmd, depth.handle(), VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
                              VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT, VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
                              VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
                              VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, VK_IMAGE_ASPECT_DEPTH_BIT );

        if ( msaaEnabled() )
        {
            // Color and depth resolves both write at COLOR_ATTACHMENT_OUTPUT.
            VkUtil::imageBarrier( p_cmd, hdrA.handle(), VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_NONE,
                                  VK_ACCESS_2_NONE, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT );
            VkUtil::imageBarrier( p_cmd, depth1x.handle(), VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_NONE,
                                  VK_ACCESS_2_NONE, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                                  VK_IMAGE_ASPECT_DEPTH_BIT );
        }

        VkRenderingAttachmentInfo colorAtt{};
        colorAtt.sType       = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
        colorAtt.imageView   = color.view();
        colorAtt.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        colorAtt.loadOp      = VK_ATTACHMENT_LOAD_OP_LOAD;
        colorAtt.storeOp     = msaaEnabled() ? VK_ATTACHMENT_STORE_OP_DONT_CARE : VK_ATTACHMENT_STORE_OP_STORE;
        if ( msaaEnabled() )
        {
            colorAtt.resolveMode        = VK_RESOLVE_MODE_AVERAGE_BIT;
            colorAtt.resolveImageView   = hdrA.view();
            colorAtt.resolveImageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        }

        VkRenderingAttachmentInfo depthAtt{};
        depthAtt.sType       = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
        depthAtt.imageView   = depth.view();
        depthAtt.imageLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
        depthAtt.loadOp      = VK_ATTACHMENT_LOAD_OP_LOAD;
        depthAtt.storeOp     = msaaEnabled() ? VK_ATTACHMENT_STORE_OP_DONT_CARE : VK_ATTACHMENT_STORE_OP_STORE;
        if ( msaaEnabled() )
        {
            depthAtt.resolveMode        = VK_RESOLVE_MODE_SAMPLE_ZERO_BIT;
            depthAtt.resolveImageView   = depth1x.view();
            depthAtt.resolveImageLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
        }

        VkRenderingInfo rendering{};
        rendering.sType                = VK_STRUCTURE_TYPE_RENDERING_INFO;
        rendering.renderArea.extent    = extent;
        rendering.layerCount           = 1;
        rendering.colorAttachmentCount = 1;
        rendering.pColorAttachments    = &colorAtt;
        rendering.pDepthAttachment     = &depthAtt;

        vkCmdBeginRendering( p_cmd, &rendering );

        VkViewport viewport{};
        viewport.width    = static_cast<float>( extent.width );
        viewport.height   = static_cast<float>( extent.height );
        viewport.minDepth = 0.0f;
        viewport.maxDepth = 1.0f;
        VkRect2D scissor{};
        scissor.extent = extent;
        vkCmdSetViewport( p_cmd, 0, 1, &viewport );
        vkCmdSetScissor( p_cmd, 0, 1, &scissor );
        vkCmdSetCullMode( p_cmd, VK_CULL_MODE_NONE );

        vkCmdBindPipeline( p_cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_particlePipeline );
        vkCmdBindDescriptorSets( p_cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_particleDrawPipeLayout, 0, 1, &p_frame.m_particleDrawSet, 0, nullptr );

        const size_t texCount = std::min<size_t>( std::max<size_t>( 1, p_state.m_particleTextures.size() ), g_kMaxParticleTextures );
        for ( size_t i = 0; i < texCount; ++i )
        {
            const TVkImage*       tex    = ( i < p_state.m_particleTextures.size() ) ? p_state.m_particleTextures[ i ] : nullptr;
            const VkDescriptorSet texSet = spriteTextureSet( tex );
            vkCmdBindDescriptorSets( p_cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_particleDrawPipeLayout, 1, 1, &texSet, 0, nullptr );

            const auto texIndex = static_cast<uint32_t>( i );
            vkCmdPushConstants( p_cmd, m_particleDrawPipeLayout, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof( uint32_t ), &texIndex );

            vkCmdDrawIndirect( p_cmd, p_frame.m_texDrawCmdBuf.handle(), i * sizeof( TParticleTexDrawCmd ), 1, sizeof( TParticleTexDrawCmd ) );
        }

        vkCmdEndRendering( p_cmd );
    }

    void TVkClusteredRenderer::forgetTexture( const TVkImage* p_image )
    {
        if ( p_image == nullptr || !p_image->valid() ) return;
        m_textureTable.release( p_image );

        const TSpriteTexKey key{ p_image->view(), p_image->sampler() };
        const auto          it = m_spriteTexSets.find( key );
        if ( it == m_spriteTexSets.end() ) return;

        m_gpu.retire( it->second );
        m_spriteTexSets.erase( it );
    }

    VkDescriptorSet TVkClusteredRenderer::spriteTextureSet( const TVkImage* p_texture )
    {
        const TVkImage* texture = ( p_texture != nullptr && p_texture->valid() ) ? p_texture : &m_gpu.defaultTexture();

        const TSpriteTexKey key{ texture->view(), texture->sampler() };
        const auto          it = m_spriteTexSets.find( key );
        if ( it != m_spriteTexSets.end() ) return it->second;

        VkDescriptorSetAllocateInfo ai{};
        ai.sType              = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        ai.descriptorPool     = m_gpu.descPool();
        ai.descriptorSetCount = 1;
        ai.pSetLayouts        = &m_spriteTexLayout;

        VkDescriptorSet set = VK_NULL_HANDLE;
        if ( vkAllocateDescriptorSets( m_gpu.device(), &ai, &set ) != VK_SUCCESS )
            throw std::runtime_error( "[TVkClusteredRenderer] Failed to allocate sprite texture set" );

        VkDescriptorImageInfo imgInfo{ texture->sampler(), texture->view(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
        VkWriteDescriptorSet  write{ VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,    nullptr,  set,     0,      0, 1,
                                    VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &imgInfo, nullptr, nullptr };
        vkUpdateDescriptorSets( m_gpu.device(), 1, &write, 0, nullptr );

        m_spriteTexSets.emplace( key, set );
        return set;
    }
}  // namespace Tomos
