#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "Tomos/core/input/TInput.hh"
#include "Tomos/util/hash/TStringHash.hh"
#include "Tomos/util/reflect/TReflectAttr.hh"

struct GLFWwindow;

namespace Tomos
{
    using TInputContextMask = uint32_t;

    namespace TInputContext
    {
        inline constexpr TInputContextMask g_gameplay = 1u << 0;
        inline constexpr TInputContextMask g_ui       = 1u << 1;
        inline constexpr TInputContextMask g_any      = ~0u;

        [[nodiscard]] constexpr TInputContextMask user( uint32_t p_index ) { return 1u << ( 2u + p_index ); }
    }  // namespace TInputContext

    enum class TActionId : uint32_t
    {
    };

    enum class TInputKind
    {
        Key,
        MouseButton,
        GamepadButton,
        GamepadAxis,
    };

    struct TInputBinding
    {
        TInputKind        m_kind     = TInputKind::Key;
        int               m_code     = 0;
        float             m_scale    = 1.0f;
        float             m_deadzone = 0.15f;
        int               m_jid      = 0;
        TInputContextMask m_contexts = TInputContext::g_gameplay;
    };

    struct TOMOS_ANN( Reflect::DataMeta{ "actionBindings", "Action Bindings" } ) TActionBindings
    {
        std::unordered_map<std::string, std::vector<TInputBinding>> m_actions;
    };

    class TActionMap
    {
    public:
        using BlockFn = TInput::BlockFn;

        void                            setActiveContexts( TInputContextMask p_contexts ) { m_active = p_contexts; }
        [[nodiscard]] TInputContextMask activeContexts() const { return m_active; }

        void setBlock( BlockFn p_block ) { m_block = std::move( p_block ); }

        TActionId                              action( std::string_view p_name );
        [[nodiscard]] std::optional<TActionId> find( std::string_view p_name ) const;

        void bindKey( TActionId p_action, int p_key, TInputContextMask p_contexts = TInputContext::g_gameplay, float p_scale = 1.0f );
        void bindMouseButton( TActionId p_action, int p_button, TInputContextMask p_contexts = TInputContext::g_gameplay, float p_scale = 1.0f );
        void bindGamepadButton( TActionId p_action, int p_button, int p_jid = 0, TInputContextMask p_contexts = TInputContext::g_gameplay,
                                float p_scale = 1.0f );
        void bindGamepadAxis( TActionId p_action, int p_axis, float p_scale = 1.0f, float p_deadzone = 0.15f, int p_jid = 0,
                              TInputContextMask p_contexts = TInputContext::g_gameplay );
        void bindKeyAxis( TActionId p_action, int p_negativeKey, int p_positiveKey, TInputContextMask p_contexts = TInputContext::g_gameplay );

        void clearBindings();

        [[nodiscard]] TActionBindings bindings() const;
        void                          setBindings( const TActionBindings& p_bindings );

        void poll( GLFWwindow* p_window );

        [[nodiscard]] bool  down( TActionId p_action ) const;
        [[nodiscard]] bool  pressed( TActionId p_action ) const;
        [[nodiscard]] bool  released( TActionId p_action ) const;
        [[nodiscard]] float value( TActionId p_action ) const;

        [[nodiscard]] bool  down( std::string_view p_action ) const;
        [[nodiscard]] bool  pressed( std::string_view p_action ) const;
        [[nodiscard]] bool  released( std::string_view p_action ) const;
        [[nodiscard]] float value( std::string_view p_action ) const;

    private:
        struct TActionState
        {
            bool  m_rawDown  = false;
            bool  m_down     = false;
            bool  m_pressed  = false;
            bool  m_released = false;
            float m_value    = 0.0f;
        };

        void                              bind( TActionId p_action, const TInputBinding& p_binding );
        [[nodiscard]] const TActionState* state( TActionId p_action ) const;

        TStringMap<TActionId>                   m_ids;
        std::vector<std::vector<TInputBinding>> m_bindings;
        std::vector<TActionState>               m_states;
        TInputContextMask                       m_active = TInputContext::g_gameplay;
        BlockFn                                 m_block;
    };
}  // namespace Tomos
