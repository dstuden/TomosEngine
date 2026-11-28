#pragma once

#include <algorithm>
#include <cstdint>
#include <deque>
#include <functional>
#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>
#include <optional>
#include <span>
#include <unordered_map>
#include <vector>

#include "Tomos/systems/TSystem.hh"
#include "Tomos/systems/physics/TColliderComponent.hh"
#include "Tomos/systems/physics/TPhysicsLayers.hh"
#include "Tomos/systems/physics/TRigidBodyComponent.hh"
#include "Tomos/systems/physics/TSpringComponent.hh"
#include "Tomos/util/math/TRay.hh"

namespace Tomos
{
    class TSceneNode;
    class TTime;

    enum class TCollisionListenerId : uint32_t
    {
    };

    struct TRaycastHit
    {
        TSceneNode*         m_node     = nullptr;
        TColliderComponent* m_collider = nullptr;
        glm::vec3           m_point{ 0.0f };
        glm::vec3           m_normal{ 0.0f };
        float               m_distance = 0.0f;
    };

    struct TOverlapHit
    {
        TSceneNode*         m_node     = nullptr;
        TColliderComponent* m_collider = nullptr;
    };

    class TPhysicsSystem : public TSystem
    {
    public:
        static constexpr float g_kMaxFrame = 0.25f;
        static constexpr int   g_kMaxSteps = 8;
        // Below this inbound |vn|, cancel normal instead of bouncing (rest jitter).
        static constexpr float g_kRestNormalSpeed = 0.5f;

        glm::vec3 m_gravity{ 0.0f, -9.81f, 0.0f };
        float     m_broadphaseCellSize = 2.0f;
        // Colliders spanning more cells than this skip the grid and pair with everything.
        int m_maxBroadphaseCellRefs = 4096;

        using TCollisionListener = std::function<void( const TCollisionEvent& p_event )>;

        [[nodiscard]] bool matches( const TComponent& p_component ) const override;

        void componentCreated( TSceneNode& p_node, TComponent& p_component ) override;
        void componentDestroyed( TSceneNode& p_node, TComponent& p_component ) override;

        void update( float p_dt ) override;

        void bind( const TSystemContext& p_ctx ) override
        {
            m_time = p_ctx.m_time;
            m_ecs  = p_ctx.m_ecs;
        }

        [[nodiscard]] TCollisionListenerId addCollisionListener( TCollisionListener p_listener );
        void                               removeCollisionListener( TCollisionListenerId p_id );

        [[nodiscard]] std::optional<TRaycastHit> raycast( const TRay& p_ray, float p_maxDist, uint32_t p_mask = TPhysicsLayer::g_all,
                                                          const TSceneNode* p_ignore = nullptr ) const;

        [[nodiscard]] std::span<const TOverlapHit> overlapSphere( const glm::vec3& p_center, float p_radius, uint32_t p_mask = TPhysicsLayer::g_all );

        [[nodiscard]] float fixedDt() const;
        [[nodiscard]] float accumulator() const { return m_accumulator; }
        [[nodiscard]] float alpha() const { return m_alpha; }
        [[nodiscard]] int   lastStepCount() const { return m_lastStepCount; }
        [[nodiscard]] int   lastContactCount() const { return m_lastContactCount; }
        [[nodiscard]] int   lastCollisionEventCount() const { return m_lastCollisionEventCount; }
        [[nodiscard]] int   activePairCount() const { return static_cast<int>( m_pairs.size() ); }

        [[nodiscard]] size_t bodyCount() const { return m_bodies.size(); }
        [[nodiscard]] size_t colliderCount() const { return m_colliders.size(); }
        [[nodiscard]] size_t springCount() const { return m_springs.size(); }

        struct TBodyDebug
        {
            TSceneNode*                m_node = nullptr;
            const TRigidBodyComponent* m_body = nullptr;
            glm::vec3                  m_simPosition{ 0.0f };
            glm::quat                  m_simOrientation{ 1.0f, 0.0f, 0.0f, 0.0f };
        };

        struct TColliderDebug
        {
            TSceneNode*               m_node     = nullptr;
            const TColliderComponent* m_collider = nullptr;
        };

        void forEachBody( const std::function<void( const TBodyDebug& )>& p_fn ) const;
        void forEachCollider( const std::function<void( const TColliderDebug& )>& p_fn ) const;

        [[nodiscard]] static bool colliderWorldAabb( const TSceneNode& p_node, const TColliderComponent& p_col, glm::vec3& p_min, glm::vec3& p_max );

    private:
        struct TBodyEntry
        {
            TSceneNode*          m_node = nullptr;
            TRigidBodyComponent* m_body = nullptr;
            glm::vec3            m_position{ 0.0f };
            glm::vec3            m_previousPosition{ 0.0f };
            glm::vec3            m_lastWritten{ 0.0f };
            glm::quat            m_orientation{ 1.0f, 0.0f, 0.0f, 0.0f };
            glm::quat            m_previousOrientation{ 1.0f, 0.0f, 0.0f, 0.0f };
            glm::quat            m_lastWrittenOrientation{ 1.0f, 0.0f, 0.0f, 0.0f };
            glm::vec3            m_scale{ 1.0f };
            glm::vec3            m_frameForce{ 0.0f };
            glm::vec3            m_frameTorque{ 0.0f };

            // Snap without interpolating from the old pose.
            void resetPosition( const glm::vec3& p_pos ) { m_position = m_previousPosition = m_lastWritten = p_pos; }
            void resetOrientation( const glm::quat& p_rot ) { m_orientation = m_previousOrientation = m_lastWrittenOrientation = p_rot; }
        };

        struct TWorldPose
        {
            glm::vec3 m_center{ 0.0f };
            glm::quat m_rotation{ 1.0f, 0.0f, 0.0f, 0.0f };
            glm::vec3 m_scale{ 1.0f };
        };

        struct TWorldAABB
        {
            glm::vec3 m_min{ 0.0f };
            glm::vec3 m_max{ 0.0f };
        };

        struct TColliderEntry
        {
            TSceneNode*          m_node      = nullptr;
            TColliderComponent*  m_collider  = nullptr;
            TRigidBodyComponent* m_body      = nullptr;
            TBodyEntry*          m_bodyEntry = nullptr;  // m_bodies entry for m_body
            int                  m_stepIndex = -1;  // index in the current step's collider list; -1 = not in it
            uint32_t             m_pairCount = 0;

            // Static colliders: cached pose/bounds, valid while transform version and shape match.
            TWorldPose m_staticPose{};
            TWorldAABB m_staticBox{};
            uint32_t   m_staticVersion   = 0;  // 0 = not cached / not in the static grid
            uint64_t   m_staticShapeHash = 0;
        };

        struct TSpringEntry
        {
            TSceneNode*          m_node   = nullptr;
            TSpringComponent*    m_spring = nullptr;
            TRigidBodyComponent* m_bodyA  = nullptr;
            TNodeHandle          m_cachedOther{};
            TSceneNode*          m_otherNode = nullptr;
            TRigidBodyComponent* m_bodyB     = nullptr;
        };

        struct TContact
        {
            glm::vec3 m_normal{ 0.0f };  // from B toward A
            float     m_penetration = 0.0f;
            glm::vec3 m_point{ 0.0f };
        };

        struct TPairKey
        {
            TColliderComponent* m_a = nullptr;
            TColliderComponent* m_b = nullptr;

            bool operator==( const TPairKey& p_o ) const { return m_a == p_o.m_a && m_b == p_o.m_b; }
        };

        struct TPairKeyHash
        {
            size_t operator()( const TPairKey& p_k ) const noexcept
            {
                const auto ha = std::hash<const void*>{}( p_k.m_a );
                const auto hb = std::hash<const void*>{}( p_k.m_b );
                return ha ^ ( hb + 0x9e3779b9 + ( ha << 6 ) + ( ha >> 2 ) );
            }
        };

        struct TPairContact
        {
            glm::vec3 m_normal{ 0.0f };
            glm::vec3 m_point{ 0.0f };
            bool      m_trigger = false;
        };

        struct TPairState
        {
            TPairContact m_contact{};
            uint32_t     m_stamp = 0;
        };

        struct TPairEvent
        {
            TColliderComponent* m_a     = nullptr;
            TSceneNode*         m_nodeA = nullptr;
            TColliderComponent* m_b     = nullptr;
            TSceneNode*         m_nodeB = nullptr;
            TCollisionPhase     m_phase = TCollisionPhase::Stay;
            TPairContact        m_contact{};
        };

        struct TListenerEntry
        {
            TCollisionListenerId m_id{};
            TCollisionListener   m_fn;
        };

        void step( float p_dt );
        void applySprings();
        void integrateBodies( float p_dt );
        void collideAndResolve();
        void writeTransforms();
        void refreshInertia( TBodyEntry& p_entry, const TWorldPose& p_pose );
        void refreshStaticCache( TColliderEntry& p_entry );
        void              ensureBroadphase() const;
        [[nodiscard]] int maxCellRefs() const { return std::max( m_maxBroadphaseCellRefs, 1 ); }
        void              notePair( TColliderEntry& p_a, TColliderEntry& p_b, const glm::vec3& p_normalTowardA, const glm::vec3& p_point, bool p_trigger );
        void              finishPairStep();
        void              exitPairsOf( const TColliderComponent* p_col );
        void              emitCollision( const TPairEvent& p_event );

        [[nodiscard]] static TColliderComponent*  colliderOn( TSceneNode* p_node );
        [[nodiscard]] static TRigidBodyComponent* bodyOn( TSceneNode* p_node );

        static TPairKey    makePairKey( TColliderComponent* p_a, TColliderComponent* p_b );
        static TWorldPose  worldPose( const TSceneNode& p_node );
        static TWorldPose  queryPose( const TColliderEntry& p_entry );
        static void        setWorldTranslation( TSceneNode& p_node, const glm::vec3& p_worldPos );
        static void        setWorldPose( TSceneNode& p_node, const glm::vec3& p_worldPos, const glm::quat& p_worldRot );
        static TWorldAABB  worldAabb( const TWorldPose& p_pose, const TColliderComponent& p_col );
        // A collider placed in the world for a contact query.
        struct TShapeWorld
        {
            glm::vec3                 m_center{ 0.0f };
            glm::quat                 m_rotation{ 1.0f, 0.0f, 0.0f, 0.0f };
            glm::vec3                 m_scale{ 1.0f };
            const TColliderComponent* m_col = nullptr;
        };
        // Collider sizes after node scale.
        struct TShapeDims
        {
            TColliderShape m_shape{};
            float          m_radius{};  // sphere
            float          m_radial{};  // capsule / cylinder XZ radius
            float          m_halfHeight{};  // capsule / cylinder
            glm::vec3      m_half{ 0.0f };  // box
        };

        static TShapeDims dimsOf( const TShapeWorld& p_s );
        static bool       narrowphase( const TShapeWorld& p_a, const TShapeDims& p_da, const TShapeWorld& p_b, const TShapeDims& p_db, glm::vec3& p_normal,
                                       float& p_penetration );
        static bool       computeContact( const TShapeWorld& p_a, const TShapeWorld& p_b, TContact& p_out );
        static glm::mat3  worldInvInertia( const glm::quat& p_orientation, const glm::vec3& p_invInertiaDiag );
        static glm::vec3  pointVelocity( const TRigidBodyComponent& p_body, const glm::vec3& p_com, const glm::vec3& p_worldPoint );
        static void       applyContactImpulse( TBodyEntry& p_body, const glm::vec3& p_normal, const glm::vec3& p_contactPoint, float p_restitution );
        static void resolveDynamicVsStatic( TBodyEntry& p_dyn, const TColliderComponent& p_dynCol, const glm::vec3& p_dynScale, const TWorldPose& p_staticPose,
                                            const TColliderComponent& p_staticCol );
        static void resolveDynamicVsDynamic( TBodyEntry& p_a, const TColliderComponent& p_colA, const glm::vec3& p_scaleA, TBodyEntry& p_b,
                                             const TColliderComponent& p_colB, const glm::vec3& p_scaleB );

        std::unordered_map<TRigidBodyComponent*, TBodyEntry>    m_bodies;
        std::unordered_map<TColliderComponent*, TColliderEntry> m_colliders;

        static constexpr float                                                   g_kStaticCellSize = 8.0f;
        mutable std::unordered_map<uint64_t, std::vector<const TColliderEntry*>> m_staticGrid;
        mutable std::vector<const TColliderEntry*>                               m_staticOversized;
        mutable TWorldAABB                                                       m_staticBounds{};
        mutable bool                                                             m_staticDirty = true;
        mutable std::vector<const TColliderEntry*>                               m_movers;
        mutable bool                                                             m_moversDirty = true;

        std::unordered_map<TSpringComponent*, TSpringEntry>    m_springs;
        std::unordered_map<TPairKey, TPairState, TPairKeyHash> m_pairs;
        uint32_t                                               m_stepStamp = 0;
        std::vector<TPairEvent>                                m_stepEvents;
        std::vector<TPairEvent>                                m_exitEvents;
        std::deque<TListenerEntry>                             m_listeners;
        uint32_t                                               m_nextListenerId = 1;
        int                                                    m_dispatchDepth  = 0;
        bool                                                   m_listenersDirty = false;
        std::vector<const TColliderEntry*>                     m_queryCandidates;
        std::vector<TOverlapHit>                               m_overlapHits;
        const TTime*                                           m_time = nullptr;
        TECS*                                                  m_ecs  = nullptr;

        float m_accumulator             = 0.0f;
        float m_alpha                   = 0.0f;
        int   m_lastStepCount           = 0;
        int   m_lastContactCount        = 0;
        int   m_lastCollisionEventCount = 0;
    };
}  // namespace Tomos
