#pragma once

#include <concepts>
#include <functional>
#include <memory>
#include <string>
#include <type_traits>
#include <typeindex>
#include <typeinfo>

#include "Tomos/systems/TComponent.hh"
#include "Tomos/systems/TComponentRegistry.hh"
#include "Tomos/util/reflect/TReflectFields.hh"

#if TOMOS_HAS_EDITOR
#include "Tomos/util/reflect/TReflectImGui.hh"
#endif

namespace Tomos
{
    class TAnimatorComponent;
    class TMeshComponent;
}  // namespace Tomos

namespace Tomos::Reflect
{
    template<typename T>
    TComponentTypeInfo makeComponentStub( const char* p_type, const char* p_label,
                                          std::function<nlohmann::json( const TComponent&, const TComponentResolveCtx& )>            p_save,
                                          std::function<std::unique_ptr<TComponent>( const nlohmann::json&, TComponentResolveCtx& )> p_load,
                                          std::function<std::unique_ptr<TComponent>()>                                               p_create = nullptr )
    {
        if ( !p_create )
        {
            if constexpr ( std::is_default_constructible_v<T> )
            {
                p_create = [] { return std::unique_ptr<TComponent>( std::make_unique<T>() ); };
            }
        }

        return TComponentTypeInfo{
                .m_type      = p_type,
                .m_label     = p_label,
                .m_typeIndex = std::type_index( typeid( T ) ),
                .m_create    = std::move( p_create ),
                .m_save      = std::move( p_save ),
                .m_load      = std::move( p_load ),
        };
    }

#if defined( __cpp_impl_reflection ) && __cpp_impl_reflection >= 202400L

    template<typename T>
        requires( hasAnnotation<ComponentMeta>( ^^T ) )
    TComponentTypeInfo makeComponentStub( std::function<nlohmann::json( const TComponent&, const TComponentResolveCtx& )>            p_save,
                                          std::function<std::unique_ptr<TComponent>( const nlohmann::json&, TComponentResolveCtx& )> p_load,
                                          std::function<std::unique_ptr<TComponent>()>                                               p_create = nullptr )
    {
        constexpr auto meta = componentMeta<T>();
        return makeComponentStub<T>( meta.type, meta.label, std::move( p_save ), std::move( p_load ), std::move( p_create ) );
    }

    inline TFieldResolveCtx fieldCtxFrom( const TComponentResolveCtx& p_ctx )
    {
        return TFieldResolveCtx{
                .m_store              = p_ctx.m_store,
                .m_nodesById          = p_ctx.m_nodesById,
                .m_pendingNodeHandles = p_ctx.m_pendingNodeHandles,
                .m_assets             = &p_ctx.m_assets,
                .m_bag                = &p_ctx.m_bag,
                .m_gpu                = p_ctx.m_gpu,
                .m_pendingSkinned     = p_ctx.m_pendingSkinned,
        };
    }

    template<typename T>
        requires( hasAnnotation<ComponentMeta>( ^^T ) )
    TComponentTypeInfo makePodComponent( std::function<void( T&, TComponentResolveCtx&, const nlohmann::json& )> p_postLoad = nullptr )
    {
        TComponentTypeInfo info = makeComponentStub<T>(
                []( const TComponent& p_c, const TComponentResolveCtx& p_ctx )
                {
                    // Matcher should guarantee type; pointer cast avoids UB on mismatch.
                    auto* obj = dynamic_cast<T*>( const_cast<TComponent*>( &p_c ) );
                    if ( obj == nullptr ) return nlohmann::json( nullptr );
                    if constexpr ( requires( T& t, const TAssetSystem& a ) { t.syncSaveRefs( a ); } ) obj->syncSaveRefs( p_ctx.m_assets );
                    if constexpr ( requires( T& t, const TSceneResourceBag& b ) { t.syncSaveRefs( b ); } ) obj->syncSaveRefs( p_ctx.m_bag );
                    const TFieldResolveCtx fields = fieldCtxFrom( p_ctx );
                    return saveFields( *obj, &fields );
                },
                [ p_postLoad ]( const nlohmann::json& p_j, TComponentResolveCtx& p_ctx ) -> std::unique_ptr<TComponent>
                {
                    auto                   obj    = std::make_unique<T>();
                    const TFieldResolveCtx fields = fieldCtxFrom( p_ctx );
                    loadFields( *obj, p_j, &fields );
                    if constexpr ( requires( T& t ) { t.onLoaded(); } ) obj->onLoaded();
                    if ( p_postLoad ) p_postLoad( *obj, p_ctx, p_j );
                    return obj;
                } );
#if TOMOS_HAS_EDITOR
        info.m_editFields = []( TComponent& p_c )
        {
            auto* obj = dynamic_cast<T*>( &p_c );
            if ( obj == nullptr || !editFields( *obj ) ) return false;
            if constexpr ( requires( T& t ) { t.onLoaded(); } ) obj->onLoaded();
            return true;
        };
#endif
        if constexpr ( std::derived_from<T, TMeshComponent> )
            info.m_collectAssets = &collectMeshAssets;
        else if constexpr ( std::derived_from<T, TAnimatorComponent> )
            info.m_collectAssets = &collectAnimatorAssets;
        return info;
    }

#else

    // clangd stubs - not used by real GCC builds.
    template<typename T>
    TComponentTypeInfo makeComponentStub( std::function<nlohmann::json( const TComponent&, const TComponentResolveCtx& )>            p_save,
                                          std::function<std::unique_ptr<TComponent>( const nlohmann::json&, TComponentResolveCtx& )> p_load,
                                          std::function<std::unique_ptr<TComponent>()>                                               p_create = nullptr )
    {
        return makeComponentStub<T>( "?", "?", std::move( p_save ), std::move( p_load ), std::move( p_create ) );
    }

    template<typename T>
    TComponentTypeInfo makePodComponent( std::function<void( T&, TComponentResolveCtx&, const nlohmann::json& )> = nullptr )
    {
        return makeComponentStub<T>( "?", "?", nullptr, nullptr, nullptr );
    }

#endif
}  // namespace Tomos::Reflect
