#pragma once

#include <functional>
#include <memory>
#include <nlohmann/json.hpp>
#include <string>
#include <string_view>
#include <type_traits>
#include <typeindex>
#include <unordered_map>
#include <utility>
#include <vector>

#include "Tomos/systems/script/TScript.hh"
#include "Tomos/util/hash/TStringHash.hh"
#include "Tomos/util/reflect/TReflectFields.hh"
#include "Tomos/util/reflect/TReflectResolve.hh"

#if TOMOS_HAS_EDITOR
#include "Tomos/util/reflect/TReflectImGui.hh"
#endif

namespace Tomos
{
    // type name -> default-constructible TScript (for TSceneSerializer).
    class TScriptRegistry
    {
    public:
        using Factory    = std::function<std::unique_ptr<TScript>()>;
        using SaveFields = std::function<nlohmann::json( const TScript&, const Reflect::TFieldResolveCtx* )>;
        using LoadFields = std::function<void( TScript&, const nlohmann::json&, const Reflect::TFieldResolveCtx* )>;
        using EditFields = std::function<bool( TScript& )>;

        static TScriptRegistry& get();

        void registerType( std::string_view p_name, Factory p_factory, SaveFields p_save = nullptr, LoadFields p_load = nullptr, EditFields p_edit = nullptr );

        template<typename T>
        void registerType( std::string_view p_name )
        {
            static_assert( std::is_base_of_v<TScript, T>, "T must derive from TScript" );
            EditFields edit;
#if TOMOS_HAS_EDITOR
            edit = []( TScript& p_script ) { return Reflect::editFields( dynamic_cast<T&>( p_script ) ); };
#endif
            registerType(
                    p_name, [] { return std::make_unique<T>(); }, []( const TScript& p_script, const Reflect::TFieldResolveCtx* p_ctx )
                    { return Reflect::saveFields( dynamic_cast<const T&>( p_script ), p_ctx ); },
                    []( TScript& p_script, const nlohmann::json& p_j, const Reflect::TFieldResolveCtx* p_ctx )
                    { Reflect::loadFields( dynamic_cast<T&>( p_script ), p_j, p_ctx ); }, std::move( edit ) );
            std::erase_if( m_byType, [ & ]( const auto& p_e ) { return p_e.second == p_name; } );
            m_byType[ typeid( T ) ] = std::string( p_name );
        }

        // Name registerType<T> recorded for p_script's dynamic type; empty if none.
        [[nodiscard]] std::string_view nameOf( const TScript& p_script ) const;

        [[nodiscard]] bool                            has( std::string_view p_name ) const;
        [[nodiscard]] std::unique_ptr<TScript>        create( std::string_view p_name ) const;
        [[nodiscard]] const std::vector<std::string>& names() const { return m_names; }

        [[nodiscard]] nlohmann::json saveFields( const TScript& p_script, const Reflect::TFieldResolveCtx* p_ctx ) const;
        void                         loadFields( TScript& p_script, const nlohmann::json& p_j, const Reflect::TFieldResolveCtx* p_ctx ) const;
        bool                         editFields( TScript& p_script ) const;

    private:
        TScriptRegistry() = default;

        struct TEntry
        {
            Factory    m_factory;
            SaveFields m_save;
            LoadFields m_load;
            EditFields m_edit;
        };

        [[nodiscard]] const TEntry* entryOf( const TScript& p_script ) const;

        TStringMap<TEntry>                               m_entries;
        std::unordered_map<std::type_index, std::string> m_byType;
        std::vector<std::string>                         m_names;
    };
}  // namespace Tomos
