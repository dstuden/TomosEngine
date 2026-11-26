#pragma once

#include <cstdint>
#include <type_traits>
#include <utility>

#include "Tomos/systems/TComponent.hh"

namespace Tomos
{
    class TAssetSystem;
    class TAudioDevice;
    class TECS;
    class TEvent;
    class TScene;
    class TSceneNode;
    class TTime;
    class TVkGpu;
    struct TFrameState;

    // Engine services handed to every system when its scene starts.
    struct TSystemContext
    {
        TScene*       m_scene  = nullptr;
        TVkGpu*       m_gpu    = nullptr;
        TAssetSystem* m_assets = nullptr;
        const TTime*  m_time   = nullptr;
        TECS*         m_ecs    = nullptr;
        TAudioDevice* m_audio  = nullptr;
    };

    struct TPopulateCtx
    {
        float m_aspect = 1.0f;
        float m_simDt  = 0.0f;
    };

    enum class TSystemPhase : uint8_t
    {
        Early  = 1,
        Update = 2,
        Late   = 4,
    };

    using TSystemPhaseMask = std::underlying_type_t<TSystemPhase>;

    [[nodiscard]] constexpr TSystemPhaseMask phaseMask( TSystemPhase p_phase ) { return std::to_underlying( p_phase ); }

    class TSystem
    {
    public:
        [[nodiscard]] virtual bool matches( const TComponent& p_component ) const = 0;

        // Pull the services this system needs; called before components attach.
        virtual void bind( const TSystemContext& /*p_ctx*/ ) {}

        virtual void earlyUpdate( float /*p_dt*/ ) {}
        virtual void update( float /*p_dt*/ ) {}
        virtual void lateUpdate( float /*p_dt*/ ) {}

        virtual void populate( TFrameState& /*p_state*/, const TPopulateCtx& /*p_ctx*/ ) {}

        virtual void fixedUpdate( float /*p_dt*/ ) {}

        virtual void onEvent( TEvent& /*p_event*/ ) {}

        [[nodiscard]] virtual TSystemPhaseMask pausedPhases() const { return 0; }

        virtual void componentCreated( TSceneNode& p_node, TComponent& p_component ) {}
        virtual void componentDestroyed( TSceneNode& p_node, TComponent& p_component ) {}

        virtual ~TSystem() = default;
    };

    template<typename T>
    class TTypedSystem : public TSystem
    {
    public:
        [[nodiscard]] bool matches( const TComponent& p_component ) const override { return dynamic_cast<const T*>( &p_component ) != nullptr; }
    };
}  // namespace Tomos
