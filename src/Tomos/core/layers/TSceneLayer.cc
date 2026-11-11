#include "Tomos/core/layers/TSceneLayer.hh"

#include "Tomos/core/app/TApplication.hh"
#include "Tomos/gpu/vulkan/TVkGpu.hh"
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
#include "Tomos/util/profile/TProfile.hh"

namespace Tomos
{
    TSceneLayer::TSceneLayer( std::string p_name ) : TLayer( std::move( p_name ) ) {}

    TScene& TSceneLayer::scene() { return TApplication::get().sceneManager().scene(); }

    void TSceneLayer::registerDefaultSystems( TScene& p_scene )
    {
        auto& ecs = p_scene.ecs();
        if ( ecs.maybeGetSystem<TScriptSystem>() == nullptr ) ecs.addSystem( std::make_unique<TScriptSystem>() );
        // Physics after scripts so gameplay can apply forces in the same frame.
        if ( ecs.maybeGetSystem<TPhysicsSystem>() == nullptr ) ecs.addSystem( std::make_unique<TPhysicsSystem>() );
        if ( ecs.maybeGetSystem<TAnimationSystem>() == nullptr ) ecs.addSystem( std::make_unique<TAnimationSystem>() );
        if ( ecs.maybeGetSystem<TAnimatedTextureSystem>() == nullptr ) ecs.addSystem( std::make_unique<TAnimatedTextureSystem>() );
        if ( ecs.maybeGetSystem<TCameraSystem>() == nullptr ) ecs.addSystem( std::make_unique<TCameraSystem>() );
        if ( ecs.maybeGetSystem<TMeshSystem>() == nullptr ) ecs.addSystem( std::make_unique<TMeshSystem>() );
        if ( ecs.maybeGetSystem<TLightSystem>() == nullptr ) ecs.addSystem( std::make_unique<TLightSystem>() );
        if ( ecs.maybeGetSystem<TColorGradeSystem>() == nullptr ) ecs.addSystem( std::make_unique<TColorGradeSystem>() );
        if ( ecs.maybeGetSystem<TSpriteSystem>() == nullptr ) ecs.addSystem( std::make_unique<TSpriteSystem>() );
        if ( ecs.maybeGetSystem<TSpriteRigSystem>() == nullptr ) ecs.addSystem( std::make_unique<TSpriteRigSystem>() );
        if ( ecs.maybeGetSystem<TParticleSystem>() == nullptr ) ecs.addSystem( std::make_unique<TParticleSystem>() );
        if ( ecs.maybeGetSystem<TAudioSystem>() == nullptr ) ecs.addSystem( std::make_unique<TAudioSystem>() );

        const TSystemContext ctx{ .m_scene  = &p_scene,
                                  .m_gpu    = TApplication::get().gpu(),
                                  .m_assets = &TApplication::get().assetSystem(),
                                  .m_time   = &TApplication::get().time(),
                                  .m_ecs    = &ecs };
        for ( const auto& system : ecs.systems() ) system->bind( ctx );
    }

    void TSceneLayer::startScene( TScene& p_scene )
    {
        registerDefaultSystems( p_scene );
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
        auto& sc  = scene();
        auto& ecs = sc.ecs();

        const bool simulating = TApplication::get().sceneManager().isSimulationPlaying();

        // earlyUpdate -> update -> computeTransforms -> lateUpdate; populate runs in onRender.
        // Paused: only animation, animated textures, camera, bones and the sprite grid tick
        // so the editor viewport stays live. Scripts, physics and audio are sim-only.
        if ( simulating )
        {
            ecs.earlyUpdate( p_dt );
            ecs.update( p_dt );
        }
        else
        {
            if ( auto* anim = ecs.maybeGetSystem<TAnimationSystem>() ) anim->update( p_dt );
            if ( auto* animTex = ecs.maybeGetSystem<TAnimatedTextureSystem>() ) animTex->update( p_dt );
        }
        sc.computeTransforms();
        if ( simulating )
            ecs.lateUpdate( p_dt );
        else
        {
            if ( auto* cam = ecs.maybeGetSystem<TCameraSystem>() ) cam->lateUpdate( p_dt );
            if ( auto* mesh = ecs.maybeGetSystem<TMeshSystem>() ) mesh->lateUpdate( p_dt );
            if ( auto* sprites = ecs.maybeGetSystem<TSpriteSystem>() ) sprites->lateUpdate( p_dt );
        }

        m_lastDt = p_dt;
    }

    void TSceneLayer::onRender()
    {
        TVkGpu* gpu = TApplication::get().gpu();
        if ( gpu == nullptr ) return;

        auto& sc  = scene();
        auto& ecs = sc.ecs();

        // Pick up TRS edits from overlays that ran after onUpdate.
        sc.computeTransforms();

        auto&       state      = gpu->frameState();
        const float aspect     = gpu->renderAspectRatio();
        const bool  simulating = TApplication::get().sceneManager().isSimulationPlaying();
        state.m_time           = TApplication::get().time().elapsed();
        state.m_dt             = TApplication::get().time().realDt();
        {
            TOMOS_PROFILE_SCOPE( "Populate.Camera" );
            ecs.getSystem<TCameraSystem>().populate( state, aspect );
        }
        {
            TOMOS_PROFILE_SCOPE( "Populate.Mesh" );
            ecs.getSystem<TMeshSystem>().populate( state );
        }
        {
            TOMOS_PROFILE_SCOPE( "Populate.Light" );
            ecs.getSystem<TLightSystem>().populate( state );
            ecs.getSystem<TColorGradeSystem>().populate( state );
        }
        {
            TOMOS_PROFILE_SCOPE( "Populate.Sprite" );
            ecs.getSystem<TSpriteSystem>().populate( state );
            ecs.getSystem<TSpriteRigSystem>().populate( state );  // appends after the sprite system
        }
        {
            TOMOS_PROFILE_SCOPE( "Populate.Particle" );
            ecs.getSystem<TParticleSystem>().populate( state, simulating ? m_lastDt : 0.0f );
        }

        gpu->render();
    }

    void TSceneLayer::onEvent( TEvent& /*p_event*/ ) {}
}  // namespace Tomos
