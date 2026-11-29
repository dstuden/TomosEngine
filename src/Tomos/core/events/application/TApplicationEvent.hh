#pragma once

#include <span>
#include <string_view>

#include "../TEvent.hh"

namespace Tomos
{
    class TWindowResizeEvent : public TEventOf<TWindowResizeEvent>
    {
    public:
        TWindowResizeEvent( int p_width, int p_height ) : m_width( p_width ), m_height( p_height ) {}

        [[nodiscard]] inline unsigned int getWidth() const { return m_width; }
        [[nodiscard]] inline unsigned int getHeight() const { return m_height; }

        [[nodiscard]] int         getCategoryFlags() const override { return static_cast<int>( TEventCategory::APPLICATION ); }
        [[nodiscard]] std::string toString() const override;

    private:
        unsigned int m_width, m_height;
    };

    class TWindowCloseEvent : public TEventOf<TWindowCloseEvent>
    {
    public:
        TWindowCloseEvent() = default;

        [[nodiscard]] int getCategoryFlags() const override { return static_cast<int>( TEventCategory::APPLICATION ); }
    };

    class TWindowFocusEvent : public TEventOf<TWindowFocusEvent>
    {
    public:
        explicit TWindowFocusEvent( bool p_focused ) : m_focused( p_focused ) {}

        [[nodiscard]] bool focused() const { return m_focused; }

        [[nodiscard]] int         getCategoryFlags() const override { return static_cast<int>( TEventCategory::APPLICATION ); }
        [[nodiscard]] std::string toString() const override;

    private:
        bool m_focused;
    };

    class TFileDropEvent : public TEventOf<TFileDropEvent>
    {
    public:
        explicit TFileDropEvent( std::span<const std::string_view> p_paths ) : m_paths( p_paths ) {}

        [[nodiscard]] std::span<const std::string_view> paths() const { return m_paths; }

        [[nodiscard]] int         getCategoryFlags() const override { return static_cast<int>( TEventCategory::APPLICATION ); }
        [[nodiscard]] std::string toString() const override;

    private:
        std::span<const std::string_view> m_paths;
    };

    class TGamepadConnectionEvent : public TEventOf<TGamepadConnectionEvent>
    {
    public:
        TGamepadConnectionEvent( int p_joystick, bool p_connected ) : m_joystick( p_joystick ), m_connected( p_connected ) {}

        [[nodiscard]] int  joystick() const { return m_joystick; }
        [[nodiscard]] bool connected() const { return m_connected; }

        [[nodiscard]] int         getCategoryFlags() const override { return static_cast<int>( TEventCategory::APPLICATION ); }
        [[nodiscard]] std::string toString() const override;

    private:
        int  m_joystick;
        bool m_connected;
    };
}  // namespace Tomos
