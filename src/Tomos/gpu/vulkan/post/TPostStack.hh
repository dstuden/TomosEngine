#pragma once

#include <algorithm>
#include <memory>
#include <optional>
#include <vector>

#include "Tomos/gpu/vulkan/post/TPostEffect.hh"

namespace Tomos
{
    class TPostStack
    {
    public:
        TPostStack() = default;
        ~TPostStack();

        TPostStack( const TPostStack& )            = delete;
        TPostStack& operator=( const TPostStack& ) = delete;

        void add( std::unique_ptr<TPostEffect> p_effect );

        template<typename T>
        void addBefore( std::unique_ptr<TPostEffect> p_effect )
        {
            const auto it =
                    std::ranges::find_if( m_effects, []( const std::unique_ptr<TPostEffect>& p_e ) { return dynamic_cast<const T*>( p_e.get() ) != nullptr; } );
            if ( it == m_effects.end() )
                add( std::move( p_effect ) );
            else
                insert( it, std::move( p_effect ) );
        }

        template<typename T>
        T* find()
        {
            for ( auto& e : m_effects )
                if ( auto* t = dynamic_cast<T*>( e.get() ) ) return t;
            return nullptr;
        }

        [[nodiscard]] const std::vector<std::unique_ptr<TPostEffect>>& effects() const { return m_effects; }

        void onResize( const TPostContext& p_ctx );
        void releaseTargets( TVkGpu& p_gpu );
        void execute( VkCommandBuffer p_cmd, TPostContext& p_ctx );

        void clear();

    private:
        void insert( std::vector<std::unique_ptr<TPostEffect>>::const_iterator p_at, std::unique_ptr<TPostEffect> p_effect );

        std::vector<std::unique_ptr<TPostEffect>> m_effects;
        std::optional<TPostContext>               m_lastCtx;
        TPostEffect*                              m_tonemap = nullptr;
        TPostEffect*                              m_bloom   = nullptr;
    };
}  // namespace Tomos
