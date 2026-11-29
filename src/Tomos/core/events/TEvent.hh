#pragma once

#include <concepts>
#include <functional>
#include <string>

#if defined( __cpp_impl_reflection ) && __cpp_impl_reflection >= 202400L
#include <meta>
#endif

namespace Tomos
{
    using TEventTypeId = const void*;

    template<class T>
    inline constexpr char g_eventTypeTag = 0;

    enum class TEventCategory
    {
        NONE         = 0,
        APPLICATION  = 1 << 0,
        INPUT        = 1 << 1,
        KEYBOARD     = 1 << 2,
        MOUSE        = 1 << 3,
        MOUSE_BUTTON = 1 << 4
    };

    class TEvent
    {
        friend class TEventDispatcher;

    public:
        [[nodiscard]] virtual TEventTypeId type() const = 0;

        [[nodiscard]] virtual int getCategoryFlags() const = 0;

        [[nodiscard]] virtual const char* getName() const = 0;

        [[nodiscard]] virtual std::string toString() const;

        [[nodiscard]] bool isInCategory( TEventCategory p_category ) const { return getCategoryFlags() & static_cast<int>( p_category ); }

        [[nodiscard]] inline bool isHandled() const { return m_handled; }

        inline void setHandled( bool p_handled = true ) { m_handled = p_handled; }

    protected:
        bool m_handled = false;
    };

    template<class Derived, class Base = TEvent>
        requires std::derived_from<Base, TEvent>
    class TEventOf : public Base
    {
    public:
        using Base::Base;

        [[nodiscard]] static constexpr TEventTypeId staticType() { return &g_eventTypeTag<Derived>; }
        [[nodiscard]] TEventTypeId                  type() const final { return staticType(); }

        [[nodiscard]] const char* getName() const final
        {
#if defined( __cpp_impl_reflection ) && __cpp_impl_reflection >= 202400L
            return std::define_static_string( std::meta::identifier_of( ^^Derived ) );
#else
            return "TEvent";
#endif
        }
    };

    class TEventDispatcher
    {
        template<typename T>
        using TEventFn = std::function<bool( T& )>;

    public:
        explicit TEventDispatcher( TEvent& p_event ) : m_event( p_event ) {}

        template<typename T>
        bool dispatch( const TEventFn<T>& p_func )
        {
            if ( m_event.type() == T::staticType() )
            {
                // Always invoke the handler; OR so a prior true is not cleared by false.
                m_event.m_handled |= p_func( *static_cast<T*>( &m_event ) );
                return true;
            }
            return false;
        }

    private:
        TEvent& m_event;
    };
}  // namespace Tomos
