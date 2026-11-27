#include "Tomos/gpu/vulkan/post/TPostStack.hh"

#include "Tomos/gpu/vulkan/post/TPostBloom.hh"
#include "Tomos/gpu/vulkan/post/TPostTonemap.hh"
#include "Tomos/util/profile/TProfile.hh"

namespace Tomos
{
    TPostStack::~TPostStack() { clear(); }

    void TPostStack::add( std::unique_ptr<TPostEffect> p_effect )
    {
        const auto at = m_tonemap != nullptr ? std::ranges::find( m_effects, m_tonemap, []( const std::unique_ptr<TPostEffect>& p_e ) { return p_e.get(); } )
                                             : m_effects.end();
        insert( at, std::move( p_effect ) );
    }

    void TPostStack::insert( std::vector<std::unique_ptr<TPostEffect>>::const_iterator p_at, std::unique_ptr<TPostEffect> p_effect )
    {
        TPostEffect* effect = p_effect.get();
        if ( dynamic_cast<TPostTonemap*>( effect ) != nullptr ) m_tonemap = effect;
        if ( dynamic_cast<TPostBloom*>( effect ) != nullptr ) m_bloom = effect;
        m_effects.insert( p_at, std::move( p_effect ) );
        if ( m_lastCtx ) effect->onResize( *m_lastCtx );
    }

    void TPostStack::clear()
    {
        for ( auto& e : m_effects ) e->destroy();
        m_effects.clear();
        m_lastCtx.reset();
        m_tonemap = nullptr;
        m_bloom   = nullptr;
    }

    void TPostStack::onResize( const TPostContext& p_ctx )
    {
        m_lastCtx = p_ctx;
        for ( auto& e : m_effects ) e->onResize( p_ctx );
    }

    void TPostStack::releaseTargets( TVkGpu& p_gpu )
    {
        for ( auto& e : m_effects ) e->releaseTargets( p_gpu );
    }

    void TPostStack::execute( VkCommandBuffer p_cmd, TPostContext& p_ctx )
    {
        for ( auto& e : m_effects )
        {
            if ( e.get() == m_tonemap ) continue;

#if TOMOS_DEBUG
            const bool isBloom = e.get() == m_bloom;
            if ( isBloom && p_ctx.m_gpuTimestamps ) TOMOS_PROFILE_GPU_BEGIN( *p_ctx.m_gpuTimestamps, p_cmd, p_ctx.m_frameIndex, Bloom );
#endif

            if ( e->m_enabled ) e->record( p_cmd, p_ctx );

#if TOMOS_DEBUG
            if ( isBloom && p_ctx.m_gpuTimestamps ) TOMOS_PROFILE_GPU_END( *p_ctx.m_gpuTimestamps, p_cmd, p_ctx.m_frameIndex, Bloom );
#endif
        }

        if ( m_tonemap != nullptr )
        {
#if TOMOS_DEBUG
            if ( p_ctx.m_gpuTimestamps ) TOMOS_PROFILE_GPU_BEGIN( *p_ctx.m_gpuTimestamps, p_cmd, p_ctx.m_frameIndex, Tonemap );
#endif
            m_tonemap->record( p_cmd, p_ctx );
#if TOMOS_DEBUG
            if ( p_ctx.m_gpuTimestamps ) TOMOS_PROFILE_GPU_END( *p_ctx.m_gpuTimestamps, p_cmd, p_ctx.m_frameIndex, Tonemap );
#endif
        }
    }
}  // namespace Tomos
