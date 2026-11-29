#include "Tomos/core/input/TActionMap.hh"

#include <algorithm>
#include <cmath>
#include <ranges>

namespace Tomos
{
    namespace
    {
        struct TSample
        {
            float m_value = 0.0f;
            bool  m_down  = false;
        };

        TSample sample( const TInputBinding& p_binding, GLFWwindow* p_window )
        {
            auto digital = [ & ]( bool p_down ) { return TSample{ .m_value = p_down ? p_binding.m_scale : 0.0f, .m_down = p_down }; };
            switch ( p_binding.m_kind )
            {
                case TInputKind::Key:
                    return digital( TInput::keyDown( p_window, p_binding.m_code ) );
                case TInputKind::MouseButton:
                    return digital( TInput::mouseButtonDown( p_window, p_binding.m_code ) );
                case TInputKind::GamepadButton:
                    return digital( TInput::gamepadButtonDown( p_binding.m_code, p_binding.m_jid ) );
                case TInputKind::GamepadAxis:
                {
                    const float axis = TInput::gamepadAxis( p_binding.m_code, p_binding.m_jid, p_binding.m_deadzone );
                    return { .m_value = axis * p_binding.m_scale, .m_down = std::abs( axis ) > 0.5f };
                }
            }
            return {};
        }
    }  // namespace

    TActionId TActionMap::action( std::string_view p_name )
    {
        if ( const auto it = m_ids.find( p_name ); it != m_ids.end() ) return it->second;

        const auto id = TActionId{ static_cast<uint32_t>( m_bindings.size() ) };
        m_ids.emplace( std::string( p_name ), id );
        m_bindings.emplace_back();
        m_states.emplace_back();
        return id;
    }

    std::optional<TActionId> TActionMap::find( std::string_view p_name ) const
    {
        const auto it = m_ids.find( p_name );
        if ( it == m_ids.end() ) return std::nullopt;
        return it->second;
    }

    void TActionMap::bind( TActionId p_action, const TInputBinding& p_binding )
    {
        if ( const auto index = std::to_underlying( p_action ); index < m_bindings.size() ) m_bindings[ index ].push_back( p_binding );
    }

    void TActionMap::bindKey( TActionId p_action, int p_key, TInputContextMask p_contexts, float p_scale )
    {
        bind( p_action, { .m_kind = TInputKind::Key, .m_code = p_key, .m_scale = p_scale, .m_contexts = p_contexts } );
    }

    void TActionMap::bindMouseButton( TActionId p_action, int p_button, TInputContextMask p_contexts, float p_scale )
    {
        bind( p_action, { .m_kind = TInputKind::MouseButton, .m_code = p_button, .m_scale = p_scale, .m_contexts = p_contexts } );
    }

    void TActionMap::bindGamepadButton( TActionId p_action, int p_button, int p_jid, TInputContextMask p_contexts, float p_scale )
    {
        bind( p_action, { .m_kind = TInputKind::GamepadButton, .m_code = p_button, .m_scale = p_scale, .m_jid = p_jid, .m_contexts = p_contexts } );
    }

    void TActionMap::bindGamepadAxis( TActionId p_action, int p_axis, float p_scale, float p_deadzone, int p_jid, TInputContextMask p_contexts )
    {
        bind( p_action,
              { .m_kind = TInputKind::GamepadAxis, .m_code = p_axis, .m_scale = p_scale, .m_deadzone = p_deadzone, .m_jid = p_jid, .m_contexts = p_contexts } );
    }

    void TActionMap::bindKeyAxis( TActionId p_action, int p_negativeKey, int p_positiveKey, TInputContextMask p_contexts )
    {
        bindKey( p_action, p_negativeKey, p_contexts, -1.0f );
        bindKey( p_action, p_positiveKey, p_contexts, 1.0f );
    }

    void TActionMap::clearBindings()
    {
        for ( auto& list : m_bindings ) list.clear();
        std::ranges::fill( m_states, TActionState{} );
    }

    TActionBindings TActionMap::bindings() const
    {
        TActionBindings out;
        for ( const auto& [ name, id ] : m_ids )
            if ( const auto& list = m_bindings[ std::to_underlying( id ) ]; !list.empty() ) out.m_actions.emplace( name, list );
        return out;
    }

    void TActionMap::setBindings( const TActionBindings& p_bindings )
    {
        clearBindings();
        for ( const auto& [ name, list ] : p_bindings.m_actions ) m_bindings[ std::to_underlying( action( name ) ) ] = list;
    }

    void TActionMap::poll( GLFWwindow* p_window )
    {
        const bool blocked = m_block && m_block();
        for ( auto&& [ actionState, list ] : std::views::zip( m_states, m_bindings ) )
        {
            bool  rawDown = false;
            float sum     = 0.0f;
            for ( const TInputBinding& binding : list )
            {
                if ( ( binding.m_contexts & m_active ) == 0 ) continue;
                const TSample s = sample( binding, p_window );
                sum += s.m_value;
                rawDown = rawDown || s.m_down;
            }

            actionState.m_pressed  = rawDown && !actionState.m_rawDown && !blocked;
            actionState.m_released = !rawDown && actionState.m_rawDown && !blocked;
            actionState.m_rawDown  = rawDown;
            actionState.m_down     = rawDown && !blocked;
            actionState.m_value    = blocked ? 0.0f : std::clamp( sum, -1.0f, 1.0f );
        }
    }

    const TActionMap::TActionState* TActionMap::state( TActionId p_action ) const
    {
        const auto index = std::to_underlying( p_action );
        return index < m_states.size() ? &m_states[ index ] : nullptr;
    }

    bool TActionMap::down( TActionId p_action ) const
    {
        const TActionState* s = state( p_action );
        return s != nullptr && s->m_down;
    }

    bool TActionMap::pressed( TActionId p_action ) const
    {
        const TActionState* s = state( p_action );
        return s != nullptr && s->m_pressed;
    }

    bool TActionMap::released( TActionId p_action ) const
    {
        const TActionState* s = state( p_action );
        return s != nullptr && s->m_released;
    }

    float TActionMap::value( TActionId p_action ) const
    {
        const TActionState* s = state( p_action );
        return s != nullptr ? s->m_value : 0.0f;
    }

    bool TActionMap::down( std::string_view p_action ) const
    {
        const auto id = find( p_action );
        return id && down( *id );
    }

    bool TActionMap::pressed( std::string_view p_action ) const
    {
        const auto id = find( p_action );
        return id && pressed( *id );
    }

    bool TActionMap::released( std::string_view p_action ) const
    {
        const auto id = find( p_action );
        return id && released( *id );
    }

    float TActionMap::value( std::string_view p_action ) const
    {
        const auto id = find( p_action );
        return id ? value( *id ) : 0.0f;
    }
}  // namespace Tomos
