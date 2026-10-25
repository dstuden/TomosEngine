#include "Tomos/systems/mesh/TMeshSystem.hh"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <tuple>
#include <vector>

#include "Tomos/core/scene/TScene.hh"
#include "Tomos/core/scene/TSceneNode.hh"
#include "Tomos/core/scene/TSceneResourceBag.hh"
#include "Tomos/gpu/TGpuEnums.hh"
#include "Tomos/gpu/TRenderLimits.hh"
#include "Tomos/gpu/vulkan/TVkGpu.hh"
#include "Tomos/gpu/vulkan/TVkMaterial.hh"
#include "Tomos/gpu/vulkan/TVkMesh.hh"
#include "Tomos/gpu/vulkan/TVkPass.hh"
#include "Tomos/systems/asset/TAssetSystem.hh"
#include "Tomos/systems/camera/TCameraSystem.hh"
#include "Tomos/util/logger/TLogger.hh"
#include "Tomos/util/math/TFrustum.hh"
#include "Tomos/util/memory/TArenaAllocator.hh"
#include "Tomos/util/memory/TFrameAllocator.hh"

namespace Tomos
{
    TMeshSystem::~TMeshSystem() { clearOverrideMaterials(); }

    namespace
    {
        struct TPendingDraw
        {
            const TVkMesh*     m_mesh     = nullptr;
            const TVkMaterial* m_material = nullptr;
            TInstanceData      m_instance{};
            bool               m_castShadow = true;
            bool               m_visible    = true;
            bool               m_blend      = false;
            bool               m_skinned    = false;
        };

        // Opaque/mask batch key.  Blend draws stay one-instance so the forward
        // pass can sort them back-to-front individually.
        auto batchKey( const TPendingDraw& p_d )
        {
            return std::tuple{ p_d.m_blend, reinterpret_cast<uintptr_t>( p_d.m_mesh ), reinterpret_cast<uintptr_t>( p_d.m_material ), p_d.m_castShadow,
                               p_d.m_visible, p_d.m_skinned };
        }

        float maxScaleOf( const glm::mat4& p_m )
        {
            return std::max( glm::length( glm::vec3( p_m[ 0 ] ) ), std::max( glm::length( glm::vec3( p_m[ 1 ] ) ), glm::length( glm::vec3( p_m[ 2 ] ) ) ) );
        }

        // Sphere at mesh-node origin covering joints; inflate by scaled bind
        // half-diagonal so surface past joints stays inside.
        void storeSkinnedCullSphere( const TSkinnedMeshComponent& p_sk, const TSceneNode& p_node, float p_maxDistSq )
        {
            const glm::mat4& world  = p_node.m_transform.getGlobalMatrix();
            float            radius = std::sqrt( p_maxDistSq );
            if ( p_sk.m_mesh != nullptr && p_sk.m_mesh->m_aabb.valid() )
            {
                const glm::vec3 ext = p_sk.m_mesh->m_aabb.m_max - p_sk.m_mesh->m_aabb.m_min;
                radius += 0.5f * glm::length( ext ) * maxScaleOf( world );
            }
            p_sk.m_cullCenter = glm::vec3( world[ 3 ] );
            p_sk.m_cullRadius = radius;
        }

        // Skinned verts are joint-world; bind AABB × mesh-node pops when the
        // skeleton root diverges. Used when lateUpdate has not warmed the cache.
        void refreshSkinnedCullSphere( const TSkinnedMeshComponent& p_sk, const TSceneNode& p_node )
        {
            const TLevelStore* store  = p_node.store();
            const glm::vec3    center = glm::vec3( p_node.m_transform.getGlobalMatrix()[ 3 ] );

            float maxDistSq = 0.0f;
            bool  anyJoint  = false;
            for ( const TSkinJoint& joint : p_sk.m_joints )
            {
                const TSceneNode* jn = joint.liveNode( store );
                if ( jn == nullptr ) continue;
                anyJoint              = true;
                const glm::vec3 delta = glm::vec3( jn->m_transform.getGlobalMatrix()[ 3 ] ) - center;
                maxDistSq             = std::max( maxDistSq, glm::dot( delta, delta ) );
            }

            if ( !anyJoint )
            {
                p_sk.m_cullRadius = -1.0f;
                return;
            }
            storeSkinnedCullSphere( p_sk, p_node, maxDistSq );
        }

        bool staticMeshIntersectsFrustum( const TMeshComponent& p_mc, const TSceneNode& p_node, const glm::vec4 p_planes[ 6 ] )
        {
            if ( p_mc.m_mesh == nullptr || !p_mc.m_mesh->m_aabb.valid() ) return true;
            const TAABB worldAabb = p_mc.m_mesh->m_aabb.transformed( p_node.m_transform.getGlobalMatrix() );
            return aabbIntersectsFrustum( worldAabb, p_planes );
        }
    }  // namespace

    void TMeshSystem::componentCreated( TSceneNode& p_node, TComponent& p_component )
    {
        auto& mc        = dynamic_cast<TMeshComponent&>( p_component );
        m_meshes[ &mc ] = &p_node;

        if ( auto* sk = dynamic_cast<TSkinnedMeshComponent*>( &mc ) ) m_skinned.push_back( sk );
    }

    void TMeshSystem::componentDestroyed( TSceneNode& /*p_node*/, TComponent& p_component )
    {
        auto& mc = dynamic_cast<TMeshComponent&>( p_component );

        // Drop bag texture borrows before the component slot is recycled.
        if ( m_scene != nullptr && m_gpu != nullptr )
        {
            TSceneResourceBag& bag = m_scene->resources();
            if ( mc.m_baseOverrideImage != nullptr )
            {
                bag.releaseTexture( *m_gpu, mc.m_baseOverrideImage );
                mc.m_baseOverrideImage = nullptr;
            }
            if ( mc.m_emissionOverrideImage != nullptr )
            {
                bag.releaseTexture( *m_gpu, mc.m_emissionOverrideImage );
                mc.m_emissionOverrideImage = nullptr;
            }
        }

        m_meshes.erase( &mc );

        if ( auto* sk = dynamic_cast<TSkinnedMeshComponent*>( &mc ) ) m_skinned.erase( std::remove( m_skinned.begin(), m_skinned.end(), sk ), m_skinned.end() );
    }

    void TMeshSystem::lateUpdate( float /*p_dt*/ )
    {
        glm::vec4 planes[ 6 ];
        bool      haveFrustum = false;

        if ( m_scene != nullptr )
        {
            if ( auto* camSys = m_scene->ecs().maybeGetSystem<TCameraSystem>() )
            {
                if ( camSys->hasActiveCamera() )
                {
                    TSceneNode*       camNode = camSys->activeCameraNode();
                    TCameraComponent* cam     = camSys->activeCamera();
                    if ( camNode != nullptr && cam != nullptr && m_gpu != nullptr )
                    {
                        const glm::mat4 viewProj = cam->projMatrix( m_gpu->renderAspectRatio() ) * camNode->m_transform.getGlobalInvMatrix();
                        extractFrustumPlanes( viewProj, planes );
                        haveFrustum = true;
                    }
                }
            }
        }

        for ( auto* sk : m_skinned )
        {
            const auto  ownerIt = m_meshes.find( sk );
            TSceneNode* owner   = ownerIt != m_meshes.end() ? ownerIt->second : nullptr;

            // Prior-frame sphere — O(1) early-out; no joint walk just to skip work.
            if ( haveFrustum && !sk->m_castShadow && owner != nullptr && sk->m_cullRadius >= 0.0f &&
                 !sphereIntersectsFrustum( sk->m_cullCenter, sk->m_cullRadius, planes ) )
                continue;

            TLevelStore*     store  = owner != nullptr ? owner->store() : nullptr;
            const glm::vec3  center = owner != nullptr ? glm::vec3( owner->m_transform.getGlobalMatrix()[ 3 ] ) : glm::vec3( 0.0f );
            float            maxDistSq = 0.0f;
            bool             anyJoint  = false;

            for ( uint32_t i = 0; i < static_cast<uint32_t>( sk->m_joints.size() ); ++i )
            {
                TSkinJoint* joint     = &sk->m_joints[ i ];
                TSceneNode* jointNode = joint->resolve( store );
                if ( jointNode == nullptr ) continue;

                const glm::mat4& jWorld = jointNode->m_transform.getGlobalMatrix();
                sk->m_boneMatrices[ i ]  = jWorld * joint->m_inverseBindMtx;

                if ( owner != nullptr )
                {
                    anyJoint              = true;
                    const glm::vec3 delta = glm::vec3( jWorld[ 3 ] ) - center;
                    maxDistSq             = std::max( maxDistSq, glm::dot( delta, delta ) );
                }
            }

            if ( owner == nullptr || !anyJoint )
            {
                sk->m_cullRadius = -1.0f;
                continue;
            }
            storeSkinnedCullSphere( *sk, *owner, maxDistSq );
        }
    }

    void TMeshSystem::clearOverrideMaterials() const
    {
        if ( m_gpu != nullptr )
        {
            for ( auto& entry : m_overrideMaterials )
            {
                if ( entry.second ) entry.second->retireInto( *m_gpu );
            }
        }
        m_overrideMaterials.clear();
    }

    void TMeshSystem::syncOverrideCache() const
    {
        const TResourceGeneration bagGen   = ( m_scene != nullptr ) ? m_scene->resources().generation() : m_overrideBagGen;
        const TResourceGeneration assetGen = ( m_assets != nullptr ) ? m_assets->generation() : m_overrideAssetGen;
        if ( bagGen == m_overrideBagGen && assetGen == m_overrideAssetGen ) return;

        // Drop material clones keyed by (possibly retired) base/override image pointers.
        // Null component override borrows on bag bump (images already retired — no releaseTexture).
        if ( bagGen != m_overrideBagGen )
        {
            for ( const auto& [ mc, node ] : m_meshes )
            {
                ( void ) node;
                mc->m_baseOverrideImage     = nullptr;
                mc->m_emissionOverrideImage = nullptr;
            }
        }
        clearOverrideMaterials();
        m_overrideBagGen    = bagGen;
        m_overrideAssetGen = assetGen;
    }

    const TVkMaterial* TMeshSystem::materialFor( const TMeshComponent& p_mc ) const
    {
        if ( p_mc.m_material == nullptr ) return nullptr;
        if ( p_mc.m_baseOverrideImage == nullptr && p_mc.m_emissionOverrideImage == nullptr ) return p_mc.m_material;

        const TOverrideKey key{ p_mc.m_material, p_mc.m_baseOverrideImage, p_mc.m_emissionOverrideImage };
        const auto         it = m_overrideMaterials.find( key );
        if ( it != m_overrideMaterials.end() ) return it->second.get();

        TVkGpu* gpu = m_gpu;
        if ( gpu == nullptr ) return p_mc.m_material;

        TVkMaterialDesc    desc = p_mc.m_material->makeDesc( p_mc.m_baseOverrideImage, p_mc.m_emissionOverrideImage );
        auto               mat  = std::make_unique<TVkMaterial>( gpu->device(), gpu->physDevice(), gpu->descPool(), gpu->layouts().m_material, desc );
        const TVkMaterial* raw  = mat.get();
        m_overrideMaterials.emplace( key, std::move( mat ) );
        return raw;
    }

    void TMeshSystem::populate( TFrameState& p_state ) const
    {
        TOMOS_HEAP_PROBE( "mesh.populate" );

        // Once per frame — not per mesh. Drops clones whose base/override pointers died.
        syncOverrideCache();

        p_state.m_drawCalls.clear();
        p_state.m_instances.clear();
        p_state.m_bones.clear();
        p_state.m_meshesTotal  = 0;
        p_state.m_meshesCulled = 0;

        glm::vec4 planes[ 6 ];
        extractFrustumPlanes( p_state.m_viewProj, planes );

        TArena&                    arena = TFrameAllocator::get().arena();
        TArenaVector<TPendingDraw> pending{ TArenaAllocator<TPendingDraw>( arena ) };
        pending.reserve( m_meshes.size() );

        bool truncatedInstances = false;
        bool truncatedBones     = false;

        for ( const auto& [ mc, node ] : m_meshes )
        {
            if ( pending.size() >= g_kMaxInstances )
            {
                truncatedInstances = true;
                break;
            }

            // Hot path: rebind/null borrows when assets were replaced or cleared.
            if ( m_assets != nullptr ) ( void ) mc->rebind( *m_assets );

            const TVkMaterial* material = materialFor( *mc );
            if ( mc->m_mesh == nullptr || material == nullptr ) continue;
            ++p_state.m_meshesTotal;

            const glm::mat4& world = node->m_transform.getGlobalMatrix();

            // One RTTI lookup per mesh — feeds cull path and bone upload.
            const auto* sk = dynamic_cast<const TSkinnedMeshComponent*>( mc );

            bool visible = true;
            if ( sk != nullptr )
            {
                // Prefer sphere left by lateUpdate (same-frame in sim and edit).
                // Refresh only when unknown (first frame / never warmed).
                if ( sk->m_cullRadius < 0.0f ) refreshSkinnedCullSphere( *sk, *node );
                visible = sk->m_cullRadius < 0.0f || sphereIntersectsFrustum( sk->m_cullCenter, sk->m_cullRadius, planes );
            }
            else
            {
                visible = staticMeshIntersectsFrustum( *mc, *node, planes );
            }

            if ( !visible )
            {
                ++p_state.m_meshesCulled;
                if ( !mc->m_castShadow ) continue;
            }

            TPendingDraw item{};
            item.m_mesh       = mc->m_mesh;
            item.m_material   = material;
            item.m_castShadow = mc->m_castShadow;
            item.m_visible    = visible;
            item.m_blend      = ( material->alphaMode() == TMatAlpha::Blend );

            item.m_instance.m_transform    = world;
            item.m_instance.m_invTransform = node->m_transform.getGlobalInvMatrix();

            if ( sk != nullptr )
            {
                const auto count = static_cast<uint32_t>( sk->m_boneMatrices.size() );
                if ( count > 0 )
                {
                    if ( p_state.m_bones.size() + count <= g_kMaxBonesPerFrame )
                    {
                        item.m_instance.m_boneOffset = static_cast<uint32_t>( p_state.m_bones.size() );
                        item.m_instance.m_boneCount  = count;
                        p_state.m_bones.insert( p_state.m_bones.end(), sk->m_boneMatrices.begin(), sk->m_boneMatrices.end() );
                    }
                    else
                    {
                        truncatedBones = true;
                    }
                }
            }

            // Skinned pipeline only when bones were uploaded. Plain TMeshComponent
            // on a skinned mesh stays static (shadow must not read garbage bones).
            item.m_skinned = item.m_instance.m_boneCount > 0 && mc->m_mesh->isSkinned() && mc->m_mesh->m_weights;

            pending.push_back( item );
        }

        std::sort( pending.begin(), pending.end(), []( const TPendingDraw& p_a, const TPendingDraw& p_b ) { return batchKey( p_a ) < batchKey( p_b ); } );

        auto flush = [ & ]( uint32_t p_offset, uint32_t p_count, const TPendingDraw& p_proto )
        {
            if ( p_count == 0 ) return;
            TDrawCall dc{};
            dc.m_mesh           = p_proto.m_mesh;
            dc.m_material       = p_proto.m_material;
            dc.m_instanceOffset = p_offset;
            dc.m_instanceCount  = p_count;
            dc.m_castShadow     = p_proto.m_castShadow;
            dc.m_visible        = p_proto.m_visible;
            dc.m_skinned        = p_proto.m_skinned;
            p_state.m_drawCalls.push_back( dc );
        };

        uint32_t     runOffset = 0;
        uint32_t     runCount  = 0;
        TPendingDraw runProto{};
        bool         haveRun = false;

        for ( const TPendingDraw& item : pending )
        {
            if ( p_state.m_instances.size() >= g_kMaxInstances )
            {
                truncatedInstances = true;
                break;
            }

            const auto instIndex = static_cast<uint32_t>( p_state.m_instances.size() );
            p_state.m_instances.push_back( item.m_instance );

            // Blend: never merge — transparent pass sorts per draw.
            if ( item.m_blend )
            {
                if ( haveRun )
                {
                    flush( runOffset, runCount, runProto );
                    haveRun  = false;
                    runCount = 0;
                }
                flush( instIndex, 1, item );
                continue;
            }

            if ( !haveRun )
            {
                haveRun   = true;
                runOffset = instIndex;
                runCount  = 1;
                runProto  = item;
                continue;
            }

            if ( batchKey( item ) == batchKey( runProto ) && instIndex == runOffset + runCount )
            {
                ++runCount;
                continue;
            }

            flush( runOffset, runCount, runProto );
            runOffset = instIndex;
            runCount  = 1;
            runProto  = item;
        }

        if ( haveRun ) flush( runOffset, runCount, runProto );

        if ( truncatedInstances ) TLOG_WARN() << "[TMeshSystem] Instance cap reached (" << g_kMaxInstances << ") — dropping remaining meshes";
        if ( truncatedBones ) TLOG_WARN() << "[TMeshSystem] Bone palette full (" << g_kMaxBonesPerFrame << ") — skinned meshes drawn without bones";
    }
}  // namespace Tomos
