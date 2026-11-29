#include "Tomos/systems/script/TScriptRegistry.hh"

#include "Tomos/util/logger/TLogger.hh"

namespace Tomos
{
    TScriptRegistry& TScriptRegistry::get()
    {
        static TScriptRegistry sInstance;
        return sInstance;
    }

    void TScriptRegistry::registerType( std::string_view p_name, Factory p_factory, SaveFields p_save, LoadFields p_load, EditFields p_edit )
    {
        if ( p_name.empty() || !p_factory )
        {
            TLOG_WARN() << "[TScriptRegistry] Ignoring empty name or null factory";
            return;
        }
        if ( m_entries.contains( p_name ) )
            TLOG_WARN() << "[TScriptRegistry] Replacing script type '" << p_name << "'";
        else
            m_names.emplace_back( p_name );
        m_entries.insert_or_assign( std::string( p_name ), TEntry{ std::move( p_factory ), std::move( p_save ), std::move( p_load ), std::move( p_edit ) } );
    }

    std::string_view TScriptRegistry::nameOf( const TScript& p_script ) const
    {
        const auto it = m_byType.find( typeid( p_script ) );
        return it != m_byType.end() ? std::string_view( it->second ) : std::string_view{};
    }

    std::string_view TScript::typeName() const { return TScriptRegistry::get().nameOf( *this ); }

    bool TScriptRegistry::has( std::string_view p_name ) const { return m_entries.contains( p_name ); }

    std::unique_ptr<TScript> TScriptRegistry::create( std::string_view p_name ) const
    {
        const auto it = m_entries.find( p_name );
        if ( it == m_entries.end() )
        {
            TLOG_WARN() << "[TScriptRegistry] Unknown script type '" << p_name << "'";
            return nullptr;
        }
        return it->second.m_factory();
    }

    const TScriptRegistry::TEntry* TScriptRegistry::entryOf( const TScript& p_script ) const
    {
        const auto it = m_entries.find( p_script.typeName() );
        return it != m_entries.end() ? &it->second : nullptr;
    }

    nlohmann::json TScriptRegistry::saveFields( const TScript& p_script, const Reflect::TFieldResolveCtx* p_ctx ) const
    {
        const TEntry* entry = entryOf( p_script );
        if ( entry == nullptr || !entry->m_save ) return nlohmann::json::object();
        return entry->m_save( p_script, p_ctx );
    }

    void TScriptRegistry::loadFields( TScript& p_script, const nlohmann::json& p_j, const Reflect::TFieldResolveCtx* p_ctx ) const
    {
        const TEntry* entry = entryOf( p_script );
        if ( entry != nullptr && entry->m_load ) entry->m_load( p_script, p_j, p_ctx );
    }

    bool TScriptRegistry::editFields( TScript& p_script ) const
    {
        const TEntry* entry = entryOf( p_script );
        return entry != nullptr && entry->m_edit && entry->m_edit( p_script );
    }
}  // namespace Tomos
