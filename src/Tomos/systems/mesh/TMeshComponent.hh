#pragma once

#include <glm/glm.hpp>
#include <memory>
#include <vector>

#include "Tomos/core/scene/TSceneNode.hh"
#include "Tomos/systems/TComponent.hh"
#include "Tomos/systems/asset/TAssetHandles.hh"

namespace Tomos
{
    struct TVkMesh;
    class TVkMaterial;
    class TVkImage;
    class TVkGpu;
    class TAssetSystem;
    class TSceneResourceBag;

    // Borrowed mesh/material from TAssetSystem (see TAssetHandles.hh).
    class TMeshComponent : public TComponent
    {
    public:
        TMeshComponent( const TVkMesh* p_mesh, const TVkMaterial* p_material, bool p_castShadow = true ) :
            m_mesh( p_mesh ), m_material( p_material ), m_castShadow( p_castShadow )
        {
        }

        TMeshComponent( TMeshAssetRef p_ref, const TVkMesh* p_mesh, const TVkMaterial* p_material, TResourceGeneration p_generation,
                        bool p_castShadow = true ) :
            m_ref( std::move( p_ref ) ), m_boundGeneration( p_generation ), m_mesh( p_mesh ), m_material( p_material ), m_castShadow( p_castShadow )
        {
        }

        TMeshAssetRef       m_ref{};
        TResourceGeneration m_boundGeneration = 0;

        const TVkMesh*     m_mesh       = nullptr;
        const TVkMaterial* m_material   = nullptr;
        bool               m_castShadow = true;

        // Optional scene-bag texture overrides (GIF / WebP / video / static).
        TBagAnimatedTextureRef m_baseTextureOverride{};
        TBagAnimatedTextureRef m_emissionTextureOverride{};
        const TVkImage*         m_baseOverrideImage     = nullptr;
        const TVkImage*         m_emissionOverrideImage = nullptr;

        bool rebind( const TAssetSystem& p_assets );

        // Set asset ref + borrowed pointers + generation together (inspector / browser / load).
        void bind( TMeshAssetRef p_ref, const TVkMesh* p_mesh, const TVkMaterial* p_material, TResourceGeneration p_generation );

        // Resolve override paths from the scene resource bag.
        void rebindOverrides( TSceneResourceBag& p_bag, TVkGpu& p_gpu );
    };

    struct TSkinJoint
    {
        TSceneNode* m_node = nullptr;
        TNodeHandle m_handle{};
        glm::mat4   m_inverseBindMtx;

        void bind( TSceneNode* p_node )
        {
            m_node   = p_node;
            m_handle = p_node != nullptr ? p_node->handle() : TNodeHandle{};
        }

        // Strict: require store + live handle whose getNode matches the cached pointer.
        // Never returns a raw m_node when the handle/store check cannot be performed.
        [[nodiscard]] TSceneNode* liveNode( const TLevelStore* p_store ) const
        {
            if ( p_store == nullptr || !m_handle.valid() || m_node == nullptr ) return nullptr;
            return p_store->getNode( m_handle ) == m_node ? m_node : nullptr;
        }

        // Refresh m_node from the handle (source of truth after pool reuse / destroy).
        TSceneNode* resolve( TLevelStore* p_store )
        {
            if ( p_store == nullptr || !m_handle.valid() )
            {
                m_node = nullptr;
                return nullptr;
            }
            m_node = p_store->getNode( m_handle );
            return m_node;
        }
    };

    // Bone matrices → TFrameState::m_bones via TMeshSystem::lateUpdate().
    class TSkinnedMeshComponent : public TMeshComponent
    {
    public:
        TSkinnedMeshComponent( const TVkMesh* p_mesh, const TVkMaterial* p_material, std::vector<TSkinJoint> p_joints ) :
            TMeshComponent( p_mesh, p_material, true ), m_joints( std::move( p_joints ) )
        {
            m_boneMatrices.resize( m_joints.size(), glm::mat4( 1.0f ) );
        }

        TSkinnedMeshComponent( TMeshAssetRef p_ref, const TVkMesh* p_mesh, const TVkMaterial* p_material, TResourceGeneration p_generation,
                               std::vector<TSkinJoint> p_joints ) :
            TMeshComponent( std::move( p_ref ), p_mesh, p_material, p_generation, true ), m_joints( std::move( p_joints ) )
        {
            m_boneMatrices.resize( m_joints.size(), glm::mat4( 1.0f ) );
        }

        std::vector<TSkinJoint> m_joints;
        std::vector<glm::mat4>  m_boneMatrices;

        // World-space cull sphere (mesh-node origin, radius covering joints).
        // Written while resolving bones / from populate; < 0 ⇒ not yet computed.
        mutable glm::vec3 m_cullCenter{ 0.0f };
        mutable float     m_cullRadius = -1.0f;
    };
}  // namespace Tomos
