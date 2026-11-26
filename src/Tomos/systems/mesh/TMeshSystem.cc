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
#include "Tomos/util/math/TDirShadow.hh"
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
            bool               m_doubleSided = false;
            int                m_technique   = -1;
            TAABB              m_bounds      = TAABB::invalid();
        };

        // Opaque batch key, ordered to minimise pipeline/material/mesh changes. Blend draws stay
        // single-instance so they can be sorted back-to-front.
        auto batchKey( const TPendingDraw& p_d )
        {
            return std::tuple{ p_d.m_blend,
                               p_d.m_technique,
                               p_d.m_skinned,
                               p_d.m_doubleSided,
                               reinterpret_cast<uintptr_t>( p_d.m_material ),
                               reinterpret_cast<uintptr_t>( p_d.m_mesh ),
                               p_d.m_castShadow,
                               p_d.m_visible };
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

        // Skinned verts are joint-world; bind AABB x mesh-node pops when the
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

        // Can an off-screen caster still shade the shadow range? p_bounds may be invalid.
        bool meshWithinShadowReach( const TAABB& p_bounds, const TSceneNode& p_node, const glm::vec3& p_cameraPos, float p_cameraFar )
        {
            if ( !p_bounds.valid() ) return withinShadowReach( p_cameraPos, glm::vec3( p_node.m_transform.getGlobalMatrix()[ 3 ] ), 0.0f, 0.0f, p_cameraFar );
            return withinShadowReach( p_cameraPos, p_bounds.center(), 0.5f * glm::length( p_bounds.m_max - p_bounds.m_min ), 0.0f, p_cameraFar );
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
                        // scripts may move the camera in lateUpdate
                        const glm::mat4 viewProj = cam->projMatrix( m_gpu->renderAspectRatio() ) * glm::inverse( camNode->worldMatrix() );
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

            // Prior-frame sphere - O(1) early-out; no joint walk just to skip work.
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

    void TMeshSystem::clearOverrideMaterials()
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

    void TMeshSystem::syncOverrideCache()
    {
        const TResourceGeneration bagGen   = ( m_scene != nullptr ) ? m_scene->resources().generation() : m_overrideBagGen;
        const TResourceGeneration assetGen = ( m_assets != nullptr ) ? m_assets->generation() : m_overrideAssetGen;
        if ( bagGen == m_overrideBagGen && assetGen == m_overrideAssetGen ) return;

        // First observe: adopt current generations without wiping live borrows.
        if ( m_overrideBagGen == 0 && m_overrideAssetGen == 0 )
        {
            m_overrideBagGen   = bagGen;
            m_overrideAssetGen = assetGen;
            return;
        }

        // Bag bump: drop material clones and override borrows (images already retired), then
        // re-resolve from path refs.
        if ( bagGen != m_overrideBagGen )
        {
            for ( const auto& [ mc, node ] : m_meshes )
            {
                ( void ) node;
                mc->m_baseOverrideImage     = nullptr;
                mc->m_emissionOverrideImage = nullptr;
                if ( m_gpu != nullptr && m_scene != nullptr ) mc->rebindOverrides( m_scene->resources(), *m_gpu );
            }
        }
        clearOverrideMaterials();
        m_overrideBagGen    = bagGen;
        m_overrideAssetGen = assetGen;
    }

    const TVkMaterial* TMeshSystem::materialFor( const TMeshComponent& p_mc )
    {
        if ( p_mc.m_material == nullptr ) return nullptr;
        if ( p_mc.m_baseOverrideImage == nullptr && p_mc.m_emissionOverrideImage == nullptr ) return p_mc.m_material;

        const TOverrideKey key{ p_mc.m_material, p_mc.m_baseOverrideImage, p_mc.m_emissionOverrideImage };
        const auto         it = m_overrideMaterials.find( key );
        if ( it != m_overrideMaterials.end() ) return it->second.get();

        TVkGpu* gpu = m_gpu;
        if ( gpu == nullptr ) return p_mc.m_material;

        TVkMaterialDesc    desc = p_mc.m_material->makeDesc( p_mc.m_baseOverrideImage, p_mc.m_emissionOverrideImage );
        auto               mat  = gpu->createMaterial( desc );
        const TVkMaterial* raw  = mat.get();
        m_overrideMaterials.emplace( key, std::move( mat ) );
        return raw;
    }

    void TMeshSystem::populate( TFrameState& p_state, const TPopulateCtx& /*p_ctx*/ )
    {
        TOMOS_HEAP_PROBE( "mesh.populate" );

        // Once per frame - not per mesh. Drops clones whose base/override pointers died.
        syncOverrideCache();

        glm::vec4 planes[ 6 ];
        extractFrustumPlanes( p_state.m_viewProj, planes );
        const glm::vec3 cameraPos = glm::vec3( p_state.m_viewInv[ 3 ] );

        TArena&                    arena = TFrameAllocator::get().arena();
        TArenaVector<TPendingDraw> pending{ TArenaAllocator<TPendingDraw>( arena ) };
        pending.reserve( m_meshes.size() );

        bool truncatedInstances = false;
        bool truncatedBones     = false;

        for ( const auto& [ mc, node ] : m_meshes )
        {
            if ( p_state.m_instances.size() + pending.size() >= g_kMaxInstances )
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

            // One RTTI lookup per mesh - feeds cull path and bone upload.
            const auto* sk = dynamic_cast<const TSkinnedMeshComponent*>( mc );

            bool  visible = true;
            TAABB bounds  = TAABB::invalid();
            if ( sk != nullptr )
            {
                // Prefer sphere left by lateUpdate (same-frame in sim and edit).
                // Refresh only when unknown (first frame / never warmed).
                if ( sk->m_cullRadius < 0.0f ) refreshSkinnedCullSphere( *sk, *node );
                if ( sk->m_cullRadius >= 0.0f )
                {
                    bounds  = { sk->m_cullCenter - glm::vec3( sk->m_cullRadius ), sk->m_cullCenter + glm::vec3( sk->m_cullRadius ) };
                    visible = sphereIntersectsFrustum( sk->m_cullCenter, sk->m_cullRadius, planes );
                }
            }
            else if ( mc->m_mesh->m_aabb.valid() )
            {
                bounds  = mc->m_mesh->m_aabb.transformed( world );
                visible = aabbIntersectsFrustum( bounds, planes );
            }

            if ( !visible )
            {
                ++p_state.m_meshesCulled;
                if ( !mc->m_castShadow || !meshWithinShadowReach( bounds, *node, cameraPos, p_state.m_far ) ) continue;
            }
            else if ( m_scene != nullptr )
            {
                if ( mc->m_baseOverrideImage != nullptr ) m_scene->resources().markTextureUsed( mc->m_baseOverrideImage );
                if ( mc->m_emissionOverrideImage != nullptr ) m_scene->resources().markTextureUsed( mc->m_emissionOverrideImage );
            }

            TPendingDraw item{};
            item.m_mesh       = mc->m_mesh;
            item.m_material   = material;
            item.m_castShadow = mc->m_castShadow;
            item.m_visible    = visible;
            item.m_blend      = ( material->alphaMode() == TMatAlpha::Blend );
            item.m_bounds      = bounds;
            item.m_technique   = static_cast<int>( material->technique() );
            item.m_doubleSided = material->doubleSided();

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

        auto flush = [ & ]( uint32_t p_offset, uint32_t p_count, const TPendingDraw& p_proto, const TAABB& p_bounds )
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
            dc.m_bounds         = p_bounds;
            p_state.m_drawCalls.push_back( dc );
        };

        uint32_t     runOffset = 0;
        uint32_t     runCount  = 0;
        TPendingDraw runProto{};
        TAABB        runBounds      = TAABB::invalid();
        bool         haveRun        = false;
        bool         runBoundsKnown = true;  // false once any instance has unknown bounds

        auto runBoundsOrInvalid = [ & ] { return runBoundsKnown ? runBounds : TAABB::invalid(); };
        auto startRun           = [ & ]( uint32_t p_offset, const TPendingDraw& p_item )
        {
            runOffset      = p_offset;
            runCount       = 1;
            runProto       = p_item;
            runBounds      = p_item.m_bounds;
            runBoundsKnown = p_item.m_bounds.valid();
        };

        for ( const TPendingDraw& item : pending )
        {
            if ( p_state.m_instances.size() >= g_kMaxInstances )
            {
                truncatedInstances = true;
                break;
            }

            const auto instIndex = static_cast<uint32_t>( p_state.m_instances.size() );
            p_state.m_instances.push_back( item.m_instance );

            // Blend: never merge - transparent pass sorts per draw.
            if ( item.m_blend )
            {
                if ( haveRun )
                {
                    flush( runOffset, runCount, runProto, runBoundsOrInvalid() );
                    haveRun  = false;
                    runCount = 0;
                }
                flush( instIndex, 1, item, item.m_bounds );
                continue;
            }

            if ( !haveRun )
            {
                haveRun = true;
                startRun( instIndex, item );
                continue;
            }

            if ( batchKey( item ) == batchKey( runProto ) && instIndex == runOffset + runCount )
            {
                ++runCount;
                runBounds.expand( item.m_bounds );
                runBoundsKnown = runBoundsKnown && item.m_bounds.valid();
                continue;
            }

            flush( runOffset, runCount, runProto, runBoundsOrInvalid() );
            startRun( instIndex, item );
        }

        if ( haveRun ) flush( runOffset, runCount, runProto, runBoundsOrInvalid() );

        if ( truncatedInstances ) TLOG_WARN() << "[TMeshSystem] Instance cap reached (" << g_kMaxInstances << ") - dropping remaining meshes";
        if ( truncatedBones ) TLOG_WARN() << "[TMeshSystem] Bone palette full (" << g_kMaxBonesPerFrame << ") - skinned meshes drawn without bones";
    }
}  // namespace Tomos
