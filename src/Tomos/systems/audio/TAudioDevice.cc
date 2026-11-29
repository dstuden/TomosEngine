#include "Tomos/systems/audio/TAudioDevice.hh"

#include <miniaudio.h>
#include <ranges>
#include <string>
#include <utility>
#include <vector>

#include "Tomos/util/hash/TStringHash.hh"
#include "Tomos/util/logger/TLogger.hh"
#include "Tomos/util/memory/TPool.hh"
#include "Tomos/util/path/TPath.hh"

namespace Tomos
{
    struct TAudioDevice::TImpl
    {
        struct TSound
        {
            ma_sound m_sound{};
            TSound*  m_clip   = nullptr;
            uint32_t m_voices = 0;
        };

        struct TBus
        {
            std::string    m_name;
            ma_sound_group m_group{};
        };

        ma_engine                           m_engine{};
        bool                                m_ready        = false;
        bool                                m_warnOnDecode = false;
        TStringMap<std::unique_ptr<TSound>> m_clips;
        std::vector<std::unique_ptr<TBus>>  m_buses;
        TStringMap<TAudioBusId>             m_busByName;
        TPool<TSound, TVoiceTag>            m_voices;
        std::vector<TVoiceHandle>           m_oneShots;
        std::vector<TVoiceHandle>           m_streams;

        [[nodiscard]] TBus* bus( TAudioBusId p_bus ) const
        {
            const auto index = std::to_underlying( p_bus );
            return index < m_buses.size() ? m_buses[ index ].get() : nullptr;
        }

        ma_sound_group* group( TAudioBusId p_bus )
        {
            TBus* found = bus( p_bus );
            return &( found != nullptr ? found : m_buses.front().get() )->m_group;
        }

        TSound* clip( std::string_view p_path )
        {
            if ( !m_ready || p_path.empty() ) return nullptr;
            if ( const auto it = m_clips.find( p_path ); it != m_clips.end() ) return it->second.get();

            if ( m_warnOnDecode ) TLOG_WARN_ONCE() << "[TAudioDevice] '" << p_path << "' decoded during play; preload clips while loading";
            auto              cached   = std::make_unique<TSound>();
            const std::string resolved = TPath::resolveString( std::string( p_path ) );
            const ma_result   result   = ma_sound_init_from_file( &m_engine, resolved.c_str(), MA_SOUND_FLAG_DECODE | MA_SOUND_FLAG_NO_SPATIALIZATION, nullptr,
                                                                  nullptr, &cached->m_sound );
            if ( result != MA_SUCCESS )
            {
                TLOG_ERROR() << "[TAudioDevice] Failed to load '" << p_path << "' (" << static_cast<int>( result ) << ")";
                cached.reset();
            }
            return m_clips.emplace( std::string( p_path ), std::move( cached ) ).first->second.get();
        }

        TVoiceHandle newVoice( TSound& p_clip, std::string_view p_name, bool p_spatial, TAudioBusId p_bus )
        {
            const TVoiceHandle handle = m_voices.create();
            TSound&            voice  = *m_voices.get( handle );
            const ma_uint32    flags  = p_spatial ? 0 : MA_SOUND_FLAG_NO_SPATIALIZATION;
            const ma_result    result = ma_sound_init_copy( &m_engine, &p_clip.m_sound, flags, group( p_bus ), &voice.m_sound );
            if ( result != MA_SUCCESS )
            {
                TLOG_ERROR() << "[TAudioDevice] Failed to instance '" << p_name << "' (" << static_cast<int>( result ) << ")";
                m_voices.destroy( handle );
                return {};
            }
            if ( p_spatial ) ma_sound_set_attenuation_model( &voice.m_sound, ma_attenuation_model_linear );
            voice.m_clip = &p_clip;
            ++p_clip.m_voices;
            return handle;
        }

        void release( TVoiceHandle p_voice )
        {
            TSound* voice = m_voices.get( p_voice );
            if ( voice == nullptr ) return;
            if ( voice->m_clip != nullptr ) --voice->m_clip->m_voices;
            ma_sound_uninit( &voice->m_sound );
            m_voices.destroy( p_voice );
        }
    };

    TAudioDevice::TAudioDevice() : m_impl( std::make_unique<TImpl>() )
    {
        ma_engine_config config = ma_engine_config_init();
        // One listener; Y-up world to match the rest of Tomos / glTF.
        config.listenerCount = 1;

        const ma_result result = ma_engine_init( &config, &m_impl->m_engine );
        if ( result != MA_SUCCESS )
        {
            TLOG_ERROR() << "[TAudioDevice] ma_engine_init failed (" << static_cast<int>( result ) << ")";
            return;
        }
        ma_engine_listener_set_world_up( &m_impl->m_engine, 0, 0.0f, 1.0f, 0.0f );

        auto master    = std::make_unique<TImpl::TBus>();
        master->m_name = "master";
        if ( ma_sound_group_init( &m_impl->m_engine, 0, nullptr, &master->m_group ) != MA_SUCCESS )
        {
            TLOG_ERROR() << "[TAudioDevice] Failed to create the master bus";
            ma_engine_uninit( &m_impl->m_engine );
            return;
        }
        m_impl->m_busByName.emplace( master->m_name, g_kMasterBus );
        m_impl->m_buses.push_back( std::move( master ) );
        m_impl->m_ready = true;
    }

    TAudioDevice::~TAudioDevice()
    {
        if ( !m_impl->m_ready ) return;

        m_impl->m_voices.forEach( []( TVoiceHandle /*p_handle*/, TImpl::TSound& p_voice ) { ma_sound_uninit( &p_voice.m_sound ); } );
        m_impl->m_voices.clear();
        for ( auto& clip : m_impl->m_clips | std::views::values )
            if ( clip != nullptr ) ma_sound_uninit( &clip->m_sound );
        for ( const auto& bus : std::views::reverse( m_impl->m_buses ) ) ma_sound_group_uninit( &bus->m_group );
        ma_engine_uninit( &m_impl->m_engine );
    }

    bool TAudioDevice::isReady() const { return m_impl->m_ready; }

    bool TAudioDevice::preload( std::string_view p_clip ) { return m_impl->clip( p_clip ) != nullptr; }

    void TAudioDevice::trimClips()
    {
        std::erase_if( m_impl->m_clips,
                       []( const auto& p_entry )
                       {
                           TImpl::TSound* clip = p_entry.second.get();
                           if ( clip == nullptr ) return true;
                           if ( clip->m_voices > 0 ) return false;
                           ma_sound_uninit( &clip->m_sound );
                           return true;
                       } );
    }

    void TAudioDevice::setWarnOnDecode( bool p_warn ) { m_impl->m_warnOnDecode = p_warn; }

    TAudioBusId TAudioDevice::createBus( std::string_view p_name, TAudioBusId p_parent )
    {
        if ( const auto existing = findBus( p_name ) ) return *existing;
        TImpl& impl = *m_impl;
        if ( !impl.m_ready ) return g_kMasterBus;

        auto bus    = std::make_unique<TImpl::TBus>();
        bus->m_name = p_name;
        if ( ma_sound_group_init( &impl.m_engine, 0, impl.group( p_parent ), &bus->m_group ) != MA_SUCCESS )
        {
            TLOG_ERROR() << "[TAudioDevice] Failed to create bus '" << p_name << "'";
            return g_kMasterBus;
        }
        const auto id = TAudioBusId{ static_cast<uint32_t>( impl.m_buses.size() ) };
        impl.m_busByName.emplace( bus->m_name, id );
        impl.m_buses.push_back( std::move( bus ) );
        return id;
    }

    std::optional<TAudioBusId> TAudioDevice::findBus( std::string_view p_name ) const
    {
        const auto it = m_impl->m_busByName.find( p_name );
        if ( it == m_impl->m_busByName.end() ) return std::nullopt;
        return it->second;
    }

    void TAudioDevice::setBusVolume( TAudioBusId p_bus, float p_volume )
    {
        if ( TImpl::TBus* bus = m_impl->bus( p_bus ) ) ma_sound_group_set_volume( &bus->m_group, p_volume );
    }

    float TAudioDevice::busVolume( TAudioBusId p_bus ) const
    {
        const TImpl::TBus* bus = m_impl->bus( p_bus );
        return bus != nullptr ? ma_sound_group_get_volume( &bus->m_group ) : 0.0f;
    }

    void TAudioDevice::playOneShot( std::string_view p_clip, const TOneShotDesc& p_desc )
    {
        TImpl&         impl = *m_impl;
        TImpl::TSound* clip = m_maxOneShots > 0 ? impl.clip( p_clip ) : nullptr;
        if ( clip == nullptr ) return;
        if ( impl.m_oneShots.size() >= m_maxOneShots )
        {
            impl.release( impl.m_oneShots.front() );
            impl.m_oneShots.erase( impl.m_oneShots.begin() );
        }

        const TVoiceHandle handle = impl.newVoice( *clip, p_clip, p_desc.m_position.has_value(), p_desc.m_bus );
        TImpl::TSound*     voice  = impl.m_voices.get( handle );
        if ( voice == nullptr ) return;
        ma_sound_set_volume( &voice->m_sound, p_desc.m_volume );
        ma_sound_set_pitch( &voice->m_sound, p_desc.m_pitch );
        if ( p_desc.m_position ) ma_sound_set_position( &voice->m_sound, p_desc.m_position->x, p_desc.m_position->y, p_desc.m_position->z );
        if ( ma_sound_start( &voice->m_sound ) != MA_SUCCESS )
        {
            impl.release( handle );
            return;
        }
        impl.m_oneShots.push_back( handle );
    }

    TVoiceHandle TAudioDevice::playStream( std::string_view p_path, const TStreamDesc& p_desc )
    {
        TImpl& impl = *m_impl;
        if ( !impl.m_ready || p_path.empty() ) return {};

        const TVoiceHandle handle   = impl.m_voices.create();
        ma_sound&          sound    = impl.m_voices.get( handle )->m_sound;
        const std::string  resolved = TPath::resolveString( std::string( p_path ) );
        const ma_result    result   = ma_sound_init_from_file( &impl.m_engine, resolved.c_str(), MA_SOUND_FLAG_STREAM | MA_SOUND_FLAG_NO_SPATIALIZATION,
                                                               impl.group( p_desc.m_bus ), nullptr, &sound );
        if ( result != MA_SUCCESS )
        {
            TLOG_ERROR() << "[TAudioDevice] Failed to stream '" << p_path << "' (" << static_cast<int>( result ) << ")";
            impl.m_voices.destroy( handle );
            return {};
        }
        ma_sound_set_volume( &sound, p_desc.m_volume );
        ma_sound_set_looping( &sound, p_desc.m_looping ? MA_TRUE : MA_FALSE );
        if ( ma_sound_start( &sound ) != MA_SUCCESS )
        {
            impl.release( handle );
            return {};
        }
        impl.m_streams.push_back( handle );
        return handle;
    }

    TVoiceHandle TAudioDevice::createVoice( std::string_view p_clip, bool p_spatial, TAudioBusId p_bus )
    {
        TImpl::TSound* clip = m_impl->clip( p_clip );
        return clip != nullptr ? m_impl->newVoice( *clip, p_clip, p_spatial, p_bus ) : TVoiceHandle{};
    }

    bool TAudioDevice::start( TVoiceHandle p_voice )
    {
        TImpl::TSound* voice = m_impl->m_voices.get( p_voice );
        if ( voice == nullptr ) return false;
        const ma_result result = ma_sound_start( &voice->m_sound );
        if ( result != MA_SUCCESS ) TLOG_ERROR() << "[TAudioDevice] ma_sound_start failed (" << static_cast<int>( result ) << ")";
        return result == MA_SUCCESS;
    }

    void TAudioDevice::setParams( TVoiceHandle p_voice, const TVoiceParams& p_params )
    {
        TImpl::TSound* voice = m_impl->m_voices.get( p_voice );
        if ( voice == nullptr ) return;
        ma_sound& sound = voice->m_sound;
        ma_sound_set_volume( &sound, p_params.m_volume );
        ma_sound_set_pitch( &sound, p_params.m_pitch );
        ma_sound_set_looping( &sound, p_params.m_looping ? MA_TRUE : MA_FALSE );
        if ( ma_sound_is_spatialization_enabled( &sound ) == MA_TRUE )
        {
            ma_sound_set_position( &sound, p_params.m_position.x, p_params.m_position.y, p_params.m_position.z );
            ma_sound_set_min_distance( &sound, p_params.m_minDistance );
            ma_sound_set_max_distance( &sound, p_params.m_maxDistance );
        }
    }

    void TAudioDevice::stop( TVoiceHandle p_voice ) { m_impl->release( p_voice ); }

    void TAudioDevice::setVolume( TVoiceHandle p_voice, float p_volume )
    {
        if ( TImpl::TSound* voice = m_impl->m_voices.get( p_voice ) ) ma_sound_set_volume( &voice->m_sound, p_volume );
    }

    bool TAudioDevice::isPlaying( TVoiceHandle p_voice ) const
    {
        const TImpl::TSound* voice = std::as_const( m_impl->m_voices ).get( p_voice );
        return voice != nullptr && ma_sound_is_playing( &voice->m_sound ) == MA_TRUE;
    }

    void TAudioDevice::updateListener( const glm::vec3& p_position, const glm::vec3& p_forward, const glm::vec3& p_up )
    {
        if ( !m_impl->m_ready ) return;
        ma_engine* engine = &m_impl->m_engine;
        ma_engine_listener_set_position( engine, 0, p_position.x, p_position.y, p_position.z );

        const glm::vec3 forward = glm::dot( p_forward, p_forward ) < 1e-8f ? glm::vec3( 0.0f, 0.0f, -1.0f ) : glm::normalize( p_forward );
        const glm::vec3 up      = glm::dot( p_up, p_up ) < 1e-8f ? glm::vec3( 0.0f, 1.0f, 0.0f ) : glm::normalize( p_up );
        ma_engine_listener_set_direction( engine, 0, forward.x, forward.y, forward.z );
        ma_engine_listener_set_world_up( engine, 0, up.x, up.y, up.z );
    }

    void TAudioDevice::tick()
    {
        TImpl&     impl     = *m_impl;
        const auto finished = [ &impl ]( TVoiceHandle p_voice )
        {
            const TImpl::TSound* voice = impl.m_voices.get( p_voice );
            if ( voice != nullptr && ma_sound_is_playing( &voice->m_sound ) == MA_TRUE ) return false;
            impl.release( p_voice );
            return true;
        };
        std::erase_if( impl.m_oneShots, finished );
        std::erase_if( impl.m_streams, finished );
    }
}  // namespace Tomos
