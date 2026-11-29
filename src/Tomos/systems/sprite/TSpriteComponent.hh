#pragma once

#include <cstdint>
#include <glm/glm.hpp>

#include "Tomos/core/scene/TSceneResourceBag.hh"
#include "Tomos/gpu/TBillboardMode.hh"
#include "Tomos/gpu/TSpriteAlphaMode.hh"
#include "Tomos/gpu/TSpriteShadowMode.hh"
#include "Tomos/systems/TComponent.hh"
#include "Tomos/systems/asset/TAssetHandles.hh"
#include "Tomos/util/reflect/TReflectAttr.hh"

namespace Tomos
{
    class TVkGpu;

    struct TSpriteFlipbook
    {
        uint16_t m_columns    = 1;
        uint16_t m_rows       = 1;
        uint16_t m_frameCount = 0;
        float    m_fps        = 0.0f;
        float    m_phase      = 0.0f;
        bool     m_loop       = true;
    };

    // Texture from TSceneResourceBag (see TAssetHandles.hh).
    class TOMOS_ANN( Reflect::ComponentMeta{ "sprite", "Sprite" } ) TSpriteComponent : public TComponent
    {
    public:
        TSpriteComponent() = default;
        explicit TSpriteComponent( const TVkImage* p_texture ) : m_texture( p_texture ) {}

        TOMOS_ANN( Reflect::Flatten{} ) TBagAnimatedTextureRef m_animRef {};

        glm::vec2 m_size     = { 1.0f, 1.0f };
        glm::vec4 m_color    = { 1.0f, 1.0f, 1.0f, 1.0f };
        glm::vec2 m_uvMin    = { 0.0f, 0.0f };
        glm::vec2 m_uvMax    = { 1.0f, 1.0f };
        float     m_rotation = 0.0f;

        TSpriteFlipbook m_flipbook{};

        // Point of the quad that sits on the node position, in billboard space: (0.5, 0.5) =
        // centre, (0.5, 0) = bottom centre (stands on the ground). Rotation turns about it.
        glm::vec2      m_pivot   = { 0.5f, 0.5f };
        TBillboardMode m_mode    = TBillboardMode::Spherical;
        bool           m_visible = true;
        // Never moves: kept in a spatial grid. Leave false for movers.
        bool m_static = false;

        TSpriteShadowMode m_shadowMode = TSpriteShadowMode::None;
        // Contact shadow radius as a fraction of width; 0 = none.
        float m_shadowContactRadius = 0.0f;

        TSpriteAlphaMode m_alphaMode   = TSpriteAlphaMode::Cutout;
        float            m_alphaCutoff = 0.5f;

        // 0 = lit, 1 = fullbright
        TOMOS_ANN( Reflect::UiRange{ 0.0f, 1.0f } ) float m_emissive = 0.0f;

        TOMOS_ANN( Reflect::Skip{} ) const TVkImage* m_texture = nullptr;

        void syncSaveRefs( const TSceneResourceBag& p_bag ) { p_bag.fillAnimRefFromImage( m_animRef, m_texture ); }

        void rebind( TSceneResourceBag& p_bag, TVkGpu& p_gpu ) { p_bag.bindTexture( p_gpu, m_texture, m_animRef ); }
    };
}  // namespace Tomos
