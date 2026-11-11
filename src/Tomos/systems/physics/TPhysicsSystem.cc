#include "Tomos/systems/physics/TPhysicsSystem.hh"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <glm/gtc/constants.hpp>
#include <glm/gtc/quaternion.hpp>
#include <limits>
#include <ranges>
#include <unordered_map>
#include <utility>
#include <vector>

#include "Tomos/core/scene/TSceneNode.hh"
#include "Tomos/util/math/TDecompose.hh"
#include "Tomos/util/memory/TArenaAllocator.hh"
#include "Tomos/util/memory/TFrameAllocator.hh"
#include "Tomos/util/memory/TLevelStore.hh"
#include "Tomos/util/time/TTime.hh"

namespace Tomos
{
    namespace
    {
        constexpr float g_kEpsilon = 1e-6f;

        glm::vec3 safeInv( const glm::vec3& p_v )
        {
            return { p_v.x > g_kEpsilon ? 1.0f / p_v.x : 0.0f, p_v.y > g_kEpsilon ? 1.0f / p_v.y : 0.0f, p_v.z > g_kEpsilon ? 1.0f / p_v.z : 0.0f };
        }

        // Inclusive grid-cell range covered by an AABB.
        struct TCellRange
        {
            glm::ivec3 m_min{ 0 };
            glm::ivec3 m_max{ -1 };

            [[nodiscard]] long long count() const
            {
                const glm::ivec3 n = m_max - m_min + 1;
                if ( n.x <= 0 || n.y <= 0 || n.z <= 0 ) return 0;
                return static_cast<long long>( n.x ) * n.y * n.z;
            }

            template<typename F>
            void forEach( F&& p_fn ) const
            {
                for ( int x = m_min.x; x <= m_max.x; ++x )
                    for ( int y = m_min.y; y <= m_max.y; ++y )
                        for ( int z = m_min.z; z <= m_max.z; ++z ) p_fn( x, y, z );
            }
        };

        template<typename TBox>
        TCellRange cellRange( const TBox& p_box, float p_cellSize )
        {
            const double inv  = 1.0 / static_cast<double>( std::max( p_cellSize, 0.1f ) );
            auto         cell = [ inv ]( float p_v ) { return static_cast<int>( std::floor( static_cast<double>( p_v ) * inv ) ); };
            return { { cell( p_box.m_min.x ), cell( p_box.m_min.y ), cell( p_box.m_min.z ) },
                     { cell( p_box.m_max.x ), cell( p_box.m_max.y ), cell( p_box.m_max.z ) } };
        }

        uint64_t shapeHash( const TColliderComponent& p_col )
        {
            uint64_t h   = 1469598103934665603ull;  // FNV-1a
            auto     mix = [ &h ]( const auto& p_v )
            {
                const auto* bytes = reinterpret_cast<const unsigned char*>( &p_v );
                for ( size_t k = 0; k < sizeof( p_v ); ++k ) h = ( h ^ bytes[ k ] ) * 1099511628211ull;
            };
            mix( p_col.m_shape );
            mix( p_col.m_radius );
            mix( p_col.m_halfHeight );
            mix( p_col.m_halfExtents );
            return h;
        }

        glm::vec3 obbWorldHalfExtents( const glm::quat& p_rot, const glm::vec3& p_localHalf )
        {
            const glm::mat3 r = glm::mat3_cast( p_rot );
            return glm::abs( r[ 0 ] ) * p_localHalf.x + glm::abs( r[ 1 ] ) * p_localHalf.y + glm::abs( r[ 2 ] ) * p_localHalf.z;
        }

        glm::vec3 scaledHalfExtents( const glm::vec3& p_localHalf, const glm::vec3& p_scale )
        {
            // Abs so mirrored scales still produce a positive volume.
            return glm::abs( p_localHalf * p_scale );
        }

        float scaledRadius( float p_localRadius, const glm::vec3& p_scale )
        {
            const glm::vec3 a = glm::abs( p_scale );
            return p_localRadius * std::max( { a.x, a.y, a.z } );
        }

        // Circular cross-section: ignore Y so non-uniform height does not inflate radius.
        float scaledRadialRadius( float p_localRadius, const glm::vec3& p_scale )
        {
            const glm::vec3 a = glm::abs( p_scale );
            return p_localRadius * std::max( a.x, a.z );
        }

        float scaledHalfHeight( float p_localHalfHeight, const glm::vec3& p_scale ) { return p_localHalfHeight * std::abs( p_scale.y ); }

        float supportAlongNormal( const glm::mat3& p_r, const glm::vec3& p_half, const glm::vec3& p_normal )
        {
            return p_half.x * std::abs( glm::dot( p_r[ 0 ], p_normal ) ) + p_half.y * std::abs( glm::dot( p_r[ 1 ], p_normal ) ) +
                   p_half.z * std::abs( glm::dot( p_r[ 2 ], p_normal ) );
        }

        // local +Y axis in world
        glm::vec3 shaftAxis( const glm::quat& p_rot ) { return p_rot * glm::vec3( 0.0f, 1.0f, 0.0f ); }

        void shaftEndpoints( const glm::vec3& p_center, const glm::quat& p_rot, float p_halfHeight, glm::vec3& p_a, glm::vec3& p_b )
        {
            const glm::vec3 axis = shaftAxis( p_rot );
            p_a                  = p_center - axis * p_halfHeight;
            p_b                  = p_center + axis * p_halfHeight;
        }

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

        void closestPointsOnSegments( const glm::vec3& p_a0, const glm::vec3& p_a1, const glm::vec3& p_b0, const glm::vec3& p_b1, glm::vec3& p_pa,
                                      glm::vec3& p_pb )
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

        bool aabbOverlap( const glm::vec3& p_amin, const glm::vec3& p_amax, const glm::vec3& p_bmin, const glm::vec3& p_bmax )
        {
            return !( p_amax.x < p_bmin.x || p_amin.x > p_bmax.x || p_amax.y < p_bmin.y || p_amin.y > p_bmax.y || p_amax.z < p_bmin.z || p_amin.z > p_bmax.z );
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

        bool capsuleVsCapsule( const glm::vec3& p_cA, const glm::quat& p_rotA, float p_rA, float p_hA, const glm::vec3& p_cB, const glm::quat& p_rotB,
                               float p_rB, float p_hB, glm::vec3& p_normal, float& p_penetration )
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

        bool cylinderVsCylinder( const glm::vec3& p_cA, const glm::quat& p_rotA, float p_rA, float p_hA, const glm::vec3& p_cB, const glm::quat& p_rotB,
                                 float p_rB, float p_hB, glm::vec3& p_normal, float& p_penetration )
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

        bool quatMeaningfullyDifferent( const glm::quat& p_a, const glm::quat& p_b ) { return ( 1.0f - std::abs( glm::dot( p_a, p_b ) ) ) > 1e-6f; }
    }  // namespace

    bool TPhysicsSystem::matches( const TComponent& p_component ) const
    {
        return dynamic_cast<const TRigidBodyComponent*>( &p_component ) != nullptr || dynamic_cast<const TColliderComponent*>( &p_component ) != nullptr ||
               dynamic_cast<const TSpringComponent*>( &p_component ) != nullptr;
    }

    float TPhysicsSystem::fixedDt() const { return m_time != nullptr ? m_time->fixedDt() : TTime::g_kDefaultFixedDt; }

    void TPhysicsSystem::componentCreated( TSceneNode& p_node, TComponent& p_component )
    {
        if ( auto* body = dynamic_cast<TRigidBodyComponent*>( &p_component ) )
        {
            const TWorldPose pose  = worldPose( p_node );
            TBodyEntry&      entry = m_bodies[ body ];
            entry                  = TBodyEntry{ .m_node = &p_node, .m_body = body, .m_scale = pose.m_scale };
            entry.resetPosition( pose.m_center );
            entry.resetOrientation( pose.m_rotation );
            refreshInertia( entry, pose );
            if ( TColliderComponent* col = colliderOn( &p_node ) )
            {
                auto it = m_colliders.find( col );
                if ( it != m_colliders.end() )
                {
                    it->second.m_body      = body;
                    it->second.m_bodyEntry = &entry;
                    m_staticDirty          = true;
                }
            }
            for ( auto& sEntry : std::views::values( m_springs ) )
            {
                if ( sEntry.m_node == &p_node ) sEntry.m_bodyA = body;
            }
            return;
        }

        if ( auto* col = dynamic_cast<TColliderComponent*>( &p_component ) )
        {
            TColliderEntry& ce = m_colliders[ col ];
            ce                 = TColliderEntry{ .m_node = &p_node, .m_collider = col, .m_body = bodyOn( &p_node ) };
            m_staticDirty      = true;
            if ( ce.m_body != nullptr )
            {
                auto it = m_bodies.find( ce.m_body );
                if ( it != m_bodies.end() )
                {
                    ce.m_bodyEntry = &it->second;
                    refreshInertia( it->second, worldPose( p_node ) );
                }
            }
            return;
        }

        if ( auto* spring = dynamic_cast<TSpringComponent*>( &p_component ) )
        {
            TSpringEntry se{};
            se.m_node           = &p_node;
            se.m_spring         = spring;
            se.m_bodyA          = bodyOn( &p_node );
            m_springs[ spring ] = se;
        }
    }

    void TPhysicsSystem::componentDestroyed( TSceneNode& p_node, TComponent& p_component )
    {
        if ( auto* body = dynamic_cast<TRigidBodyComponent*>( &p_component ) )
        {
            if ( TColliderComponent* col = colliderOn( &p_node ) )
            {
                auto it = m_colliders.find( col );
                if ( it != m_colliders.end() && it->second.m_body == body )
                {
                    it->second.m_body      = nullptr;
                    it->second.m_bodyEntry = nullptr;
                    m_staticDirty          = true;
                }
            }
            for ( auto& sEntry : std::views::values( m_springs ) )
            {
                if ( sEntry.m_bodyA == body ) sEntry.m_bodyA = nullptr;
                if ( sEntry.m_bodyB == body ) sEntry.m_bodyB = nullptr;
            }
            m_bodies.erase( body );
            return;
        }
        if ( auto* spring = dynamic_cast<TSpringComponent*>( &p_component ) )
        {
            m_springs.erase( spring );
            return;
        }
        if ( auto* col = dynamic_cast<TColliderComponent*>( &p_component ) )
        {
            for ( auto it = m_activeOverlaps.begin(); it != m_activeOverlaps.end(); )
            {
                if ( it->m_a == col || it->m_b == col )
                {
                    // Emit Exit while both collider entries are still registered.
                    auto aIt = m_colliders.find( it->m_a );
                    auto bIt = m_colliders.find( it->m_b );
                    if ( aIt != m_colliders.end() && bIt != m_colliders.end() )
                        emitOverlap( *aIt->second.m_collider, *aIt->second.m_node, *bIt->second.m_collider, *bIt->second.m_node, TOverlapPhase::Exit );
                    it = m_activeOverlaps.erase( it );
                }
                else
                    ++it;
            }
            m_colliders.erase( col );
            m_staticDirty = true;
        }
    }

    void TPhysicsSystem::refreshInertia( TBodyEntry& p_entry, const TWorldPose& p_pose )
    {
        TRigidBodyComponent& body = *p_entry.m_body;
        if ( !body.isDynamic() )
        {
            body.m_invInertia = glm::vec3( 0.0f );
            return;
        }

        // Keep invMass in sync if mass was written without setMass().
        body.setMass( body.m_mass );

        const TWorldPose& pose         = p_pose;
        p_entry.m_scale                = pose.m_scale;
        const TColliderComponent* col  = colliderOn( p_entry.m_node );
        const float               mass = std::max( body.m_mass, g_kEpsilon );

        if ( col == nullptr || col->m_shape == TColliderShape::Sphere )
        {
            const float r =
                    col != nullptr ? scaledRadius( col->m_radius, pose.m_scale ) : 0.5f * std::max( { pose.m_scale.x, pose.m_scale.y, pose.m_scale.z } );
            const float i     = ( 2.0f / 5.0f ) * mass * r * r;
            body.m_invInertia = safeInv( glm::vec3( i ) );
            return;
        }

        if ( col->m_shape == TColliderShape::Capsule || col->m_shape == TColliderShape::Cylinder )
        {
            const float r  = scaledRadialRadius( col->m_radius, pose.m_scale );
            const float h  = 2.0f * scaledHalfHeight( col->m_halfHeight, pose.m_scale );  // shaft length
            float       ix = 0.0f;
            float       iy = 0.0f;
            float       iz = 0.0f;

            if ( col->m_shape == TColliderShape::Cylinder )
            {
                // Solid cylinder about local Y.
                iy = 0.5f * mass * r * r;
                ix = iz = ( 1.0f / 12.0f ) * mass * ( 3.0f * r * r + h * h );
            }
            else
            {
                // Solid capsule ~ cylinder + sphere, mass split by volume.
                constexpr float kPi  = glm::pi<float>();
                const float     vCyl = kPi * r * r * h;
                const float     vSph = ( 4.0f / 3.0f ) * kPi * r * r * r;
                const float     vTot = std::max( vCyl + vSph, g_kEpsilon );
                const float     mCyl = mass * ( vCyl / vTot );
                const float     mSph = mass * ( vSph / vTot );
                iy                   = 0.5f * mCyl * r * r + 0.4f * mSph * r * r;
                ix = iz = mCyl * ( h * h / 12.0f + r * r * 0.25f ) + mSph * ( 0.4f * r * r + h * h * 0.25f );
            }

            body.m_invInertia = safeInv( { ix, iy, iz } );
            return;
        }

        const glm::vec3 h  = scaledHalfExtents( col->m_halfExtents, pose.m_scale );
        const float     ix = ( 1.0f / 3.0f ) * mass * ( h.y * h.y + h.z * h.z );
        const float     iy = ( 1.0f / 3.0f ) * mass * ( h.x * h.x + h.z * h.z );
        const float     iz = ( 1.0f / 3.0f ) * mass * ( h.x * h.x + h.y * h.y );
        body.m_invInertia  = safeInv( { ix, iy, iz } );
    }

    void TPhysicsSystem::update( float p_dt )
    {
        // Authoritative sim pose lives on the entry (world space). Dynamic bodies
        // normally ignore the node (it holds last frame's interpolated render pose),
        // but an external write (inspector / teleportTo / script) is detected by
        // comparing world pose against the last pose we ourselves wrote.
        for ( auto& entry : std::views::values( m_bodies ) )
        {
            const TWorldPose nodePose = worldPose( *entry.m_node );
            // Mass/collider/scale can change from scripts/editor.
            if ( entry.m_body->isDynamic() ) refreshInertia( entry, nodePose );

            if ( entry.m_body->hasPendingTeleport() )
            {
                const glm::vec3 pos = entry.m_body->takePendingTeleport();
                entry.resetPosition( pos );
                if ( entry.m_body->hasPendingOrientation() )
                {
                    const glm::quat q = entry.m_body->takePendingOrientation();
                    entry.resetOrientation( q );
                    setWorldPose( *entry.m_node, pos, q );
                }
                else
                {
                    // position-only teleport keeps orientation
                    setWorldTranslation( *entry.m_node, pos );
                }
                continue;
            }

            if ( !entry.m_body->isDynamic() )
            {
                entry.resetPosition( nodePose.m_center );
                entry.resetOrientation( nodePose.m_rotation );
                entry.m_scale = nodePose.m_scale;
                continue;
            }

            // Parented dynamics can accumulate float error vs lastWritten - scale epsilon
            // by pose magnitude so round-trip noise is not treated as an external write.
            const glm::vec3 delta   = nodePose.m_center - entry.m_lastWritten;
            const float     maxLen2 = std::max( glm::dot( entry.m_lastWritten, entry.m_lastWritten ), glm::dot( nodePose.m_center, nodePose.m_center ) );
            const float     scale   = std::max( 1.0f, std::sqrt( maxLen2 ) );
            const float     eps     = g_kEpsilon * scale;
            if ( glm::dot( delta, delta ) > eps * eps )
            {
                entry.resetPosition( nodePose.m_center );
                entry.m_scale = nodePose.m_scale;
            }

            if ( quatMeaningfullyDifferent( nodePose.m_rotation, entry.m_lastWrittenOrientation ) )
            {
                entry.resetOrientation( nodePose.m_rotation );
                entry.m_scale = nodePose.m_scale;
            }
        }

        // transforms don't change between substeps
        for ( TColliderEntry& entry : std::views::values( m_colliders ) )
            if ( entry.m_body == nullptr && entry.m_collider != nullptr && entry.m_collider->m_enabled ) refreshStaticCache( entry );

        const float frameTime = std::min( p_dt, g_kMaxFrame );
        m_accumulator += frameTime;

        const float stepDt      = fixedDt();
        m_lastStepCount         = 0;
        m_lastTriggerEventCount = 0;
        while ( m_accumulator >= stepDt && m_lastStepCount < g_kMaxSteps )
        {
            for ( auto& entry : std::views::values( m_bodies ) )
            {
                if ( entry.m_body->isDynamic() )
                {
                    entry.m_previousPosition    = entry.m_position;
                    entry.m_previousOrientation = entry.m_orientation;
                }
            }

            step( stepDt );
            m_accumulator -= stepDt;
            ++m_lastStepCount;
        }

        m_alpha = m_accumulator / stepDt;
        writeTransforms();
    }

    void TPhysicsSystem::step( float p_dt )
    {
        applySprings();
        integrateBodies( p_dt );
        collideAndResolve();
    }

    void TPhysicsSystem::applySprings()
    {
        for ( auto& entry : std::views::values( m_springs ) )
        {
            TSpringComponent& spring = *entry.m_spring;
            if ( !spring.m_enabled || entry.m_node == nullptr ) continue;

            TSceneNode* nodeA = entry.m_node;
            TSceneNode* nodeB = nullptr;

            if ( !spring.m_useWorldAnchor )
            {
                TLevelStore* store = nodeA->store();
                if ( store == nullptr || !spring.m_other.valid() ) continue;

                if ( entry.m_cachedOther != spring.m_other || entry.m_otherNode == nullptr || store->getNode( spring.m_other ) != entry.m_otherNode )
                {
                    entry.m_cachedOther = spring.m_other;
                    entry.m_otherNode   = store->getNode( spring.m_other );
                    entry.m_bodyB       = bodyOn( entry.m_otherNode );
                }
                nodeB = entry.m_otherNode;
                if ( nodeB == nullptr || nodeB == nodeA ) continue;
            }

            auto endpointState = [ this ]( TSceneNode* p_node, TRigidBodyComponent* p_bodyComp, const glm::vec3& p_localOffset, glm::vec3& p_point,
                                           glm::vec3& p_vel, TBodyEntry*& p_bodyOut )
            {
                p_bodyOut = nullptr;
                if ( p_node == nullptr ) return;
                if ( p_bodyComp != nullptr )
                {
                    auto it = m_bodies.find( p_bodyComp );
                    if ( it != m_bodies.end() )
                    {
                        p_bodyOut             = &it->second;
                        const glm::vec3 world = p_bodyOut->m_position + ( p_bodyOut->m_orientation * ( p_localOffset * p_bodyOut->m_scale ) );
                        p_point               = world;
                        p_vel                 = pointVelocity( *p_bodyComp, p_bodyOut->m_position, world );
                        return;
                    }
                }
                const TWorldPose pose = worldPose( *p_node );
                p_point               = pose.m_center + ( pose.m_rotation * ( p_localOffset * pose.m_scale ) );
                p_vel                 = glm::vec3( 0.0f );
            };

            glm::vec3   pointA{ 0.0f }, velA{ 0.0f };
            glm::vec3   pointB{ 0.0f }, velB{ 0.0f };
            TBodyEntry* bodyA = nullptr;
            TBodyEntry* bodyB = nullptr;
            endpointState( nodeA, entry.m_bodyA, spring.m_localOffsetA, pointA, velA, bodyA );

            if ( spring.m_useWorldAnchor )
            {
                pointB = spring.m_worldAnchor;
            }
            else
            {
                endpointState( nodeB, entry.m_bodyB, spring.m_localOffsetB, pointB, velB, bodyB );
            }

            glm::vec3 delta = pointA - pointB;
            float     dist  = glm::length( delta );
            if ( spring.m_restLength < 0.0f ) spring.m_restLength = dist;

            if ( dist < g_kEpsilon )
            {
                if ( spring.m_restLength <= g_kEpsilon ) continue;
                delta = glm::vec3( 0.0f, 1.0f, 0.0f );
                dist  = g_kEpsilon;
            }

            const glm::vec3 dir     = delta / dist;
            const float     stretch = dist - spring.m_restLength;
            const float     vAlong  = glm::dot( velA - velB, dir );
            const glm::vec3 forceA  = ( -spring.m_stiffness * stretch - spring.m_damping * vAlong ) * dir;

            if ( bodyA != nullptr && bodyA->m_body->isDynamic() ) bodyA->m_body->addForceAtPoint( forceA, pointA, bodyA->m_position );
            if ( bodyB != nullptr && bodyB->m_body->isDynamic() ) bodyB->m_body->addForceAtPoint( -forceA, pointB, bodyB->m_position );
        }
    }

    void TPhysicsSystem::integrateBodies( float p_dt )
    {
        for ( auto& entry : std::views::values( m_bodies ) )
        {
            TRigidBodyComponent& body = *entry.m_body;
            if ( !body.isDynamic() )
            {
                body.clearForces();
                continue;
            }

            glm::vec3 force = body.m_force;
            if ( body.m_useGravity ) force += m_gravity * body.m_mass * body.m_gravityScale;

            body.m_linearVelocity += force * body.m_invMass * p_dt;

            const glm::mat3 invI = worldInvInertia( entry.m_orientation, body.m_invInertia );
            body.m_angularVelocity += invI * body.m_torque * p_dt;

            const float linDamp = std::clamp( 1.0f - body.m_linearDamping, 0.0f, 1.0f );
            const float angDamp = std::clamp( 1.0f - body.m_angularDamping, 0.0f, 1.0f );
            body.m_linearVelocity *= std::pow( linDamp, p_dt * 60.0f );
            body.m_angularVelocity *= std::pow( angDamp, p_dt * 60.0f );

            entry.m_position += body.m_linearVelocity * p_dt;

            const glm::quat spin = 0.5f * glm::quat( 0.0f, body.m_angularVelocity.x, body.m_angularVelocity.y, body.m_angularVelocity.z ) * entry.m_orientation;
            entry.m_orientation  = glm::normalize( entry.m_orientation + spin * p_dt );

            body.clearForces();
        }
    }

    TColliderComponent* TPhysicsSystem::colliderOn( TSceneNode* p_node )
    {
        if ( p_node == nullptr ) return nullptr;
        return p_node->findComponent<TColliderComponent>();
    }

    TRigidBodyComponent* TPhysicsSystem::bodyOn( TSceneNode* p_node )
    {
        if ( p_node == nullptr ) return nullptr;
        return p_node->findComponent<TRigidBodyComponent>();
    }

    TPhysicsSystem::TOverlapKey TPhysicsSystem::makeOverlapKey( TColliderComponent* p_a, TColliderComponent* p_b )
    {
        if ( p_a > p_b ) std::swap( p_a, p_b );
        return TOverlapKey{ p_a, p_b };
    }

    TPhysicsSystem::TWorldPose TPhysicsSystem::worldPose( const TSceneNode& p_node )
    {
        const TTRS trs = decomposeTRS( p_node.worldMatrix() );
        return { trs.m_translation, trs.m_rotation, trs.m_scale };
    }

    void TPhysicsSystem::setWorldTranslation( TSceneNode& p_node, const glm::vec3& p_worldPos )
    {
        if ( auto parent = p_node.getParent() )
        {
            const glm::mat4 parentWorld = parent->worldMatrix();
            p_node.m_transform.setTranslation( glm::vec3( glm::inverse( parentWorld ) * glm::vec4( p_worldPos, 1.0f ) ) );
        }
        else
        {
            p_node.m_transform.setTranslation( p_worldPos );
        }
    }

    void TPhysicsSystem::setWorldPose( TSceneNode& p_node, const glm::vec3& p_worldPos, const glm::quat& p_worldRot )
    {
        const glm::quat q = glm::normalize( p_worldRot );
        if ( auto parent = p_node.getParent() )
        {
            const glm::mat4 parentMat = parent->worldMatrix();
            p_node.m_transform.setTranslation( glm::vec3( glm::inverse( parentMat ) * glm::vec4( p_worldPos, 1.0f ) ) );

            const glm::quat parentRot = decomposeTRS( parentMat ).m_rotation;
            p_node.m_transform.setRotation( glm::normalize( glm::inverse( parentRot ) * q ) );
        }
        else
        {
            p_node.m_transform.setTranslation( p_worldPos );
            p_node.m_transform.setRotation( q );
        }
    }

    TPhysicsSystem::TWorldAABB TPhysicsSystem::worldAabb( const TWorldPose& p_pose, const TColliderComponent& p_col )
    {
        TWorldAABB box{};
        if ( p_col.m_shape == TColliderShape::Sphere )
        {
            const glm::vec3 r( scaledRadius( p_col.m_radius, p_pose.m_scale ) );
            box.m_min = p_pose.m_center - r;
            box.m_max = p_pose.m_center + r;
        }
        else if ( p_col.m_shape == TColliderShape::Capsule || p_col.m_shape == TColliderShape::Cylinder )
        {
            const float r = scaledRadialRadius( p_col.m_radius, p_pose.m_scale );
            const float h = scaledHalfHeight( p_col.m_halfHeight, p_pose.m_scale );
            glm::vec3   a, b;
            shaftEndpoints( p_pose.m_center, p_pose.m_rotation, h, a, b );
            const glm::vec3 pad( r );
            box.m_min = glm::min( a, b ) - pad;
            box.m_max = glm::max( a, b ) + pad;
        }
        else
        {
            const glm::vec3 wh = obbWorldHalfExtents( p_pose.m_rotation, scaledHalfExtents( p_col.m_halfExtents, p_pose.m_scale ) );
            box.m_min          = p_pose.m_center - wh;
            box.m_max          = p_pose.m_center + wh;
        }
        return box;
    }

    TPhysicsSystem::TShapeDims TPhysicsSystem::dimsOf( const TShapeWorld& p_s )
    {
        const TColliderComponent& c = *p_s.m_col;
        return { c.m_shape, scaledRadius( c.m_radius, p_s.m_scale ), scaledRadialRadius( c.m_radius, p_s.m_scale ),
                 scaledHalfHeight( c.m_halfHeight, p_s.m_scale ), scaledHalfExtents( c.m_halfExtents, p_s.m_scale ) };
    }

    bool TPhysicsSystem::narrowphase( const TShapeWorld& p_a, const TShapeDims& p_da, const TShapeWorld& p_b, const TShapeDims& p_db, glm::vec3& p_normal,
                                      float& p_penetration )
    {
        // Canonical order: p_da.m_shape >= p_db.m_shape. Normal points from B toward A.
        using S             = TColliderShape;
        const glm::vec3& ca = p_a.m_center;
        const glm::vec3& cb = p_b.m_center;
        const glm::quat& qa = p_a.m_rotation;
        const glm::quat& qb = p_b.m_rotation;

        switch ( p_da.m_shape )
        {
            case S::Sphere:
                return sphereVsSphere( ca, p_da.m_radius, cb, p_db.m_radius, p_normal, p_penetration );

            case S::Box:
                if ( p_db.m_shape == S::Box ) return obbVsObb( ca, qa, p_da.m_half, cb, qb, p_db.m_half, p_normal, p_penetration );
                if ( !sphereVsObb( cb, p_db.m_radius, ca, qa, p_da.m_half, p_normal, p_penetration ) ) return false;
                p_normal = -p_normal;
                return true;

            case S::Capsule:
                if ( p_db.m_shape == S::Sphere ) return capsuleVsSphere( ca, qa, p_da.m_radial, p_da.m_halfHeight, cb, p_db.m_radius, p_normal, p_penetration );
                if ( p_db.m_shape == S::Box ) return capsuleVsObb( ca, qa, p_da.m_radial, p_da.m_halfHeight, cb, qb, p_db.m_half, p_normal, p_penetration );
                return capsuleVsCapsule( ca, qa, p_da.m_radial, p_da.m_halfHeight, cb, qb, p_db.m_radial, p_db.m_halfHeight, p_normal, p_penetration );

            case S::Cylinder:
                switch ( p_db.m_shape )
                {
                    case S::Sphere:
                        return cylinderVsSphere( ca, qa, p_da.m_radial, p_da.m_halfHeight, cb, p_db.m_radius, p_normal, p_penetration );
                    case S::Box:
                        return cylinderVsObb( ca, qa, p_da.m_radial, p_da.m_halfHeight, cb, qb, p_db.m_half, p_normal, p_penetration );
                    case S::Capsule:
                        return cylinderVsCapsule( ca, qa, p_da.m_radial, p_da.m_halfHeight, cb, qb, p_db.m_radial, p_db.m_halfHeight, p_normal, p_penetration );
                    case S::Cylinder:
                        return cylinderVsCylinder( ca, qa, p_da.m_radial, p_da.m_halfHeight, cb, qb, p_db.m_radial, p_db.m_halfHeight, p_normal,
                                                   p_penetration );
                }
        }
        return false;
    }

    bool TPhysicsSystem::computeContact( const TShapeWorld& p_a, const TShapeWorld& p_b, TContact& p_out )
    {
        const TShapeDims da = dimsOf( p_a );
        const TShapeDims db = dimsOf( p_b );

        glm::vec3 normal{ 0.0f };
        float     penetration = 0.0f;
        bool      hit         = false;
        if ( da.m_shape >= db.m_shape )
            hit = narrowphase( p_a, da, p_b, db, normal, penetration );
        else if ( ( hit = narrowphase( p_b, db, p_a, da, normal, penetration ) ) )
            normal = -normal;

        if ( !hit || penetration <= 0.0f ) return false;
        p_out.m_normal      = normal;
        p_out.m_penetration = penetration;

        // Approximate world contact: surface of A along -normal from COM.
        float supportA = 0.0f;
        if ( da.m_shape == TColliderShape::Sphere )
            supportA = da.m_radius;
        else if ( da.m_shape == TColliderShape::Capsule )
            supportA = supportCapsule( p_a.m_rotation, da.m_radial, da.m_halfHeight, normal );
        else if ( da.m_shape == TColliderShape::Cylinder )
            supportA = supportCylinder( p_a.m_rotation, da.m_radial, da.m_halfHeight, normal );
        else
            supportA = supportAlongNormal( glm::mat3_cast( glm::normalize( p_a.m_rotation ) ), da.m_half, normal );
        p_out.m_point = p_a.m_center - normal * std::max( supportA - 0.5f * penetration, 0.0f );
        return true;
    }

    glm::mat3 TPhysicsSystem::worldInvInertia( const glm::quat& p_orientation, const glm::vec3& p_invInertiaDiag )
    {
        const glm::mat3 r = glm::mat3_cast( glm::normalize( p_orientation ) );
        glm::mat3       invLocal( 0.0f );
        invLocal[ 0 ][ 0 ] = p_invInertiaDiag.x;
        invLocal[ 1 ][ 1 ] = p_invInertiaDiag.y;
        invLocal[ 2 ][ 2 ] = p_invInertiaDiag.z;
        return r * invLocal * glm::transpose( r );
    }

    glm::vec3 TPhysicsSystem::pointVelocity( const TRigidBodyComponent& p_body, const glm::vec3& p_com, const glm::vec3& p_worldPoint )
    {
        return p_body.m_linearVelocity + glm::cross( p_body.m_angularVelocity, p_worldPoint - p_com );
    }

    void TPhysicsSystem::applyContactImpulse( TBodyEntry& p_entry, const glm::vec3& p_normal, const glm::vec3& p_contactPoint, float p_restitution )
    {
        TRigidBodyComponent& body = *p_entry.m_body;
        const glm::vec3      r    = p_contactPoint - p_entry.m_position;
        const glm::vec3      v    = pointVelocity( body, p_entry.m_position, p_contactPoint );
        const float          vn   = glm::dot( v, p_normal );
        if ( vn >= 0.0f ) return;

        const float     bounce  = ( -vn >= g_kRestNormalSpeed ) ? p_restitution : 0.0f;
        const glm::mat3 invI    = worldInvInertia( p_entry.m_orientation, body.m_invInertia );
        const glm::vec3 rn      = glm::cross( r, p_normal );
        const float     angTerm = glm::dot( p_normal, glm::cross( invI * rn, r ) );
        const float     denom   = body.m_invMass + angTerm;
        if ( denom <= g_kEpsilon ) return;

        const float     j       = -( 1.0f + bounce ) * vn / denom;
        const glm::vec3 impulse = j * p_normal;
        body.m_linearVelocity += impulse * body.m_invMass;
        body.m_angularVelocity += invI * glm::cross( r, impulse );
    }

    void TPhysicsSystem::resolveDynamicVsStatic( TBodyEntry& p_dyn, const TColliderComponent& p_dynCol, const glm::vec3& p_dynScale,
                                                 const TWorldPose& p_staticPose, const TColliderComponent& p_staticCol )
    {
        TContact contact{};
        if ( !computeContact( { p_dyn.m_position, p_dyn.m_orientation, p_dynScale, &p_dynCol },
                              { p_staticPose.m_center, p_staticPose.m_rotation, p_staticPose.m_scale, &p_staticCol }, contact ) )
            return;

        // Impulse before positional correction so r = point - com stays consistent.
        applyContactImpulse( p_dyn, contact.m_normal, contact.m_point, p_dyn.m_body->m_restitution );
        p_dyn.m_position += contact.m_normal * contact.m_penetration;
    }

    void TPhysicsSystem::resolveDynamicVsDynamic( TBodyEntry& p_a, const TColliderComponent& p_colA, const glm::vec3& p_scaleA, TBodyEntry& p_b,
                                                  const TColliderComponent& p_colB, const glm::vec3& p_scaleB )
    {
        TContact contact{};
        if ( !computeContact( { p_a.m_position, p_a.m_orientation, p_scaleA, &p_colA }, { p_b.m_position, p_b.m_orientation, p_scaleB, &p_colB }, contact ) )
            return;

        TRigidBodyComponent& bodyA  = *p_a.m_body;
        TRigidBodyComponent& bodyB  = *p_b.m_body;
        const float          invSum = bodyA.m_invMass + bodyB.m_invMass;
        if ( invSum <= g_kEpsilon ) return;

        const glm::vec3 rA     = contact.m_point - p_a.m_position;
        const glm::vec3 rB     = contact.m_point - p_b.m_position;
        const glm::vec3 relVel = pointVelocity( bodyA, p_a.m_position, contact.m_point ) - pointVelocity( bodyB, p_b.m_position, contact.m_point );
        const float     vn     = glm::dot( relVel, contact.m_normal );
        if ( vn < 0.0f )
        {
            float e = std::min( bodyA.m_restitution, bodyB.m_restitution );
            if ( -vn < g_kRestNormalSpeed ) e = 0.0f;

            const glm::mat3 invIA = worldInvInertia( p_a.m_orientation, bodyA.m_invInertia );
            const glm::mat3 invIB = worldInvInertia( p_b.m_orientation, bodyB.m_invInertia );
            const float     angA  = glm::dot( contact.m_normal, glm::cross( invIA * glm::cross( rA, contact.m_normal ), rA ) );
            const float     angB  = glm::dot( contact.m_normal, glm::cross( invIB * glm::cross( rB, contact.m_normal ), rB ) );
            const float     denom = invSum + angA + angB;
            if ( denom > g_kEpsilon )
            {
                const float     j       = -( 1.0f + e ) * vn / denom;
                const glm::vec3 impulse = j * contact.m_normal;
                bodyA.m_linearVelocity += impulse * bodyA.m_invMass;
                bodyB.m_linearVelocity -= impulse * bodyB.m_invMass;
                bodyA.m_angularVelocity += invIA * glm::cross( rA, impulse );
                bodyB.m_angularVelocity -= invIB * glm::cross( rB, impulse );
            }
        }

        const float shareA = bodyA.m_invMass / invSum;
        const float shareB = bodyB.m_invMass / invSum;
        p_a.m_position += contact.m_normal * ( contact.m_penetration * shareA );
        p_b.m_position -= contact.m_normal * ( contact.m_penetration * shareB );
    }

    void TPhysicsSystem::emitOverlap( TColliderComponent& p_a, TSceneNode& p_nodeA, TColliderComponent& p_b, TSceneNode& p_nodeB, TOverlapPhase p_phase )
    {
        ++m_lastTriggerEventCount;
        if ( !p_a.m_onOverlap && !p_b.m_onOverlap && !m_overlapListener ) return;

        // Capture identities + copy callbacks before invoke - a callback may destroy either side.
        TColliderComponent* const a        = &p_a;
        TColliderComponent* const b        = &p_b;
        TSceneNode* const         nodeA    = &p_nodeA;
        TSceneNode* const         nodeB    = &p_nodeB;
        const TOverlapCallback    cbA      = p_a.m_onOverlap;
        const TOverlapCallback    cbB      = p_b.m_onOverlap;
        const TOverlapListener    listener = m_overlapListener;

        if ( cbA ) cbA( *nodeA, *nodeB, p_phase );
        if ( !m_colliders.contains( a ) || !m_colliders.contains( b ) ) return;
        if ( cbB ) cbB( *nodeB, *nodeA, p_phase );
        if ( !m_colliders.contains( a ) || !m_colliders.contains( b ) ) return;
        if ( listener ) listener( *nodeA, *nodeB, p_phase );
    }

    void TPhysicsSystem::finishOverlapFrame()
    {
        // Snapshot events, commit active set (swap - no heap copy), then dispatch.
        // Member scratches (not frame arena): physics can run multiple fixed steps per frame.
        m_scratchOverlapEvents.clear();
        m_scratchOverlapEvents.reserve( m_activeOverlaps.size() + m_scratchOverlaps.size() );

        for ( const TOverlapKey& key : m_activeOverlaps )
        {
            if ( m_scratchOverlaps.contains( key ) ) continue;
            auto aIt = m_colliders.find( key.m_a );
            auto bIt = m_colliders.find( key.m_b );
            if ( aIt == m_colliders.end() || bIt == m_colliders.end() ) continue;
            m_scratchOverlapEvents.push_back( { aIt->second.m_collider, aIt->second.m_node, bIt->second.m_collider, bIt->second.m_node, TOverlapPhase::Exit } );
        }

        for ( const TOverlapKey& key : m_scratchOverlaps )
        {
            auto aIt = m_colliders.find( key.m_a );
            auto bIt = m_colliders.find( key.m_b );
            if ( aIt == m_colliders.end() || bIt == m_colliders.end() ) continue;

            const TOverlapPhase phase = m_activeOverlaps.contains( key ) ? TOverlapPhase::Stay : TOverlapPhase::Enter;
            m_scratchOverlapEvents.push_back( { aIt->second.m_collider, aIt->second.m_node, bIt->second.m_collider, bIt->second.m_node, phase } );
        }

        m_activeOverlaps.swap( m_scratchOverlaps );
        m_scratchOverlaps.clear();

        for ( const TOverlapEvent& e : m_scratchOverlapEvents )
        {
            if ( !m_colliders.contains( e.m_a ) || !m_colliders.contains( e.m_b ) ) continue;
            emitOverlap( *e.m_a, *e.m_nodeA, *e.m_b, *e.m_nodeB, e.m_phase );
        }
    }

    void TPhysicsSystem::refreshStaticCache( TColliderEntry& p_entry )
    {
        // version 0 = globals not computed yet
        const uint32_t version = p_entry.m_node->m_transform.globalVersion();
        const uint64_t hash    = shapeHash( *p_entry.m_collider );
        if ( version != 0 && version == p_entry.m_staticVersion && hash == p_entry.m_staticShapeHash ) return;

        p_entry.m_staticPose      = worldPose( *p_entry.m_node );
        p_entry.m_staticBox       = worldAabb( p_entry.m_staticPose, *p_entry.m_collider );
        p_entry.m_staticVersion   = std::max( version, 1u );
        p_entry.m_staticShapeHash = hash;
        m_staticDirty             = true;
    }

    void TPhysicsSystem::collideAndResolve()
    {
        TOMOS_HEAP_PROBE( "physics.collideAndResolve" );
        m_lastContactCount = 0;

        struct TCollCached
        {
            TColliderEntry* m_entry     = nullptr;
            TBodyEntry*     m_bodyEntry = nullptr;
            TWorldPose      m_pose{};
            TWorldAABB      m_box{};
            bool            m_dynamic = false;
            bool            m_static  = false;  // no rigid body: lives in the cached static grid
        };

        struct TCellRef
        {
            uint64_t m_key   = 0;
            int      m_index = 0;
        };

        TArena& arena = TFrameAllocator::get().arena();

        TArenaVector<TCollCached> colliders{ TArenaAllocator<TCollCached>( arena ) };
        colliders.reserve( m_colliders.size() );

        for ( auto& entry : std::views::values( m_colliders ) )
        {
            entry.m_stepIndex = -1;
            if ( entry.m_collider == nullptr || !entry.m_collider->m_enabled )
            {
                if ( entry.m_staticVersion != 0 ) m_staticDirty = true;
                entry.m_staticVersion = 0;
                continue;
            }

            TCollCached c{};
            c.m_entry  = &entry;
            c.m_static = entry.m_body == nullptr;

            if ( c.m_static )
            {
                c.m_pose = entry.m_staticPose;
                c.m_box  = entry.m_staticBox;
            }
            else if ( entry.m_body->isDynamic() )
            {
                if ( entry.m_bodyEntry == nullptr ) continue;
                c.m_bodyEntry       = entry.m_bodyEntry;
                c.m_dynamic         = true;
                c.m_pose.m_center   = entry.m_bodyEntry->m_position;
                c.m_pose.m_rotation = entry.m_bodyEntry->m_orientation;
                c.m_pose.m_scale    = entry.m_bodyEntry->m_scale;
                c.m_box             = worldAabb( c.m_pose, *entry.m_collider );
            }
            else
            {
                c.m_pose = worldPose( *entry.m_node );
                c.m_box  = worldAabb( c.m_pose, *entry.m_collider );
            }

            entry.m_stepIndex = static_cast<int>( colliders.size() );
            colliders.push_back( c );
        }

        const float cellSize = std::max( m_broadphaseCellSize, 0.1f );
        auto cellKey   = []( int p_x, int p_y, int p_z ) -> uint64_t
        {
            const auto ux = static_cast<uint32_t>( p_x );
            const auto uy = static_cast<uint32_t>( p_y );
            const auto uz = static_cast<uint32_t>( p_z );
            return ( static_cast<uint64_t>( ux ) * 73856093ull ) ^ ( static_cast<uint64_t>( uy ) * 19349663ull ) ^
                   ( static_cast<uint64_t>( uz ) * 83492791ull );
        };
        auto packPair = []( int p_a, int p_b ) -> uint64_t
        {
            if ( p_a > p_b ) std::swap( p_a, p_b );
            return ( static_cast<uint64_t>( static_cast<uint32_t>( p_a ) ) << 32 ) | static_cast<uint32_t>( p_b );
        };

        const int maxCellRefs = std::max( m_maxBroadphaseCellRefs, 1 );

        // Static grid: rebuilt only when a static collider is added, removed, moved or resized.
        if ( m_staticDirty )
        {
            m_staticDirty = false;
            m_staticGrid.clear();
            m_staticOversized.clear();
            for ( const TCollCached& c : colliders )
            {
                if ( !c.m_static ) continue;
                const TCellRange r = cellRange( c.m_box, g_kStaticCellSize );
                if ( r.count() <= 0 ) continue;
                if ( r.count() > maxCellRefs )
                {
                    m_staticOversized.push_back( c.m_entry );
                    continue;
                }
                r.forEach( [ & ]( int x, int y, int z ) { m_staticGrid[ cellKey( x, y, z ) ].push_back( c.m_entry ); } );
            }
        }


        TArenaVector<TCellRef> cellRefs{ TArenaAllocator<TCellRef>( arena ) };
        cellRefs.reserve( colliders.size() * 4 );

        TArenaVector<int> oversized{ TArenaAllocator<int>( arena ) };
        oversized.reserve( 4 );

        for ( int i = 0; i < static_cast<int>( colliders.size() ); ++i )
        {
            if ( colliders[ static_cast<size_t>( i ) ].m_static ) continue;  // in the cached static grid
            const TCellRange r = cellRange( colliders[ static_cast<size_t>( i ) ].m_box, cellSize );
            if ( r.count() <= 0 ) continue;
            if ( r.count() > maxCellRefs )
            {
                oversized.push_back( i );
                continue;
            }
            r.forEach( [ & ]( int x, int y, int z ) { cellRefs.push_back( TCellRef{ cellKey( x, y, z ), i } ); } );
        }

        std::sort( cellRefs.begin(), cellRefs.end(), []( const TCellRef& p_a, const TCellRef& p_b )
                   { return p_a.m_key < p_b.m_key || ( p_a.m_key == p_b.m_key && p_a.m_index < p_b.m_index ); } );

        TArenaVector<uint64_t> pairs{ TArenaAllocator<uint64_t>( arena ) };
        pairs.reserve( cellRefs.size() + oversized.size() * colliders.size() );

        for ( size_t begin = 0; begin < cellRefs.size(); )
        {
            size_t end = begin + 1;
            while ( end < cellRefs.size() && cellRefs[ end ].m_key == cellRefs[ begin ].m_key ) ++end;
            for ( size_t ii = begin; ii < end; ++ii )
            {
                for ( size_t jj = ii + 1; jj < end; ++jj )
                {
                    if ( cellRefs[ ii ].m_index == cellRefs[ jj ].m_index ) continue;
                    pairs.push_back( packPair( cellRefs[ ii ].m_index, cellRefs[ jj ].m_index ) );
                }
            }
            begin = end;
        }

        // Movers vs the cached static grid (and oversized statics such as map floors).
        for ( int i = 0; i < static_cast<int>( colliders.size() ); ++i )
        {
            const TCollCached& c = colliders[ static_cast<size_t>( i ) ];
            if ( c.m_static ) continue;
            const TCellRange r = cellRange( c.m_box, g_kStaticCellSize );
            if ( r.count() <= maxCellRefs )
            {
                r.forEach(
                        [ & ]( int x, int y, int z )
                        {
                            const auto cell = m_staticGrid.find( cellKey( x, y, z ) );
                            if ( cell == m_staticGrid.end() ) return;
                            for ( const TColliderEntry* e : cell->second )
                                if ( e->m_stepIndex >= 0 ) pairs.push_back( packPair( i, e->m_stepIndex ) );
                        } );
            }
            for ( const TColliderEntry* e : m_staticOversized )
                if ( e->m_stepIndex >= 0 ) pairs.push_back( packPair( i, e->m_stepIndex ) );
        }

        // Large non-static AABBs: pair against everything that moves.
        for ( int oi : oversized )
        {
            const bool oiDynamic = colliders[ static_cast<size_t>( oi ) ].m_dynamic;
            for ( int j = 0; j < static_cast<int>( colliders.size() ); ++j )
            {
                if ( j == oi ) continue;
                if ( !oiDynamic && !colliders[ static_cast<size_t>( j ) ].m_dynamic ) continue;
                pairs.push_back( packPair( oi, j ) );
            }
        }

        std::sort( pairs.begin(), pairs.end() );
        pairs.erase( std::unique( pairs.begin(), pairs.end() ), pairs.end() );

        m_scratchOverlaps.clear();

        for ( uint64_t packed : pairs )
        {
            const int    i = static_cast<int>( packed >> 32 );
            const int    j = static_cast<int>( packed & 0xffffffffu );
            TCollCached& a = colliders[ static_cast<size_t>( i ) ];
            TCollCached& b = colliders[ static_cast<size_t>( j ) ];
            if ( a.m_entry->m_node == b.m_entry->m_node ) continue;
            if ( !aabbOverlap( a.m_box.m_min, a.m_box.m_max, b.m_box.m_min, b.m_box.m_max ) ) continue;

            TColliderComponent& colA = *a.m_entry->m_collider;
            TColliderComponent& colB = *b.m_entry->m_collider;
            if ( !colA.interactsWith( colB ) ) continue;

            TContact contact{};
            if ( !computeContact( { a.m_pose.m_center, a.m_pose.m_rotation, a.m_pose.m_scale, &colA },
                                  { b.m_pose.m_center, b.m_pose.m_rotation, b.m_pose.m_scale, &colB }, contact ) )
                continue;

            const bool triggerPair = colA.m_isTrigger || colB.m_isTrigger;
            if ( triggerPair )
            {
                m_scratchOverlaps.insert( makeOverlapKey( &colA, &colB ) );
                continue;
            }

            if ( a.m_dynamic && b.m_dynamic )
            {
                resolveDynamicVsDynamic( *a.m_bodyEntry, colA, a.m_pose.m_scale, *b.m_bodyEntry, colB, b.m_pose.m_scale );
                a.m_pose.m_center   = a.m_bodyEntry->m_position;
                a.m_pose.m_rotation = a.m_bodyEntry->m_orientation;
                b.m_pose.m_center   = b.m_bodyEntry->m_position;
                b.m_pose.m_rotation = b.m_bodyEntry->m_orientation;
                a.m_box             = worldAabb( a.m_pose, colA );
                b.m_box             = worldAabb( b.m_pose, colB );
                ++m_lastContactCount;
            }
            else if ( a.m_dynamic && !b.m_dynamic )
            {
                resolveDynamicVsStatic( *a.m_bodyEntry, colA, a.m_pose.m_scale, b.m_pose, colB );
                a.m_pose.m_center   = a.m_bodyEntry->m_position;
                a.m_pose.m_rotation = a.m_bodyEntry->m_orientation;
                a.m_box             = worldAabb( a.m_pose, colA );
                ++m_lastContactCount;
            }
            else if ( b.m_dynamic && !a.m_dynamic )
            {
                resolveDynamicVsStatic( *b.m_bodyEntry, colB, b.m_pose.m_scale, a.m_pose, colA );
                b.m_pose.m_center   = b.m_bodyEntry->m_position;
                b.m_pose.m_rotation = b.m_bodyEntry->m_orientation;
                b.m_box             = worldAabb( b.m_pose, colB );
                ++m_lastContactCount;
            }
        }

        finishOverlapFrame();
    }

    void TPhysicsSystem::writeTransforms()
    {
        // Blend previous -> current by leftover accumulator fraction so the
        // rendered pose tracks wall-clock time between fixed steps.
        for ( auto& entry : std::views::values( m_bodies ) )
        {
            if ( !entry.m_body->isDynamic() ) continue;
            entry.m_lastWritten            = glm::mix( entry.m_previousPosition, entry.m_position, m_alpha );
            entry.m_lastWrittenOrientation = glm::normalize( glm::slerp( entry.m_previousOrientation, entry.m_orientation, m_alpha ) );
            setWorldPose( *entry.m_node, entry.m_lastWritten, entry.m_lastWrittenOrientation );
        }
    }

    void TPhysicsSystem::forEachBody( const std::function<void( const TBodyDebug& )>& p_fn ) const
    {
        for ( const auto& entry : std::views::values( m_bodies ) )
        {
            TBodyDebug d{};
            d.m_node           = entry.m_node;
            d.m_body           = entry.m_body;
            d.m_simPosition    = entry.m_position;
            d.m_simOrientation = entry.m_orientation;
            p_fn( d );
        }
    }

    void TPhysicsSystem::forEachCollider( const std::function<void( const TColliderDebug& )>& p_fn ) const
    {
        for ( const auto& entry : std::views::values( m_colliders ) )
        {
            TColliderDebug d{};
            d.m_node     = entry.m_node;
            d.m_collider = entry.m_collider;
            p_fn( d );
        }
    }

    bool TPhysicsSystem::colliderWorldAabb( const TSceneNode& p_node, const TColliderComponent& p_col, glm::vec3& p_min, glm::vec3& p_max )
    {
        if ( !p_col.m_enabled ) return false;
        const TWorldPose pose = worldPose( p_node );
        const TWorldAABB box  = worldAabb( pose, p_col );
        p_min                 = box.m_min;
        p_max                 = box.m_max;
        return true;
    }
}  // namespace Tomos
