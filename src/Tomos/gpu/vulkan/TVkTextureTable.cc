#include "Tomos/gpu/vulkan/TVkTextureTable.hh"

#include <stdexcept>

#include "Tomos/gpu/vulkan/TVkImage.hh"
#include "Tomos/util/logger/TLogger.hh"

namespace Tomos
{
    void TVkTextureTable::create( VkDevice p_device, const TVkImage& p_defaultTexture, uint32_t p_capacity, uint32_t p_framesInFlight )
    {
        m_device         = p_device;
        m_capacity       = p_capacity;
        m_framesInFlight = p_framesInFlight;

        // update-after-bind + partially bound: slots can be written while frames are in flight
        const VkDescriptorBindingFlags bindingFlags =
                VK_DESCRIPTOR_BINDING_UPDATE_AFTER_BIND_BIT | VK_DESCRIPTOR_BINDING_PARTIALLY_BOUND_BIT | VK_DESCRIPTOR_BINDING_UPDATE_UNUSED_WHILE_PENDING_BIT;

        VkDescriptorSetLayoutBindingFlagsCreateInfo flagsInfo{};
        flagsInfo.sType         = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO;
        flagsInfo.bindingCount  = 1;
        flagsInfo.pBindingFlags = &bindingFlags;

        VkDescriptorSetLayoutBinding binding{};
        binding.binding         = 0;
        binding.descriptorType  = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        binding.descriptorCount = m_capacity;
        binding.stageFlags      = VK_SHADER_STAGE_FRAGMENT_BIT;

        VkDescriptorSetLayoutCreateInfo layoutInfo{};
        layoutInfo.sType        = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
        layoutInfo.pNext        = &flagsInfo;
        layoutInfo.flags        = VK_DESCRIPTOR_SET_LAYOUT_CREATE_UPDATE_AFTER_BIND_POOL_BIT;
        layoutInfo.bindingCount = 1;
        layoutInfo.pBindings    = &binding;
        if ( vkCreateDescriptorSetLayout( m_device, &layoutInfo, nullptr, &m_layout ) != VK_SUCCESS )
            throw std::runtime_error( "[TVkTextureTable] Failed to create descriptor set layout" );

        const VkDescriptorPoolSize poolSize{ VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, m_capacity };
        VkDescriptorPoolCreateInfo poolInfo{};
        poolInfo.sType         = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
        poolInfo.flags         = VK_DESCRIPTOR_POOL_CREATE_UPDATE_AFTER_BIND_BIT;
        poolInfo.maxSets       = 1;
        poolInfo.poolSizeCount = 1;
        poolInfo.pPoolSizes    = &poolSize;
        if ( vkCreateDescriptorPool( m_device, &poolInfo, nullptr, &m_pool ) != VK_SUCCESS )
            throw std::runtime_error( "[TVkTextureTable] Failed to create descriptor pool" );

        VkDescriptorSetAllocateInfo allocInfo{};
        allocInfo.sType              = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        allocInfo.descriptorPool     = m_pool;
        allocInfo.descriptorSetCount = 1;
        allocInfo.pSetLayouts        = &m_layout;
        if ( vkAllocateDescriptorSets( m_device, &allocInfo, &m_set ) != VK_SUCCESS )
            throw std::runtime_error( "[TVkTextureTable] Failed to allocate descriptor set" );

        write( 0, p_defaultTexture.view(), p_defaultTexture.sampler() );
    }

    void TVkTextureTable::destroy()
    {
        if ( m_device == VK_NULL_HANDLE ) return;
        if ( m_pool != VK_NULL_HANDLE ) vkDestroyDescriptorPool( m_device, m_pool, nullptr );  // frees m_set
        if ( m_layout != VK_NULL_HANDLE ) vkDestroyDescriptorSetLayout( m_device, m_layout, nullptr );
        m_pool   = VK_NULL_HANDLE;
        m_layout = VK_NULL_HANDLE;
        m_set    = VK_NULL_HANDLE;
        m_slots.clear();
        m_freeSlots.clear();
        m_pendingFree.clear();
        m_device = VK_NULL_HANDLE;
    }

    void TVkTextureTable::write( uint32_t p_slot, VkImageView p_view, VkSampler p_sampler )
    {
        const VkDescriptorImageInfo imageInfo{ p_sampler, p_view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
        VkWriteDescriptorSet        write{};
        write.sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        write.dstSet          = m_set;
        write.dstBinding      = 0;
        write.dstArrayElement = p_slot;
        write.descriptorCount = 1;
        write.descriptorType  = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        write.pImageInfo      = &imageInfo;
        vkUpdateDescriptorSets( m_device, 1, &write, 0, nullptr );
    }

    uint32_t TVkTextureTable::slotFor( const TVkImage* p_image )
    {
        if ( m_set == VK_NULL_HANDLE || p_image == nullptr || !p_image->valid() ) return 0;

        const TKey key{ p_image->view(), p_image->sampler() };
        if ( const auto it = m_slots.find( key ); it != m_slots.end() ) return it->second;

        uint32_t slot = 0;
        if ( !m_freeSlots.empty() )
        {
            slot = m_freeSlots.back();
            m_freeSlots.pop_back();
        }
        else if ( m_nextSlot < m_capacity )
        {
            slot = m_nextSlot++;
        }
        else
        {
            TLOG_WARN_ONCE() << "[TVkTextureTable] full (" << m_capacity << " textures) - using default texture";
            return 0;
        }

        write( slot, key.m_view, key.m_sampler );
        m_slots.emplace( key, slot );
        return slot;
    }

    void TVkTextureTable::release( const TVkImage* p_image )
    {
        if ( p_image == nullptr || !p_image->valid() ) return;
        const auto it = m_slots.find( TKey{ p_image->view(), p_image->sampler() } );
        if ( it == m_slots.end() ) return;
        m_pendingFree.emplace_back( it->second, m_frame );
        m_slots.erase( it );
    }

    void TVkTextureTable::beginFrame()
    {
        ++m_frame;
        std::erase_if( m_pendingFree,
                       [ & ]( const std::pair<uint32_t, uint64_t>& p_e )
                       {
                           if ( m_frame - p_e.second <= m_framesInFlight ) return false;
                           m_freeSlots.push_back( p_e.first );
                           return true;
                       } );
    }
}  // namespace Tomos
