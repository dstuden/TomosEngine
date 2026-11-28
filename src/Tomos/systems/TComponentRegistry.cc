#include "Tomos/systems/TComponentRegistry.hh"

#include <glm/glm.hpp>

#include "Tomos/gpu/vulkan/TVkGpu.hh"
#include "Tomos/systems/animation/TAnimatorComponent.hh"
#include "Tomos/systems/audio/TAudioComponent.hh"
#include "Tomos/systems/camera/TCameraComponent.hh"
#include "Tomos/systems/light/TLightComponent.hh"
#include "Tomos/systems/mesh/TMeshComponent.hh"
#include "Tomos/systems/particle/TParticleEmitterComponent.hh"
#include "Tomos/systems/physics/TColliderComponent.hh"
#include "Tomos/systems/physics/TRigidBodyComponent.hh"
#include "Tomos/systems/physics/TSpringComponent.hh"
#include "Tomos/systems/post/TColorGradeComponent.hh"
#include "Tomos/systems/script/TScriptComponent.hh"
#include "Tomos/systems/script/TScriptRegistry.hh"
#include "Tomos/systems/sprite/TSpriteComponent.hh"
#include "Tomos/systems/spriterig/TSpriteRigComponent.hh"
#include "Tomos/util/logger/TLogger.hh"
#include "Tomos/util/reflect/TReflectComponent.hh"
#include "Tomos/util/reflect/TReflectFields.hh"

namespace Tomos
{
    using json = nlohmann::json;

    namespace
    {
        void rebindMesh( TMeshComponent& p_mesh, TComponentResolveCtx& p_ctx, const json& p_j )
        {
            Reflect::absorbLegacyAnimTexture( p_mesh.m_baseTextureOverride, p_j, "base" );
            Reflect::absorbLegacyAnimTexture( p_mesh.m_emissionTextureOverride, p_j, "emission" );
            if ( !p_mesh.m_ref.empty() && !p_mesh.rebind( p_ctx.m_assets ) )
                TLOG_WARN() << "[TComponentRegistry] mesh asset not found: " << p_mesh.m_ref.m_assetName;
            if ( p_ctx.m_gpu != nullptr && ( !p_mesh.m_baseTextureOverride.empty() || !p_mesh.m_emissionTextureOverride.empty() ) )
                p_mesh.rebindOverrides( p_ctx.m_bag, *p_ctx.m_gpu );
        }

        void rebindSkinned( TSkinnedMeshComponent& p_mesh, TComponentResolveCtx& p_ctx, const json& p_j )
        {
            rebindMesh( p_mesh, p_ctx, p_j );
            if ( p_ctx.m_pendingSkinned != nullptr ) p_ctx.m_pendingSkinned->push_back( TPendingSkinnedJoints{ &p_mesh } );
        }

        void rebindAnimator( TAnimatorComponent& p_anim, TComponentResolveCtx& p_ctx, const json& ) { ( void ) p_anim.rebind( p_ctx.m_assets ); }

        // Sprites and particle emitters: one (possibly animated) bag texture.
        template<typename T>
        void rebindAnimTexture( T& p_c, TComponentResolveCtx& p_ctx, const json& p_j )
        {
            Reflect::absorbLegacyAnimTexture( p_c.m_animRef, p_j );
            if ( p_ctx.m_gpu != nullptr ) p_c.rebind( p_ctx.m_bag, *p_ctx.m_gpu );
        }

        void rebindAudio( TAudioComponent& p_a, TComponentResolveCtx& p_ctx, const json& ) { p_a.rebind( p_ctx.m_bag ); }
    }  // namespace

    void collectMeshAssets( const TComponent& p_component, const TAssetSystem& p_assets, std::unordered_set<std::string>& p_used )
    {
        const auto&   mesh = dynamic_cast<const TMeshComponent&>( p_component );
        TMeshAssetRef ref  = mesh.m_ref;
        if ( ref.empty() ) ( void ) p_assets.resolveMesh( mesh.m_mesh, mesh.m_material, ref );
        if ( !ref.empty() ) p_used.insert( ref.m_assetName );
    }

    void collectAnimatorAssets( const TComponent& p_component, const TAssetSystem& p_assets, std::unordered_set<std::string>& p_used )
    {
        const auto&   anim = dynamic_cast<const TAnimatorComponent&>( p_component );
        TClipAssetRef ref  = anim.m_clipRef;
        if ( ref.empty() && anim.m_clip != nullptr ) ( void ) p_assets.resolveClip( anim.m_clip, ref );
        if ( !ref.empty() ) p_used.insert( ref.m_assetName );
        for ( const TAnimState& state : anim.m_stateMachine.m_states )
        {
            TClipAssetRef stateRef = state.m_clipRef;
            if ( stateRef.empty() && state.m_clip != nullptr ) ( void ) p_assets.resolveClip( state.m_clip, stateRef );
            if ( !stateRef.empty() ) p_used.insert( stateRef.m_assetName );
        }
    }

    TComponentRegistry& TComponentRegistry::get()
    {
        static TComponentRegistry sInstance;
        sInstance.ensureDefaults();
        return sInstance;
    }

    void TComponentRegistry::registerType( TComponentTypeInfo p_info )
    {
        size_t index = m_types.size();
        if ( const auto it = m_byType.find( p_info.m_type ); it != m_byType.end() )
        {
            index = it->second;
            m_byTypeIndex.erase( m_types[ index ].m_typeIndex );
            m_types[ index ] = std::move( p_info );
        }
        else
        {
            m_byType.emplace( p_info.m_type, index );
            m_types.push_back( std::move( p_info ) );
        }
        m_byTypeIndex[ m_types[ index ].m_typeIndex ] = index;
    }

    const TComponentTypeInfo* TComponentRegistry::find( std::string_view p_type ) const
    {
        const auto it = m_byType.find( p_type );
        return it != m_byType.end() ? &m_types[ it->second ] : nullptr;
    }

    const TComponentTypeInfo* TComponentRegistry::infoOf( const TComponent& p_component ) const
    {
        const auto it = m_byTypeIndex.find( typeid( p_component ) );
        return it != m_byTypeIndex.end() ? &m_types[ it->second ] : nullptr;
    }

    std::string_view TComponentRegistry::typeOf( const TComponent& p_component ) const
    {
        const TComponentTypeInfo* info = infoOf( p_component );
        return info != nullptr ? std::string_view( info->m_type ) : std::string_view{};
    }

    nlohmann::json TComponentRegistry::saveComponent( const TComponent& p_component, const TComponentResolveCtx& p_ctx ) const
    {
        const TComponentTypeInfo* info = infoOf( p_component );
        if ( info == nullptr || !info->m_save ) return nullptr;
        json j = info->m_save( p_component, p_ctx );
        if ( j.is_null() ) return nullptr;
        j[ "type" ] = info->m_type;
        return j;
    }

    std::unique_ptr<TComponent> TComponentRegistry::loadComponent( const nlohmann::json& p_json, TComponentResolveCtx& p_ctx ) const
    {
        if ( !p_json.is_object() || !p_json.contains( "type" ) ) return nullptr;
        const auto* info = find( p_json[ "type" ].get_ref<const std::string&>() );
        if ( info == nullptr || !info->m_load ) return nullptr;
        return info->m_load( p_json, p_ctx );
    }

    std::unique_ptr<TComponent> TComponentRegistry::createDefault( std::string_view p_type ) const
    {
        const auto* info = find( p_type );
        if ( info == nullptr || !info->m_create ) return nullptr;
        return info->m_create();
    }

    void TComponentRegistry::wireSkinnedJoints( std::vector<TPendingSkinnedJoints>& p_pending, TLevelStore* p_store )
    {
        for ( auto& entry : p_pending )
        {
            if ( entry.m_component == nullptr ) continue;
            for ( TSkinJoint& joint : entry.m_component->m_joints ) joint.resolve( p_store );
            entry.m_component->m_boneMatrices.assign( entry.m_component->m_joints.size(), glm::mat4( 1.0f ) );
        }
    }

    void TComponentRegistry::wireNodeHandles( std::vector<TPendingNodeHandle>& p_pending, const std::unordered_map<uint64_t, TSceneNode*>& p_byId,
                                              TSceneNode* p_fallbackRoot )
    {
        for ( auto& entry : p_pending )
        {
            if ( entry.m_slot == nullptr || entry.m_nodeId == 0 ) continue;
            const auto it = p_byId.find( entry.m_nodeId );
            if ( it != p_byId.end() && it->second != nullptr )
            {
                *entry.m_slot = it->second->handle();
                continue;
            }
            // Duplicate remaps only cover the copied subtree; keep live external targets.
            if ( p_fallbackRoot != nullptr )
            {
                if ( TSceneNode* live = p_fallbackRoot->findById( entry.m_nodeId ) ) *entry.m_slot = live->handle();
            }
        }
    }

    void TComponentRegistry::ensureDefaults()
    {
        if ( m_defaultsRegistered ) return;
        m_defaultsRegistered = true;

        registerType( Reflect::makePodComponent<TCameraComponent>() );

        registerType( Reflect::makePodComponent<TLightComponent>() );

        registerType( Reflect::makePodComponent<TColorGradeComponent>() );

        registerType( Reflect::makePodComponent<TMeshComponent>( &rebindMesh ) );

        registerType( Reflect::makePodComponent<TSkinnedMeshComponent>( &rebindSkinned ) );

        registerType( Reflect::makePodComponent<TAnimatorComponent>( &rebindAnimator ) );

        registerType( Reflect::makePodComponent<TSpriteComponent>( &rebindAnimTexture<TSpriteComponent> ) );

        registerType( Reflect::makePodComponent<TSpriteRigComponent>() );

        registerType( Reflect::makePodComponent<TParticleEmitterComponent>( &rebindAnimTexture<TParticleEmitterComponent> ) );

        registerType( Reflect::makePodComponent<TAudioComponent>( &rebindAudio ) );

        registerType( Reflect::makePodComponent<TRigidBodyComponent>() );

        registerType( Reflect::makePodComponent<TColliderComponent>() );

        registerType( Reflect::makePodComponent<TSpringComponent>() );

        registerType( Reflect::makeComponentStub<TScriptComponent>(
                "script", "Script",
                []( const TComponent& p_c, const TComponentResolveCtx& p_ctx )
                {
                    const auto&            sc         = dynamic_cast<const TScriptComponent&>( p_c );
                    const std::string_view scriptType = sc.typeName();
                    if ( scriptType.empty() ) return json( nullptr );

                    const Reflect::TFieldResolveCtx fields = Reflect::fieldCtxFrom( p_ctx );
                    json                            j      = TScriptRegistry::get().saveFields( sc.script(), &fields );
                    j[ "script" ]                          = scriptType;
                    return j;
                },
                []( const json& p_j, TComponentResolveCtx& p_ctx ) -> std::unique_ptr<TComponent>
                {
                    const std::string scriptType = p_j.value( "script", std::string{} );
                    if ( scriptType.empty() ) return {};
                    auto sc = TScriptComponent::makeFromType( scriptType );
                    if ( sc == nullptr ) return {};
                    const Reflect::TFieldResolveCtx fields = Reflect::fieldCtxFrom( p_ctx );
                    TScriptRegistry::get().loadFields( sc->script(), p_j, &fields );
                    return sc;
                },
                nullptr ) );
    }
}  // namespace Tomos
