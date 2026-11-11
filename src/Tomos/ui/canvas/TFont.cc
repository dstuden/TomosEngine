#include "Tomos/ui/canvas/TFont.hh"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <vector>

#define STB_TRUETYPE_IMPLEMENTATION
#include <stb/stb_truetype.h>

#include "Tomos/gpu/vulkan/TVkGpu.hh"
#include "Tomos/util/logger/TLogger.hh"
#include "Tomos/util/path/TPath.hh"

namespace Tomos
{
    namespace
    {
        constexpr int kFirstCodepoint = 32;
        constexpr int kGlyphCount     = 96;
        constexpr int kAtlasSize      = 512;
    }  // namespace

    std::unique_ptr<TFont> TFont::load( TVkGpu& p_gpu, const std::string& p_path, float p_pixelHeight )
    {
        const std::string resolved = TPath::resolveString( p_path );
        std::ifstream     file( resolved, std::ios::binary | std::ios::ate );
        if ( !file )
        {
            TLOG_WARN() << "[TFont] failed to open " << p_path;
            return nullptr;
        }

        const auto                 size = static_cast<size_t>( file.tellg() );
        std::vector<unsigned char> ttf( size );
        file.seekg( 0 );
        file.read( reinterpret_cast<char*>( ttf.data() ), static_cast<std::streamsize>( size ) );
        if ( !file )
        {
            TLOG_WARN() << "[TFont] failed to read " << p_path;
            return nullptr;
        }

        stbtt_fontinfo info{};
        if ( !stbtt_InitFont( &info, ttf.data(), stbtt_GetFontOffsetForIndex( ttf.data(), 0 ) ) )
        {
            TLOG_WARN() << "[TFont] stbtt_InitFont failed for " << p_path;
            return nullptr;
        }

        auto font         = std::unique_ptr<TFont>( new TFont( p_gpu ) );
        font->m_bakedSize = std::max( 8.0f, p_pixelHeight );

        const float scale = stbtt_ScaleForPixelHeight( &info, font->m_bakedSize );
        int         ascent{}, descent{}, lineGap{};
        stbtt_GetFontVMetrics( &info, &ascent, &descent, &lineGap );
        font->m_ascent = static_cast<float>( ascent ) * scale;

        int advance{}, lsb{};
        stbtt_GetCodepointHMetrics( &info, ' ', &advance, &lsb );
        font->m_fallbackAdvance = static_cast<float>( advance ) * scale;

        std::vector<unsigned char> atlas( static_cast<size_t>( kAtlasSize ) * static_cast<size_t>( kAtlasSize ), 0 );

        int penX = 1;
        int penY = 1;
        int rowH = 0;

        for ( int i = 0; i < kGlyphCount; ++i )
        {
            const int      code = kFirstCodepoint + i;
            int            w{}, h{}, xoff{}, yoff{};
            unsigned char* bmp = stbtt_GetCodepointBitmap( &info, 0.0f, scale, code, &w, &h, &xoff, &yoff );
            stbtt_GetCodepointHMetrics( &info, code, &advance, &lsb );

            Glyph& g    = font->m_glyphs[ static_cast<size_t>( i ) ];
            g.m_advance = static_cast<float>( advance ) * scale;

            if ( bmp == nullptr || w <= 0 || h <= 0 ) continue;

            if ( penX + w + 1 >= kAtlasSize )
            {
                penX = 1;
                penY += rowH + 1;
                rowH = 0;
            }
            if ( penY + h + 1 >= kAtlasSize )
            {
                stbtt_FreeBitmap( bmp, nullptr );
                TLOG_WARN() << "[TFont] atlas overflow for " << p_path;
                return nullptr;
            }

            for ( int row = 0; row < h; ++row )
            {
                unsigned char*       dst = atlas.data() + static_cast<size_t>( ( penY + row ) * kAtlasSize + penX );
                const unsigned char* src = bmp + static_cast<size_t>( row * w );
                std::memcpy( dst, src, static_cast<size_t>( w ) );
            }

            g.m_x0 = static_cast<float>( xoff );
            g.m_y0 = static_cast<float>( yoff );
            g.m_x1 = static_cast<float>( xoff + w );
            g.m_y1 = static_cast<float>( yoff + h );
            g.m_u0 = static_cast<float>( penX ) / static_cast<float>( kAtlasSize );
            g.m_v0 = static_cast<float>( penY ) / static_cast<float>( kAtlasSize );
            g.m_u1 = static_cast<float>( penX + w ) / static_cast<float>( kAtlasSize );
            g.m_v1 = static_cast<float>( penY + h ) / static_cast<float>( kAtlasSize );

            penX += w + 1;
            rowH = std::max( rowH, h );
            stbtt_FreeBitmap( bmp, nullptr );
        }

        // Expand R -> RGBA (alpha = coverage).
        std::vector<unsigned char> rgba( static_cast<size_t>( kAtlasSize ) * static_cast<size_t>( kAtlasSize ) * 4u );
        for ( size_t i = 0; i < atlas.size(); ++i )
        {
            const unsigned char a = atlas[ i ];
            rgba[ i * 4 + 0 ]     = 255;
            rgba[ i * 4 + 1 ]     = 255;
            rgba[ i * 4 + 2 ]     = 255;
            rgba[ i * 4 + 3 ]     = a;
        }

        TVkImageDesc desc{};
        desc.m_width     = kAtlasSize;
        desc.m_height    = kAtlasSize;
        desc.m_mipLevels = 1;
        desc.m_format    = TImgFormat::RGBA8Unorm;
        desc.m_usage     = TImgUsage::CopyDst | TImgUsage::Sampled;
        desc.m_sampled   = true;
        desc.m_filter    = TTexFilter::Nearest;
        desc.m_addr      = TTexAddr::Clamp;

        font->m_atlas = TVkImage( p_gpu.device(), p_gpu.physDevice(), desc );
        p_gpu.uploadImage( font->m_atlas, rgba.data(), kAtlasSize, kAtlasSize );

        TLOG_INFO() << "[TFont] baked " << p_path << " @ " << font->m_bakedSize << "px";
        return font;
    }

    TFont::~TFont() { m_gpu->retire( std::move( m_atlas ) ); }

    const TFont::Glyph* TFont::glyph( int p_codepoint ) const
    {
        if ( p_codepoint < kFirstCodepoint || p_codepoint >= kFirstCodepoint + kGlyphCount ) return nullptr;
        const size_t i = static_cast<size_t>( p_codepoint - kFirstCodepoint );
        return &m_glyphs[ i ];
    }

    float TFont::measure( std::string_view p_text, float p_pxSize ) const
    {
        if ( p_pxSize <= 0.0f ) return 0.0f;
        const float scale = p_pxSize / m_bakedSize;
        float       w     = 0.0f;
        for ( unsigned char ch : p_text )
        {
            const Glyph* g = glyph( static_cast<int>( ch ) );
            w += ( g != nullptr ? g->m_advance : m_fallbackAdvance ) * scale;
        }
        return w;
    }
}  // namespace Tomos
