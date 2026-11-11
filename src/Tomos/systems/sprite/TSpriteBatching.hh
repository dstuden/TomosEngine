#pragma once

#include <vector>

#include "Tomos/gpu/vulkan/TVkPass.hh"

namespace Tomos
{
    // Add record p_index to p_batches, extending the last batch if it is contiguous and has the
    // same blend mode. Several batch lists index one sprite buffer, so contiguity is checked.
    inline void addToBatch( std::vector<TSpriteBatch>& p_batches, uint32_t p_index, bool p_blend = false )
    {
        if ( !p_batches.empty() && p_batches.back().m_blend == p_blend && p_batches.back().m_offset + p_batches.back().m_count == p_index )
            ++p_batches.back().m_count;
        else
            p_batches.push_back( { p_index, 1, p_blend } );
    }

    inline void appendSpriteBatched( std::vector<TSpriteData>& p_sprites, std::vector<TSpriteBatch>& p_batches, const TSpriteData& p_data,
                                     bool p_blend = false )
    {
        addToBatch( p_batches, static_cast<uint32_t>( p_sprites.size() ), p_blend );
        p_sprites.push_back( p_data );
    }
}  // namespace Tomos
