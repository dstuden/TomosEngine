#include "Tomos/ui/canvas/TFont.hh"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

#define STB_TRUETYPE_IMPLEMENTATION
#include <stb/stb_truetype.h>

#include "Tomos/gpu/vulkan/TVkGpu.hh"
#include "Tomos/util/logger/TLogger.hh"
#include "Tomos/util/path/TPath.hh"
#include "Tomos/util/text/TUtf8.hh"

namespace Tomos
{
    namespace
    {
        constexpr int g_kMinAtlasSize = 512;
        constexpr int g_kMaxAtlasSize = 2048;

        struct TStbFree
        {
            void operator()( unsigned char* p_bitmap ) const { stbtt_FreeBitmap( p_bitmap, nullptr ); }
        };

        struct TBakedGlyph
        {
            char32_t                                 m_codepoint = 0;
            float                                    m_advance   = 0.0f;
            int                                      m_w = 0, m_h = 0, m_xoff = 0, m_yoff = 0;
            int                                      m_x = 0, m_y = 0;
            std::unique_ptr<unsigned char, TStbFree> m_bitmap;
        };

        bool shelfPack( std::vector<TBakedGlyph>& p_glyphs, int p_size )
        {
            int penX = 1;
            int penY = 1;
            int rowH = 0;
            for ( TBakedGlyph& g : p_glyphs )
            {
                if ( g.m_bitmap == nullptr ) continue;
                if ( penX + g.m_w + 1 >= p_size )
                {
                    penX = 1;
                    penY += rowH + 1;
                    rowH = 0;
                }
                if ( penX + g.m_w + 1 >= p_size || penY + g.m_h + 1 >= p_size ) return false;
                g.m_x = penX;
                g.m_y = penY;
                penX += g.m_w + 1;
                rowH = std::max( rowH, g.m_h );
            }
            return true;
        }

        struct TBakeResult
        {
            std::vector<TBakedGlyph> m_glyphs;
            size_t                   m_missing = 0;
        };

        TBakeResult bakeGlyphs( const stbtt_fontinfo& p_info, float p_scale, std::span<const TCodepointRange> p_ranges )
        {
            TBakeResult result;
            for ( const TCodepointRange& range : p_ranges )
            {
                for ( char32_t cp = range.m_first; cp <= range.m_last; ++cp )
                {
                    const int index = stbtt_FindGlyphIndex( &p_info, static_cast<int>( cp ) );
                    if ( index == 0 )
                    {
                        ++result.m_missing;
                        continue;
                    }
                    TBakedGlyph& g = result.m_glyphs.emplace_back();
                    g.m_codepoint  = cp;
                    int advance{}, lsb{};
                    stbtt_GetGlyphHMetrics( &p_info, index, &advance, &lsb );
                    g.m_advance = static_cast<float>( advance ) * p_scale;
                    g.m_bitmap.reset( stbtt_GetGlyphBitmap( &p_info, 0.0f, p_scale, index, &g.m_w, &g.m_h, &g.m_xoff, &g.m_yoff ) );
                    if ( g.m_w <= 0 || g.m_h <= 0 ) g.m_bitmap.reset();
                }
            }
            std::ranges::sort( result.m_glyphs, {}, &TBakedGlyph::m_codepoint );
            const auto duplicates = std::ranges::unique( result.m_glyphs, {}, &TBakedGlyph::m_codepoint );
            result.m_glyphs.erase( duplicates.begin(), duplicates.end() );
            return result;
        }

        struct TAtlas
        {
            int                                            m_size = 0;
            std::vector<unsigned char>                     m_rgba;
            std::vector<std::pair<char32_t, TFont::Glyph>> m_glyphs;
        };

        TAtlas composeAtlas( std::vector<TBakedGlyph>& p_glyphs )
        {
            TAtlas atlas;
            int    size = g_kMinAtlasSize;
            while ( !shelfPack( p_glyphs, size ) )
            {
                if ( size >= g_kMaxAtlasSize ) return atlas;
                size *= 2;
            }

            atlas.m_size         = size;
            const auto  atlasDim = static_cast<size_t>( size );
            const float inv      = 1.0f / static_cast<float>( size );
            atlas.m_rgba.assign( atlasDim * atlasDim * 4u, 0 );
            atlas.m_glyphs.reserve( p_glyphs.size() );
            for ( const TBakedGlyph& b : p_glyphs )
            {
                TFont::Glyph g{};
                g.m_advance = b.m_advance;
                if ( b.m_bitmap != nullptr )
                {
                    for ( int row = 0; row < b.m_h; ++row )
                    {
                        for ( int col = 0; col < b.m_w; ++col )
                        {
                            unsigned char* texel =
                                    atlas.m_rgba.data() + ( static_cast<size_t>( b.m_y + row ) * atlasDim + static_cast<size_t>( b.m_x + col ) ) * 4u;
                            std::memset( texel, 255, 3 );
                            texel[ 3 ] = b.m_bitmap.get()[ row * b.m_w + col ];
                        }
                    }
                    g.m_x0 = static_cast<float>( b.m_xoff );
                    g.m_y0 = static_cast<float>( b.m_yoff );
                    g.m_x1 = static_cast<float>( b.m_xoff + b.m_w );
                    g.m_y1 = static_cast<float>( b.m_yoff + b.m_h );
                    g.m_u0 = static_cast<float>( b.m_x ) * inv;
                    g.m_v0 = static_cast<float>( b.m_y ) * inv;
                    g.m_u1 = static_cast<float>( b.m_x + b.m_w ) * inv;
                    g.m_v1 = static_cast<float>( b.m_y + b.m_h ) * inv;
                }
                atlas.m_glyphs.emplace_back( b.m_codepoint, g );
            }
            return atlas;
        }
    }  // namespace

    std::unique_ptr<TFont> TFont::load( TVkGpu& p_gpu, std::string_view p_path, float p_pixelHeight, std::span<const TCodepointRange> p_ranges )
    {
        const std::string resolved = TPath::resolveString( std::string( p_path ) );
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

        TBakeResult  baked = bakeGlyphs( info, scale, p_ranges );
        const TAtlas atlas = composeAtlas( baked.m_glyphs );
        if ( atlas.m_size == 0 )
        {
            TLOG_WARN() << "[TFont] glyphs of " << p_path << " overflow a " << g_kMaxAtlasSize << " atlas";
            return nullptr;
        }
        for ( const auto& [ codepoint, glyph ] : atlas.m_glyphs )
        {
            if ( codepoint < font->m_ascii.size() )
                font->m_ascii[ codepoint ] = glyph;
            else
                font->m_extended.emplace_back( codepoint, glyph );
        }

        TVkImageDesc desc{};
        desc.m_width     = static_cast<uint32_t>( atlas.m_size );
        desc.m_height    = static_cast<uint32_t>( atlas.m_size );
        desc.m_mipLevels = 1;
        desc.m_format    = TImgFormat::RGBA8Unorm;
        desc.m_usage     = TImgUsage::CopyDst | TImgUsage::Sampled;
        desc.m_sampled   = true;
        desc.m_filter    = TTexFilter::Nearest;
        desc.m_addr      = TTexAddr::Clamp;

        font->m_atlas = TVkImage( p_gpu.device(), p_gpu.physDevice(), desc );
        p_gpu.uploadImage( font->m_atlas, atlas.m_rgba.data(), desc.m_width, desc.m_height );

        TLOG_INFO() << "[TFont] baked " << p_path << " @ " << font->m_bakedSize << "px: " << atlas.m_glyphs.size() << " glyphs, " << baked.m_missing
                    << " requested code points missing, " << atlas.m_size << "px atlas";
        return font;
    }

    TFont::~TFont() { m_gpu->retire( std::move( m_atlas ) ); }

    const TFont::Glyph* TFont::extendedGlyph( char32_t p_codepoint ) const
    {
        const auto it = std::ranges::lower_bound( m_extended, p_codepoint, {}, &std::pair<char32_t, Glyph>::first );
        return it != m_extended.end() && it->first == p_codepoint ? &it->second : nullptr;
    }

    float TFont::measure( std::string_view p_text, float p_pxSize ) const
    {
        if ( p_pxSize <= 0.0f ) return 0.0f;
        const float scale = p_pxSize / m_bakedSize;
        float       w     = 0.0f;
        for ( size_t pos = 0; pos < p_text.size(); )
        {
            const Glyph* g = glyph( decodeUtf8( p_text, pos ) );
            w += ( g != nullptr ? g->m_advance : m_fallbackAdvance ) * scale;
        }
        return w;
    }
}  // namespace Tomos
