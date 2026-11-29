#pragma once

#include "Tomos/core/scene/TSceneResourceBag.hh"
#include "Tomos/systems/TComponent.hh"
#include "Tomos/systems/asset/TAssetHandles.hh"
#include "Tomos/systems/audio/TAudioClip.hh"
#include "Tomos/util/reflect/TReflectAttr.hh"

namespace Tomos
{
    class TOMOS_ANN( Reflect::ComponentMeta{ "audio", "Audio" } ) TAudioComponent : public TComponent
    {
    public:
        TAudioComponent() = default;
        explicit TAudioComponent( const TAudioClip* p_clip ) : m_clip( p_clip ) {}

        TOMOS_ANN( Reflect::Flatten{} ) TBagAudioRef m_clipRef {};

        float m_volume = 1.0f;
        float m_pitch  = 1.0f;

        float m_minDistance = 1.0f;
        float m_maxDistance = 40.0f;

        bool m_looping     = false;
        bool m_spatial     = true;
        bool m_playOnStart = false;

        std::string m_bus;

        TOMOS_ANN( Reflect::Skip{} ) const TAudioClip* m_clip = nullptr;
        TOMOS_ANN( Reflect::Skip{} ) bool m_playing           = false;
        TOMOS_ANN( Reflect::Skip{} ) bool m_restart           = false;
        TOMOS_ANN( Reflect::Skip{} ) bool m_stop              = false;

        void syncSaveRefs( const TSceneResourceBag& p_bag )
        {
            if ( !m_clipRef.empty() || m_clip == nullptr ) return;
            if ( const std::string* path = p_bag.findClipPath( m_clip ) )
                m_clipRef.m_path = *path;
            else if ( !m_clip->m_path.empty() )
                m_clipRef.m_path = m_clip->m_path;
            m_clipRef.m_name = m_clip->m_name;
        }

        void rebind( TSceneResourceBag& p_bag )
        {
            if ( m_clipRef.empty() )
            {
                m_clip = nullptr;
                return;
            }
            m_clip = p_bag.getOrCreateClip( m_clipRef.m_path, m_clipRef.m_name );
        }

        void play( bool p_restart = true )
        {
            m_playing = m_clip != nullptr;
            m_restart = p_restart;
        }

        void stop()
        {
            m_playing = false;
            m_restart = false;
            m_stop    = true;
        }
    };
}  // namespace Tomos
