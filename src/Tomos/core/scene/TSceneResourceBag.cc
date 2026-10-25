#include "Tomos/core/scene/TSceneResourceBag.hh"

#include <stdexcept>

#include "Tomos/gpu/TGpuEnums.hh"
#include "Tomos/gpu/vulkan/TVkGpu.hh"
#include "Tomos/systems/texture/TAnimatedTextureDecoder.hh"
#include "Tomos/util/image/TImageLoad.hh"
#include "Tomos/util/logger/TLogger.hh"

namespace Tomos
{
    TAudioClip* TSceneResourceBag::addClip( std::unique_ptr<TAudioClip> p_clip )
    {
        if ( p_clip == nullptr ) return nullptr;
        TAudioClip* raw    = p_clip.get();
        m_clipPaths[ raw ] = raw->m_path;
        if ( !raw->m_path.empty() ) m_clipsByPath[ raw->m_path ] = raw;
        m_clips.push_back( std::move( p_clip ) );
        return raw;
    }

    TAudioClip* TSceneResourceBag::getOrCreateClip( const std::string& p_path, const std::string& p_name )
    {
        if ( auto* existing = findClipByPath( p_path ) ) return existing;
        return addClip( std::make_unique<TAudioClip>( p_path, p_name.empty() ? p_path : p_name ) );
    }

    TAudioClip* TSceneResourceBag::findClipByPath( const std::string& p_path ) const
    {
        const auto it = m_clipsByPath.find( p_path );
        return it != m_clipsByPath.end() ? it->second : nullptr;
    }

    const std::string* TSceneResourceBag::findClipPath( const TAudioClip* p_clip ) const
    {
        const auto it = m_clipPaths.find( p_clip );
        return it != m_clipPaths.end() ? &it->second : nullptr;
    }

    TVkImage* TSceneResourceBag::addImage( const std::string& p_path, std::unique_ptr<TVkImage> p_image )
    {
        if ( p_image == nullptr ) return nullptr;
        TVkImage* raw            = p_image.get();
        m_imagesByPath[ p_path ] = raw;
        m_imagePaths[ raw ]      = p_path;
        m_failedImagePaths.erase( p_path );
        m_images.push_back( std::move( p_image ) );
        return raw;
    }

    TVkImage* TSceneResourceBag::findImage( const std::string& p_path ) const
    {
        const auto it = m_imagesByPath.find( p_path );
        return it != m_imagesByPath.end() ? it->second : nullptr;
    }

    const std::string* TSceneResourceBag::findImagePath( const TVkImage* p_image ) const
    {
        if ( p_image == nullptr ) return nullptr;
        const auto it = m_imagePaths.find( p_image );
        if ( it != m_imagePaths.end() ) return &it->second;
        const auto ait = m_animatedPaths.find( p_image );
        return ait != m_animatedPaths.end() ? &ait->second : nullptr;
    }

    TVkImage* TSceneResourceBag::loadImage( TVkGpu& p_gpu, const std::string& p_path )
    {
        if ( auto* existing = findImage( p_path ) ) return existing;

        if ( m_failedImagePaths.contains( p_path ) ) return const_cast<TVkImage*>( &p_gpu.missingTexture() );

        TRgbaPixels filePx = loadRgbaFile( p_path );
        if ( !filePx )
        {
            TLOG_WARN() << "[TSceneResourceBag] Failed to load image: " << p_path << " — using missing texture";
            m_failedImagePaths.insert( p_path );
            return const_cast<TVkImage*>( &p_gpu.missingTexture() );
        }

        TVkImageDesc desc{};
        desc.m_width     = static_cast<uint32_t>( filePx.m_width );
        desc.m_height    = static_cast<uint32_t>( filePx.m_height );
        desc.m_mipLevels = TVkImage::calcMipLevels( desc.m_width, desc.m_height );
        desc.m_format    = TImgFormat::RGBA8Unorm;
        desc.m_usage     = TImgUsage::CopySrc | TImgUsage::CopyDst | TImgUsage::Sampled;
        desc.m_sampled   = true;
        desc.m_addr      = TTexAddr::Clamp;

        auto image = std::make_unique<TVkImage>( p_gpu.device(), p_gpu.physDevice(), desc );
        p_gpu.uploadImage( *image, filePx.pixels(), desc.m_width, desc.m_height );

        TLOG_INFO() << "[TSceneResourceBag] Loaded image " << p_path << " (" << filePx.m_width << "x" << filePx.m_height << ")";
        return addImage( p_path, std::move( image ) );
    }

    TAnimatedTexture* TSceneResourceBag::createAnimatedTexture( TVkGpu& p_gpu, const std::string& p_path, const TBagAnimatedTextureRef& p_opts )
    {
        if ( m_failedAnimatedPaths.contains( p_path ) ) return nullptr;

        auto anim = std::make_unique<TAnimatedTexture>();
        if ( !anim->create( p_gpu, p_path, p_opts ) )
        {
            TLOG_WARN() << "[TSceneResourceBag] Failed to create animated texture: " << p_path;
            m_failedAnimatedPaths.insert( p_path );
            return nullptr;
        }

        TAnimatedTexture* raw = anim.get();
        TVkImage*         img = raw->image();
        if ( img == nullptr ) return nullptr;

        m_animatedByImage[ img ] = raw;
        m_animatedPaths[ img ]   = p_path;
        m_animatedTextures.push_back( std::move( anim ) );
        return raw;
    }

    TAnimatedTexture* TSceneResourceBag::findAnimatedTexture( const TVkImage* p_image )
    {
        if ( p_image == nullptr ) return nullptr;
        const auto it = m_animatedByImage.find( p_image );
        return it != m_animatedByImage.end() ? it->second : nullptr;
    }

    const TAnimatedTexture* TSceneResourceBag::findAnimatedTexture( const TVkImage* p_image ) const
    {
        if ( p_image == nullptr ) return nullptr;
        const auto it = m_animatedByImage.find( p_image );
        return it != m_animatedByImage.end() ? it->second : nullptr;
    }

    void TSceneResourceBag::tickAnimatedTextures( TVkGpu& p_gpu, float p_dt, const std::unordered_set<const TVkImage*>& p_inUse )
    {
        if ( p_inUse.empty() ) return;

        // Advance clocks first; only open a transfer batch when something is dirty.
        std::vector<TAnimatedTexture*> dirty;
        dirty.reserve( p_inUse.size() );
        for ( const TVkImage* img : p_inUse )
        {
            TAnimatedTexture* anim = findAnimatedTexture( img );
            if ( anim != nullptr && anim->advance( p_dt ) ) dirty.push_back( anim );
        }
        if ( dirty.empty() ) return;

        p_gpu.beginUploadBatch();
        for ( TAnimatedTexture* anim : dirty ) anim->uploadIfDirty( p_gpu );
        p_gpu.endUploadBatch();
    }

    void TSceneResourceBag::destroyAnimatedTexture( TVkGpu* p_gpu, TAnimatedTexture* p_anim )
    {
        if ( p_anim == nullptr ) return;

        if ( TVkImage* img = p_anim->image() )
        {
            m_animatedByImage.erase( img );
            m_animatedPaths.erase( img );
            if ( p_gpu != nullptr ) p_anim->retireImage( *p_gpu );
        }

        for ( auto it = m_animatedTextures.begin(); it != m_animatedTextures.end(); ++it )
        {
            if ( it->get() != p_anim ) continue;
            m_animatedTextures.erase( it );
            break;
        }
    }

    void TSceneResourceBag::releaseTexture( TVkGpu& p_gpu, const TVkImage* p_image )
    {
        TAnimatedTexture* anim = findAnimatedTexture( p_image );
        if ( anim == nullptr ) return;

        if ( const auto it = m_sharedAnimated.find( anim->path() ); it != m_sharedAnimated.end() && it->second.m_anim == anim )
        {
            if ( --it->second.m_refs > 0 ) return;
            m_sharedAnimated.erase( it );
        }

        destroyAnimatedTexture( &p_gpu, anim );
    }

    TVkImage* TSceneResourceBag::resolveTexture( TVkGpu& p_gpu, const std::string& p_path, const TBagAnimatedTextureRef& p_opts, bool p_shared )
    {
        if ( p_path.empty() ) return nullptr;

        if ( !isAnimatedTexturePath( p_path ) ) return loadImage( p_gpu, p_path );

        TBagAnimatedTextureRef opts = p_opts;
        if ( opts.m_path.empty() ) opts.m_path = p_path;

        if ( p_shared )
        {
            if ( const auto it = m_sharedAnimated.find( p_path ); it != m_sharedAnimated.end() )
            {
                TAnimatedTexture* anim = it->second.m_anim;
                TVkImage*         img  = anim != nullptr ? anim->image() : nullptr;
                if ( img == nullptr ) return const_cast<TVkImage*>( &p_gpu.missingTexture() );
                ++it->second.m_refs;
                // Shared instances share one playback clock — opts apply only at create
                // and on same-path bindTexture early-out (inspector edits).
                return img;
            }

            TAnimatedTexture* anim = createAnimatedTexture( p_gpu, p_path, opts );
            TVkImage*         img  = anim != nullptr ? anim->image() : nullptr;
            if ( img == nullptr ) return const_cast<TVkImage*>( &p_gpu.missingTexture() );

            m_sharedAnimated.emplace( p_path, TSharedAnimSlot{ anim, 1 } );
            return img;
        }

        if ( auto* anim = createAnimatedTexture( p_gpu, p_path, opts ) )
        {
            if ( TVkImage* img = anim->image() ) return img;
        }
        return const_cast<TVkImage*>( &p_gpu.missingTexture() );
    }

    void TSceneResourceBag::bindTexture( TVkGpu& p_gpu, const TVkImage*& p_image, const TBagAnimatedTextureRef& p_ref, bool p_shared )
    {
        if ( p_ref.empty() )
        {
            if ( p_image != nullptr )
            {
                releaseTexture( p_gpu, p_image );
                p_image = nullptr;
            }
            return;
        }

        if ( p_image != nullptr )
        {
            if ( auto* anim = findAnimatedTexture( p_image ) )
            {
                if ( anim->path() == p_ref.m_path )
                {
                    anim->applyOpts( p_ref );
                    return;
                }
            }
            else if ( const std::string* path = findImagePath( p_image ); path != nullptr && *path == p_ref.m_path )
            {
                return;
            }
        }

        const TVkImage* old = p_image;
        p_image             = resolveTexture( p_gpu, p_ref.m_path, p_ref, p_shared );
        if ( old != nullptr && old != p_image ) releaseTexture( p_gpu, old );
    }

    void TSceneResourceBag::clear( TVkGpu* p_gpu )
    {
        if ( p_gpu == nullptr )
        {
            bool hasGpu = false;
            for ( const auto& img : m_images )
            {
                if ( img != nullptr && img->valid() )
                {
                    hasGpu = true;
                    break;
                }
            }
            if ( !hasGpu )
            {
                for ( const auto& anim : m_animatedTextures )
                {
                    if ( anim != nullptr && anim->valid() )
                    {
                        hasGpu = true;
                        break;
                    }
                }
            }
            if ( hasGpu )
                throw std::runtime_error( "[TSceneResourceBag] clear() with live GPU images requires a TVkGpu*" );
        }

        if ( !m_clips.empty() || !m_images.empty() || !m_animatedTextures.empty() || !m_failedImagePaths.empty() || !m_failedAnimatedPaths.empty() )
            bumpGeneration();

        if ( p_gpu != nullptr )
        {
            for ( auto& anim : m_animatedTextures )
            {
                if ( anim ) anim->retireImage( *p_gpu );
            }
            for ( auto& img : m_images )
            {
                if ( img == nullptr ) continue;
                if ( img->valid() ) p_gpu->retire( std::move( *img ) );
            }
        }

        m_clips.clear();
        m_clipsByPath.clear();
        m_clipPaths.clear();
        m_images.clear();
        m_imagesByPath.clear();
        m_imagePaths.clear();
        m_failedImagePaths.clear();
        m_animatedTextures.clear();
        m_animatedByImage.clear();
        m_animatedPaths.clear();
        m_failedAnimatedPaths.clear();
        m_sharedAnimated.clear();
    }
}  // namespace Tomos
