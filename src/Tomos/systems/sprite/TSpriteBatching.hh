#pragma once

#include <vector>

#include "Tomos/gpu/vulkan/TVkPass.hh"

namespace Tomos
{
    inline void addToBatch( std::vector<TSpriteBatch>& p_batches, uint32_t p_firstOwn, uint32_t p_index, bool p_blend = false )
    {
        if ( !p_batches.empty() )
        {
            TSpriteBatch& last = p_batches.back();
            if ( last.m_offset >= p_firstOwn && last.m_blend == p_blend && last.m_offset + last.m_count == p_index )
            {
                ++last.m_count;
                return;
            }
        }
        p_batches.push_back( { p_index, 1, p_blend } );
    }

    inline void appendSpriteBatched( std::vector<TSpriteData>& p_sprites, std::vector<TSpriteBatch>& p_batches, uint32_t p_firstOwn, const TSpriteData& p_data,
                                     bool p_blend = false )
    {
        addToBatch( p_batches, p_firstOwn, static_cast<uint32_t>( p_sprites.size() ), p_blend );
        p_sprites.push_back( p_data );
    }
}  // namespace Tomos
