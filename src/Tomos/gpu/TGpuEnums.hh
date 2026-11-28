#pragma once

#include <cstdint>

namespace Tomos
{
    enum class TPresentPolicy
    {
        Fifo,
        Mailbox,
        Immediate,
    };

    enum class TBufUsage : uint32_t
    {
        None     = 0,
        CopySrc  = 1 << 0,
        CopyDst  = 1 << 1,
        Vertex   = 1 << 2,
        Index    = 1 << 3,
        Uniform  = 1 << 4,
        Storage  = 1 << 5,
        Indirect = 1 << 6,
        // Host-visible upload scratch - persistently mapped for the staging ring.
        Staging  = 1 << 7,
        // Opt-in host-visible + persistently mapped (CPU memcpy Storage SSBOs).
        // Plain Storage is device-local; combine with HostVisible when CPU writes.
        HostVisible = 1 << 8,
    };

    inline constexpr TBufUsage operator|( TBufUsage p_a, TBufUsage p_b )
    {
        return static_cast<TBufUsage>( static_cast<uint32_t>( p_a ) | static_cast<uint32_t>( p_b ) );
    }

    inline constexpr bool operator&( TBufUsage p_a, TBufUsage p_b )
    {
        return ( static_cast<uint32_t>( p_a ) & static_cast<uint32_t>( p_b ) ) != 0;
    }

    enum class TImgUsage : uint32_t
    {
        None            = 0,
        CopySrc         = 1 << 0,
        CopyDst         = 1 << 1,
        Sampled         = 1 << 2,
        ColorAttachment = 1 << 3,
        DepthAttachment = 1 << 4,
        Storage         = 1 << 5,
    };

    inline constexpr TImgUsage operator|( TImgUsage p_a, TImgUsage p_b )
    {
        return static_cast<TImgUsage>( static_cast<uint32_t>( p_a ) | static_cast<uint32_t>( p_b ) );
    }

    inline constexpr bool operator&( TImgUsage p_a, TImgUsage p_b )
    {
        return ( static_cast<uint32_t>( p_a ) & static_cast<uint32_t>( p_b ) ) != 0;
    }

    enum class TImgFormat
    {
        RGBA8Unorm,
        RGBA8Srgb,
        RGBA16Float,
        RG8Unorm,
        R8Unorm,
        R32Float,
        B8G8R8A8Unorm,
        B8G8R8A8Srgb,
        D32Float,
        D24UnormS8Uint,
        B10G11R11UFloat,
    };

    // Host-side texel size for staging uploads (packed formats use their store size).
    [[nodiscard]] inline constexpr uint32_t bytesPerPixel( TImgFormat p_format )
    {
        switch ( p_format )
        {
            case TImgFormat::R8Unorm:
                return 1;
            case TImgFormat::RG8Unorm:
                return 2;
            case TImgFormat::RGBA8Unorm:
            case TImgFormat::RGBA8Srgb:
            case TImgFormat::B8G8R8A8Unorm:
            case TImgFormat::B8G8R8A8Srgb:
            case TImgFormat::R32Float:
            case TImgFormat::D32Float:
            case TImgFormat::B10G11R11UFloat:
                return 4;
            case TImgFormat::D24UnormS8Uint:
                return 4;
            case TImgFormat::RGBA16Float:
                return 8;
        }
        return 4;
    }

    enum class TTexFilter
    {
        Nearest,
        Linear,
    };

    enum class TTexAddr
    {
        Clamp,
        Repeat,
        Mirror,
    };

    enum class TMatAlpha
    {
        Opaque,
        Mask,
        Blend,
    };
}  // namespace Tomos
