#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

#include "Tomos/gpu/vulkan/TVkImage.hh"

namespace Tomos
{
    class TVkGpu;

    struct TCodepointRange
    {
        char32_t m_first = 0;
        char32_t m_last  = 0;
    };

    inline constexpr std::array<TCodepointRange, 3> g_kLatinDefault{ { { 0x20, 0x7E }, { 0xA0, 0xFF }, { 0x100, 0x17F } } };

    class TFont
    {
    public:
        struct Glyph
        {
            float m_advance{};
            float m_x0{}, m_y0{}, m_x1{}, m_y1{};  // relative to baseline
            float m_u0{}, m_v0{}, m_u1{}, m_v1{};
        };

        [[nodiscard]] static std::unique_ptr<TFont> load( TVkGpu& p_gpu, std::string_view p_path, float p_pixelHeight,
                                                          std::span<const TCodepointRange> p_ranges = g_kLatinDefault );

        [[nodiscard]] const TVkImage& atlas() const { return m_atlas; }
        [[nodiscard]] float           bakedSize() const { return m_bakedSize; }
        [[nodiscard]] float           ascent() const { return m_ascent; }
        [[nodiscard]] float           fallbackAdvance() const { return m_fallbackAdvance; }

        [[nodiscard]] const Glyph* glyph( char32_t p_codepoint ) const
        {
            if ( p_codepoint < m_ascii.size() ) return m_ascii[ p_codepoint ] ? &*m_ascii[ p_codepoint ] : nullptr;
            return extendedGlyph( p_codepoint );
        }

        [[nodiscard]] float measure( std::string_view p_text, float p_pxSize ) const;

        ~TFont();
        TFont( const TFont& )            = delete;
        TFont& operator=( const TFont& ) = delete;

    private:
        explicit TFont( TVkGpu& p_gpu ) : m_gpu( &p_gpu ) {}

        [[nodiscard]] const Glyph* extendedGlyph( char32_t p_codepoint ) const;

        TVkGpu*                                 m_gpu = nullptr;
        TVkImage                                m_atlas;
        float                                   m_bakedSize       = 32.0f;
        float                                   m_ascent          = 0.0f;
        float                                   m_fallbackAdvance = 8.0f;
        std::array<std::optional<Glyph>, 128>   m_ascii{};
        std::vector<std::pair<char32_t, Glyph>> m_extended;
    };
}  // namespace Tomos
