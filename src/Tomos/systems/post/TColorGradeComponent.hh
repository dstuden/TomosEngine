#pragma once

#include "Tomos/gpu/TColorGrade.hh"
#include "Tomos/systems/TComponent.hh"
#include "Tomos/util/reflect/TReflectAttr.hh"

namespace Tomos
{
    // Scene color grade; overrides the tonemap's own grade while enabled.
    class TOMOS_ANN( Reflect::ComponentMeta{ "colorGrade", "Color Grade" } ) TColorGradeComponent : public TComponent, public TColorGrade
    {
    public:
        bool m_enabled = true;

        [[nodiscard]] const TColorGrade& grade() const { return *this; }
        void                             setGrade( const TColorGrade& p_grade ) { static_cast<TColorGrade&>( *this ) = p_grade; }
    };
}  // namespace Tomos
