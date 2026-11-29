#pragma once

#include "../TEvent.hh"

namespace Tomos
{
    class TKeyEvent : public TEvent
    {
    public:
        [[nodiscard]] inline int getKeyCode() const { return m_keyCode; }
        [[nodiscard]] int        getCategoryFlags() const override;

    protected:
        explicit TKeyEvent( int p_keyCode ) : m_keyCode( p_keyCode ) {}

        int m_keyCode;
    };

    class TKeyPressedEvent : public TEventOf<TKeyPressedEvent, TKeyEvent>
    {
    public:
        TKeyPressedEvent( int p_keyCode, int p_repeatCount ) : TEventOf( p_keyCode ), m_repeatCount( p_repeatCount ) {}

        [[nodiscard]] inline int getRepeatCount() const { return m_repeatCount; }

        [[nodiscard]] std::string toString() const override;

    protected:
        int m_repeatCount;
    };

    class TKeyReleasedEvent : public TEventOf<TKeyReleasedEvent, TKeyEvent>
    {
    public:
        explicit TKeyReleasedEvent( int p_keyCode ) : TEventOf( p_keyCode ) {}

        [[nodiscard]] std::string toString() const override;
    };

    class TCharEvent : public TEventOf<TCharEvent>
    {
    public:
        explicit TCharEvent( char32_t p_codepoint ) : m_codepoint( p_codepoint ) {}

        [[nodiscard]] char32_t codepoint() const { return m_codepoint; }

        [[nodiscard]] int getCategoryFlags() const override { return static_cast<int>( TEventCategory::KEYBOARD ) | static_cast<int>( TEventCategory::INPUT ); }
        [[nodiscard]] std::string toString() const override;

    private:
        char32_t m_codepoint;
    };

}  // namespace Tomos
