#pragma once

#include "Tomos/systems/TComponent.hh"

namespace Tomos
{
    class TAssetSystem;
    class TECS;
    class TScene;
    class TSceneNode;
    class TTime;
    class TVkGpu;

    // Engine services handed to every system when its scene starts.
    struct TSystemContext
    {
        TScene*       m_scene  = nullptr;
        TVkGpu*       m_gpu    = nullptr;
        TAssetSystem* m_assets = nullptr;
        const TTime*  m_time   = nullptr;
        TECS*         m_ecs    = nullptr;
    };

    class TSystem
    {
    public:
        [[nodiscard]] virtual bool matches( const TComponent& p_component ) const = 0;

        // Pull the services this system needs; called before components attach.
        virtual void bind( const TSystemContext& /*p_ctx*/ ) {}

        virtual void earlyUpdate( float /*p_dt*/ ) {}
        virtual void update( float /*p_dt*/ ) {}
        virtual void lateUpdate( float /*p_dt*/ ) {}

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
