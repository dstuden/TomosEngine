#include "Tomos/systems/physics/TPhysicsShapes.hh"

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace Tomos::PhysicsShapes
{
    namespace
    {
        TRay toLocal( const TRay& p_ray, const glm::vec3& p_center, const glm::quat& p_rot )
        {
            const glm::quat invR = glm::conjugate( glm::normalize( p_rot ) );
            return { invR * ( p_ray.m_origin - p_center ), invR * p_ray.m_dir };
        }
    }  // namespace

    float supportCapsule( const glm::quat& p_rot, float p_radius, float p_halfHeight, const glm::vec3& p_normal )
    {
        return p_halfHeight * std::abs( glm::dot( shaftAxis( p_rot ), p_normal ) ) + p_radius;
    }

    float supportCylinder( const glm::quat& p_rot, float p_radius, float p_halfHeight, const glm::vec3& p_normal )
    {
        const glm::vec3 axis  = shaftAxis( p_rot );
        const float     nAxis = glm::dot( axis, p_normal );
        const glm::vec3 nRad  = p_normal - axis * nAxis;
        return p_halfHeight * std::abs( nAxis ) + p_radius * glm::length( nRad );
    }

    glm::vec3 closestPointOnSegment( const glm::vec3& p_a, const glm::vec3& p_b, const glm::vec3& p_p )
    {
        const glm::vec3 ab = p_b - p_a;
        const float     t  = glm::dot( p_p - p_a, ab );
        const float     d  = glm::dot( ab, ab );
        if ( d <= g_kEpsilon ) return p_a;
        return p_a + ab * std::clamp( t / d, 0.0f, 1.0f );
    }

    void closestPointsOnSegments( const glm::vec3& p_a0, const glm::vec3& p_a1, const glm::vec3& p_b0, const glm::vec3& p_b1, glm::vec3& p_pa, glm::vec3& p_pb )
    {
        const glm::vec3 d1 = p_a1 - p_a0;
        const glm::vec3 d2 = p_b1 - p_b0;
        const glm::vec3 r  = p_a0 - p_b0;
        const float     a  = glm::dot( d1, d1 );
        const float     e  = glm::dot( d2, d2 );
        const float     f  = glm::dot( d2, r );

        float s = 0.0f;
        float t = 0.0f;

        if ( a <= g_kEpsilon && e <= g_kEpsilon )
        {
            p_pa = p_a0;
            p_pb = p_b0;
            return;
        }
        if ( a <= g_kEpsilon )
        {
            s = 0.0f;
            t = std::clamp( f / e, 0.0f, 1.0f );
        }
        else
        {
            const float c = glm::dot( d1, r );
            if ( e <= g_kEpsilon )
            {
                t = 0.0f;
                s = std::clamp( -c / a, 0.0f, 1.0f );
            }
            else
            {
                const float b     = glm::dot( d1, d2 );
                const float denom = a * e - b * b;
                s                 = denom > g_kEpsilon ? std::clamp( ( b * f - c * e ) / denom, 0.0f, 1.0f ) : 0.0f;
                t                 = ( b * s + f ) / e;
                if ( t < 0.0f )
                {
                    t = 0.0f;
                    s = std::clamp( -c / a, 0.0f, 1.0f );
                }
                else if ( t > 1.0f )
                {
                    t = 1.0f;
                    s = std::clamp( ( b - c ) / a, 0.0f, 1.0f );
                }
            }
        }
        p_pa = p_a0 + d1 * s;
        p_pb = p_b0 + d2 * t;
    }

    // Closest points between a segment and an OBB (segment vs AABB in box local space).
    void closestPointsSegmentObb( const glm::vec3& p_a0, const glm::vec3& p_a1, const glm::vec3& p_boxCenter, const glm::quat& p_boxRot,
                                  const glm::vec3& p_half, glm::vec3& p_onSeg, glm::vec3& p_onBox )
    {
        const glm::quat invR = glm::conjugate( glm::normalize( p_boxRot ) );
        const glm::vec3 la   = invR * ( p_a0 - p_boxCenter );
        const glm::vec3 lb   = invR * ( p_a1 - p_boxCenter );
        const glm::vec3 d    = lb - la;

        float bestT    = 0.0f;
        float bestDist = std::numeric_limits<float>::infinity();

        auto consider = [ & ]( float p_t )
        {
            p_t                     = std::clamp( p_t, 0.0f, 1.0f );
            const glm::vec3 p       = la + d * p_t;
            const glm::vec3 clamped = glm::clamp( p, -p_half, p_half );
            const glm::vec3 delta   = p - clamped;
            const float     distSq  = glm::dot( delta, delta );
            if ( distSq < bestDist )
            {
                bestDist = distSq;
                bestT    = p_t;
            }
        };

        consider( 0.0f );
        consider( 1.0f );

        // Candidate t where the line crosses each AABB slab face.
        for ( int axis = 0; axis < 3; ++axis )
        {
            if ( std::abs( d[ axis ] ) < g_kEpsilon ) continue;
            consider( ( -p_half[ axis ] - la[ axis ] ) / d[ axis ] );
            consider( ( p_half[ axis ] - la[ axis ] ) / d[ axis ] );
        }

        const glm::vec3 localSeg = la + d * bestT;
        const glm::vec3 localBox = glm::clamp( localSeg, -p_half, p_half );
        p_onSeg                  = p_boxCenter + p_boxRot * localSeg;
        p_onBox                  = p_boxCenter + p_boxRot * localBox;
    }

    // Sphere vs oriented box.  Normal points from box toward sphere (outward).
    // p_half is already world-scaled local half-extents.
    bool sphereVsObb( const glm::vec3& p_sphere, float p_radius, const glm::vec3& p_boxCenter, const glm::quat& p_boxRot, const glm::vec3& p_half,
                      glm::vec3& p_normal, float& p_penetration )
    {
        const glm::quat invR    = glm::conjugate( glm::normalize( p_boxRot ) );
        const glm::vec3 local   = invR * ( p_sphere - p_boxCenter );
        const glm::vec3 closest = glm::clamp( local, -p_half, p_half );
        const glm::vec3 delta   = local - closest;
        const float     distSq  = glm::dot( delta, delta );

        glm::vec3 localNormal{ 0.0f };

        if ( distSq < g_kEpsilon )
        {
            const glm::vec3 toMin = local + p_half;
            const glm::vec3 toMax = p_half - local;
            const float     dx    = std::min( toMin.x, toMax.x );
            const float     dy    = std::min( toMin.y, toMax.y );
            const float     dz    = std::min( toMin.z, toMax.z );
            if ( dx <= dy && dx <= dz )
            {
                localNormal   = ( toMin.x < toMax.x ) ? glm::vec3( -1, 0, 0 ) : glm::vec3( 1, 0, 0 );
                p_penetration = p_radius + dx;
            }
            else if ( dy <= dz )
            {
                localNormal   = ( toMin.y < toMax.y ) ? glm::vec3( 0, -1, 0 ) : glm::vec3( 0, 1, 0 );
                p_penetration = p_radius + dy;
            }
            else
            {
                localNormal   = ( toMin.z < toMax.z ) ? glm::vec3( 0, 0, -1 ) : glm::vec3( 0, 0, 1 );
                p_penetration = p_radius + dz;
            }
        }
        else if ( distSq < p_radius * p_radius )
        {
            const float dist = std::sqrt( distSq );
            localNormal      = delta / dist;
            p_penetration    = p_radius - dist;
        }
        else
        {
            return false;
        }

        p_normal = glm::normalize( p_boxRot * localNormal );
        return p_penetration > 0.0f;
    }

    bool sphereVsSphere( const glm::vec3& p_a, float p_ra, const glm::vec3& p_b, float p_rb, glm::vec3& p_normal, float& p_penetration )
    {
        glm::vec3   delta  = p_a - p_b;
        float       distSq = glm::dot( delta, delta );
        const float rSum   = p_ra + p_rb;
        if ( distSq >= rSum * rSum ) return false;

        float dist = std::sqrt( std::max( distSq, g_kEpsilon ) );
        p_normal   = delta / dist;
        if ( distSq < g_kEpsilon ) p_normal = glm::vec3( 0, 1, 0 );
        p_penetration = rSum - dist;
        return p_penetration > 0.0f;
    }

    // OBB-OBB via SAT. Normal points from B toward A.
    bool obbVsObb( const glm::vec3& p_cA, const glm::quat& p_rotA, const glm::vec3& p_halfA, const glm::vec3& p_cB, const glm::quat& p_rotB,
                   const glm::vec3& p_halfB, glm::vec3& p_normal, float& p_penetration )
    {
        const glm::mat3 ra = glm::mat3_cast( glm::normalize( p_rotA ) );
        const glm::mat3 rb = glm::mat3_cast( glm::normalize( p_rotB ) );

        glm::vec3 axis[ 15 ];
        axis[ 0 ] = ra[ 0 ];
        axis[ 1 ] = ra[ 1 ];
        axis[ 2 ] = ra[ 2 ];
        axis[ 3 ] = rb[ 0 ];
        axis[ 4 ] = rb[ 1 ];
        axis[ 5 ] = rb[ 2 ];
        int nAxes = 6;
        for ( int i = 0; i < 3; ++i )
        {
            for ( int j = 0; j < 3; ++j )
            {
                const glm::vec3 cross = glm::cross( ra[ i ], rb[ j ] );
                const float     lenSq = glm::dot( cross, cross );
                if ( lenSq > g_kEpsilon ) axis[ nAxes++ ] = cross / std::sqrt( lenSq );
            }
        }

        const glm::vec3 t = p_cA - p_cB;

        float     minPen = std::numeric_limits<float>::infinity();
        glm::vec3 bestAxis{ 0.0f, 1.0f, 0.0f };

        for ( int i = 0; i < nAxes; ++i )
        {
            glm::vec3   a   = axis[ i ];
            const float len = glm::length( a );
            if ( len < g_kEpsilon ) continue;
            a /= len;

            const float dist = std::abs( glm::dot( t, a ) );
            const float raP  = supportAlongNormal( ra, p_halfA, a );
            const float rbP  = supportAlongNormal( rb, p_halfB, a );
            const float pen  = raP + rbP - dist;
            if ( pen <= 0.0f ) return false;
            if ( pen < minPen )
            {
                minPen   = pen;
                bestAxis = a;
            }
        }

        if ( glm::dot( t, bestAxis ) < 0.0f ) bestAxis = -bestAxis;
        p_normal      = bestAxis;
        p_penetration = minPen;
        return minPen > 0.0f && minPen < std::numeric_limits<float>::infinity();
    }

    // Capsule / cylinder narrowphase. Contact normals point B -> A (same as sphere/box).
    bool capsuleVsSphere( const glm::vec3& p_capCenter, const glm::quat& p_capRot, float p_capRadius, float p_capHalfHeight, const glm::vec3& p_sphere,
                          float p_sphereRadius, glm::vec3& p_normal, float& p_penetration )
    {
        glm::vec3 a, b;
        shaftEndpoints( p_capCenter, p_capRot, p_capHalfHeight, a, b );
        return sphereVsSphere( closestPointOnSegment( a, b, p_sphere ), p_capRadius, p_sphere, p_sphereRadius, p_normal, p_penetration );
    }

    bool capsuleVsCapsule( const glm::vec3& p_cA, const glm::quat& p_rotA, float p_rA, float p_hA, const glm::vec3& p_cB, const glm::quat& p_rotB, float p_rB,
                           float p_hB, glm::vec3& p_normal, float& p_penetration )
    {
        glm::vec3 a0, a1, b0, b1;
        shaftEndpoints( p_cA, p_rotA, p_hA, a0, a1 );
        shaftEndpoints( p_cB, p_rotB, p_hB, b0, b1 );
        glm::vec3 pa, pb;
        closestPointsOnSegments( a0, a1, b0, b1, pa, pb );
        return sphereVsSphere( pa, p_rA, pb, p_rB, p_normal, p_penetration );
    }

    bool capsuleVsObb( const glm::vec3& p_capCenter, const glm::quat& p_capRot, float p_capRadius, float p_capHalfHeight, const glm::vec3& p_boxCenter,
                       const glm::quat& p_boxRot, const glm::vec3& p_half, glm::vec3& p_normal, float& p_penetration )
    {
        glm::vec3 a0, a1;
        shaftEndpoints( p_capCenter, p_capRot, p_capHalfHeight, a0, a1 );
        glm::vec3 onSeg, onBox;
        closestPointsSegmentObb( a0, a1, p_boxCenter, p_boxRot, p_half, onSeg, onBox );
        ( void ) onBox;
        return sphereVsObb( onSeg, p_capRadius, p_boxCenter, p_boxRot, p_half, p_normal, p_penetration );
    }

    bool cylinderVsSphere( const glm::vec3& p_cylCenter, const glm::quat& p_cylRot, float p_cylRadius, float p_cylHalfHeight, const glm::vec3& p_sphere,
                           float p_sphereRadius, glm::vec3& p_normal, float& p_penetration )
    {
        const glm::vec3 local  = glm::conjugate( p_cylRot ) * ( p_sphere - p_cylCenter );
        const float     radLen = std::sqrt( local.x * local.x + local.z * local.z );
        const bool      inside = ( radLen <= p_cylRadius + g_kEpsilon ) && ( std::abs( local.y ) <= p_cylHalfHeight + g_kEpsilon );

        if ( inside )
        {
            const float sidePen = p_cylRadius - radLen;
            const float capPen  = p_cylHalfHeight - std::abs( local.y );
            glm::vec3   localN{ 0.0f };
            if ( sidePen <= capPen )
            {
                localN        = radLen < g_kEpsilon ? glm::vec3( -1.0f, 0.0f, 0.0f ) : glm::vec3( -local.x / radLen, 0.0f, -local.z / radLen );
                p_penetration = p_sphereRadius + sidePen;
            }
            else
            {
                localN        = { 0.0f, local.y >= 0.0f ? -1.0f : 1.0f, 0.0f };
                p_penetration = p_sphereRadius + capPen;
            }
            p_normal = glm::normalize( p_cylRot * localN );
            return p_penetration > 0.0f;
        }

        glm::vec3 closestLocal = local;
        if ( radLen > p_cylRadius )
        {
            const float inv = p_cylRadius / std::max( radLen, g_kEpsilon );
            closestLocal.x *= inv;
            closestLocal.z *= inv;
        }
        closestLocal.y = std::clamp( local.y, -p_cylHalfHeight, p_cylHalfHeight );
        return sphereVsSphere( p_cylCenter + p_cylRot * closestLocal, 0.0f, p_sphere, p_sphereRadius, p_normal, p_penetration );
    }

    bool cylinderVsCapsule( const glm::vec3& p_cylCenter, const glm::quat& p_cylRot, float p_cylRadius, float p_cylHalfHeight, const glm::vec3& p_capCenter,
                            const glm::quat& p_capRot, float p_capRadius, float p_capHalfHeight, glm::vec3& p_normal, float& p_penetration )
    {
        glm::vec3 c0, c1, a0, a1;
        shaftEndpoints( p_capCenter, p_capRot, p_capHalfHeight, c0, c1 );
        shaftEndpoints( p_cylCenter, p_cylRot, p_cylHalfHeight, a0, a1 );
        glm::vec3 pa, pb;
        closestPointsOnSegments( a0, a1, c0, c1, pa, pb );
        ( void ) pa;
        return cylinderVsSphere( p_cylCenter, p_cylRot, p_cylRadius, p_cylHalfHeight, pb, p_capRadius, p_normal, p_penetration );
    }

    bool cylinderVsCylinder( const glm::vec3& p_cA, const glm::quat& p_rotA, float p_rA, float p_hA, const glm::vec3& p_cB, const glm::quat& p_rotB, float p_rB,
                             float p_hB, glm::vec3& p_normal, float& p_penetration )
    {
        glm::vec3 a0, a1, b0, b1;
        shaftEndpoints( p_cA, p_rotA, p_hA, a0, a1 );
        shaftEndpoints( p_cB, p_rotB, p_hB, b0, b1 );
        glm::vec3 pa, pb;
        closestPointsOnSegments( a0, a1, b0, b1, pa, pb );

        const float     rSum    = p_rA + p_rB;
        const glm::vec3 axisA   = shaftAxis( p_rotA );
        const glm::vec3 axisB   = shaftAxis( p_rotB );
        const float     eps2    = g_kEpsilon * g_kEpsilon;
        auto            len2    = []( const glm::vec3& p_v ) { return glm::dot( p_v, p_v ); };
        const bool      paAtEnd = len2( pa - a0 ) < eps2 || len2( pa - a1 ) < eps2;
        const bool      pbAtEnd = len2( pb - b0 ) < eps2 || len2( pb - b1 ) < eps2;

        if ( paAtEnd && pbAtEnd && std::abs( glm::dot( axisA, axisB ) ) > 0.9f )
        {
            const float sep = glm::dot( p_cA - p_cB, axisA );
            const float pen = ( p_hA + p_hB ) - std::abs( sep );
            if ( pen <= 0.0f ) return false;
            const glm::vec3 radial = ( p_cA - p_cB ) - axisA * sep;
            if ( len2( radial ) > rSum * rSum ) return false;
            p_normal      = sep >= 0.0f ? axisA : -axisA;
            p_penetration = pen;
            return true;
        }

        return sphereVsSphere( pa, p_rA, pb, p_rB, p_normal, p_penetration );
    }

    bool cylinderVsObb( const glm::vec3& p_cylCenter, const glm::quat& p_cylRot, float p_cylRadius, float p_cylHalfHeight, const glm::vec3& p_boxCenter,
                        const glm::quat& p_boxRot, const glm::vec3& p_half, glm::vec3& p_normal, float& p_penetration )
    {
        glm::vec3 a0, a1;
        shaftEndpoints( p_cylCenter, p_cylRot, p_cylHalfHeight, a0, a1 );
        glm::vec3 onSeg, onBox;
        closestPointsSegmentObb( a0, a1, p_boxCenter, p_boxRot, p_half, onSeg, onBox );

        const glm::vec3 axis     = shaftAxis( p_cylRot );
        const glm::vec3 delta    = onBox - onSeg;
        const glm::vec3 radial   = delta - axis * glm::dot( delta, axis );
        const float     radLenSq = glm::dot( radial, radial );
        const float     eps2     = g_kEpsilon * g_kEpsilon;
        const bool      atEnd    = glm::dot( onSeg - a0, onSeg - a0 ) < eps2 || glm::dot( onSeg - a1, onSeg - a1 ) < eps2;
        const float     rLimit   = p_cylRadius + g_kEpsilon;

        if ( atEnd && radLenSq <= rLimit * rLimit )
        {
            const float endSign   = glm::dot( onSeg - p_cylCenter, axis ) >= 0.0f ? 1.0f : -1.0f;
            const float planeDist = glm::dot( onBox - p_cylCenter, axis ) * endSign - p_cylHalfHeight;
            if ( planeDist >= 0.0f ) return sphereVsObb( onSeg, p_cylRadius, p_boxCenter, p_boxRot, p_half, p_normal, p_penetration );
            p_normal      = -endSign * axis;
            p_penetration = -planeDist;
            return p_penetration > 0.0f;
        }

        return sphereVsObb( onSeg, p_cylRadius, p_boxCenter, p_boxRot, p_half, p_normal, p_penetration );
    }

    std::optional<TShapeRayHit> raySphere( const TRay& p_ray, const glm::vec3& p_center, float p_radius, float p_maxT )
    {
        const glm::vec3 oc = p_ray.m_origin - p_center;
        const float     b  = glm::dot( oc, p_ray.m_dir );
        const float     c  = glm::dot( oc, oc ) - p_radius * p_radius;
        const float     h  = b * b - c;
        if ( c <= 0.0f || h < 0.0f ) return std::nullopt;

        const float t = -b - std::sqrt( h );
        if ( t < 0.0f || t > p_maxT ) return std::nullopt;
        return TShapeRayHit{ t, glm::normalize( p_ray.at( t ) - p_center ) };
    }

    std::optional<TShapeRayHit> rayObb( const TRay& p_ray, const glm::vec3& p_center, const glm::quat& p_rot, const glm::vec3& p_half, float p_maxT )
    {
        const TRay local = toLocal( p_ray, p_center, p_rot );
        const auto span  = rayAabb( local, -p_half, p_half );
        if ( !span || span->x < 0.0f || span->x > p_maxT ) return std::nullopt;

        const glm::vec3 p    = local.at( span->x );
        int             axis = 0;
        float           best = -1.0f;
        for ( int i = 0; i < 3; ++i )
        {
            const float closeness = std::abs( p[ i ] ) / std::max( p_half[ i ], g_kEpsilon );
            if ( closeness > best )
            {
                best = closeness;
                axis = i;
            }
        }
        glm::vec3 normal( 0.0f );
        normal[ axis ] = p[ axis ] >= 0.0f ? 1.0f : -1.0f;
        return TShapeRayHit{ span->x, glm::normalize( p_rot * normal ) };
    }

    namespace
    {
        std::optional<float> rayCylinderSide( const TRay& p_local, float p_radius, float p_halfHeight )
        {
            const glm::vec2 o( p_local.m_origin.x, p_local.m_origin.z );
            const glm::vec2 d( p_local.m_dir.x, p_local.m_dir.z );
            const float     a = glm::dot( d, d );
            if ( a < g_kEpsilon ) return std::nullopt;
            const float b = glm::dot( o, d );
            const float c = glm::dot( o, o ) - p_radius * p_radius;
            const float h = b * b - a * c;
            if ( h < 0.0f ) return std::nullopt;
            const float t = ( -b - std::sqrt( h ) ) / a;
            if ( t < 0.0f || std::abs( p_local.m_origin.y + t * p_local.m_dir.y ) > p_halfHeight ) return std::nullopt;
            return t;
        }
    }  // namespace

    std::optional<TShapeRayHit> rayCapsule( const TRay& p_ray, const glm::vec3& p_center, const glm::quat& p_rot, float p_radius, float p_halfHeight,
                                            float p_maxT )
    {
        const TRay      local = toLocal( p_ray, p_center, p_rot );
        const glm::vec3 a( 0.0f, -p_halfHeight, 0.0f );
        const glm::vec3 b( 0.0f, p_halfHeight, 0.0f );
        const glm::vec3 fromAxis = local.m_origin - closestPointOnSegment( a, b, local.m_origin );
        if ( glm::dot( fromAxis, fromAxis ) <= p_radius * p_radius ) return std::nullopt;

        float t = std::numeric_limits<float>::infinity();
        if ( const auto side = rayCylinderSide( local, p_radius, p_halfHeight ) ) t = *side;
        for ( const glm::vec3& end : { a, b } )
            if ( const auto cap = raySphere( local, end, p_radius, t ) ) t = cap->m_t;
        if ( !std::isfinite( t ) || t > p_maxT ) return std::nullopt;

        const glm::vec3 p = local.at( t );
        return TShapeRayHit{ t, glm::normalize( p_rot * ( p - closestPointOnSegment( a, b, p ) ) ) };
    }

    std::optional<TShapeRayHit> rayCylinder( const TRay& p_ray, const glm::vec3& p_center, const glm::quat& p_rot, float p_radius, float p_halfHeight,
                                             float p_maxT )
    {
        const TRay      local = toLocal( p_ray, p_center, p_rot );
        const glm::vec3 o     = local.m_origin;
        if ( o.x * o.x + o.z * o.z <= p_radius * p_radius && std::abs( o.y ) <= p_halfHeight ) return std::nullopt;

        float     t = std::numeric_limits<float>::infinity();
        glm::vec3 normal( 0.0f );
        if ( const auto side = rayCylinderSide( local, p_radius, p_halfHeight ) )
        {
            t                 = *side;
            const glm::vec3 p = local.at( t );
            normal            = glm::normalize( glm::vec3( p.x, 0.0f, p.z ) );
        }
        if ( std::abs( local.m_dir.y ) > g_kEpsilon )
        {
            for ( const float side : { -1.0f, 1.0f } )
            {
                const float capT = ( side * p_halfHeight - o.y ) / local.m_dir.y;
                if ( capT < 0.0f || capT >= t ) continue;
                const glm::vec3 p = local.at( capT );
                if ( p.x * p.x + p.z * p.z > p_radius * p_radius ) continue;
                t      = capT;
                normal = glm::vec3( 0.0f, side, 0.0f );
            }
        }
        if ( !std::isfinite( t ) || t > p_maxT ) return std::nullopt;
        return TShapeRayHit{ t, glm::normalize( p_rot * normal ) };
    }
}  // namespace Tomos::PhysicsShapes
