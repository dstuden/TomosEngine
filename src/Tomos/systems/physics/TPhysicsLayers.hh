#pragma once

#include <array>
#include <bit>
#include <cassert>
#include <cstdint>
#include <string>
#include <string_view>

namespace Tomos::TPhysicsLayer
{
    [[nodiscard]] constexpr uint32_t bit( uint32_t p_index ) { return 1u << p_index; }

    constexpr uint32_t g_default = bit( 0 );
    constexpr uint32_t g_all     = 0xFFFFFFFFu;
}  // namespace Tomos::TPhysicsLayer

namespace Tomos
{
    class TPhysicsLayerNames
    {
    public:
        static constexpr uint32_t g_kCount = 32;

        [[nodiscard]] static TPhysicsLayerNames& get()
        {
            static TPhysicsLayerNames sInstance;
            return sInstance;
        }

        void setName( uint32_t p_layer, std::string_view p_name ) { m_names[ index( p_layer ) ] = p_name; }

        [[nodiscard]] std::string_view name( uint32_t p_layer ) const { return m_names[ index( p_layer ) ]; }

    private:
        [[nodiscard]] static uint32_t index( uint32_t p_layer )
        {
            assert( std::has_single_bit( p_layer ) && "a layer is a single bit" );
            return static_cast<uint32_t>( std::countr_zero( p_layer ) );
        }

        TPhysicsLayerNames() { m_names[ 0 ] = "Default"; }

        std::array<std::string, g_kCount> m_names;
    };
}  // namespace Tomos
