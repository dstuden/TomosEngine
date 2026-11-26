#pragma once

#include <cstddef>
#include <string_view>

namespace Tomos
{
    inline constexpr char32_t g_kReplacementChar = U'\uFFFD';

    [[nodiscard]] constexpr char32_t decodeUtf8( std::string_view p_text, size_t& p_pos )
    {
        const auto byteAt = [ p_text ]( size_t p_i ) { return static_cast<unsigned char>( p_text[ p_i ] ); };

        const unsigned char lead = byteAt( p_pos );
        if ( lead < 0x80 )
        {
            ++p_pos;
            return lead;
        }

        size_t   length   = 0;
        char32_t cp       = 0;
        char32_t smallest = 0;
        if ( ( lead & 0xE0 ) == 0xC0 )
        {
            length   = 2;
            cp       = lead & 0x1Fu;
            smallest = 0x80;
        }
        else if ( ( lead & 0xF0 ) == 0xE0 )
        {
            length   = 3;
            cp       = lead & 0x0Fu;
            smallest = 0x800;
        }
        else if ( ( lead & 0xF8 ) == 0xF0 )
        {
            length   = 4;
            cp       = lead & 0x07u;
            smallest = 0x10000;
        }

        const auto invalid = [ &p_pos ]
        {
            ++p_pos;
            return g_kReplacementChar;
        };
        if ( length == 0 || p_pos + length > p_text.size() ) return invalid();

        for ( size_t i = 1; i < length; ++i )
        {
            const unsigned char next = byteAt( p_pos + i );
            if ( ( next & 0xC0 ) != 0x80 ) return invalid();
            cp = ( cp << 6 ) | ( next & 0x3Fu );
        }
        if ( cp < smallest || cp > 0x10FFFF || ( cp >= 0xD800 && cp <= 0xDFFF ) ) return invalid();

        p_pos += length;
        return cp;
    }
}  // namespace Tomos
