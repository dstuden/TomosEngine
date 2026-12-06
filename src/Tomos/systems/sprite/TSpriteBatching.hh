#pragma once

#include <cstdint>
#include <vector>

#include "Tomos/gpu/vulkan/TVkPass.hh"

namespace Tomos
{
    inline void appendToBatch( std::vector<TSpriteBatch>& p_batches, uint32_t p_index, bool p_blend )
    {
        if ( !p_batches.empty() )
        {
            TSpriteBatch& last = p_batches.back();
            if ( last.m_blend == p_blend && last.m_offset + last.m_count == p_index )
            {
                ++last.m_count;
                return;
            }
        }
        p_batches.push_back( { p_index, 1, p_blend } );
    }

    inline bool emitSprite( TFrameState& p_state, const TSpriteData& p_data, bool p_blend )
    {
        if ( p_state.m_sprites.size() >= g_kMaxSprites ) return false;

        const auto index = static_cast<uint32_t>( p_state.m_sprites.size() );
        p_state.m_sprites.push_back( p_data );
        appendToBatch( p_state.m_spriteBatches, index, p_blend );
        return true;
    }
}  // namespace Tomos
