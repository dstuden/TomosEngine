#include "Tomos/ui/canvas/TCanvas.hh"

#include <algorithm>
#include <cmath>

#include "Tomos/gpu/vulkan/TVkImage.hh"
#include "Tomos/ui/canvas/TFont.hh"
#include "Tomos/util/text/TUtf8.hh"

namespace Tomos
{
    void TCanvas::begin( float p_width, float p_height )
    {
        m_width     = std::max( p_width, 1.0f );
        m_height    = std::max( p_height, 1.0f );
        m_recording = true;
        m_vertices.clear();
        m_batches.clear();
        if ( m_vertices.capacity() < 2048u ) m_vertices.reserve( 2048u );
        if ( m_batches.capacity() < 64u ) m_batches.reserve( 64u );
    }

    void TCanvas::end() { m_recording = false; }

    void TCanvas::clear()
    {
        m_vertices.clear();
        m_batches.clear();
    }

    void TCanvas::ensureBatch( const TVkImage* p_tex )
    {
        if ( !m_batches.empty() && m_batches.back().m_texture == p_tex ) return;
        TBatch b{};
        b.m_texture     = p_tex;
        b.m_firstVertex = static_cast<uint32_t>( m_vertices.size() );
        b.m_vertexCount = 0;
        m_batches.push_back( b );
    }

    void TCanvas::pushQuad( const TVkImage* p_tex, float p_x0, float p_y0, float p_x1, float p_y1, float p_x2, float p_y2, float p_x3, float p_y3, float p_u0,
                            float p_v0, float p_u1, float p_v1, const glm::vec4& p_color )
    {
        if ( !m_recording || p_tex == nullptr ) return;
        ensureBatch( p_tex );

        const auto emit = [ & ]( float p_x, float p_y, float p_u, float p_v )
        {
            TCanvasVertex v{};
            v.m_x = p_x;
            v.m_y = p_y;
            v.m_u = p_u;
            v.m_v = p_v;
            v.m_r = p_color.r;
            v.m_g = p_color.g;
            v.m_b = p_color.b;
            v.m_a = p_color.a;
            m_vertices.push_back( v );
        };

        emit( p_x0, p_y0, p_u0, p_v0 );
        emit( p_x1, p_y1, p_u1, p_v0 );
        emit( p_x2, p_y2, p_u1, p_v1 );
        emit( p_x0, p_y0, p_u0, p_v0 );
        emit( p_x2, p_y2, p_u1, p_v1 );
        emit( p_x3, p_y3, p_u0, p_v1 );

        m_batches.back().m_vertexCount += 6;
    }

    void TCanvas::pushAxisQuad( const TVkImage* p_tex, float p_x, float p_y, float p_w, float p_h, float p_u0, float p_v0, float p_u1, float p_v1,
                                const glm::vec4& p_color )
    {
        if ( p_w <= 0.0f || p_h <= 0.0f ) return;
        pushQuad( p_tex, p_x, p_y, p_x + p_w, p_y, p_x + p_w, p_y + p_h, p_x, p_y + p_h, p_u0, p_v0, p_u1, p_v1, p_color );
    }

    void TCanvas::rect( float p_x, float p_y, float p_w, float p_h, const glm::vec4& p_color )
    {
        pushAxisQuad( m_white, p_x, p_y, p_w, p_h, 0.0f, 0.0f, 1.0f, 1.0f, p_color );
    }

    void TCanvas::image( const TVkImage* p_tex, float p_x, float p_y, float p_w, float p_h, const glm::vec4& p_tint, const glm::vec2& p_uvMin,
                         const glm::vec2& p_uvMax )
    {
        pushAxisQuad( p_tex, p_x, p_y, p_w, p_h, p_uvMin.x, p_uvMin.y, p_uvMax.x, p_uvMax.y, p_tint );
    }

    void TCanvas::imageRotated( const TVkImage* p_tex, float p_cx, float p_cy, float p_w, float p_h, float p_radians, const glm::vec4& p_tint,
                                const glm::vec2& p_uvMin, const glm::vec2& p_uvMax )
    {
        if ( !m_recording || p_tex == nullptr || p_w <= 0.0f || p_h <= 0.0f ) return;

        const float hx = p_w * 0.5f;
        const float hy = p_h * 0.5f;
        const float c  = std::cos( p_radians );
        const float s  = std::sin( p_radians );

        auto rot = [ & ]( float p_lx, float p_ly ) -> glm::vec2 { return { p_cx + p_lx * c - p_ly * s, p_cy + p_lx * s + p_ly * c }; };

        const glm::vec2 p0 = rot( -hx, -hy );
        const glm::vec2 p1 = rot( hx, -hy );
        const glm::vec2 p2 = rot( hx, hy );
        const glm::vec2 p3 = rot( -hx, hy );

        pushQuad( p_tex, p0.x, p0.y, p1.x, p1.y, p2.x, p2.y, p3.x, p3.y, p_uvMin.x, p_uvMin.y, p_uvMax.x, p_uvMax.y, p_tint );
    }

    void TCanvas::nineSlice( const TVkImage* p_tex, float p_x, float p_y, float p_w, float p_h, const TCanvasMargins& p_margins, const glm::vec4& p_tint,
                             float p_borderScale )
    {
        if ( p_tex == nullptr || p_w <= 0.0f || p_h <= 0.0f ) return;

        const float tl = std::max( 0.0f, p_margins.m_left );
        const float tt = std::max( 0.0f, p_margins.m_top );
        const float tr = std::max( 0.0f, p_margins.m_right );
        const float tb = std::max( 0.0f, p_margins.m_bottom );

        float ml = tl * p_borderScale;
        float mt = tt * p_borderScale;
        float mr = tr * p_borderScale;
        float mb = tb * p_borderScale;

        if ( ml + mr > p_w )
        {
            const float s = p_w / ( ml + mr );
            ml *= s;
            mr *= s;
        }
        if ( mt + mb > p_h )
        {
            const float s = p_h / ( mt + mb );
            mt *= s;
            mb *= s;
        }

        const float texW = static_cast<float>( p_tex->width() );
        const float texH = static_cast<float>( p_tex->height() );
        if ( texW <= 0.0f || texH <= 0.0f ) return;

        const float u0 = 0.0f;
        const float u1 = tl / texW;
        const float u2 = 1.0f - tr / texW;
        const float u3 = 1.0f;
        const float v0 = 0.0f;
        const float v1 = tt / texH;
        const float v2 = 1.0f - tb / texH;
        const float v3 = 1.0f;

        const float x0 = p_x;
        const float x1 = p_x + ml;
        const float x2 = p_x + p_w - mr;
        const float x3 = p_x + p_w;
        const float y0 = p_y;
        const float y1 = p_y + mt;
        const float y2 = p_y + p_h - mb;
        const float y3 = p_y + p_h;

        pushAxisQuad( p_tex, x0, y0, ml, mt, u0, v0, u1, v1, p_tint );
        pushAxisQuad( p_tex, x2, y0, mr, mt, u2, v0, u3, v1, p_tint );
        pushAxisQuad( p_tex, x0, y2, ml, mb, u0, v2, u1, v3, p_tint );
        pushAxisQuad( p_tex, x2, y2, mr, mb, u2, v2, u3, v3, p_tint );
        pushAxisQuad( p_tex, x1, y0, x2 - x1, mt, u1, v0, u2, v1, p_tint );
        pushAxisQuad( p_tex, x1, y2, x2 - x1, mb, u1, v2, u2, v3, p_tint );
        pushAxisQuad( p_tex, x0, y1, ml, y2 - y1, u0, v1, u1, v2, p_tint );
        pushAxisQuad( p_tex, x2, y1, mr, y2 - y1, u2, v1, u3, v2, p_tint );
        pushAxisQuad( p_tex, x1, y1, x2 - x1, y2 - y1, u1, v1, u2, v2, p_tint );
    }

    void TCanvas::text( const TFont& p_font, std::string_view p_text, float p_x, float p_y, float p_pxSize, const glm::vec4& p_color )
    {
        if ( !m_recording || p_text.empty() || p_pxSize <= 0.0f ) return;

        const float scale    = p_pxSize / p_font.bakedSize();
        float       penX     = p_x;
        const float baseline = p_y + p_font.ascent() * scale;

        for ( size_t pos = 0; pos < p_text.size(); )
        {
            const char32_t cp = decodeUtf8( p_text, pos );
            if ( cp < 32 ) continue;

            const TFont::Glyph* g = p_font.glyph( cp );
            if ( g == nullptr )
            {
                penX += p_font.fallbackAdvance() * scale;
                continue;
            }

            const float x0 = penX + g->m_x0 * scale;
            const float y0 = baseline + g->m_y0 * scale;
            const float x1 = penX + g->m_x1 * scale;
            const float y1 = baseline + g->m_y1 * scale;

            pushAxisQuad( &p_font.atlas(), x0, y0, x1 - x0, y1 - y0, g->m_u0, g->m_v0, g->m_u1, g->m_v1, p_color );
            penX += g->m_advance * scale;
        }
    }
}  // namespace Tomos
