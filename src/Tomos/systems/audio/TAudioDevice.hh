#pragma once

#include <cstdint>
#include <glm/glm.hpp>
#include <memory>
#include <optional>
#include <string_view>

#include "Tomos/util/memory/THandle.hh"

namespace Tomos
{
    struct TVoiceTag;
    using TVoiceHandle = THandle<TVoiceTag>;

    enum class TAudioBusId : uint32_t
    {
    };
    inline constexpr TAudioBusId g_kMasterBus{ 0 };

    struct TOneShotDesc
    {
        std::optional<glm::vec3> m_position;
        float                    m_volume = 1.0f;
        float                    m_pitch  = 1.0f;
        TAudioBusId              m_bus    = g_kMasterBus;
    };

    struct TStreamDesc
    {
        float       m_volume  = 1.0f;
        bool        m_looping = true;
        TAudioBusId m_bus     = g_kMasterBus;
    };

    struct TVoiceParams
    {
        float     m_volume  = 1.0f;
        float     m_pitch   = 1.0f;
        bool      m_looping = false;
        glm::vec3 m_position{ 0.0f };
        float     m_minDistance = 1.0f;
        float     m_maxDistance = 40.0f;
    };

    class TAudioDevice
    {
    public:
        TAudioDevice();
        ~TAudioDevice();

        TAudioDevice( const TAudioDevice& )            = delete;
        TAudioDevice& operator=( const TAudioDevice& ) = delete;

        [[nodiscard]] bool isReady() const;

        bool preload( std::string_view p_clip );
        void trimClips();
        void setWarnOnDecode( bool p_warn );

        TAudioBusId                              createBus( std::string_view p_name, TAudioBusId p_parent = g_kMasterBus );
        [[nodiscard]] std::optional<TAudioBusId> findBus( std::string_view p_name ) const;
        void                                     setBusVolume( TAudioBusId p_bus, float p_volume );
        [[nodiscard]] float                      busVolume( TAudioBusId p_bus ) const;

        void playOneShot( std::string_view p_clip, const TOneShotDesc& p_desc = {} );

        [[nodiscard]] TVoiceHandle playStream( std::string_view p_path, const TStreamDesc& p_desc = {} );

        [[nodiscard]] TVoiceHandle createVoice( std::string_view p_clip, bool p_spatial, TAudioBusId p_bus );
        bool                       start( TVoiceHandle p_voice );
        void                       setParams( TVoiceHandle p_voice, const TVoiceParams& p_params );

        void               stop( TVoiceHandle p_voice );
        void               setVolume( TVoiceHandle p_voice, float p_volume );
        [[nodiscard]] bool isPlaying( TVoiceHandle p_voice ) const;

        void updateListener( const glm::vec3& p_position, const glm::vec3& p_forward, const glm::vec3& p_up );

        void tick();

        uint32_t m_maxOneShots = 32;

    private:
        struct TImpl;
        std::unique_ptr<TImpl> m_impl;
    };
}  // namespace Tomos
