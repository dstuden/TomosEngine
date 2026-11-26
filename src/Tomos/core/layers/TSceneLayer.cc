#include "Tomos/core/layers/TSceneLayer.hh"

#include <memory>

#include "Tomos/core/app/TApplication.hh"
#include "Tomos/gpu/vulkan/TVkGpu.hh"
#include "Tomos/systems/TSystemOrder.hh"
#include "Tomos/systems/animation/TAnimationSystem.hh"
#include "Tomos/systems/asset/TAssetSystem.hh"
#include "Tomos/systems/audio/TAudioSystem.hh"
#include "Tomos/systems/camera/TCameraSystem.hh"
#include "Tomos/systems/light/TLightSystem.hh"
#include "Tomos/systems/mesh/TMeshSystem.hh"
#include "Tomos/systems/particle/TParticleSystem.hh"
#include "Tomos/systems/physics/TPhysicsSystem.hh"
#include "Tomos/systems/post/TColorGradeSystem.hh"
#include "Tomos/systems/script/TScriptSystem.hh"
#include "Tomos/systems/sprite/TSpriteSystem.hh"
#include "Tomos/systems/spriterig/TSpriteRigSystem.hh"
#include "Tomos/systems/texture/TAnimatedTextureSystem.hh"

namespace Tomos
{
    namespace
    {
        template<typename T>
        void ensure( TECS& p_ecs, int32_t p_order )
        {
            if ( p_ecs.maybeGetSystem<T>() == nullptr ) p_ecs.addSystem( std::make_unique<T>(), p_order );
        }
    }  // namespace

    TSceneLayer::TSceneLayer( std::string p_name ) : TLayer( std::move( p_name ) ) {}

    TScene& TSceneLayer::scene() { return TApplication::get().sceneManager().scene(); }

    void TSceneLayer::registerDefaultSystems( TScene& p_scene )
    {
        TECS& ecs = p_scene.ecs();
        ensure<TScriptSystem>( ecs, TSystemOrder::g_script );
        ensure<TPhysicsSystem>( ecs, TSystemOrder::g_physics );
        ensure<TAnimationSystem>( ecs, TSystemOrder::g_animation );
        ensure<TAnimatedTextureSystem>( ecs, TSystemOrder::g_animatedTexture );
        ensure<TCameraSystem>( ecs, TSystemOrder::g_camera );
        ensure<TMeshSystem>( ecs, TSystemOrder::g_mesh );
        ensure<TLightSystem>( ecs, TSystemOrder::g_light );
        ensure<TColorGradeSystem>( ecs, TSystemOrder::g_colorGrade );
        ensure<TSpriteSystem>( ecs, TSystemOrder::g_sprite );
        ensure<TSpriteRigSystem>( ecs, TSystemOrder::g_spriteRig );
        ensure<TParticleSystem>( ecs, TSystemOrder::g_particle );
        ensure<TAudioSystem>( ecs, TSystemOrder::g_audio );
    }

    void TSceneLayer::startScene( TScene& p_scene )
    {
        TApplication& app = TApplication::get();
        TECS&         ecs = p_scene.ecs();

        p_scene.registerSystemsOnce();
        registerDefaultSystems( p_scene );
        ecs.bind( { .m_scene = &p_scene, .m_gpu = app.gpu(), .m_assets = &app.assetSystem(), .m_time = &app.time(), .m_ecs = &ecs, .m_audio = &app.audio() } );
        p_scene.activate();
        p_scene.notifySystemsReady();
    }

    void TSceneLayer::onAttach() { startScene( scene() ); }

    void TSceneLayer::onDetach()
    {
        if ( auto scene = TApplication::get().sceneManager().scenePtr() ) scene->deactivate();
    }

    void TSceneLayer::onUpdate( float p_dt )
    {
        auto&      sc         = scene();
        auto&      ecs        = sc.ecs();
        const bool simulating = TApplication::get().sceneManager().isSimulationPlaying();

        // earlyUpdate -> update -> computeTransforms -> lateUpdate; populate runs in onRender.
        ecs.earlyUpdate( p_dt, simulating );
        ecs.update( p_dt, simulating );
        sc.computeTransforms();
        ecs.lateUpdate( p_dt, simulating );

        m_lastDt = p_dt;
    }

    void TSceneLayer::onRender()
    {
        TVkGpu* gpu = TApplication::get().gpu();
        if ( gpu == nullptr ) return;

        auto& sc = scene();

        // Pick up TRS edits from overlays that ran after onUpdate.
        sc.computeTransforms();

        auto&      state      = gpu->frameState();
        const bool simulating = TApplication::get().sceneManager().isSimulationPlaying();
        state.m_time          = TApplication::get().time().elapsed();
        state.m_dt            = TApplication::get().time().realDt();
        state.beginPopulate();
        sc.ecs().populate( state, { .m_aspect = gpu->renderAspectRatio(), .m_simDt = simulating ? m_lastDt : 0.0f } );

        gpu->render();
    }

    void TSceneLayer::onEvent( TEvent& p_event )
    {
        if ( TApplication::get().sceneManager().isSimulationPlaying() ) scene().ecs().dispatchEvent( p_event );
    }
}  // namespace Tomos
