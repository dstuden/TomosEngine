#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>

#include "Tomos/gpu/vulkan/TVkImage.hh"

namespace Tomos
{
    class TVkGpu;

    // Baked TTF atlas for canvas text drawing (ASCII printable).
    class TFont
    {
    public:
        struct Glyph
        {
            float m_advance{};
            float m_x0{}, m_y0{}, m_x1{}, m_y1{};  // relative to baseline
            float m_u0{}, m_v0{}, m_u1{}, m_v1{};
        };

        [[nodiscard]] static std::unique_ptr<TFont> load( TVkGpu& p_gpu, const std::string& p_path, float p_pixelHeight );

        [[nodiscard]] const TVkImage& atlas() const { return m_atlas; }
        [[nodiscard]] float           bakedSize() const { return m_bakedSize; }
        [[nodiscard]] float           ascent() const { return m_ascent; }
        [[nodiscard]] float           fallbackAdvance() const { return m_fallbackAdvance; }
        [[nodiscard]] const Glyph*    glyph( int p_codepoint ) const;

        [[nodiscard]] float measure( std::string_view p_text, float p_pxSize ) const;

        ~TFont();
        TFont( const TFont& )            = delete;
        TFont& operator=( const TFont& ) = delete;

    private:
        explicit TFont( TVkGpu& p_gpu ) : m_gpu( &p_gpu ) {}

        TVkGpu*               m_gpu = nullptr;
        TVkImage              m_atlas;
        float                 m_bakedSize       = 32.0f;
        float                 m_ascent          = 0.0f;
        float                 m_fallbackAdvance = 8.0f;
        std::array<Glyph, 96> m_glyphs{};  // codepoints 32..127
    };
}  // namespace Tomos
