#pragma once

#include <algorithm>
#include <cstdint>
#include <random>
#include <ranges>

namespace Tomos
{
    // Value-type RNG. Not thread-safe - use a local instance per thread if needed.
    // Prefer TRandom::global() for non-reproducible helpers; own seeded instances for gameplay/procgen.
    class TRandom
    {
    public:
        TRandom();
        explicit TRandom( uint64_t p_seed );

        void     setSeed( uint64_t p_seed );
        uint64_t seed() const { return m_seed; }

        // Ints are inclusive on both ends; floats are in [min, max).
        int32_t  nextInt( int32_t p_min, int32_t p_max );
        uint32_t nextUInt( uint32_t p_min, uint32_t p_max );
        int64_t  nextInt64( int64_t p_min, int64_t p_max );
        uint64_t nextUInt64( uint64_t p_min, uint64_t p_max );
        float    nextFloat();
        float    nextFloat( float p_min, float p_max );
        double   nextDouble();
        bool     nextBool( float p_probability = 0.5f );

        template<typename It>
        void shuffle( It p_first, It p_last )
        {
            const auto n = static_cast<uint64_t>( p_last - p_first );
            for ( uint64_t i = n; i > 1; --i )
            {
                const uint64_t j = nextUInt64( 0, i - 1 );
                std::iter_swap( p_first + i - 1, p_first + j );
            }
        }

        template<std::ranges::random_access_range R>
        decltype( auto ) pick( R&& p_range )
        {
            return std::ranges::begin( p_range )[ static_cast<std::ranges::range_difference_t<R>>( nextUInt64( 0, std::ranges::size( p_range ) - 1 ) ) ];
        }

        static TRandom& global();

    private:
        uint64_t next() { return m_engine(); }

        uint64_t        m_seed = 0;
        std::mt19937_64 m_engine;
    };
}  // namespace Tomos
