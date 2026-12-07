#include "Tomos/util/memory/TFrameAllocator.hh"

#include <cassert>
#include <cstdlib>
#include <new>

#include "Tomos/util/logger/TLogger.hh"

#if TOMOS_DEBUG
namespace
{
    struct THeapCount
    {
        uint64_t m_allocs = 0;
        uint64_t m_bytes  = 0;
    };

    thread_local THeapCount t_heap;
}  // namespace

#if !defined( __SANITIZE_ADDRESS__ )
void* operator new( std::size_t p_size )
{
    ++t_heap.m_allocs;
    t_heap.m_bytes += p_size;
    if ( void* ptr = std::malloc( p_size != 0 ? p_size : 1 ) ) return ptr;
    throw std::bad_alloc();
}

void* operator new( std::size_t p_size, std::align_val_t p_align )
{
    const auto align = static_cast<std::size_t>( p_align );
    ++t_heap.m_allocs;
    t_heap.m_bytes += p_size;
    if ( void* ptr = std::aligned_alloc( align, ( p_size + align - 1 ) / align * align ) ) return ptr;
    throw std::bad_alloc();
}

void operator delete( void* p_ptr ) noexcept { std::free( p_ptr ); }
void operator delete( void* p_ptr, std::size_t ) noexcept { std::free( p_ptr ); }
void operator delete( void* p_ptr, std::align_val_t ) noexcept { std::free( p_ptr ); }
void operator delete( void* p_ptr, std::size_t, std::align_val_t ) noexcept { std::free( p_ptr ); }
#endif
#endif

namespace Tomos
{
    TFrameAllocator* TFrameAllocator::g_sCurrent = nullptr;

    TFrameAllocator::TFrameAllocator( size_t p_chunkSize ) : m_arena( p_chunkSize ) {}

    void TFrameAllocator::beginFrame()
    {
        m_heapProbeBytesAccum  = 0;
        m_heapProbeAllocsAccum = 0;
    }

    void TFrameAllocator::endFrame()
    {
        m_stats.m_arenaBytes      = m_arena.used();
        m_stats.m_arenaAllocs     = m_arena.allocCount();
        m_stats.m_arenaPeakBytes  = m_arena.highWater();
        m_stats.m_heapProbeBytes  = m_heapProbeBytesAccum;
        m_stats.m_heapProbeAllocs = m_heapProbeAllocsAccum;

#if TOMOS_DEBUG
        // Console only on large heap probes; arena stats live in the Performance panel.
        if ( m_stats.m_heapProbeBytes > 64 * 1024 )
        {
            TLOG_DEBUG() << "[FrameMem] arena " << m_stats.m_arenaBytes << "B / " << m_stats.m_arenaAllocs << " allocs (peak " << m_stats.m_arenaPeakBytes
                         << "B); heap probes +" << m_stats.m_heapProbeBytes << "B / " << m_stats.m_heapProbeAllocs << " allocs";
        }
#endif

        m_arena.rewind();
    }

    void TFrameAllocator::noteHeapProbe( uint64_t p_allocs, uint64_t p_bytes )
    {
        m_heapProbeAllocsAccum += p_allocs;
        m_heapProbeBytesAccum += p_bytes;
    }

    TFrameAllocator* TFrameAllocator::current() { return g_sCurrent; }

    void TFrameAllocator::setCurrent( TFrameAllocator* p_alloc ) { g_sCurrent = p_alloc; }

    TFrameAllocator& TFrameAllocator::get()
    {
        assert( g_sCurrent != nullptr && "TFrameAllocator::setCurrent not called" );
        return *g_sCurrent;
    }

#if TOMOS_DEBUG
    TScopedHeapProbe::TScopedHeapProbe( const char* p_label ) : m_label( p_label ), m_allocs( t_heap.m_allocs ), m_bytes( t_heap.m_bytes ) {}

    TScopedHeapProbe::~TScopedHeapProbe()
    {
        const uint64_t allocs = t_heap.m_allocs - m_allocs;
        const uint64_t bytes  = t_heap.m_bytes - m_bytes;
        if ( bytes > 64 * 1024 ) TLOG_DEBUG() << "[FrameMem] heap " << allocs << " allocs / " << bytes << "B in scope '" << m_label << "'";
        if ( TFrameAllocator* fa = TFrameAllocator::current() ) fa->noteHeapProbe( allocs, bytes );
    }
#endif
}  // namespace Tomos
