#define STB_IMAGE_IMPLEMENTATION
#include "Tomos/util/image/TImageLoad.hh"

#include <stb/stb_image.h>
#include <utility>
#include <vector>

#include "Tomos/gpu/vulkan/TVkGpu.hh"
#include "Tomos/gpu/vulkan/TVkImage.hh"
#include "Tomos/util/path/TPath.hh"

namespace Tomos
{
    namespace
    {
        void bleedIntoTransparent( TRgbaPixels& p_px )
        {
            const int            w    = p_px.m_width;
            const int            h    = p_px.m_height;
            uint8_t*             data = p_px.m_data.data();
            std::vector<int32_t> queue;
            std::vector<uint8_t> filled( static_cast<size_t>( w ) * static_cast<size_t>( h ) );
            for ( int i = 0; i < w * h; ++i )
            {
                if ( data[ i * 4 + 3 ] == 0 ) continue;
                filled[ static_cast<size_t>( i ) ] = 1;
                queue.push_back( i );
            }
            if ( queue.empty() || queue.size() == filled.size() ) return;

            for ( size_t head = 0; head < queue.size(); ++head )
            {
                const int32_t i = queue[ head ];
                const int     x = i % w;
                const int     y = i / w;
                for ( const auto [ dx, dy ] : { std::pair{ 1, 0 }, std::pair{ -1, 0 }, std::pair{ 0, 1 }, std::pair{ 0, -1 } } )
                {
                    const int nx = x + dx;
                    const int ny = y + dy;
                    if ( nx < 0 || ny < 0 || nx >= w || ny >= h ) continue;
                    const int32_t n = ny * w + nx;
                    if ( filled[ static_cast<size_t>( n ) ] != 0 ) continue;
                    filled[ static_cast<size_t>( n ) ] = 1;
                    for ( int c = 0; c < 3; ++c ) data[ n * 4 + c ] = data[ i * 4 + c ];
                    queue.push_back( n );
                }
            }
        }
    }  // namespace

    TRgbaPixels loadRgbaFile( const std::string& p_path )
    {
        const std::string filePath = TPath::resolveString( p_path );
        int               w = 0, h = 0, ch = 0;
        stbi_uc*          raw = stbi_load( filePath.c_str(), &w, &h, &ch, 4 );
        if ( raw == nullptr ) return {};

        TRgbaPixels out;
        out.m_width  = w;
        out.m_height = h;
        out.m_data.assign( raw, raw + static_cast<size_t>( w ) * static_cast<size_t>( h ) * 4u );
        stbi_image_free( raw );
        return out;
    }

    std::unique_ptr<TVkImage> createSampledImageFromFile( TVkGpu& p_gpu, const std::string& p_path, TTexFilter p_filter, TTexAddr p_addr )
    {
        TRgbaPixels px = loadRgbaFile( p_path );
        if ( !px ) return nullptr;
        bleedIntoTransparent( px );

        TVkImageDesc desc{};
        desc.m_width     = static_cast<uint32_t>( px.m_width );
        desc.m_height    = static_cast<uint32_t>( px.m_height );
        desc.m_mipLevels = ( p_filter == TTexFilter::Nearest ) ? 1u : TVkImage::calcMipLevels( desc.m_width, desc.m_height );
        desc.m_format    = TImgFormat::RGBA8Unorm;
        desc.m_usage     = TImgUsage::CopySrc | TImgUsage::CopyDst | TImgUsage::Sampled;
        desc.m_sampled   = true;
        desc.m_filter    = p_filter;
        desc.m_addr      = p_addr;

        auto image = std::make_unique<TVkImage>( p_gpu.device(), p_gpu.physDevice(), desc );
        p_gpu.uploadImage( *image, px.pixels(), desc.m_width, desc.m_height );
        return image;
    }
}  // namespace Tomos
