#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <unordered_map>
#include <utility>
#include <vector>
#include <vulkan/vulkan.h>

namespace Tomos
{
    class TVkImage;

    // Bindless COMBINED_IMAGE_SAMPLER array indexed by slot. Slot 0 is the default texture;
    // released slots are recycled once no frame in flight can read them.
    class TVkTextureTable
    {
    public:
        void create( VkDevice p_device, const TVkImage& p_defaultTexture, uint32_t p_capacity, uint32_t p_framesInFlight );
        void destroy();

        [[nodiscard]] VkDescriptorSetLayout layout() const { return m_layout; }
        [[nodiscard]] VkDescriptorSet       set() const { return m_set; }

        // Slot for p_image, registered on first use; 0 for null/invalid images or a full table.
        uint32_t slotFor( const TVkImage* p_image );

        // Free p_image's slot once in-flight frames are done with it.
        void release( const TVkImage* p_image );

        // Once per frame before recording; recycles released slots.
        void beginFrame();

    private:
        struct TKey
        {
            VkImageView m_view    = VK_NULL_HANDLE;
            VkSampler   m_sampler = VK_NULL_HANDLE;
            bool        operator==( const TKey& p_o ) const noexcept { return m_view == p_o.m_view && m_sampler == p_o.m_sampler; }
        };
        struct TKeyHash
        {
            size_t operator()( const TKey& p_k ) const noexcept
            {
                return std::hash<const void*>{}( p_k.m_view ) ^ ( std::hash<const void*>{}( p_k.m_sampler ) << 1 );
            }
        };

        void write( uint32_t p_slot, VkImageView p_view, VkSampler p_sampler );

        VkDevice              m_device         = VK_NULL_HANDLE;
        VkDescriptorSetLayout m_layout         = VK_NULL_HANDLE;
        VkDescriptorPool      m_pool           = VK_NULL_HANDLE;
        VkDescriptorSet       m_set            = VK_NULL_HANDLE;
        uint32_t              m_capacity       = 0;
        uint32_t              m_framesInFlight = 1;
        uint32_t              m_nextSlot       = 1;  // 0 = default texture
        uint64_t              m_frame          = 0;

        std::unordered_map<TKey, uint32_t, TKeyHash> m_slots;
        std::vector<uint32_t>                        m_freeSlots;
        std::vector<std::pair<uint32_t, uint64_t>>   m_pendingFree;  // slot, frame it was released
    };
}  // namespace Tomos
