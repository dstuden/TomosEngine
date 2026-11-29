#pragma once

#include <glm/glm.hpp>
#include <memory>
#include <string_view>

#include "Tomos/gpu/vulkan/TVkMesh.hh"

namespace Tomos
{
    class TAssetSystem;
    class TVkGpu;
    struct TGpuAsset;
    struct TVkMaterialDesc;

    namespace TMeshPrimitives
    {
        [[nodiscard]] std::unique_ptr<TVkMesh> makeBox( TVkGpu& p_gpu );
        [[nodiscard]] std::unique_ptr<TVkMesh> makePlane( TVkGpu& p_gpu );
        [[nodiscard]] std::unique_ptr<TVkMesh> makeUVSphere( TVkGpu& p_gpu, int p_segments = 24, int p_rings = 16 );

        // makeBox with one material, registered as asset p_name (mesh 0, material 0) so mesh
        // components using it save and load by name. Returns the existing asset if p_name is
        // taken, null if registration fails. A null base texture becomes the default texture.
        [[nodiscard]] TGpuAsset* boxAsset( TVkGpu& p_gpu, TAssetSystem& p_assets, std::string_view p_name, const TVkMaterialDesc& p_material );
        [[nodiscard]] TGpuAsset* sphereAsset( TVkGpu& p_gpu, TAssetSystem& p_assets, std::string_view p_name, const TVkMaterialDesc& p_material );
    }  // namespace TMeshPrimitives
}  // namespace Tomos
