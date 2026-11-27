#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "Tomos/gpu/vulkan/TVkImage.hh"
#include "Tomos/systems/asset/TAssetHandles.hh"
#include "Tomos/systems/texture/TAnimatedTextureDecoder.hh"

namespace Tomos
{
    class TVkGpu;

    // Playback instance: owns a stable TVkImage (mipLevels=1). Re-uploads are
    // fence-gated so in-flight FIF frames can keep sampling the previous contents.
    class TAnimatedTexture
    {
    public:
        TAnimatedTexture();
        ~TAnimatedTexture();

        TAnimatedTexture( const TAnimatedTexture& )            = delete;
        TAnimatedTexture& operator=( const TAnimatedTexture& ) = delete;

        // Create GPU image + decoder/cache. Returns false on failure (image invalid).
        [[nodiscard]] bool create( TVkGpu& p_gpu, const std::string& p_path, const TBagAnimatedTextureRef& p_opts );

        // Retire the current GPU image (same C++ object may be recreated later).
        void retireImage( TVkGpu& p_gpu );

        // Advance playback clock; returns true when a GPU re-upload is needed.
        [[nodiscard]] bool advance( float p_dt );
        // Upload current frame if dirty (no-op otherwise). Caller should batch.
        // Defers while prior FIF frames may still sample this image.
        void uploadIfDirty( TVkGpu& p_gpu );

        [[nodiscard]] TVkImage*       image() { return m_image.valid() ? &m_image : nullptr; }
        [[nodiscard]] const TVkImage* image() const { return m_image.valid() ? &m_image : nullptr; }
        [[nodiscard]] bool            valid() const { return m_image.valid(); }
        [[nodiscard]] const std::string& path() const { return m_path; }

        bool  m_looping = true;
        bool  m_playing = true;
        float m_speed   = 1.0f;

        uint32_t m_usedEpoch = 0;

        void applyOpts( const TBagAnimatedTextureRef& p_opts )
        {
            m_looping = p_opts.m_looping;
            m_playing = p_opts.m_playing;
            m_speed   = p_opts.m_speed;
        }

    private:
        void uploadFrame( TVkGpu& p_gpu, const uint8_t* p_rgba );

        std::string                          m_path;
        TVkImage                             m_image;
        // Earliest gpu.frameNumber() at which updateImage is safe.
        uint64_t                             m_uploadSafeAt = 0;
        std::shared_ptr<TAnimatedFrameCache> m_cache;
        TVideoDecoder                        m_video;
        std::vector<uint8_t>                 m_scratch;

        uint32_t m_frameIndex   = 0;
        float    m_frameTime    = 0.0f;
        float    m_holdDuration = 1.0f / 24.0f;
        bool     m_dirty        = true;
        bool     m_useVideo     = false;
        bool     m_ended        = false;
    };
}  // namespace Tomos
