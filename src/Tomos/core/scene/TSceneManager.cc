#include "TSceneManager.hh"

#include "Tomos/core/app/TApplication.hh"
#include "Tomos/core/layers/TSceneLayer.hh"
#include "Tomos/gpu/vulkan/TVkGpu.hh"

namespace Tomos
{
    TSceneManager::TSceneManager() : m_scene( std::make_shared<TScene>( "Main" ) ) {}

    TSceneManager::TSceneManager( std::shared_ptr<TScene> p_initialScene ) : m_scene( std::move( p_initialScene ) ) {}

    void TSceneManager::queueScene( TSceneFactory p_factory ) { m_switchToScene = std::move( p_factory ); }

    void TSceneManager::switchPoint()
    {
        if ( !m_switchToScene ) return;

        // Align with serializer: idle, destroy components (releaseTexture) while the
        // bag is still alive, then retire bag images. Avoids dangling borrows between
        // bag.clear and clearLevel.
        TVkGpu* gpu = TApplication::get().gpu();
        if ( gpu != nullptr ) gpu->waitIdle();
        m_scene->clearLevel();
        m_scene->resources().clear( gpu );
        TAudioDevice& audio = TApplication::get().audio();
        audio.trimClips();
        audio.setWarnOnDecode( false );
        m_scene         = m_switchToScene();
        m_switchToScene = nullptr;
        TSceneLayer::startScene( *m_scene );
    }

    void TSceneManager::shutdown()
    {
        m_switchToScene = nullptr;
        if ( m_scene == nullptr ) return;

        TVkGpu* gpu = TApplication::get().gpu();
        m_scene->clearLevel();
        m_scene->resources().clear( gpu );
        // Drop ECS (mesh override materials, etc.) before TVkGpu teardown.
        m_scene.reset();
    }
}  // namespace Tomos
