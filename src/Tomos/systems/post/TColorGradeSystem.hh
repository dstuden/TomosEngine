#pragma once

#include <unordered_set>

#include "Tomos/gpu/vulkan/TVkPass.hh"
#include "Tomos/systems/TSystem.hh"
#include "Tomos/systems/post/TColorGradeComponent.hh"

namespace Tomos
{
    // Publishes the scene's color grade into the frame state.
    class TColorGradeSystem : public TTypedSystem<TColorGradeComponent>
    {
    public:
        void componentCreated( TSceneNode& /*p_node*/, TComponent& p_component ) override
        {
            m_grades.insert( &dynamic_cast<TColorGradeComponent&>( p_component ) );
        }
        void componentDestroyed( TSceneNode& /*p_node*/, TComponent& p_component ) override
        {
            m_grades.erase( &dynamic_cast<TColorGradeComponent&>( p_component ) );
        }

        void populate( TFrameState& p_state ) const
        {
            p_state.m_grade.reset();
            for ( const TColorGradeComponent* g : m_grades )
            {
                if ( !g->m_enabled ) continue;
                p_state.m_grade = g->grade();
                return;
            }
        }

    private:
        std::unordered_set<TColorGradeComponent*> m_grades;
    };
}  // namespace Tomos
