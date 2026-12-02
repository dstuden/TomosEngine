#pragma once

// CPU <-> GPU frame types - layouts must match shader std140/std430.

#include <cstddef>
#include <cstdint>
#include <glm/glm.hpp>
#include <optional>
#include <vector>

#include "Tomos/gpu/TBillboardMode.hh"
#include "Tomos/gpu/TColorGrade.hh"
#include "Tomos/gpu/TRenderLimits.hh"
#include "Tomos/util/math/TFrustum.hh"

namespace Tomos
{
    class TVkMesh;
    class TVkMaterial;
    class TVkImage;

    enum class TDebugView : uint32_t
    {
        None         = 0,
        ClusterGrid  = 1,
        LightHeatmap = 2,
        DepthSlices  = 3,
    };

    struct alignas( 16 ) TSceneUBO
    {
        glm::mat4  m_viewProj;
        glm::mat4  m_view;
        glm::mat4  m_viewInv;
        glm::mat4  m_projInv;
        glm::vec4  m_cameraPosNear;
        glm::vec4  m_screenFar;
        glm::uvec4 m_clusterGrid;
        glm::uvec4 m_debug;
        glm::vec4  m_ambient{ 0.0f };
        float      m_time{ 0.0f };
        float      m_padTime[ 3 ]{ 0.0f, 0.0f, 0.0f };
        glm::vec4  m_blobGrid{ 0.0f };
    };

    struct alignas( 16 ) TInstanceData
    {
        glm::mat4 m_transform{};
        glm::mat4 m_invTransform{};
        uint32_t  m_boneOffset{ 0 };
        uint32_t  m_boneCount{ 0 };
        uint32_t  m_pad0{ 0 };
        uint32_t  m_pad1{ 0 };
    };

    struct alignas( 16 ) TLightData
    {
        glm::vec3 m_position;
        float     m_pad0{ 0.0f };
        glm::vec3 m_direction;
        float     m_pad1{ 0.0f };
        glm::vec3 m_color;
        uint32_t  m_type;
        float     m_intensity;
        float     m_maxRange;
        float     m_innerCone;
        float     m_outerCone;
        int32_t   m_shadowMap;
        int32_t   m_cascadeCount{ 0 };
        float     m_shadowTexelSlope{ 0.0f };
        float     m_shadowFadeStart{ 0.0f };
        glm::vec4 m_cascadeSplits{ 0.0f };
        glm::vec4 m_cascadeTexel{ 0.0f };
        glm::mat4 m_cascadeVP[ 4 ];
    };
    static_assert( sizeof( TLightData ) == 368, "TLightData must match common/light.glsl std430" );

    struct alignas( 16 ) TBlobShadowData
    {
        glm::vec3 m_position{};
        float     m_radius{ 0.5f };
        float     m_strength{ 0.8f };
        float     m_softness{ 0.6f };
        float     m_pad0{ 0.0f };
        float     m_pad1{ 0.0f };
    };
    static_assert( sizeof( TBlobShadowData ) == 32, "TBlobShadowData must match common/blob_shadow.glsl std430" );

    struct TLightCell
    {
        uint32_t m_offset;
        uint32_t m_count;
    };

    struct TDrawCall
    {
        const TVkMesh*     m_mesh{};
        const TVkMaterial* m_material{};
        uint32_t           m_instanceOffset{};
        uint32_t           m_instanceCount{};
        bool               m_castShadow{};
        bool m_visible = true;
        bool m_skinned = false;
        TAABB m_bounds = TAABB::invalid();
    };

    struct alignas( 16 ) TSpriteData
    {
        glm::vec3 m_position;
        float     m_rotation;
        glm::vec2 m_size;
        glm::vec2 m_uvMin;
        glm::vec2 m_uvMax;
        uint32_t  m_mode;
        float     m_alphaCutoff;
        glm::vec4 m_color;
        uint32_t  m_shadowMode;
        float     m_sunShadowMinLength{ 0.0f };
        float     m_shadowAlphaCutoff;
        uint32_t  m_textureIndex{ 0 };
        glm::vec2 m_partOffset{ 0.0f };
        float     m_layerBias{ 0.0f };
        float     m_emissive{ 0.0f };
    };
    static_assert( sizeof( TSpriteData ) == 96 );
    static_assert( offsetof( TSpriteData, m_partOffset ) == 80 );
    static_assert( offsetof( TSpriteData, m_color ) == 48 );
    static_assert( offsetof( TSpriteData, m_shadowMode ) == 64 );

    struct TSpriteBatch
    {
        uint32_t m_offset;
        uint32_t m_count;
        bool     m_blend;
    };

    struct alignas( 16 ) TParticleData
    {
        glm::vec3 m_position{};
        float     m_life{};
        glm::vec3 m_velocity{};
        float     m_maxLife{};
        glm::vec2 m_sizeStart{};
        glm::vec2 m_sizeEnd{};
        glm::vec4 m_colorStart{};
        glm::vec4 m_colorEnd{};
        float     m_rotation{};
        float     m_gravity{};
        uint32_t  m_texIndex{ 0 };
        uint32_t  m_pad0{ 0 };
        glm::vec2 m_uvMin{ 0.0f, 0.0f };
        glm::vec2 m_uvMax{ 1.0f, 1.0f };
    };
    static_assert( sizeof( TParticleData ) == 112, "TParticleData must match particle_*.glsl std430" );
    static_assert( offsetof( TParticleData, m_texIndex ) == 88, "TParticleData::m_texIndex offset" );

    struct alignas( 16 ) TEmitterData
    {
        glm::vec3 m_position;
        float     m_gravity;
        glm::vec3 m_velocityMin;
        float     m_lifetimeMin;
        glm::vec3 m_velocityMax;
        float     m_lifetimeMax;
        glm::vec4 m_colorStart;
        glm::vec4 m_colorEnd;
        glm::vec2 m_sizeStart;
        glm::vec2 m_sizeEnd;
        uint32_t  m_spawnCount{ 0 };
        uint32_t  m_seed{ 0 };
        uint32_t  m_texIndex{ 0 };
        uint32_t  m_pad0{ 0 };
        glm::vec2 m_uvMin{ 0.0f, 0.0f };
        glm::vec2 m_uvMax{ 1.0f, 1.0f };
    };
    static_assert( sizeof( TEmitterData ) == 128, "TEmitterData must match particle_sim.comp std430" );
    static_assert( offsetof( TEmitterData, m_texIndex ) == 104, "TEmitterData::m_texIndex offset" );

    // Particle free-list + indirect draw args (GPU). Layout must match particle_sim.comp.
    struct alignas( 16 ) TParticleCounters
    {
        uint32_t m_freeCount{ 0 };
        uint32_t m_aliveCount{ 0 };
        uint32_t m_pad0{ 0 };
        uint32_t m_pad1{ 0 };
        uint32_t m_vertexCount{ 6 };
        uint32_t m_instanceCount{ 0 };
        uint32_t m_firstVertex{ 0 };
        uint32_t m_firstInstance{ 0 };
    };

    // Per-texture particle bucketing. Layout must match common/particle_buckets.glsl.
    struct alignas( 16 ) TParticleTexBuckets
    {
        uint32_t m_counts[ g_kMaxParticleTextures ]{};
        uint32_t m_offsets[ g_kMaxParticleTextures ]{};
        uint32_t m_write[ g_kMaxParticleTextures ]{};
    };

    struct alignas( 16 ) TParticleTexDrawCmd
    {
        uint32_t m_vertexCount{ 6 };
        uint32_t m_instanceCount{ 0 };
        uint32_t m_firstVertex{ 0 };
        uint32_t m_firstInstance{ 0 };
    };
    static_assert( sizeof( TParticleTexDrawCmd ) == 16, "TParticleTexDrawCmd must match VkDrawIndirectCommand" );

    struct alignas( 16 ) TParticleSimUBO
    {
        float    m_dt{ 0.0f };
        uint32_t m_emitterCount{ 0 };
        uint32_t m_maxParticles{ g_kMaxParticles };
        uint32_t m_frameIndex{ 0 };
    };

    struct TFrameState
    {
        glm::mat4                  m_viewProj{ 1.0f };
        glm::mat4                  m_view{ 1.0f };
        glm::mat4                  m_viewInv{ 1.0f };
        glm::mat4                  m_viewProjInv{ 1.0f };
        glm::mat4                  m_proj{ 1.0f };
        glm::mat4                  m_projInv{ 1.0f };
        float                      m_near{ 0.1f };
        float                      m_far{ 1000.0f };
        float                      m_time{ 0.0f };
        glm::vec3                  m_ambient{ 0.0f };
        std::optional<TColorGrade> m_grade;
        float                      m_dt{ 0.0f };
        float                      m_particleDt{ 0.0f };
        TDebugView                 m_debugMode{ TDebugView::None };
        uint32_t                   m_meshesTotal{ 0 };
        uint32_t                   m_meshesCulled{ 0 };
        uint32_t                   m_shadowSlotsUsed{ 0 };
        std::vector<TDrawCall>     m_drawCalls;
        std::vector<TInstanceData> m_instances;
        std::vector<glm::mat4>     m_bones;
        std::vector<TLightData>    m_lights;
        std::vector<TSpriteData>   m_sprites;
        std::vector<TSpriteBatch>  m_spriteBatches;
        std::vector<TSpriteBatch>  m_shadowSpriteBatches;
        std::vector<TEmitterData>  m_emitters;
        std::vector<TBlobShadowData> m_blobShadows;
        std::vector<uint32_t>        m_blobGrid;
        glm::vec4                    m_blobGridParams{ 0.0f };
        std::vector<const TVkImage*> m_particleTextures;

        void beginPopulate()
        {
            m_ambient = glm::vec3( 0.0f );
            m_grade.reset();
            m_particleDt      = 0.0f;
            m_meshesTotal     = 0;
            m_meshesCulled    = 0;
            m_shadowSlotsUsed = 0;
            m_drawCalls.clear();
            m_instances.clear();
            m_bones.clear();
            m_lights.clear();
            m_sprites.clear();
            m_spriteBatches.clear();
            m_shadowSpriteBatches.clear();
            m_emitters.clear();
            m_blobShadows.clear();
            m_blobGrid.clear();
            m_blobGridParams = glm::vec4( 0.0f );
        }
    };
}
