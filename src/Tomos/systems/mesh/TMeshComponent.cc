#include "Tomos/systems/mesh/TMeshComponent.hh"

#include "Tomos/core/scene/TSceneResourceBag.hh"
#include "Tomos/gpu/vulkan/TVkGpu.hh"
#include "Tomos/systems/asset/TAssetSystem.hh"

namespace Tomos
{
    bool TMeshComponent::rebind( const TAssetSystem& p_assets )
    {
        if ( m_ref.empty() ) return m_mesh != nullptr;

        if ( m_boundGeneration == p_assets.generation() && m_mesh != nullptr ) return true;

        const TVkMesh*     mesh = nullptr;
        const TVkMaterial* mat  = nullptr;
        if ( !p_assets.tryResolve( m_ref, mesh, mat ) )
        {
            m_mesh            = nullptr;
            m_material        = nullptr;
            m_boundGeneration = 0;
            return false;
        }

        // Keep m_ref; only refresh borrowed pointers + generation.
        m_mesh            = mesh;
        m_material        = mat;
        m_boundGeneration = p_assets.generation();
        return true;
    }

    void TMeshComponent::syncSaveRefs( const TAssetSystem& p_assets )
    {
        if ( m_ref.empty() ) ( void ) p_assets.resolveMesh( m_mesh, m_material, m_ref );
    }

    void TMeshComponent::bind( TMeshAssetRef p_ref, const TVkMesh* p_mesh, const TVkMaterial* p_material, TResourceGeneration p_generation )
    {
        m_ref             = std::move( p_ref );
        m_mesh            = p_mesh;
        m_material        = p_material;
        m_boundGeneration = p_generation;
    }

    void TMeshComponent::rebindOverrides( TSceneResourceBag& p_bag, TVkGpu& p_gpu )
    {
        p_bag.bindTexture( p_gpu, m_baseOverrideImage, m_baseTextureOverride );
        p_bag.bindTexture( p_gpu, m_emissionOverrideImage, m_emissionTextureOverride );
    }
}  // namespace Tomos
