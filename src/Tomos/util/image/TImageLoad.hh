#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "Tomos/gpu/TGpuEnums.hh"

namespace Tomos
{
    class TVkGpu;
    class TVkImage;

    // Empty m_data = load failed.
    struct TRgbaPixels
    {
        std::vector<uint8_t> m_data;
        int                  m_width  = 0;
        int                  m_height = 0;

        [[nodiscard]] explicit    operator bool() const { return !m_data.empty(); }
        [[nodiscard]] const void* pixels() const { return m_data.data(); }
    };

    [[nodiscard]] TRgbaPixels loadRgbaFile( const std::string& p_path );

    // Owns a new sampled image (caller lifetime). nullptr if the file cannot be loaded.
    [[nodiscard]] std::unique_ptr<TVkImage> createSampledImageFromFile( TVkGpu& p_gpu, const std::string& p_path, TTexFilter p_filter = TTexFilter::Linear,
                                                                        TTexAddr p_addr = TTexAddr::Clamp );
}  // namespace Tomos
