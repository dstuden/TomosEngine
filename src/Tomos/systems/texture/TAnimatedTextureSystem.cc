#include "Tomos/systems/texture/TAnimatedTextureSystem.hh"

#include "Tomos/core/scene/TScene.hh"
#include "Tomos/core/scene/TSceneResourceBag.hh"
#include "Tomos/gpu/vulkan/TVkGpu.hh"

namespace Tomos
{
    void TAnimatedTextureSystem::update( float p_dt )
    {
        if ( m_gpu != nullptr && m_scene != nullptr ) m_scene->resources().tickAnimatedTextures( *m_gpu, p_dt );
    }
}  // namespace Tomos
