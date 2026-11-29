#pragma once

#include <cstddef>
#include <stdexcept>
#include <string_view>

namespace Tomos
{
    class TEvent;
    class TScene;
    class TSceneNode;
    class TScriptSystem;

    // Serialized by the name it was registered under (TScriptRegistry::registerType<T>).
    class TScript
    {
    public:
        virtual ~TScript() = default;

        TScript( const TScript& )            = delete;
        TScript& operator=( const TScript& ) = delete;

        // Registered type name; empty = not serialized.
        [[nodiscard]] virtual std::string_view typeName() const;

        virtual void onAttach() {}
        virtual void onStart() {}

        virtual void onDetach() {}

        virtual void earlyUpdate( float /*p_dt*/ ) {}
        virtual void update( float /*p_dt*/ ) {}
        virtual void lateUpdate( float /*p_dt*/ ) {}

        virtual void fixedUpdate( float /*p_dt*/ ) {}

        virtual void onEvent( TEvent& /*p_event*/ ) {}

        // Throws if called before onAttach.
        [[nodiscard]] TSceneNode& node() const
        {
            if ( m_node == nullptr ) throw std::runtime_error( "[TScript] node() called while script is not attached" );
            return *m_node;
        }

        // Throws if called before onAttach.
        [[nodiscard]] TScene& scene() const
        {
            if ( m_scene == nullptr ) throw std::runtime_error( "[TScript] scene() called while script is not attached" );
            return *m_scene;
        }

    protected:
        TScript() = default;

    private:
        friend class TScriptSystem;
        TSceneNode* m_node         = nullptr;
        TScene*     m_scene        = nullptr;
        size_t      m_slot         = 0;
        bool        m_pendingStart = false;
        bool        m_started      = false;
    };
}  // namespace Tomos
