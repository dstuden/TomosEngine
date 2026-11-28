#pragma once

#include <algorithm>
#include <cmath>
#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>
#include <optional>

#include "Tomos/util/math/TRay.hh"

namespace Tomos::PhysicsShapes
{
    inline constexpr float g_kEpsilon = 1e-6f;

    [[nodiscard]] inline glm::vec3 obbWorldHalfExtents( const glm::quat& p_rot, const glm::vec3& p_localHalf )
    {
        const glm::mat3 r = glm::mat3_cast( p_rot );
        return glm::abs( r[ 0 ] ) * p_localHalf.x + glm::abs( r[ 1 ] ) * p_localHalf.y + glm::abs( r[ 2 ] ) * p_localHalf.z;
    }

    // Abs so mirrored scales still produce a positive volume.
    [[nodiscard]] inline glm::vec3 scaledHalfExtents( const glm::vec3& p_localHalf, const glm::vec3& p_scale ) { return glm::abs( p_localHalf * p_scale ); }

    [[nodiscard]] inline float scaledRadius( float p_localRadius, const glm::vec3& p_scale )
    {
        const glm::vec3 a = glm::abs( p_scale );
        return p_localRadius * std::max( { a.x, a.y, a.z } );
    }

    // Circular cross-section: ignore Y so non-uniform height does not inflate radius.
    [[nodiscard]] inline float scaledRadialRadius( float p_localRadius, const glm::vec3& p_scale )
    {
        const glm::vec3 a = glm::abs( p_scale );
        return p_localRadius * std::max( a.x, a.z );
    }

    [[nodiscard]] inline float scaledHalfHeight( float p_localHalfHeight, const glm::vec3& p_scale ) { return p_localHalfHeight * std::abs( p_scale.y ); }

    [[nodiscard]] inline float supportAlongNormal( const glm::mat3& p_r, const glm::vec3& p_half, const glm::vec3& p_normal )
    {
        return p_half.x * std::abs( glm::dot( p_r[ 0 ], p_normal ) ) + p_half.y * std::abs( glm::dot( p_r[ 1 ], p_normal ) ) +
               p_half.z * std::abs( glm::dot( p_r[ 2 ], p_normal ) );
    }

    [[nodiscard]] inline glm::vec3 shaftAxis( const glm::quat& p_rot ) { return p_rot * glm::vec3( 0.0f, 1.0f, 0.0f ); }

    inline void shaftEndpoints( const glm::vec3& p_center, const glm::quat& p_rot, float p_halfHeight, glm::vec3& p_a, glm::vec3& p_b )
    {
        const glm::vec3 axis = shaftAxis( p_rot );
        p_a                  = p_center - axis * p_halfHeight;
        p_b                  = p_center + axis * p_halfHeight;
    }

    [[nodiscard]] float supportCapsule( const glm::quat& p_rot, float p_radius, float p_halfHeight, const glm::vec3& p_normal );
    [[nodiscard]] float supportCylinder( const glm::quat& p_rot, float p_radius, float p_halfHeight, const glm::vec3& p_normal );

    [[nodiscard]] glm::vec3 closestPointOnSegment( const glm::vec3& p_a, const glm::vec3& p_b, const glm::vec3& p_p );
    void closestPointsOnSegments( const glm::vec3& p_a0, const glm::vec3& p_a1, const glm::vec3& p_b0, const glm::vec3& p_b1, glm::vec3& p_pa,
                                  glm::vec3& p_pb );
    void closestPointsSegmentObb( const glm::vec3& p_a0, const glm::vec3& p_a1, const glm::vec3& p_boxCenter, const glm::quat& p_boxRot,
                                  const glm::vec3& p_half, glm::vec3& p_onSeg, glm::vec3& p_onBox );

    [[nodiscard]] inline bool aabbOverlap( const glm::vec3& p_amin, const glm::vec3& p_amax, const glm::vec3& p_bmin, const glm::vec3& p_bmax )
    {
        return !( p_amax.x < p_bmin.x || p_amin.x > p_bmax.x || p_amax.y < p_bmin.y || p_amin.y > p_bmax.y || p_amax.z < p_bmin.z || p_amin.z > p_bmax.z );
    }

    bool sphereVsObb( const glm::vec3& p_sphere, float p_radius, const glm::vec3& p_boxCenter, const glm::quat& p_boxRot, const glm::vec3& p_half,
                      glm::vec3& p_normal, float& p_penetration );
    bool sphereVsSphere( const glm::vec3& p_a, float p_ra, const glm::vec3& p_b, float p_rb, glm::vec3& p_normal, float& p_penetration );
    bool obbVsObb( const glm::vec3& p_cA, const glm::quat& p_rotA, const glm::vec3& p_halfA, const glm::vec3& p_cB, const glm::quat& p_rotB,
                   const glm::vec3& p_halfB, glm::vec3& p_normal, float& p_penetration );
    bool capsuleVsSphere( const glm::vec3& p_capCenter, const glm::quat& p_capRot, float p_capRadius, float p_capHalfHeight, const glm::vec3& p_sphere,
                          float p_sphereRadius, glm::vec3& p_normal, float& p_penetration );
    bool capsuleVsCapsule( const glm::vec3& p_cA, const glm::quat& p_rotA, float p_rA, float p_hA, const glm::vec3& p_cB, const glm::quat& p_rotB, float p_rB,
                           float p_hB, glm::vec3& p_normal, float& p_penetration );
    bool capsuleVsObb( const glm::vec3& p_capCenter, const glm::quat& p_capRot, float p_capRadius, float p_capHalfHeight, const glm::vec3& p_boxCenter,
                       const glm::quat& p_boxRot, const glm::vec3& p_half, glm::vec3& p_normal, float& p_penetration );
    bool cylinderVsSphere( const glm::vec3& p_cylCenter, const glm::quat& p_cylRot, float p_cylRadius, float p_cylHalfHeight, const glm::vec3& p_sphere,
                           float p_sphereRadius, glm::vec3& p_normal, float& p_penetration );
    bool cylinderVsCapsule( const glm::vec3& p_cylCenter, const glm::quat& p_cylRot, float p_cylRadius, float p_cylHalfHeight, const glm::vec3& p_capCenter,
                            const glm::quat& p_capRot, float p_capRadius, float p_capHalfHeight, glm::vec3& p_normal, float& p_penetration );
    bool cylinderVsCylinder( const glm::vec3& p_cA, const glm::quat& p_rotA, float p_rA, float p_hA, const glm::vec3& p_cB, const glm::quat& p_rotB, float p_rB,
                             float p_hB, glm::vec3& p_normal, float& p_penetration );
    bool cylinderVsObb( const glm::vec3& p_cylCenter, const glm::quat& p_cylRot, float p_cylRadius, float p_cylHalfHeight, const glm::vec3& p_boxCenter,
                        const glm::quat& p_boxRot, const glm::vec3& p_half, glm::vec3& p_normal, float& p_penetration );

    struct TShapeRayHit
    {
        float     m_t = 0.0f;
        glm::vec3 m_normal{ 0.0f };
    };

    [[nodiscard]] std::optional<TShapeRayHit> raySphere( const TRay& p_ray, const glm::vec3& p_center, float p_radius, float p_maxT );
    [[nodiscard]] std::optional<TShapeRayHit> rayObb( const TRay& p_ray, const glm::vec3& p_center, const glm::quat& p_rot, const glm::vec3& p_half,
                                                      float p_maxT );
    [[nodiscard]] std::optional<TShapeRayHit> rayCapsule( const TRay& p_ray, const glm::vec3& p_center, const glm::quat& p_rot, float p_radius,
                                                          float p_halfHeight, float p_maxT );
    [[nodiscard]] std::optional<TShapeRayHit> rayCylinder( const TRay& p_ray, const glm::vec3& p_center, const glm::quat& p_rot, float p_radius,
                                                           float p_halfHeight, float p_maxT );
}  // namespace Tomos::PhysicsShapes
