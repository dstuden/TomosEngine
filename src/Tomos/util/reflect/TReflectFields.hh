#pragma once

#include <cstdint>
#include <glm/glm.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <nlohmann/json.hpp>
#include <string>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <vector>

#include "Tomos/core/scene/TSceneNode.hh"
#include "Tomos/systems/asset/TAssetHandles.hh"
#include "Tomos/util/logger/TLogger.hh"
#include "Tomos/util/memory/THandle.hh"
#include "Tomos/util/memory/TLevelStore.hh"
#include "Tomos/util/reflect/TReflectEnum.hh"
#include "Tomos/util/reflect/TReflectMeta.hh"
#include "Tomos/util/reflect/TReflectResolve.hh"

#if !defined( __cpp_impl_reflection ) || __cpp_impl_reflection < 202400L

namespace Tomos::Reflect
{
    template<typename T>
    nlohmann::json saveFields( const T&, const TFieldResolveCtx* = nullptr )
    {
        return nlohmann::json::object();
    }

    template<typename T>
    void loadFields( T&, const nlohmann::json&, const TFieldResolveCtx* = nullptr )
    {
    }
}  // namespace Tomos::Reflect

#else

namespace Tomos::Reflect
{
    template<typename T>
    nlohmann::json saveFields( const T& p_obj, const TFieldResolveCtx* p_ctx = nullptr );

    template<typename T>
    void loadFields( T& p_obj, const nlohmann::json& p_j, const TFieldResolveCtx* p_ctx = nullptr );

    namespace detail
    {
        template<typename T>
        concept GlmVecOrQuat = std::is_same_v<T, glm::vec2> || std::is_same_v<T, glm::vec3> || std::is_same_v<T, glm::vec4> || std::is_same_v<T, glm::quat>;

        template<typename T>
        concept OptionalAssetRef = std::is_same_v<T, TMeshAssetRef> || std::is_same_v<T, TClipAssetRef> || std::is_same_v<T, TBagAnimatedTextureRef> ||
                                   std::is_same_v<T, TBagAudioRef>;

        template<typename T>
        concept ReflectAggregate =
                std::is_class_v<T> && !std::is_same_v<T, std::string> && !GlmVecOrQuat<T> && !std::is_same_v<T, glm::mat4> && !std::is_same_v<T, TNodeHandle> &&
                !std::is_pointer_v<T> && !std::is_function_v<std::remove_pointer_t<T> > && !std::is_enum_v<T>;

        template<typename T>
        concept IsVector = requires {
            typename T::value_type;
            requires std::is_same_v<T, std::vector<typename T::value_type> >;
        };

        template<typename T>
        concept IsStringMap = requires {
            typename T::key_type;
            typename T::mapped_type;
            requires std::is_same_v<T, std::unordered_map<std::string, typename T::mapped_type> >;
        };

        template<typename T>
        concept JsonLeaf = std::is_enum_v<T> || std::integral<T> || std::floating_point<T> || std::is_same_v<T, std::string> || GlmVecOrQuat<T> ||
                           std::is_same_v<T, glm::mat4> || std::is_same_v<T, TNodeHandle>;

        template<typename T>
        concept JsonSerializable = JsonLeaf<T> || IsVector<T> || IsStringMap<T> || ReflectAggregate<T>;

        template<typename T>
        nlohmann::json toJson( const T& p_v, const TFieldResolveCtx* p_ctx )
        {
            if constexpr ( std::is_same_v<T, nlohmann::json> )
                return p_v;
            else if constexpr ( std::is_same_v<T, TNodeHandle> )
            {
                if ( !p_v || p_ctx == nullptr || p_ctx->m_store == nullptr ) return 0;
                const TSceneNode* node = p_ctx->m_store->getNode( p_v );
                return node != nullptr ? node->m_id : 0;
            }
            else if constexpr ( IsVector<T> )
            {
                nlohmann::json arr = nlohmann::json::array();
                for ( const auto& e : p_v ) arr.push_back( toJson( e, p_ctx ) );
                return arr;
            }
            else if constexpr ( IsStringMap<T> )
            {
                nlohmann::json obj = nlohmann::json::object();
                for ( const auto& [ k, val ] : p_v ) obj[ k ] = toJson( val, p_ctx );
                return obj;
            }
            else if constexpr ( ReflectAggregate<T> )
            {
                if constexpr ( OptionalAssetRef<T> )
                {
                    if ( p_v.empty() ) return nullptr;
                }
                return saveFields( p_v, p_ctx );
            }
            else if constexpr ( std::is_enum_v<T> )
            {
                return std::string( enumNameLower( p_v ) );
            }
            else if constexpr ( std::is_same_v<T, std::string> )
            {
                return p_v;
            }
            else if constexpr ( std::is_same_v<T, glm::vec2> )
            {
                return nlohmann::json::array( { p_v.x, p_v.y } );
            }
            else if constexpr ( std::is_same_v<T, glm::vec3> )
            {
                return nlohmann::json::array( { p_v.x, p_v.y, p_v.z } );
            }
            else if constexpr ( std::is_same_v<T, glm::vec4> )
            {
                return nlohmann::json::array( { p_v.x, p_v.y, p_v.z, p_v.w } );
            }
            else if constexpr ( std::is_same_v<T, glm::quat> )
            {
                return nlohmann::json::array( { p_v.x, p_v.y, p_v.z, p_v.w } );
            }
            else if constexpr ( std::is_same_v<T, glm::mat4> )
            {
                nlohmann::json arr = nlohmann::json::array();
                const float*   m   = glm::value_ptr( p_v );
                for ( int i = 0; i < 16; ++i ) arr.push_back( m[ i ] );
                return arr;
            }
            else if constexpr ( std::integral<T> || std::floating_point<T> )
            {
                return p_v;
            }
            else
            {
                static_assert( sizeof( T ) == 0, "unsupported Reflect field type" );
            }
        }

        template<typename T>
        void fromJson( T& p_out, const nlohmann::json& p_j, const T& p_fallback, const TFieldResolveCtx* p_ctx )
        {
            if constexpr ( std::is_same_v<T, nlohmann::json> )
                p_out = p_j;
            else if constexpr ( std::is_same_v<T, TNodeHandle> )
            {
                p_out             = {};
                const uint64_t id = p_j.is_number_unsigned() || p_j.is_number_integer() ? p_j.get<uint64_t>() : 0;
                if ( id == 0 ) return;

                if ( p_ctx != nullptr && p_ctx->m_nodesById != nullptr )
                {
                    const auto it = p_ctx->m_nodesById->find( id );
                    if ( it != p_ctx->m_nodesById->end() && it->second != nullptr )
                    {
                        p_out = it->second->handle();
                        return;
                    }
                }

                if ( p_ctx != nullptr && p_ctx->m_pendingNodeHandles != nullptr ) p_ctx->m_pendingNodeHandles->push_back( TPendingNodeHandle{ &p_out, id } );
            }
            else if constexpr ( IsVector<T> )
            {
                p_out.clear();
                if ( !p_j.is_array() ) return;
                // Decode in place: pending node handles keep pointers into the elements.
                p_out.resize( p_j.size() );
                const typename T::value_type fallback{};
                for ( size_t i = 0; i < p_out.size(); ++i ) fromJson( p_out[ i ], p_j[ i ], fallback, p_ctx );
            }
            else if constexpr ( IsStringMap<T> )
            {
                p_out.clear();
                if ( !p_j.is_object() ) return;
                const typename T::mapped_type fallback{};
                for ( auto it = p_j.begin(); it != p_j.end(); ++it ) fromJson( p_out[ it.key() ], it.value(), fallback, p_ctx );
            }
            else if constexpr ( ReflectAggregate<T> )
            {
                if ( p_j.is_object() ) loadFields( p_out, p_j, p_ctx );
            }
            else if constexpr ( std::is_enum_v<T> )
            {
                if ( p_j.is_string() )
                {
                    const std::string name = p_j.get<std::string>();
                    if ( const auto parsed = enumParseLower<T>( name ) )
                        p_out = *parsed;
                    else
                    {
                        // Unknown enum value: keep default.
                        TLOG_WARN() << "[Reflect] unknown value '" << name << "' for " << std::meta::display_string_of( ^^T ) << "; keeping default";
                        p_out = p_fallback;
                    }
                }
                else
                    p_out = p_fallback;
            }
            else if constexpr ( std::is_same_v<T, std::string> )
            {
                p_out = p_j.is_string() ? p_j.get<std::string>() : p_fallback;
            }
            else if constexpr ( std::is_same_v<T, glm::vec2> )
            {
                if ( p_j.is_array() && p_j.size() >= 2 )
                    p_out = { p_j[ 0 ].get<float>(), p_j[ 1 ].get<float>() };
                else
                    p_out = p_fallback;
            }
            else if constexpr ( std::is_same_v<T, glm::vec3> )
            {
                if ( p_j.is_array() && p_j.size() >= 3 )
                    p_out = { p_j[ 0 ].get<float>(), p_j[ 1 ].get<float>(), p_j[ 2 ].get<float>() };
                else
                    p_out = p_fallback;
            }
            else if constexpr ( std::is_same_v<T, glm::vec4> )
            {
                if ( p_j.is_array() && p_j.size() >= 4 )
                    p_out = { p_j[ 0 ].get<float>(), p_j[ 1 ].get<float>(), p_j[ 2 ].get<float>(), p_j[ 3 ].get<float>() };
                else
                    p_out = p_fallback;
            }
            else if constexpr ( std::is_same_v<T, glm::quat> )
            {
                if ( p_j.is_array() && p_j.size() >= 4 )
                    p_out = glm::quat( p_j[ 3 ].get<float>(), p_j[ 0 ].get<float>(), p_j[ 1 ].get<float>(), p_j[ 2 ].get<float>() );
                else
                    p_out = p_fallback;
            }
            else if constexpr ( std::is_same_v<T, glm::mat4> )
            {
                if ( p_j.is_array() && p_j.size() >= 16 )
                {
                    float m[ 16 ];
                    for ( int i = 0; i < 16; ++i ) m[ i ] = p_j[ i ].get<float>();
                    p_out = glm::make_mat4( m );
                }
                else
                    p_out = p_fallback;
            }
            else if constexpr ( std::is_same_v<T, bool> )
            {
                p_out = p_j.is_boolean() ? p_j.get<bool>() : p_fallback;
            }
            else if constexpr ( std::integral<T> )
            {
                p_out = p_j.is_number_integer() || p_j.is_number_unsigned() ? p_j.get<T>() : p_fallback;
            }
            else if constexpr ( std::floating_point<T> )
            {
                p_out = p_j.is_number() ? p_j.get<T>() : p_fallback;
            }
            else
            {
                static_assert( sizeof( T ) == 0, "unsupported Reflect field type" );
            }
        }

        // Prefixed legacy keys: baseTexturePath / emissionTexturePath / texturePath.
        inline void absorbLegacyAnimTexture( TBagAnimatedTextureRef& p_ref, const nlohmann::json& p_j, std::string_view p_prefix )
        {
            if ( !p_ref.empty() || !p_j.is_object() ) return;

            const std::string pathKey  = p_prefix.empty() ? "texturePath" : std::string( p_prefix ) + "TexturePath";
            const std::string loopKey  = p_prefix.empty() ? "animLoop" : std::string( p_prefix ) + "AnimLoop";
            const std::string playKey  = p_prefix.empty() ? "animPlaying" : std::string( p_prefix ) + "AnimPlaying";
            const std::string speedKey = p_prefix.empty() ? "animSpeed" : std::string( p_prefix ) + "AnimSpeed";

            if ( !p_j.contains( pathKey ) || !p_j[ pathKey ].is_string() ) return;
            p_ref.m_path    = p_j[ pathKey ].get<std::string>();
            p_ref.m_looping = p_j.value( loopKey, true );
            p_ref.m_playing = p_j.value( playKey, true );
            p_ref.m_speed   = p_j.value( speedKey, 1.0f );
        }
    }  // namespace detail

    // Merge legacy flat anim-texture keys into refs after loadFields (mesh overrides, etc.).
    inline void absorbLegacyAnimTexture( TBagAnimatedTextureRef& p_ref, const nlohmann::json& p_j, std::string_view p_prefix = {} )
    {
        detail::absorbLegacyAnimTexture( p_ref, p_j, p_prefix );
    }

    template<typename T>
    nlohmann::json saveFields( const T& p_obj, const TFieldResolveCtx* p_ctx )
    {
        nlohmann::json j = nlohmann::json::object();
        template for ( constexpr auto m : publicMembers<T>() )
        {
            if constexpr ( !hasAnnotation<Skip>( m ) )
            {
                using MT = [:std::meta::type_of( m ):];
                static_assert( detail::JsonSerializable<MT>, "unsupported Reflect field type - annotate with Reflect::Skip or extend TReflectFields" );

                if constexpr ( detail::OptionalAssetRef<MT> )
                {
                    if ( p_obj.[:m:].empty() ) continue;
                }

                if constexpr ( hasAnnotation<Flatten>( m ) )
                {
                    static_assert( detail::ReflectAggregate<MT>, "Reflect::Flatten requires a reflected aggregate field" );
                    nlohmann::json nested = saveFields( p_obj.[:m:], p_ctx );
                    for ( auto it = nested.begin(); it != nested.end(); ++it ) j[ it.key() ] = std::move( it.value() );
                }
                else
                {
                    constexpr auto key = memberJsonKey<m>();
                    nlohmann::json val = detail::toJson( p_obj.[:m:], p_ctx );
                    if ( !val.is_null() ) j[ std::string( key ) ] = std::move( val );
                }
            }
        }
        return j;
    }

    template<typename T>
    void loadFields( T& p_obj, const nlohmann::json& p_j, const TFieldResolveCtx* p_ctx )
    {
        if ( !p_j.is_object() ) return;
        template for ( constexpr auto m : publicMembers<T>() )
        {
            if constexpr ( !hasAnnotation<Skip>( m ) )
            {
                using MT = [:std::meta::type_of( m ):];
                static_assert( detail::JsonSerializable<MT>, "unsupported Reflect field type - annotate with Reflect::Skip or extend TReflectFields" );

                if constexpr ( hasAnnotation<Flatten>( m ) )
                {
                    static_assert( detail::ReflectAggregate<MT>, "Reflect::Flatten requires a reflected aggregate field" );
                    detail::fromJson( p_obj.[:m:], p_j, p_obj.[:m:], p_ctx );
                }
                else
                {
                    constexpr auto key = memberJsonKey<m>();
                    const auto     it  = p_j.find( std::string( key ) );
                    if ( it == p_j.end() ) continue;
                    detail::fromJson( p_obj.[:m:], *it, p_obj.[:m:], p_ctx );
                }
            }
        }
    }
}  // namespace Tomos::Reflect

#endif
