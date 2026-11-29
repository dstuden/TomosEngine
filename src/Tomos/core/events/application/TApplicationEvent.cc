#include "TApplicationEvent.hh"

#include <format>
#include <sstream>

namespace Tomos
{
    std::string TWindowResizeEvent::toString() const
    {
        std::stringstream ss;
        ss << "TWindowResizeEvent: " << m_width << ", " << m_height;
        return ss.str();
    }

    std::string TWindowFocusEvent::toString() const { return m_focused ? "TWindowFocusEvent: focused" : "TWindowFocusEvent: lost"; }

    std::string TFileDropEvent::toString() const { return std::format( "TFileDropEvent: {} file(s)", m_paths.size() ); }

    std::string TGamepadConnectionEvent::toString() const
    {
        return std::format( "TGamepadConnectionEvent: {} {}", m_joystick, m_connected ? "connected" : "disconnected" );
    }
}  // namespace Tomos
