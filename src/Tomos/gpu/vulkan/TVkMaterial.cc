#include "Tomos/gpu/vulkan/TVkMaterial.hh"

#include <array>
#include <stdexcept>

#include "Tomos/gpu/vulkan/TVkGpu.hh"
#include "Tomos/util/logger/TLogger.hh"

namespace Tomos
{
    static_assert( g_kMaterialFramesInFlight == g_kFramesInFlight, "material FIF must match GPU FIF" );

    void TVkMaterial::retireInto( TVkGpu& p_gpu )
    {
        for ( VkDescriptorSet& set : m_descriptorSets )
        {
            if ( set != VK_NULL_HANDLE )
            {
                p_gpu.retire( set );
                set = VK_NULL_HANDLE;
            }
        }
        for ( TVkBuffer& buf : m_uniformBuffers )
        {
            if ( buf.valid() ) p_gpu.retire( std::move( buf ) );
        }
        if ( m_storageBuffer.valid() ) p_gpu.retire( std::move( m_storageBuffer ) );
        m_uploadedMask = 0;
        m_device       = VK_NULL_HANDLE;
        m_pool         = VK_NULL_HANDLE;
    }

    TVkMaterial::~TVkMaterial()
    {
        for ( VkDescriptorSet& set : m_descriptorSets )
        {
            if ( set != VK_NULL_HANDLE && m_device != VK_NULL_HANDLE && m_pool != VK_NULL_HANDLE )
            {
                TLOG_WARN() << "[TVkMaterial] Destroying live descriptor set without retireInto - "
                               "safe only after waitIdle";
                vkFreeDescriptorSets( m_device, m_pool, 1, &set );
            }
            set = VK_NULL_HANDLE;
        }
        m_device = VK_NULL_HANDLE;
        m_pool   = VK_NULL_HANDLE;
    }

    TVkMaterial::TVkMaterial( VkDevice p_device, VkPhysicalDevice p_physDevice, VkDescriptorPool p_pool, VkDescriptorSetLayout p_layout,
                              const TVkMaterialDesc& p_desc ) :
        m_device( p_device ), m_pool( p_pool ), m_hasNormalMap( p_desc.m_hasNormalMap ), m_doubleSided( p_desc.m_doubleSided ),
        m_alphaMode( p_desc.m_alphaMode ), m_technique( p_desc.m_technique )
    {
        m_ubo.m_baseFactor     = p_desc.m_baseColorFactor;
        m_ubo.m_emissionFactor = p_desc.m_emissionFactor;
        m_ubo.m_metalFactor    = p_desc.m_metallicFactor;
        m_ubo.m_roughFactor    = p_desc.m_roughnessFactor;
        m_ubo.m_normalScale    = p_desc.m_normalScale;
        m_ubo.m_alphaCutoff    = p_desc.m_alphaCutoff;
        // MASK alpha-tests.  OPAQUE and BLEND skip discard; BLEND uses base.a
        // for framebuffer blending in the transparent forward pipelines.
        m_ubo.m_ignoreAlpha  = ( p_desc.m_alphaMode == TMatAlpha::Mask ) ? 0u : 1u;
        m_ubo.m_hasNormalMap = p_desc.m_hasNormalMap ? 1u : 0u;

        m_baseTexture     = p_desc.m_baseTexture;
        m_metRghTexture   = p_desc.m_metRghTexture;
        m_emissionTexture = p_desc.m_emissionTexture;
        m_normalTexture   = p_desc.m_normalTexture;

        // Combined-image-samplers must never be VK_NULL_HANDLE.
        if ( p_desc.m_baseTexture == nullptr ) throw std::runtime_error( "[TVkMaterial] m_baseTexture is required (use gpu.defaultTexture())" );

        auto imgInfo = [ & ]( const TVkImage* p_tex ) -> VkDescriptorImageInfo
        {
            const TVkImage*       tex = ( p_tex != nullptr ) ? p_tex : p_desc.m_baseTexture;
            VkDescriptorImageInfo info{};
            info.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            info.imageView   = tex->view();
            info.sampler     = tex->sampler();
            return info;
        };

        VkDescriptorImageInfo baseInfo = imgInfo( p_desc.m_baseTexture );
        VkDescriptorImageInfo mrInfo   = imgInfo( p_desc.m_metRghTexture );
        VkDescriptorImageInfo emsInfo  = imgInfo( p_desc.m_emissionTexture );
        VkDescriptorImageInfo normInfo = imgInfo( p_desc.m_normalTexture );

        std::array<VkDescriptorSetLayout, g_kMaterialFramesInFlight> layouts{};
        layouts.fill( p_layout );

        VkDescriptorSetAllocateInfo allocInfo{};
        allocInfo.sType              = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        allocInfo.descriptorPool     = p_pool;
        allocInfo.descriptorSetCount = g_kMaterialFramesInFlight;
        allocInfo.pSetLayouts        = layouts.data();

        if ( vkAllocateDescriptorSets( m_device, &allocInfo, m_descriptorSets.data() ) != VK_SUCCESS )
            throw std::runtime_error( "[TVkMaterial] Failed to allocate descriptor sets" );

        VkDescriptorBufferInfo storageInfo{};
        if ( !p_desc.m_storageData.empty() )
        {
            m_storageData.assign( p_desc.m_storageData.begin(), p_desc.m_storageData.end() );
            // Device-local; TVkGpu::createMaterial stages the contents.
            m_storageBuffer = TVkBuffer( p_device, p_physDevice, m_storageData.size(), TBufUsage::Storage | TBufUsage::CopyDst );
            storageInfo     = { m_storageBuffer.handle(), 0, VK_WHOLE_SIZE };
        }

        for ( uint32_t i = 0; i < g_kMaterialFramesInFlight; ++i )
        {
            m_uniformBuffers[ i ] = TVkBuffer( p_device, p_physDevice, sizeof( TMaterialUBO ), TBufUsage::Uniform );

            VkDescriptorBufferInfo bufInfo{};
            bufInfo.buffer = m_uniformBuffers[ i ].handle();
            bufInfo.offset = 0;
            bufInfo.range  = sizeof( TMaterialUBO );

            std::array<VkWriteDescriptorSet, 5> writes{};
            writes[ 0 ] = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, m_descriptorSets[ i ], 0,      0, 1,
                            VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,      nullptr, &bufInfo,              nullptr };
            writes[ 1 ] = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,    nullptr,   m_descriptorSets[ i ], 1,      0, 1,
                            VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &baseInfo, nullptr,               nullptr };
            writes[ 2 ] = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,    nullptr, m_descriptorSets[ i ], 2,      0, 1,
                            VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &mrInfo, nullptr,               nullptr };
            writes[ 3 ] = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,    nullptr,  m_descriptorSets[ i ], 3,      0, 1,
                            VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &emsInfo, nullptr,               nullptr };
            writes[ 4 ] = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,    nullptr,   m_descriptorSets[ i ], 4,      0, 1,
                            VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &normInfo, nullptr,               nullptr };

            const VkWriteDescriptorSet storageWrite{ VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, m_descriptorSets[ i ], 5,      0, 1,
                                                     VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,      nullptr, &storageInfo,          nullptr };

            vkUpdateDescriptorSets( m_device, static_cast<uint32_t>( writes.size() ), writes.data(), 0, nullptr );
            if ( m_storageBuffer.valid() ) vkUpdateDescriptorSets( m_device, 1, &storageWrite, 0, nullptr );
        }

        // Seed every slot so the first bind does not see uninitialized UBO memory.
        for ( uint32_t i = 0; i < g_kMaterialFramesInFlight; ++i ) uploadSlot( i );
        m_uploadedMask = ( 1u << g_kMaterialFramesInFlight ) - 1u;
    }

    void TVkMaterial::push() { m_uploadedMask = 0; }

    void TVkMaterial::uploadSlot( uint32_t p_slot ) const
    {
        m_uniformBuffers[ p_slot ].upload( &m_ubo, 0, sizeof( TMaterialUBO ) );
    }

    VkDescriptorSet TVkMaterial::descriptorSet( uint32_t p_frameIndex ) const
    {
        const uint32_t slot = p_frameIndex % g_kMaterialFramesInFlight;
        const uint32_t bit  = 1u << slot;
        if ( ( m_uploadedMask & bit ) == 0 )
        {
            uploadSlot( slot );
            m_uploadedMask |= bit;
        }
        return m_descriptorSets[ slot ];
    }
}  // namespace Tomos
