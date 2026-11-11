#pragma once

#include <glm/glm.hpp>

#include "Tomos/util/reflect/TReflectAttr.hh"

namespace Tomos
{
    // Display-space color grade applied by the tonemap pass. Neutral by default.
    struct TColorGrade
    {
        TOMOS_ANN( Reflect::UiRange{ 0.0f, 8.0f } ) float m_exposure   = 1.0f;
        TOMOS_ANN( Reflect::UiRange{ 0.0f, 2.0f } ) float m_contrast   = 1.0f;
        TOMOS_ANN( Reflect::UiRange{ 0.0f, 2.0f } ) float m_saturation = 1.0f;
        TOMOS_ANN( Reflect::UiColor{} ) glm::vec3 m_lift { 0.0f };  // raises shadows toward this color
        TOMOS_ANN( Reflect::UiColor{} ) glm::vec3 m_gamma { 1.0f };  // midtones (>1 brightens)
        TOMOS_ANN( Reflect::UiColor{} ) glm::vec3 m_gain { 1.0f };  // highlights
        TOMOS_ANN( Reflect::UiRange{ 0.0f, 1.0f } ) float m_vignette = 0.0f;

        [[nodiscard]] static TColorGrade mix( const TColorGrade& p_a, const TColorGrade& p_b, float p_t )
        {
            return { glm::mix( p_a.m_exposure, p_b.m_exposure, p_t ),     glm::mix( p_a.m_contrast, p_b.m_contrast, p_t ),
                     glm::mix( p_a.m_saturation, p_b.m_saturation, p_t ), glm::mix( p_a.m_lift, p_b.m_lift, p_t ),
                     glm::mix( p_a.m_gamma, p_b.m_gamma, p_t ),           glm::mix( p_a.m_gain, p_b.m_gain, p_t ),
                     glm::mix( p_a.m_vignette, p_b.m_vignette, p_t ) };
        }
    };
}  // namespace Tomos
