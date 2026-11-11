#include "Tomos/systems/script/TScriptRegistry.hh"

#include "Tomos/util/logger/TLogger.hh"

namespace Tomos
{
    TScriptRegistry& TScriptRegistry::get()
    {
        static TScriptRegistry sInstance;
        return sInstance;
    }

    void TScriptRegistry::registerType( const std::string& p_name, Factory p_factory, SaveFields p_save, LoadFields p_load )
    {
        if ( p_name.empty() || !p_factory )
        {
            TLOG_WARN() << "[TScriptRegistry] Ignoring empty name or null factory";
            return;
        }
        if ( m_entries.contains( p_name ) )
            TLOG_WARN() << "[TScriptRegistry] Replacing script type '" << p_name << "'";
        else
            m_names.push_back( p_name );
        m_entries[ p_name ] = TEntry{ std::move( p_factory ), std::move( p_save ), std::move( p_load ) };
    }

    std::string_view TScriptRegistry::nameOf( const TScript& p_script ) const
    {
        const auto it = m_byType.find( typeid( p_script ) );
        return it != m_byType.end() ? std::string_view( it->second ) : std::string_view{};
    }

    std::string_view TScript::typeName() const { return TScriptRegistry::get().nameOf( *this ); }

    bool TScriptRegistry::has( const std::string& p_name ) const { return m_entries.contains( p_name ); }

    std::unique_ptr<TScript> TScriptRegistry::create( const std::string& p_name ) const
    {
        const auto it = m_entries.find( p_name );
        if ( it == m_entries.end() )
        {
            TLOG_WARN() << "[TScriptRegistry] Unknown script type '" << p_name << "'";
            return nullptr;
        }
        return it->second.m_factory();
    }

    nlohmann::json TScriptRegistry::saveFields( const TScript& p_script, const Reflect::TFieldResolveCtx* p_ctx ) const
    {
        const std::string name( p_script.typeName() );
        const auto        it = m_entries.find( name );
        if ( it == m_entries.end() || !it->second.m_save ) return nlohmann::json::object();
        return it->second.m_save( p_script, p_ctx );
    }

    void TScriptRegistry::loadFields( TScript& p_script, const nlohmann::json& p_j, const Reflect::TFieldResolveCtx* p_ctx ) const
    {
        const std::string name( p_script.typeName() );
        const auto        it = m_entries.find( name );
        if ( it == m_entries.end() || !it->second.m_load ) return;
        it->second.m_load( p_script, p_j, p_ctx );
    }
}  // namespace Tomos
