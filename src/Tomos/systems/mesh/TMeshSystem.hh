#pragma once

#include <memory>
#include <tuple>
#include <unordered_map>
#include <vector>

#include "Tomos/systems/TSystem.hh"
#include "Tomos/systems/asset/TAssetHandles.hh"
#include "Tomos/systems/mesh/TMeshComponent.hh"

namespace Tomos
{
    class TAssetSystem;
    class TScene;
    class TVkGpu;
    class TVkMaterial;
    class TVkImage;

    // Blend batches opaque/mask; blend materials stay one instance per draw.
    class TMeshSystem : public TTypedSystem<TMeshComponent>
    {
    public:
        TMeshSystem() = default;
        ~TMeshSystem() override;

        void bind( const TSystemContext& p_ctx ) override
        {
            m_scene  = p_ctx.m_scene;
            m_gpu    = p_ctx.m_gpu;
            m_assets = p_ctx.m_assets;
        }

        void componentCreated( TSceneNode& p_node, TComponent& p_component ) override;
        void componentDestroyed( TSceneNode& p_node, TComponent& p_component ) override;

        void lateUpdate( float p_dt ) override;

        void populate( TFrameState& p_state, const TPopulateCtx& p_ctx ) override;

        [[nodiscard]] TSystemPhaseMask pausedPhases() const override { return phaseMask( TSystemPhase::Late ); }

        // Override-material cache size (descriptor sets). Used by --verify.
        [[nodiscard]] size_t overrideMaterialCount() const { return m_overrideMaterials.size(); }

    private:
        [[nodiscard]] const TVkMaterial* materialFor( const TMeshComponent& p_mc );
        void                             syncOverrideCache();
        void                             clearOverrideMaterials();

        TScene*       m_scene  = nullptr;
        TVkGpu*       m_gpu    = nullptr;
        TAssetSystem* m_assets = nullptr;

        std::unordered_map<TMeshComponent*, TSceneNode*> m_meshes;
        std::vector<TSkinnedMeshComponent*>              m_skinned;

        using TOverrideKey = std::tuple<const TVkMaterial*, const TVkImage*, const TVkImage*>;
        struct TOverrideKeyHash
        {
            size_t operator()( const TOverrideKey& p_k ) const noexcept
            {
                const auto h0 = std::hash<const void*>{}( std::get<0>( p_k ) );
                const auto h1 = std::hash<const void*>{}( std::get<1>( p_k ) );
                const auto h2 = std::hash<const void*>{}( std::get<2>( p_k ) );
                return h0 ^ ( h1 << 1 ) ^ ( h2 << 2 );
            }
        };
        std::unordered_map<TOverrideKey, std::unique_ptr<TVkMaterial>, TOverrideKeyHash> m_overrideMaterials;
        TResourceGeneration                                                              m_overrideBagGen   = 0;
        TResourceGeneration                                                              m_overrideAssetGen = 0;
    };
}  // namespace Tomos
