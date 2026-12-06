#pragma once

#include <cstdint>
#include <glm/glm.hpp>
#include <span>
#include <utility>
#include <vector>

#include "Tomos/systems/sprite/TSpriteComponent.hh"

namespace Tomos
{
    class TSpriteInstancesComponent : public TSpriteComponent
    {
    public:
        using TSpriteComponent::TSpriteComponent;

        void setPositions( std::vector<glm::vec3> p_positions )
        {
            m_positions = std::move( p_positions );
            ++m_revision;
        }

        [[nodiscard]] std::span<const glm::vec3> positions() const { return m_positions; }

        // Bumped by setPositions; TSpriteSystem caches bounds per revision.
        [[nodiscard]] uint32_t revision() const { return m_revision; }

    private:
        std::vector<glm::vec3> m_positions;
        uint32_t               m_revision = 0;
    };
}  // namespace Tomos
