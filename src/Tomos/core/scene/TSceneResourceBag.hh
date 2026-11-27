#pragma once

#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "Tomos/gpu/vulkan/TVkImage.hh"
#include "Tomos/systems/asset/TAssetHandles.hh"
#include "Tomos/systems/audio/TAudioClip.hh"
#include "Tomos/systems/texture/TAnimatedTexture.hh"

namespace Tomos
{
    class TVkGpu;

    // Owns per-scene textures/audio. See TAssetHandles.hh.
    class TSceneResourceBag
    {
    public:
        [[nodiscard]] TResourceGeneration generation() const { return m_generation; }

        // Live animated-texture instances (shared + unique). Used by --verify.
        [[nodiscard]] size_t animatedTextureCount() const { return m_animatedTextures.size(); }

        TAudioClip*        addClip( std::unique_ptr<TAudioClip> p_clip );
        TAudioClip*        getOrCreateClip( const std::string& p_path, const std::string& p_name = {} );
        TAudioClip*        findClipByPath( const std::string& p_path ) const;
        const std::string* findClipPath( const TAudioClip* p_clip ) const;

        TVkImage*          addImage( const std::string& p_path, std::unique_ptr<TVkImage> p_image );
        TVkImage*          findImage( const std::string& p_path ) const;
        const std::string* findImagePath( const TVkImage* p_image ) const;

        // Fill empty anim-texture ref path from a bag-owned image (scene save).
        void fillAnimRefFromImage( TBagAnimatedTextureRef& p_ref, const TVkImage* p_image ) const;

        // Path-deduped. On failure: missingTexture() if required, else nullptr.
        TVkImage* loadImage( TVkGpu& p_gpu, const std::string& p_path, TTexAddr p_addr = TTexAddr::Clamp, bool p_required = true,
                             TTexFilter p_filter = TTexFilter::Linear );

        // New animated instance each call (independent playback). nullptr on failure.
        TAnimatedTexture* createAnimatedTexture( TVkGpu& p_gpu, const std::string& p_path, const TBagAnimatedTextureRef& p_opts = {} );

        TAnimatedTexture*       findAnimatedTexture( const TVkImage* p_image );
        const TAnimatedTexture* findAnimatedTexture( const TVkImage* p_image ) const;

        void markTextureUsed( const TVkImage* p_image )
        {
            if ( !m_animatedByImage.empty() ) markAnimated( p_image );
        }

        void tickAnimatedTextures( TVkGpu& p_gpu, float p_dt );

        // Static -> loadImage (path-deduped). Animated + p_shared -> one instance per path
        // (opts at create only; cache hits do not applyOpts). Animated + !p_shared -> unique.
        // On failure returns gpu.missingTexture() (not retained - do not releaseTexture it).
        TVkImage* resolveTexture( TVkGpu& p_gpu, const std::string& p_path, const TBagAnimatedTextureRef& p_opts = {}, bool p_shared = true );

        // Replace p_image with resolve(ref): same-path early-out (applyOpts only - inspector
        // edits that assignment), otherwise acquire new and releaseTexture the previous borrow.
        void bindTexture( TVkGpu& p_gpu, const TVkImage*& p_image, const TBagAnimatedTextureRef& p_ref, bool p_shared = true );

        // Drop one shared borrow, or destroy a unique animated texture. Static no-op.
        void releaseTexture( TVkGpu& p_gpu, const TVkImage* p_image );

        // Retires GPU images when p_gpu is set (retire also forgets sprite texture sets).
        // Throws if GPU resources remain and p_gpu is null.
        void clear( TVkGpu* p_gpu = nullptr );

    private:
        struct TSharedAnimSlot
        {
            TAnimatedTexture* m_anim = nullptr;
            uint32_t          m_refs = 0;
        };

        void bumpGeneration() { ++m_generation; }
        void markAnimated( const TVkImage* p_image );
        void destroyAnimatedTexture( TVkGpu* p_gpu, TAnimatedTexture* p_anim );

        TResourceGeneration                                m_generation = 1;
        uint32_t                                           m_useEpoch   = 1;
        std::vector<std::unique_ptr<TAudioClip>>           m_clips;
        std::unordered_map<std::string, TAudioClip*>       m_clipsByPath;
        std::vector<std::unique_ptr<TVkImage>>             m_images;
        std::unordered_map<std::string, TVkImage*>         m_imagesByPath;
        std::unordered_map<const TVkImage*, std::string>   m_imagePaths;
        std::unordered_map<const TAudioClip*, std::string> m_clipPaths;
        std::unordered_set<std::string>                    m_failedImagePaths;

        std::vector<std::unique_ptr<TAnimatedTexture>>         m_animatedTextures;
        std::unordered_map<const TVkImage*, TAnimatedTexture*> m_animatedByImage;
        std::unordered_map<const TVkImage*, std::string>       m_animatedPaths;
        std::unordered_set<std::string>                        m_failedAnimatedPaths;
        std::unordered_map<std::string, TSharedAnimSlot>       m_sharedAnimated;
    };
}  // namespace Tomos
