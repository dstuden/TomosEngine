#include "Tomos/systems/asset/TAssetSystem.hh"

#include <unordered_map>

#include "Tomos/core/scene/TSceneNode.hh"
#include "Tomos/gpu/vulkan/TVkGpu.hh"
#include "Tomos/systems/mesh/TMeshComponent.hh"
#include "Tomos/util/memory/TLevelStore.hh"

namespace Tomos
{
    namespace
    {
        void retireMesh( TVkGpu& p_gpu, TVkMesh& p_mesh )
        {
            auto retireBuf = [ & ]( std::unique_ptr<TVkBuffer>& p_buf )
            {
                if ( p_buf == nullptr ) return;
                if ( p_buf->valid() ) p_gpu.retire( std::move( *p_buf ) );
                p_buf.reset();
            };
            retireBuf( p_mesh.m_position );
            retireBuf( p_mesh.m_texCoord );
            retireBuf( p_mesh.m_normal );
            retireBuf( p_mesh.m_tangent );
            retireBuf( p_mesh.m_joints );
            retireBuf( p_mesh.m_weights );
            retireBuf( p_mesh.m_index );
        }

        void retireGpuAsset( TVkGpu& p_gpu, TGpuAsset& p_asset )
        {
            for ( auto& mesh : p_asset.m_meshes )
            {
                if ( mesh ) retireMesh( p_gpu, *mesh );
            }
            for ( auto& mat : p_asset.m_materials )
            {
                if ( mat ) mat->retireInto( p_gpu );
            }
            for ( auto& tex : p_asset.m_textures )
            {
                if ( tex == nullptr ) continue;
                if ( tex->valid() ) p_gpu.retire( std::move( *tex ) );
                tex.reset();
            }
        }
    }  // namespace

    TSceneNode* TGpuAsset::instantiate( TLevelStore& p_store, TSceneNode* p_parent, TResourceGeneration p_generation ) const
    {
        if ( m_nodes.empty() ) return nullptr;

        std::vector<TSceneNode*>                     nodes;
        std::unordered_map<std::string, TSceneNode*> byName;
        nodes.reserve( m_nodes.size() );
        byName.reserve( m_nodes.size() );

        for ( const TCpuNodeData& nd : m_nodes )
        {
            TNodeHandle h = p_store.createNode( nd.m_name );
            TSceneNode* n = p_store.getNode( h );
            n->m_transform.setLocalTRS( nd.m_translation, nd.m_rotation, nd.m_scale );
            nodes.push_back( n );
            if ( !byName.emplace( nd.m_name, n ).second )
                TLOG_WARN() << "[TGpuAsset] Duplicate Assimp node name '" << nd.m_name << "' - skin binds keep the first occurrence\n";
        }

        for ( size_t i = 0; i < m_nodes.size(); ++i )
        {
            const TCpuNodeData& nd = m_nodes[ i ];
            if ( nd.m_parent >= 0 && static_cast<size_t>( nd.m_parent ) < nodes.size() )
                nodes[ static_cast<size_t>( nd.m_parent ) ]->addChild( nodes[ i ] );
        }

        for ( size_t i = 0; i < m_nodes.size(); ++i )
        {
            const TCpuNodeData& nd    = m_nodes[ i ];
            TSceneNode*         tNode = nodes[ i ];
            for ( uint32_t meshIdx : nd.m_meshIndices )
            {
                if ( meshIdx >= m_meshes.size() ) continue;
                const TVkMesh* mesh = m_meshes[ meshIdx ].get();
                if ( mesh == nullptr ) continue;

                const TGpuMeshBinding* binding = ( meshIdx < m_meshBindings.size() ) ? &m_meshBindings[ meshIdx ] : nullptr;
                const uint32_t         matIdx  = binding != nullptr ? binding->m_materialIndex : 0;
                const TVkMaterial*     mat     = ( matIdx < m_materials.size() ) ? m_materials[ matIdx ].get() : nullptr;
                const TMeshAssetRef    meshRef{ m_name, meshIdx, matIdx };
                const bool             skinned = binding != nullptr && binding->m_skinned && mesh->isSkinned();
                if ( skinned )
                {
                    std::vector<TSkinJoint> joints;
                    joints.reserve( binding->m_boneNames.size() );
                    for ( size_t b = 0; b < binding->m_boneNames.size(); ++b )
                    {
                        TSkinJoint j{};
                        if ( b < binding->m_inverseBindMatrices.size() ) j.m_inverseBindMtx = binding->m_inverseBindMatrices[ b ];
                        const auto it = byName.find( binding->m_boneNames[ b ] );
                        if ( it != byName.end() )
                            j.bind( it->second );
                        else
                            TLOG_WARN() << "[TGpuAsset] Bone node not found: " << binding->m_boneNames[ b ] << "\n";
                        joints.push_back( std::move( j ) );
                    }
                    tNode->emplaceComponent<TSkinnedMeshComponent>( meshRef, mesh, mat, p_generation, std::move( joints ) );
                }
                else
                {
                    tNode->emplaceComponent<TMeshComponent>( meshRef, mesh, mat, p_generation );
                }
            }
        }

        TSceneNode* root = nodes.front();
        if ( p_parent != nullptr ) p_parent->addChild( root );

        return root;
    }

    TGpuAsset* TAssetSystem::registerAsset( std::unique_ptr<TGpuAsset>& p_asset, TVkGpu* p_gpu, bool p_replace )
    {
        if ( p_asset == nullptr ) return nullptr;

        if ( p_asset->m_id.empty() )
        {
            if ( !p_asset->m_sourcePath.empty() )
                p_asset->m_id = makeStableId( p_asset->m_sourcePath );
            else
                p_asset->m_id = p_asset->m_name;
        }

        if ( !p_asset->m_sourcePath.empty() )
        {
            const std::string normalized = makeStableId( p_asset->m_sourcePath );
            if ( !normalized.empty() ) p_asset->m_sourcePath = normalized;
        }

        const std::string name = p_asset->m_name;
        if ( name.empty() ) throw std::runtime_error( "[TAssetSystem] Cannot register asset with empty name" );

        if ( m_assets.contains( name ) )
        {
            if ( !p_replace )
            {
                TLOG_ERROR() << "[TAssetSystem] Refusing to replace asset '" << name << "' without p_replace";
                return nullptr;
            }
            TLOG_WARN() << "[TAssetSystem] Replacing asset '" << name << "' (generation bump)";
            if ( p_gpu != nullptr ) retireGpuAsset( *p_gpu, *m_assets[ name ] );
            erasePathIndexFor( name );
            bumpGeneration();
        }
        // Drop any alias that would collide with this owned name.
        m_aliases.erase( name );

        TGpuAsset* raw   = p_asset.get();
        m_assets[ name ] = std::move( p_asset );
        indexPaths( *raw );
        return raw;
    }

    void TAssetSystem::discardUnregistered( std::unique_ptr<TGpuAsset> p_asset, TVkGpu* p_gpu )
    {
        if ( p_asset == nullptr ) return;
        if ( p_gpu != nullptr ) retireGpuAsset( *p_gpu, *p_asset );
        p_asset.reset();
    }

    void TAssetSystem::clear( TVkGpu* p_gpu )
    {
        if ( !m_assets.empty() ) bumpGeneration();
        if ( p_gpu != nullptr )
        {
            for ( auto& [ name, asset ] : m_assets )
            {
                (void)name;
                if ( asset ) retireGpuAsset( *p_gpu, *asset );
            }
        }
        m_aliases.clear();
        m_byPath.clear();
        m_assets.clear();
    }
}  // namespace Tomos
