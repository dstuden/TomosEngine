#pragma once

#include <memory>
#include <stdexcept>
#include <string>
#include <utility>

#include "Tomos/systems/TComponent.hh"
#include "Tomos/systems/script/TScript.hh"
#include "Tomos/systems/script/TScriptRegistry.hh"

namespace Tomos
{
    class TScriptComponent : public TComponent
    {
    public:
        explicit TScriptComponent( std::unique_ptr<TScript> p_script ) : m_script( std::move( p_script ) )
        {
            if ( m_script == nullptr ) throw std::invalid_argument( "[TScriptComponent] script must be non-null" );
        }

        TScriptComponent()                                     = delete;
        TScriptComponent( TScriptComponent&& )                 = default;
        TScriptComponent& operator=( TScriptComponent&& )      = default;

        template<typename T, typename... Args>
        [[nodiscard]] static std::unique_ptr<TScriptComponent> make( Args&&... p_args )
        {
            static_assert( std::is_base_of_v<TScript, T>, "T must derive from TScript" );
            return std::make_unique<TScriptComponent>( std::make_unique<T>( std::forward<Args>( p_args )... ) );
        }

        [[nodiscard]] static std::unique_ptr<TScriptComponent> makeFromType( const std::string& p_typeName )
        {
            auto script = TScriptRegistry::get().create( p_typeName );
            if ( script == nullptr ) return nullptr;
            return std::make_unique<TScriptComponent>( std::move( script ) );
        }

        // Prefer script(); this exists for defensive call sites outside the invariant.
        [[nodiscard]] TScript*       scriptOrNull() { return m_script.get(); }
        [[nodiscard]] const TScript* scriptOrNull() const { return m_script.get(); }

        [[nodiscard]] TScript&       script() { return *m_script; }
        [[nodiscard]] const TScript& script() const { return *m_script; }

        [[nodiscard]] std::string typeName() const { return std::string( m_script->typeName() ); }

    private:
        std::unique_ptr<TScript> m_script;
    };
}  // namespace Tomos
