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

#include "Tomos/core/ecs/TECS.hh"
#include "Tomos/core/scene/TSceneNode.hh"
#include "Tomos/systems/physics/TPhysicsShapes.hh"
#include "Tomos/util/math/TDecompose.hh"
#include "Tomos/util/memory/TArenaAllocator.hh"
#include "Tomos/util/memory/TFrameAllocator.hh"
#include "Tomos/util/memory/TLevelStore.hh"
#include "Tomos/util/time/TTime.hh"

namespace Tomos
{
    using namespace PhysicsShapes;

    namespace
    {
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

        uint64_t cellKey( int p_x, int p_y, int p_z )
        {
            const auto ux = static_cast<uint32_t>( p_x );
            const auto uy = static_cast<uint32_t>( p_y );
            const auto uz = static_cast<uint32_t>( p_z );
            return ( static_cast<uint64_t>( ux ) * 73856093ull ) ^ ( static_cast<uint64_t>( uy ) * 19349663ull ) ^
                   ( static_cast<uint64_t>( uz ) * 83492791ull );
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

        bool quatMeaningfullyDifferent( const glm::quat& p_a, const glm::quat& p_b ) { return ( 1.0f - std::abs( glm::dot( p_a, p_b ) ) ) > 1e-6f; }

        std::optional<TShapeRayHit> rayVsCollider( const TRay& p_ray, float p_maxT, const glm::vec3& p_center, const glm::quat& p_rot, const glm::vec3& p_scale,
                                                   const TColliderComponent& p_col )
        {
            switch ( p_col.m_shape )
            {
                case TColliderShape::Sphere:
                    return raySphere( p_ray, p_center, scaledRadius( p_col.m_radius, p_scale ), p_maxT );
                case TColliderShape::Box:
                    return rayObb( p_ray, p_center, p_rot, scaledHalfExtents( p_col.m_halfExtents, p_scale ), p_maxT );
                case TColliderShape::Capsule:
                    return rayCapsule( p_ray, p_center, p_rot, scaledRadialRadius( p_col.m_radius, p_scale ), scaledHalfHeight( p_col.m_halfHeight, p_scale ),
                                       p_maxT );
                case TColliderShape::Cylinder:
                    return rayCylinder( p_ray, p_center, p_rot, scaledRadialRadius( p_col.m_radius, p_scale ), scaledHalfHeight( p_col.m_halfHeight, p_scale ),
                                        p_maxT );
            }
            return std::nullopt;
        }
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
                    TColliderEntry& ce = it->second;
                    ce.m_body          = body;
                    ce.m_bodyEntry     = &entry;
                    if ( ce.m_staticVersion != 0 ) m_staticDirty = true;
                    ce.m_staticVersion = 0;
                    m_moversDirty      = true;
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
            m_moversDirty      = true;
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
                    m_moversDirty          = true;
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
            const auto it = m_colliders.find( col );
            if ( it == m_colliders.end() ) return;
            if ( it->second.m_pairCount > 0 ) exitPairsOf( col );
            const auto self = m_colliders.find( col );
            if ( self == m_colliders.end() ) return;
            if ( self->second.m_staticVersion != 0 ) m_staticDirty = true;
            m_moversDirty = true;
            m_colliders.erase( self );
        }
    }

    void TPhysicsSystem::exitPairsOf( const TColliderComponent* p_col )
    {
        auto run = [ & ]( auto& p_exits )
        {
            for ( auto it = m_pairs.begin(); it != m_pairs.end(); )
            {
                if ( it->first.m_a != p_col && it->first.m_b != p_col )
                {
                    ++it;
                    continue;
                }
                const auto aIt = m_colliders.find( it->first.m_a );
                const auto bIt = m_colliders.find( it->first.m_b );
                if ( aIt != m_colliders.end() && bIt != m_colliders.end() )
                {
                    --aIt->second.m_pairCount;
                    --bIt->second.m_pairCount;
                    p_exits.push_back( TPairEvent{ .m_a       = aIt->second.m_collider,
                                                   .m_nodeA   = aIt->second.m_node,
                                                   .m_b       = bIt->second.m_collider,
                                                   .m_nodeB   = bIt->second.m_node,
                                                   .m_phase   = TCollisionPhase::Exit,
                                                   .m_contact = it->second.m_contact } );
                }
                it = m_pairs.erase( it );
            }
            for ( const TPairEvent& e : p_exits )
                if ( m_colliders.contains( e.m_a ) && m_colliders.contains( e.m_b ) ) emitCollision( e );
        };

        if ( TFrameAllocator* fa = TFrameAllocator::current() )
        {
            TArenaVector<TPairEvent> exits( TArenaAllocator<TPairEvent>( fa->arena() ) );
            run( exits );
            return;
        }
        std::vector<TPairEvent> exits;
        run( exits );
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
        if ( body.m_lockRotation )
        {
            body.m_invInertia      = glm::vec3( 0.0f );
            body.m_angularVelocity = glm::vec3( 0.0f );
            return;
        }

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

        for ( auto& entry : std::views::values( m_bodies ) )
        {
            entry.m_frameForce  = entry.m_body->m_force;
            entry.m_frameTorque = entry.m_body->m_torque;
        }

        const float stepDt        = fixedDt();
        m_lastStepCount           = 0;
        m_lastCollisionEventCount = 0;
        while ( m_accumulator >= stepDt && m_lastStepCount < g_kMaxSteps )
        {
            for ( auto& entry : std::views::values( m_bodies ) )
            {
                entry.m_body->m_force  = entry.m_frameForce;
                entry.m_body->m_torque = entry.m_frameTorque;
                if ( entry.m_body->isDynamic() )
                {
                    entry.m_previousPosition    = entry.m_position;
                    entry.m_previousOrientation = entry.m_orientation;
                }
            }

            if ( m_ecs != nullptr ) m_ecs->fixedUpdate( stepDt );
            step( stepDt );
            m_accumulator -= stepDt;
            ++m_lastStepCount;
        }

        for ( auto& entry : std::views::values( m_bodies ) ) entry.m_body->clearForces();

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
            if ( !body.isDynamic() ) continue;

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

    TPhysicsSystem::TPairKey TPhysicsSystem::makePairKey( TColliderComponent* p_a, TColliderComponent* p_b )
    {
        if ( p_a > p_b ) std::swap( p_a, p_b );
        return TPairKey{ .m_a = p_a, .m_b = p_b };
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

    TCollisionListenerId TPhysicsSystem::addCollisionListener( TCollisionListener p_listener )
    {
        const auto id = TCollisionListenerId{ m_nextListenerId++ };
        m_listeners.push_back( { .m_id = id, .m_fn = std::move( p_listener ) } );
        return id;
    }

    void TPhysicsSystem::removeCollisionListener( TCollisionListenerId p_id )
    {
        const auto it = std::ranges::find( m_listeners, p_id, &TListenerEntry::m_id );
        if ( it == m_listeners.end() ) return;
        if ( m_dispatchDepth == 0 )
        {
            m_listeners.erase( it );
            return;
        }
        it->m_id         = TCollisionListenerId{};
        m_listenersDirty = true;
    }

    void TPhysicsSystem::emitCollision( const TPairEvent& p_event )
    {
        ++m_lastCollisionEventCount;
        TColliderComponent* const a = p_event.m_a;
        TColliderComponent* const b = p_event.m_b;
        if ( !a->m_onCollision && !b->m_onCollision && m_listeners.empty() ) return;

        const TPairContact&   c = p_event.m_contact;
        const TCollisionEvent forA{ .m_self    = *p_event.m_nodeA,
                                    .m_other   = *p_event.m_nodeB,
                                    .m_phase   = p_event.m_phase,
                                    .m_trigger = c.m_trigger,
                                    .m_normal  = c.m_normal,
                                    .m_point   = c.m_point };
        const TCollisionEvent forB{ .m_self    = *p_event.m_nodeB,
                                    .m_other   = *p_event.m_nodeA,
                                    .m_phase   = p_event.m_phase,
                                    .m_trigger = c.m_trigger,
                                    .m_normal  = -c.m_normal,
                                    .m_point   = c.m_point };

        auto alive = [ & ] { return m_colliders.contains( a ) && m_colliders.contains( b ); };

        if ( a->m_onCollision )
        {
            const TCollisionCallback callback = a->m_onCollision;
            callback( forA );
            if ( !alive() ) return;
        }
        if ( b->m_onCollision )
        {
            const TCollisionCallback callback = b->m_onCollision;
            callback( forB );
        }

        ++m_dispatchDepth;
        const size_t count = m_listeners.size();
        for ( size_t i = 0; i < count && alive(); ++i )
            if ( m_listeners[ i ].m_id != TCollisionListenerId{} ) m_listeners[ i ].m_fn( forA );
        if ( --m_dispatchDepth == 0 && m_listenersDirty )
        {
            std::erase_if( m_listeners, []( const TListenerEntry& p_e ) { return p_e.m_id == TCollisionListenerId{}; } );
            m_listenersDirty = false;
        }
    }

    void TPhysicsSystem::notePair( TColliderEntry& p_a, TColliderEntry& p_b, const glm::vec3& p_normalTowardA, const glm::vec3& p_point, bool p_trigger )
    {
        const TPairKey     key = makePairKey( p_a.m_collider, p_b.m_collider );
        const TPairContact contact{ .m_normal = key.m_a == p_a.m_collider ? p_normalTowardA : -p_normalTowardA, .m_point = p_point, .m_trigger = p_trigger };

        const auto [ it, entered ] = m_pairs.try_emplace( key );
        it->second                 = TPairState{ .m_contact = contact, .m_stamp = m_stepStamp };
        if ( entered )
        {
            ++p_a.m_pairCount;
            ++p_b.m_pairCount;
        }

        const bool aFirst = key.m_a == p_a.m_collider;
        m_stepEvents.push_back( TPairEvent{ .m_a       = key.m_a,
                                            .m_nodeA   = aFirst ? p_a.m_node : p_b.m_node,
                                            .m_b       = key.m_b,
                                            .m_nodeB   = aFirst ? p_b.m_node : p_a.m_node,
                                            .m_phase   = entered ? TCollisionPhase::Enter : TCollisionPhase::Stay,
                                            .m_contact = contact } );
    }

    void TPhysicsSystem::finishPairStep()
    {
        m_exitEvents.clear();
        for ( auto it = m_pairs.begin(); it != m_pairs.end(); )
        {
            if ( it->second.m_stamp == m_stepStamp )
            {
                ++it;
                continue;
            }
            const auto aIt = m_colliders.find( it->first.m_a );
            const auto bIt = m_colliders.find( it->first.m_b );
            if ( aIt != m_colliders.end() && bIt != m_colliders.end() )
            {
                --aIt->second.m_pairCount;
                --bIt->second.m_pairCount;
                m_exitEvents.push_back( TPairEvent{ .m_a       = aIt->second.m_collider,
                                                    .m_nodeA   = aIt->second.m_node,
                                                    .m_b       = bIt->second.m_collider,
                                                    .m_nodeB   = bIt->second.m_node,
                                                    .m_phase   = TCollisionPhase::Exit,
                                                    .m_contact = it->second.m_contact } );
            }
            it = m_pairs.erase( it );
        }

        for ( const std::vector<TPairEvent>* events : { &m_exitEvents, &m_stepEvents } )
            for ( const TPairEvent& e : *events )
                if ( m_colliders.contains( e.m_a ) && m_colliders.contains( e.m_b ) ) emitCollision( e );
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
        ++m_stepStamp;
        m_stepEvents.clear();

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

            const bool isStatic  = entry.m_body == nullptr;
            const bool isDynamic = !isStatic && entry.m_body->isDynamic();
            if ( isDynamic && entry.m_bodyEntry == nullptr ) continue;

            TCollCached c{ .m_entry     = &entry,
                           .m_bodyEntry = isDynamic ? entry.m_bodyEntry : nullptr,
                           .m_pose      = queryPose( entry ),
                           .m_dynamic   = isDynamic,
                           .m_static    = isStatic };
            c.m_box = isStatic ? entry.m_staticBox : worldAabb( c.m_pose, *entry.m_collider );

            entry.m_stepIndex = static_cast<int>( colliders.size() );
            colliders.push_back( c );
        }

        const float cellSize = std::max( m_broadphaseCellSize, 0.1f );
        auto        packPair = []( int p_a, int p_b ) -> uint64_t
        {
            if ( p_a > p_b ) std::swap( p_a, p_b );
            return ( static_cast<uint64_t>( static_cast<uint32_t>( p_a ) ) << 32 ) | static_cast<uint32_t>( p_b );
        };

        const int cellRefCap = maxCellRefs();
        ensureBroadphase();

        TArenaVector<TCellRef> cellRefs{ TArenaAllocator<TCellRef>( arena ) };
        cellRefs.reserve( colliders.size() * 4 );

        TArenaVector<int> oversized{ TArenaAllocator<int>( arena ) };
        oversized.reserve( 4 );

        for ( int i = 0; i < static_cast<int>( colliders.size() ); ++i )
        {
            if ( colliders[ static_cast<size_t>( i ) ].m_static ) continue;  // in the cached static grid
            const TCellRange r = cellRange( colliders[ static_cast<size_t>( i ) ].m_box, cellSize );
            if ( r.count() <= 0 ) continue;
            if ( r.count() > cellRefCap )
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
            if ( r.count() <= cellRefCap )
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
            if ( triggerPair || colA.m_reportContacts || colB.m_reportContacts )
                notePair( *a.m_entry, *b.m_entry, contact.m_normal, contact.m_point, triggerPair );
            if ( triggerPair ) continue;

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

        finishPairStep();
    }

    void TPhysicsSystem::ensureBroadphase() const
    {
        if ( m_moversDirty )
        {
            m_movers.clear();
            for ( const TColliderEntry& entry : std::views::values( m_colliders ) )
                if ( entry.m_body != nullptr ) m_movers.push_back( &entry );
            m_moversDirty = false;
        }

        if ( !m_staticDirty ) return;
        for ( auto& cell : std::views::values( m_staticGrid ) ) cell.clear();
        m_staticOversized.clear();
        m_staticBounds = { glm::vec3( std::numeric_limits<float>::max() ), glm::vec3( std::numeric_limits<float>::lowest() ) };

        const int cellRefCap = maxCellRefs();
        for ( const TColliderEntry& entry : std::views::values( m_colliders ) )
        {
            if ( entry.m_body != nullptr || entry.m_staticVersion == 0 || !entry.m_collider->m_enabled ) continue;
            const TCellRange r = cellRange( entry.m_staticBox, g_kStaticCellSize );
            if ( r.count() <= 0 ) continue;
            if ( r.count() > cellRefCap )
            {
                m_staticOversized.push_back( &entry );
                continue;
            }
            r.forEach( [ & ]( int p_x, int p_y, int p_z ) { m_staticGrid[ cellKey( p_x, p_y, p_z ) ].push_back( &entry ); } );
            m_staticBounds.m_min = glm::min( m_staticBounds.m_min, entry.m_staticBox.m_min );
            m_staticBounds.m_max = glm::max( m_staticBounds.m_max, entry.m_staticBox.m_max );
        }
        m_staticDirty = false;
    }

    TPhysicsSystem::TWorldPose TPhysicsSystem::queryPose( const TColliderEntry& p_entry )
    {
        if ( p_entry.m_body == nullptr ) return p_entry.m_staticPose;
        if ( p_entry.m_body->isDynamic() && p_entry.m_bodyEntry != nullptr )
            return { p_entry.m_bodyEntry->m_position, p_entry.m_bodyEntry->m_orientation, p_entry.m_bodyEntry->m_scale };
        return worldPose( *p_entry.m_node );
    }

    std::optional<TRaycastHit> TPhysicsSystem::raycast( const TRay& p_ray, float p_maxDist, uint32_t p_mask, const TSceneNode* p_ignore ) const
    {
        ensureBroadphase();

        std::optional<TRaycastHit> best;
        float                      bestT = p_maxDist;
        auto                       test  = [ & ]( const TColliderEntry& p_entry, const TWorldPose& p_pose )
        {
            const TColliderComponent& col = *p_entry.m_collider;
            if ( !col.m_enabled || ( col.m_layer & p_mask ) == 0 || p_entry.m_node == p_ignore ) return;
            const auto hit = rayVsCollider( p_ray, bestT, p_pose.m_center, p_pose.m_rotation, p_pose.m_scale, col );
            if ( !hit ) return;
            bestT = hit->m_t;
            best  = TRaycastHit{ .m_node     = p_entry.m_node,
                                 .m_collider = p_entry.m_collider,
                                 .m_point    = p_ray.at( hit->m_t ),
                                 .m_normal   = hit->m_normal,
                                 .m_distance = hit->m_t };
        };

        for ( const TColliderEntry* entry : m_movers )
        {
            const TWorldPose pose = queryPose( *entry );
            const TWorldAABB box  = worldAabb( pose, *entry->m_collider );
            const auto       span = rayAabb( p_ray, box.m_min, box.m_max );
            if ( span && span->x <= bestT ) test( *entry, pose );
        }

        for ( const TColliderEntry* entry : m_staticOversized ) test( *entry, entry->m_staticPose );

        const auto span = rayAabb( p_ray, m_staticBounds.m_min, m_staticBounds.m_max );
        if ( m_staticGrid.empty() || !span ) return best;

        float      t    = std::max( span->x, 0.0f );
        glm::ivec3 cell = glm::ivec3( glm::floor( p_ray.at( t ) / g_kStaticCellSize ) );
        glm::ivec3 step( 0 );
        glm::vec3  tMax( std::numeric_limits<float>::infinity() );
        glm::vec3  tDelta( std::numeric_limits<float>::infinity() );
        for ( int axis = 0; axis < 3; ++axis )
        {
            const float d = p_ray.m_dir[ axis ];
            if ( std::abs( d ) < g_kEpsilon ) continue;
            step[ axis ]         = d > 0.0f ? 1 : -1;
            const float boundary = static_cast<float>( cell[ axis ] + ( d > 0.0f ? 1 : 0 ) ) * g_kStaticCellSize;
            tMax[ axis ]         = ( boundary - p_ray.m_origin[ axis ] ) / d;
            tDelta[ axis ]       = g_kStaticCellSize / std::abs( d );
        }

        while ( t <= std::min( span->y, bestT ) )
        {
            if ( const auto it = m_staticGrid.find( cellKey( cell.x, cell.y, cell.z ) ); it != m_staticGrid.end() )
                for ( const TColliderEntry* entry : it->second ) test( *entry, entry->m_staticPose );

            const int axis = tMax.x < tMax.y ? ( tMax.x < tMax.z ? 0 : 2 ) : ( tMax.y < tMax.z ? 1 : 2 );
            t              = tMax[ axis ];
            cell[ axis ] += step[ axis ];
            tMax[ axis ] += tDelta[ axis ];
        }
        return best;
    }

    std::span<const TOverlapHit> TPhysicsSystem::overlapSphere( const glm::vec3& p_center, float p_radius, uint32_t p_mask )
    {
        ensureBroadphase();
        m_queryCandidates.clear();
        m_overlapHits.clear();

        const TWorldAABB box{ p_center - glm::vec3( p_radius ), p_center + glm::vec3( p_radius ) };
        for ( const TColliderEntry* entry : m_movers )
        {
            const TWorldAABB moverBox = worldAabb( queryPose( *entry ), *entry->m_collider );
            if ( aabbOverlap( box.m_min, box.m_max, moverBox.m_min, moverBox.m_max ) ) m_queryCandidates.push_back( entry );
        }

        m_queryCandidates.insert( m_queryCandidates.end(), m_staticOversized.begin(), m_staticOversized.end() );
        const auto addCell = [ & ]( const std::vector<const TColliderEntry*>& p_cell )
        { m_queryCandidates.insert( m_queryCandidates.end(), p_cell.begin(), p_cell.end() ); };
        const TCellRange cells = cellRange( box, g_kStaticCellSize );
        if ( cells.count() > maxCellRefs() )
        {
            for ( const auto& cell : std::views::values( m_staticGrid ) ) addCell( cell );
        }
        else
        {
            cells.forEach(
                    [ & ]( int p_x, int p_y, int p_z )
                    {
                        if ( const auto it = m_staticGrid.find( cellKey( p_x, p_y, p_z ) ); it != m_staticGrid.end() ) addCell( it->second );
                    } );
        }
        std::ranges::sort( m_queryCandidates );
        const auto duplicates = std::ranges::unique( m_queryCandidates );
        m_queryCandidates.erase( duplicates.begin(), duplicates.end() );

        const TShapeWorld sphere{ p_center, glm::quat( 1.0f, 0.0f, 0.0f, 0.0f ), glm::vec3( 1.0f ), nullptr };
        const TShapeDims  sphereDims{ .m_shape = TColliderShape::Sphere, .m_radius = p_radius };
        for ( const TColliderEntry* entry : m_queryCandidates )
        {
            const TColliderComponent& col = *entry->m_collider;
            if ( !col.m_enabled || ( col.m_layer & p_mask ) == 0 ) continue;
            const TWorldPose  pose = queryPose( *entry );
            const TShapeWorld shape{ pose.m_center, pose.m_rotation, pose.m_scale, &col };
            glm::vec3         normal{ 0.0f };
            float             penetration = 0.0f;
            if ( narrowphase( shape, dimsOf( shape ), sphere, sphereDims, normal, penetration ) && penetration > 0.0f )
                m_overlapHits.push_back( { entry->m_node, entry->m_collider } );
        }
        return m_overlapHits;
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
