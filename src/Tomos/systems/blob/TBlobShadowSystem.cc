#include "Tomos/systems/blob/TBlobShadowSystem.hh"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <glm/glm.hpp>
#include <utility>
#include <vector>

#include "Tomos/core/scene/TSceneNode.hh"
#include "Tomos/gpu/vulkan/TVkPass.hh"
#include "Tomos/systems/sprite/TSpriteInstancesComponent.hh"
#include "Tomos/util/logger/TLogger.hh"

namespace Tomos
{
    void TBlobShadowSystem::componentCreated( TSceneNode& p_node, TComponent& p_component )
    {
        m_blobs[ &dynamic_cast<TBlobShadowComponent&>( p_component ) ] = &p_node;
    }

    void TBlobShadowSystem::componentDestroyed( TSceneNode& , TComponent& p_component )
    {
        m_blobs.erase( &dynamic_cast<TBlobShadowComponent&>( p_component ) );
    }

    void TBlobShadowSystem::populate( TFrameState& p_state, const TPopulateCtx&  )
    {
        bool full = false;
        auto add  = [ & ]( const TBlobShadowComponent& p_blob, const glm::vec3& p_base )
        {
            if ( p_state.m_blobShadows.size() >= g_kMaxBlobShadows )
            {
                full = true;
                return;
            }
            p_state.m_blobShadows.push_back( { .m_position = p_base,
                                               .m_radius   = p_blob.m_radius,
                                               .m_strength = glm::clamp( p_blob.m_strength, 0.0f, 1.0f ),
                                               .m_softness = glm::clamp( p_blob.m_softness, 0.0f, 1.0f ) } );
        };

        for ( const auto& [ bc, node ] : m_blobs )
        {
            if ( bc->m_radius <= 0.0f || bc->m_strength <= 0.0f ) continue;

            const glm::mat4& world = node->m_transform.getGlobalMatrix();
            if ( const auto* instances = node->findComponent<TSpriteInstancesComponent>() )
            {
                if ( !instances->m_visible ) continue;
                for ( const glm::vec3& p : instances->positions() ) add( *bc, glm::vec3( world * glm::vec4( p, 1.0f ) ) + bc->m_offset );
            }
            else
            {
                add( *bc, glm::vec3( world[ 3 ] ) + bc->m_offset );
            }
        }
        if ( full ) TLOG_WARN_ONCE() << "[TBlobShadowSystem] Blob shadow cap reached (" << g_kMaxBlobShadows << ") - dropping the rest";

        binBlobShadows( p_state );
    }

    void binBlobShadows( TFrameState& p_state )
    {
        const auto& blobs = p_state.m_blobShadows;
        if ( blobs.empty() ) return;

        constexpr float    kCell      = g_kBlobGridCell;
        constexpr uint32_t kDim       = g_kBlobGridDim;
        constexpr float    kHalfSpan  = 0.5f * kCell * static_cast<float>( kDim );
        constexpr uint32_t kCellWords = g_kBlobGridCellCount * 2;

        float groundY = 0.0f;
        for ( const TBlobShadowData& b : blobs ) groundY += b.m_position.y;
        groundY /= static_cast<float>( blobs.size() );

        const glm::vec3 camPos  = glm::vec3( p_state.m_viewInv[ 3 ] );
        const glm::vec3 forward = -glm::normalize( glm::vec3( p_state.m_viewInv[ 2 ] ) );
        float           reach   = 0.5f * kHalfSpan;
        if ( forward.y < -0.05f ) reach = glm::clamp( ( camPos.y - groundY ) / -forward.y, 0.0f, kHalfSpan );
        const glm::vec2 focus  = glm::vec2( camPos.x, camPos.z ) + glm::vec2( forward.x, forward.z ) * reach;
        const glm::vec2 origin = glm::floor( focus / kCell ) * kCell - glm::vec2( kHalfSpan );

        auto forEachCell = [ & ]( const TBlobShadowData& p_blob, auto&& p_fn )
        {
            const glm::vec2  c  = glm::vec2( p_blob.m_position.x, p_blob.m_position.z ) - origin;
            const glm::ivec2 lo = glm::max( glm::ivec2( glm::floor( ( c - p_blob.m_radius ) / kCell ) ), glm::ivec2( 0 ) );
            const glm::ivec2 hi = glm::min( glm::ivec2( glm::floor( ( c + p_blob.m_radius ) / kCell ) ), glm::ivec2( kDim - 1 ) );
            for ( int z = lo.y; z <= hi.y; ++z )
                for ( int x = lo.x; x <= hi.x; ++x ) p_fn( static_cast<uint32_t>( x + z * static_cast<int>( kDim ) ) * 2 );
        };

        std::vector<uint32_t>& grid = p_state.m_blobGrid;
        grid.assign( kCellWords, 0u );
        for ( const TBlobShadowData& b : blobs ) forEachCell( b, [ & ]( uint32_t p_cell ) { ++grid[ p_cell + 1 ]; } );

        uint32_t total = 0;
        for ( uint32_t c = 0; c < kCellWords; c += 2 )
        {
            grid[ c ] = kCellWords + total;
            total += std::exchange( grid[ c + 1 ], 0u );
        }
        if ( total > g_kMaxBlobGridRefs ) TLOG_WARN_ONCE() << "[TBlobShadowSystem] Blob grid full (" << g_kMaxBlobGridRefs << " refs) - some blobs are missing";
        grid.resize( kCellWords + std::min( total, g_kMaxBlobGridRefs ), 0u );

        for ( uint32_t i = 0; i < blobs.size(); ++i )
        {
            forEachCell( blobs[ i ],
                         [ & ]( uint32_t p_cell )
                         {
                             const uint32_t slot = grid[ p_cell ] + grid[ p_cell + 1 ];
                             if ( slot >= grid.size() ) return;
                             grid[ slot ] = i;
                             ++grid[ p_cell + 1 ];
                         } );
        }

        p_state.m_blobGridParams = glm::vec4( origin.x, origin.y, kCell, static_cast<float>( kDim ) );
    }
}
