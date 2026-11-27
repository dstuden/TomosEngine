#pragma once

#include <array>
#include <concepts>
#include <cstdint>
#include <memory>
#include <optional>
#include <string_view>
#include <unordered_map>
#include <vector>
#include <vulkan/vulkan.h>

#include "Tomos/gpu/vulkan/TMeshTechnique.hh"
#include "Tomos/gpu/vulkan/TVkBuffer.hh"
#include "Tomos/gpu/vulkan/TVkGpu.hh"
#include "Tomos/gpu/vulkan/TVkImage.hh"
#include "Tomos/gpu/vulkan/TVkPass.hh"
#include "Tomos/gpu/vulkan/TVkTextureTable.hh"
#include "Tomos/gpu/vulkan/post/TPostStack.hh"
#include "Tomos/gpu/vulkan/renderer/TRenderHook.hh"
#include "Tomos/util/hash/TStringHash.hh"

#if TOMOS_DEBUG
#include "Tomos/util/profile/TGpuTimestamps.hh"
#endif

namespace Tomos
{
    class TVkGpu;

    class TVkClusteredRenderer
    {
    public:
        explicit TVkClusteredRenderer( TVkGpu& p_gpu );
        ~TVkClusteredRenderer();

        TVkClusteredRenderer( const TVkClusteredRenderer& )            = delete;
        TVkClusteredRenderer& operator=( const TVkClusteredRenderer& ) = delete;

        void onResize();
        void onRenderExtentChanged( VkExtent2D p_extent );
        void render( VkCommandBuffer p_cmd, uint32_t p_frameIndex, const TFrameState& p_state );

        void uploadParticles( uint32_t p_frameIndex, const TFrameState& p_state );

        // Bindless slot for a sprite texture (TSpriteData::m_textureIndex). 0 = default texture.
        uint32_t textureSlot( const TVkImage* p_texture ) { return m_textureTable.slotFor( p_texture ); }
        // Bindless table for passes outside the renderer (UI); index it with textureSlot().
        [[nodiscard]] VkDescriptorSetLayout textureTableLayout() const { return m_textureTable.layout(); }
        [[nodiscard]] VkDescriptorSet       textureTableSet() const { return m_textureTable.set(); }

        [[nodiscard]] TPostStack& postStack() { return m_post; }

        TMeshTechniqueId                              registerMeshTechnique( const TMeshTechniqueDesc& p_desc );
        [[nodiscard]] std::optional<TMeshTechniqueId> findMeshTechnique( std::string_view p_name ) const;

        template<std::derived_from<TRenderHook> T>
        T& addRenderHook( TRenderStage p_stage, std::unique_ptr<T> p_hook )
        {
            T& hook = *p_hook;
            addHook( p_stage, std::move( p_hook ) );
            return hook;
        }
        void removeRenderHook( TRenderHook& p_hook );

        void forgetTexture( const TVkImage* p_image );

        [[nodiscard]] VkExtent2D renderExtent() const { return m_renderExtent; }

        // Last completed FIF slot - safe while the next frame writes.
        [[nodiscard]] VkImageView sceneColorView() const;
        [[nodiscard]] VkSampler   sceneColorSampler() const;
        [[nodiscard]] TVkImage&       sceneColor( uint32_t p_frameIndex );
        [[nodiscard]] const TVkImage& sceneColor( uint32_t p_frameIndex ) const;
        [[nodiscard]] TVkImage&       sceneColor() { return sceneColor( m_gpu.currentFrameIndex() ); }
        [[nodiscard]] const TVkImage& sceneColor() const { return sceneColor( m_gpu.currentFrameIndex() ); }
        [[nodiscard]] bool      sceneColorReady() const { return m_sceneColor[ 0 ].valid(); }
        [[nodiscard]] uint32_t  sceneColorGeneration() const { return m_sceneColorGeneration; }

#if TOMOS_DEBUG
        [[nodiscard]] const std::array<float, g_kGpuPassCount>& gpuPassMs() const { return m_gpuTimestamps.lastPassMs(); }
        [[nodiscard]] bool                                      gpuPassMsValid() const { return m_gpuTimestamps.hasResults(); }
#endif

    private:
        struct TFrameResources
        {
            TVkBuffer       m_lightGrid;
            TVkBuffer       m_lightIndices;
            TVkBuffer       m_counter;
            TVkBuffer       m_emitterBuf;
            TVkBuffer       m_particleSimUBO;
            TVkBuffer       m_particleBuf;
            TVkBuffer       m_freeListBuf;
            TVkBuffer       m_drawIndexBuf;
            TVkBuffer       m_particleCounters;
            TVkBuffer       m_texBucketBuf;
            TVkBuffer       m_compactDrawIndexBuf;
            TVkBuffer       m_texDrawCmdBuf;
            VkDescriptorSet m_sceneSet        = VK_NULL_HANDLE;
            VkDescriptorSet m_cullSet         = VK_NULL_HANDLE;
            VkDescriptorSet m_spriteSet       = VK_NULL_HANDLE;
            VkDescriptorSet m_particleSimSet  = VK_NULL_HANDLE;
            VkDescriptorSet m_particleDrawSet = VK_NULL_HANDLE;
        };

        void                       releaseSizedTargets();
        void                       createDepth();
        void                       createHdr();
        void                       createSceneColor();
        void                       createShadowResources();
        void                       createParticleResources();
        void                       createLayouts();
        void                       createFrameResources();
        void                       createPipelineLayouts();
        void                       createGraphicsPipelines();
        void                       destroyGraphicsPipelines();
        void                       createPipelines();
        void                       initPostStack();
        void                       resolveMsaaSampleCount();
        [[nodiscard]] bool         msaaEnabled() const { return m_msaaSamples != VK_SAMPLE_COUNT_1_BIT; }
        [[nodiscard]] TPostContext makePostContext();

        [[nodiscard]] TMeshTechniqueCreateCtx techniqueCtx() const;
        TMeshTechniqueId                      addTechniqueDesc( const TMeshTechniqueDesc& p_desc );
        [[nodiscard]] TRenderTargetInfo       renderTargetInfo() const;
        void                                  addHook( TRenderStage p_stage, std::unique_ptr<TRenderHook> p_hook );
        void                                  notifyRenderHooks( bool p_pipelinesChanged );
        void                                  recordHooks( VkCommandBuffer p_cmd, TRenderStage p_stage, const TRenderHookCtx& p_ctx );

        void recordShadowPasses( VkCommandBuffer p_cmd, uint32_t p_frameIndex, const TFrameState& p_state, const TFrameResources& p_frame );
        void recordClusterCull( VkCommandBuffer p_cmd, const TFrameResources& p_frame );
        void recordForwardPass( VkCommandBuffer p_cmd, uint32_t p_frameIndex, const TFrameState& p_state, const TFrameResources& p_frame );
        void recordSprites( VkCommandBuffer p_cmd, const TFrameState& p_state, const TFrameResources& p_frame, bool p_blend );
        void recordParticleSim( VkCommandBuffer p_cmd, uint32_t p_frameIndex, TFrameResources& p_frame, uint32_t p_emitterCount );
        void recordParticlePass( VkCommandBuffer p_cmd, uint32_t p_frameIndex, const TFrameState& p_state, const TFrameResources& p_frame );
        void recordPost( VkCommandBuffer p_cmd, uint32_t p_frameIndex, const TFrameState& p_state );

        VkDescriptorSet spriteTextureSet( const TVkImage* p_texture );

        [[nodiscard]] static TImgFormat imgFormatFromVk( VkFormat p_format );

        // View+sampler - not TVkImage*, so heap address reuse after bag reload cannot hit a stale set.
        struct TSpriteTexKey
        {
            VkImageView m_view    = VK_NULL_HANDLE;
            VkSampler   m_sampler = VK_NULL_HANDLE;

            bool operator==( const TSpriteTexKey& p_o ) const noexcept { return m_view == p_o.m_view && m_sampler == p_o.m_sampler; }
        };
        struct TSpriteTexKeyHash
        {
            size_t operator()( const TSpriteTexKey& p_k ) const noexcept
            {
                const auto h0 = std::hash<uintptr_t>{}( reinterpret_cast<uintptr_t>( p_k.m_view ) );
                const auto h1 = std::hash<uintptr_t>{}( reinterpret_cast<uintptr_t>( p_k.m_sampler ) );
                return h0 ^ ( h1 << 1 );
            }
        };

        TVkGpu& m_gpu;

        VkExtent2D            m_renderExtent{};
        VkSampleCountFlagBits m_msaaSamples = VK_SAMPLE_COUNT_1_BIT;

        // Per FIF slot - single copies tore full-screen vertical streaks under overlap.
        // m_hdrA / m_depth are 1x resolve + post sample targets; MSAA pair is geometry-only.
        std::array<TVkImage, g_kFramesInFlight> m_depth{};
        std::array<TVkImage, g_kFramesInFlight> m_depthMsaa{};
        std::array<TVkImage, g_kFramesInFlight> m_hdrA{};
        std::array<TVkImage, g_kFramesInFlight> m_hdrMsaa{};
        std::array<TVkImage, g_kFramesInFlight> m_hdrB{};
        std::array<TVkImage, g_kFramesInFlight> m_sceneColor{};
        uint32_t                                m_sceneColorGeneration = 0;

        std::array<TVkImage, g_kFramesInFlight>                                m_shadowMaps{};
        std::array<std::array<VkImageView, g_kMaxShadowMaps>, g_kFramesInFlight> m_shadowLayerViews{};

        uint32_t m_particleFrameCounter = 0;

        VkDescriptorSetLayout m_sceneLayout        = VK_NULL_HANDLE;
        VkDescriptorSetLayout m_cullLayout         = VK_NULL_HANDLE;
        VkDescriptorSetLayout m_spriteSetLayout    = VK_NULL_HANDLE;
        VkDescriptorSetLayout m_spriteTexLayout    = VK_NULL_HANDLE;
        VkDescriptorSetLayout m_particleSimLayout  = VK_NULL_HANDLE;
        VkDescriptorSetLayout m_particleDrawLayout = VK_NULL_HANDLE;

        VkPipelineLayout m_shadowPipeLayout       = VK_NULL_HANDLE;
        VkPipelineLayout m_cullPipeLayout         = VK_NULL_HANDLE;
        VkPipelineLayout m_forwardPipeLayout      = VK_NULL_HANDLE;
        VkPipelineLayout m_spritePipeLayout       = VK_NULL_HANDLE;
        VkPipelineLayout m_shadowSpritePipeLayout = VK_NULL_HANDLE;
        VkPipelineLayout m_particleSimPipeLayout  = VK_NULL_HANDLE;
        VkPipelineLayout m_particleDrawPipeLayout = VK_NULL_HANDLE;

        VkPipeline m_shadowPipeline        = VK_NULL_HANDLE;
        VkPipeline m_skinnedShadowPipeline = VK_NULL_HANDLE;
        VkPipeline m_shadowSpritePipeline  = VK_NULL_HANDLE;
        VkPipeline m_cullPipeline          = VK_NULL_HANDLE;
        VkPipeline m_spriteCutoutPipeline  = VK_NULL_HANDLE;
        VkPipeline m_spriteBlendPipeline   = VK_NULL_HANDLE;
        VkPipeline m_particleSimPipeline   = VK_NULL_HANDLE;
        VkPipeline m_particlePipeline      = VK_NULL_HANDLE;

        std::vector<TMeshTechniqueDesc>      m_techniqueDescs;
        std::vector<TMeshTechniquePipelines> m_meshTechniques;
        TStringMap<TMeshTechniqueId>         m_techniqueByName;

        struct THookEntry
        {
            TRenderStage                 m_stage = TRenderStage::AfterOpaque;
            std::unique_ptr<TRenderHook> m_hook;
        };
        std::vector<THookEntry> m_hooks;

        std::vector<TFrameResources>                                   m_frames;
        std::unordered_map<TSpriteTexKey, VkDescriptorSet, TSpriteTexKeyHash> m_spriteTexSets;  // particles
        TVkTextureTable                                                       m_textureTable;  // sprites (bindless)

        TPostStack m_post;

#if TOMOS_DEBUG
        TGpuTimestamps m_gpuTimestamps;
        uint32_t       m_tsFrameIndex = 0;
#endif
    };
}  // namespace Tomos
