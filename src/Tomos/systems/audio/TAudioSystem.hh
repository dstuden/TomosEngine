#pragma once

#include <glm/glm.hpp>
#include <unordered_map>

#include "Tomos/systems/TSystem.hh"
#include "Tomos/systems/audio/TAudioComponent.hh"
#include "Tomos/systems/audio/TAudioDevice.hh"

namespace Tomos
{
    class TSceneNode;
    class TCameraSystem;

    class TAudioSystem : public TTypedSystem<TAudioComponent>
    {
    public:
        void bind( const TSystemContext& p_ctx ) override;

        void componentCreated( TSceneNode& p_node, TComponent& p_component ) override;
        void componentDestroyed( TSceneNode& p_node, TComponent& p_component ) override;

        void lateUpdate( float p_dt ) override;

    private:
        struct TEmitter
        {
            TSceneNode*  m_node = nullptr;
            TVoiceHandle m_voice{};
            TAudioBusId  m_bus         = g_kMasterBus;
            bool         m_spatialized = false;
            bool         m_started     = false;
        };

        void stopVoice( TEmitter& p_emitter );
        bool ensureVoice( const TAudioComponent& p_comp, TEmitter& p_emitter );
        void syncListenerFromCamera();

        std::unordered_map<TAudioComponent*, TEmitter> m_emitters;

        TAudioDevice*  m_audio   = nullptr;
        TCameraSystem* m_cameras = nullptr;
        glm::vec3      m_listenerPos{ 0.0f };
        bool           m_hasListener = false;
    };
}  // namespace Tomos
