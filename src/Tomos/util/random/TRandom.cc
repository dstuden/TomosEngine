#include "Tomos/util/random/TRandom.hh"

#include <utility>

namespace Tomos
{
    namespace
    {
        uint64_t seedFromDevice()
        {
            std::random_device rd;
            const uint64_t     high = static_cast<uint64_t>( rd() ) << 32;
            const uint64_t     low  = static_cast<uint64_t>( rd() );
            return high | low;
        }
    }  // namespace

    TRandom::TRandom() : TRandom( seedFromDevice() ) {}

    TRandom::TRandom( uint64_t p_seed ) { setSeed( p_seed ); }

    void TRandom::setSeed( uint64_t p_seed )
    {
        m_seed = p_seed;
        m_engine.seed( p_seed );
    }

    int32_t TRandom::nextInt( int32_t p_min, int32_t p_max ) { return static_cast<int32_t>( nextInt64( p_min, p_max ) ); }

    uint32_t TRandom::nextUInt( uint32_t p_min, uint32_t p_max ) { return static_cast<uint32_t>( nextUInt64( p_min, p_max ) ); }

    int64_t TRandom::nextInt64( int64_t p_min, int64_t p_max )
    {
        if ( p_min > p_max ) std::swap( p_min, p_max );
        const uint64_t span = static_cast<uint64_t>( p_max ) - static_cast<uint64_t>( p_min );
        return static_cast<int64_t>( static_cast<uint64_t>( p_min ) + nextUInt64( 0, span ) );
    }

    uint64_t TRandom::nextUInt64( uint64_t p_min, uint64_t p_max )
    {
        if ( p_min > p_max ) std::swap( p_min, p_max );
        const uint64_t range = p_max - p_min + 1;
        if ( range == 0 ) return next();
        const uint64_t limit = UINT64_MAX - ( UINT64_MAX % range );  // reject biased tail
        uint64_t       r;
        do
        {
            r = next();
        }
        while ( r >= limit );
        return p_min + ( r % range );
    }

    float TRandom::nextFloat()
    {
        return static_cast<float>( next() >> 40 ) * ( 1.0f / 16777216.0f );  // 24 bits, [0,1)
    }

    float TRandom::nextFloat( float p_min, float p_max )
    {
        if ( p_min > p_max ) std::swap( p_min, p_max );
        return p_min + nextFloat() * ( p_max - p_min );
    }

    double TRandom::nextDouble()
    {
        return static_cast<double>( next() >> 11 ) * ( 1.0 / 9007199254740992.0 );  // 53 bits, [0,1)
    }

    bool TRandom::nextBool( float p_probability )
    {
        if ( p_probability <= 0.0f ) return false;
        if ( p_probability >= 1.0f ) return true;
        return nextFloat() < p_probability;
    }

    TRandom& TRandom::global()
    {
        static TRandom sInstance;
        return sInstance;
    }
}  // namespace Tomos
