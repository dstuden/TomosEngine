#pragma once

#include <functional>
#include <memory>
#include <nlohmann/json.hpp>
#include <string>
#include <type_traits>
#include <typeindex>
#include <unordered_map>
#include <vector>

#include "Tomos/systems/script/TScript.hh"
#include "Tomos/util/reflect/TReflectFields.hh"
#include "Tomos/util/reflect/TReflectResolve.hh"

namespace Tomos
{
    // type name -> default-constructible TScript (for TSceneSerializer).
    class TScriptRegistry
    {
    public:
        using Factory    = std::function<std::unique_ptr<TScript>()>;
        using SaveFields = std::function<nlohmann::json( const TScript&, const Reflect::TFieldResolveCtx* )>;
        using LoadFields = std::function<void( TScript&, const nlohmann::json&, const Reflect::TFieldResolveCtx* )>;

        static TScriptRegistry& get();

        void registerType( const std::string& p_name, Factory p_factory, SaveFields p_save = nullptr, LoadFields p_load = nullptr );

        template<typename T>
        void registerType( const std::string& p_name )
        {
            static_assert( std::is_base_of_v<TScript, T>, "T must derive from TScript" );
            registerType(
                    p_name, [] { return std::make_unique<T>(); }, []( const TScript& p_script, const Reflect::TFieldResolveCtx* p_ctx )
                    { return Reflect::saveFields( dynamic_cast<const T&>( p_script ), p_ctx ); },
                    []( TScript& p_script, const nlohmann::json& p_j, const Reflect::TFieldResolveCtx* p_ctx )
                    { Reflect::loadFields( dynamic_cast<T&>( p_script ), p_j, p_ctx ); } );
            std::erase_if( m_byType, [ & ]( const auto& p_e ) { return p_e.second == p_name; } );
            m_byType[ typeid( T ) ] = p_name;
        }

        // Name registerType<T> recorded for p_script's dynamic type; empty if none.
        [[nodiscard]] std::string_view nameOf( const TScript& p_script ) const;

        [[nodiscard]] bool                            has( const std::string& p_name ) const;
        [[nodiscard]] std::unique_ptr<TScript>        create( const std::string& p_name ) const;
        [[nodiscard]] const std::vector<std::string>& names() const { return m_names; }

        [[nodiscard]] nlohmann::json saveFields( const TScript& p_script, const Reflect::TFieldResolveCtx* p_ctx ) const;
        void                         loadFields( TScript& p_script, const nlohmann::json& p_j, const Reflect::TFieldResolveCtx* p_ctx ) const;

    private:
        TScriptRegistry() = default;

        struct TEntry
        {
            Factory    m_factory;
            SaveFields m_save;
            LoadFields m_load;
        };

        std::unordered_map<std::string, TEntry>          m_entries;
        std::unordered_map<std::type_index, std::string> m_byType;
        std::vector<std::string>                         m_names;
    };
}  // namespace Tomos
