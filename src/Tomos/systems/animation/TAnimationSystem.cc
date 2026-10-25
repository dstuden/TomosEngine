#include "Tomos/systems/animation/TAnimationSystem.hh"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <glm/gtc/quaternion.hpp>
#include <limits>
#include <string>
#include <unordered_map>

#include "Tomos/core/scene/TSceneNode.hh"
#include "Tomos/systems/asset/TAssetSystem.hh"

namespace Tomos
{
    namespace
    {
        constexpr uint32_t g_kInvalidPoseSlot = std::numeric_limits<uint32_t>::max();

        // Lower-bound index of the key at or before p_time; returns [i0, i1, t].
        struct TSampleKeys
        {
            size_t m_i0 = 0;
            size_t m_i1 = 0;
            float  m_t  = 0.0f;
        };

        TSampleKeys sampleKeys( const std::vector<float>& p_times, float p_time )
        {
            TSampleKeys out{};
            if ( p_times.empty() ) return out;
            if ( p_times.size() == 1 || p_time <= p_times.front() )
            {
                out.m_i0 = out.m_i1 = 0;
                return out;
            }
            if ( p_time >= p_times.back() )
            {
                out.m_i0 = out.m_i1 = p_times.size() - 1;
                return out;
            }

            const auto it  = std::upper_bound( p_times.begin(), p_times.end(), p_time );
            out.m_i1       = static_cast<size_t>( it - p_times.begin() );
            out.m_i0       = out.m_i1 - 1;
            const float t0 = p_times[ out.m_i0 ];
            const float t1 = p_times[ out.m_i1 ];
            out.m_t        = ( t1 > t0 ) ? ( p_time - t0 ) / ( t1 - t0 ) : 0.0f;
            return out;
        }

        void sampleChannel( const TAnimationChannel& p_ch, float p_time, TAnimationSystem::TJointPose& p_pose )
        {
            const TSampleKeys keys = sampleKeys( p_ch.m_times, p_time );
            switch ( p_ch.m_path )
            {
                case TAnimPath::Translation:
                    if ( p_ch.m_translations.empty() ) break;
                    p_pose.m_hasT = true;
                    p_pose.m_t    = ( keys.m_i0 == keys.m_i1 ) ? p_ch.m_translations[ keys.m_i0 ]
                                                               : glm::mix( p_ch.m_translations[ keys.m_i0 ], p_ch.m_translations[ keys.m_i1 ], keys.m_t );
                    break;
                case TAnimPath::Rotation:
                    if ( p_ch.m_rotations.empty() ) break;
                    p_pose.m_hasR = true;
                    p_pose.m_r    = ( keys.m_i0 == keys.m_i1 )
                                            ? p_ch.m_rotations[ keys.m_i0 ]
                                            : glm::normalize( glm::slerp( p_ch.m_rotations[ keys.m_i0 ], p_ch.m_rotations[ keys.m_i1 ], keys.m_t ) );
                    break;
                case TAnimPath::Scale:
                    if ( p_ch.m_scales.empty() ) break;
                    p_pose.m_hasS = true;
                    p_pose.m_s    = ( keys.m_i0 == keys.m_i1 ) ? p_ch.m_scales[ keys.m_i0 ]
                                                               : glm::mix( p_ch.m_scales[ keys.m_i0 ], p_ch.m_scales[ keys.m_i1 ], keys.m_t );
                    break;
            }
        }

        void sampleClipIndexed( const TAnimationClip& p_clip, float p_time, const std::vector<uint32_t>& p_channelSlots,
                                std::vector<TAnimationSystem::TJointPose>& p_out )
        {
            const size_t n = std::min( p_clip.m_channels.size(), p_channelSlots.size() );
            for ( size_t i = 0; i < n; ++i )
            {
                const uint32_t slot = p_channelSlots[ i ];
                if ( slot == g_kInvalidPoseSlot || slot >= p_out.size() ) continue;
                sampleChannel( p_clip.m_channels[ i ], p_time, p_out[ slot ] );
            }
        }

        void advanceClipTime( const TAnimationClip* p_clip, float& p_time, float p_speed, bool p_looping, bool& p_playing, float p_dt )
        {
            if ( p_clip == nullptr ) return;
            p_time += p_dt * p_speed;
            if ( p_clip->m_duration <= 0.0f ) return;

            if ( p_looping )
            {
                p_time = std::fmod( p_time, p_clip->m_duration );
                if ( p_time < 0.0f ) p_time += p_clip->m_duration;
            }
            else if ( p_time >= p_clip->m_duration )
            {
                p_time    = p_clip->m_duration;
                p_playing = false;
            }
        }

        void bindClipChannels( TSceneNode& p_root, const TAnimationClip* p_clip, std::unordered_map<std::string, uint32_t>& p_nameToSlot,
                               std::vector<TSceneNode*>& p_jointNodes, std::vector<uint32_t>& p_channelSlots )
        {
            p_channelSlots.clear();
            if ( p_clip == nullptr ) return;

            p_channelSlots.resize( p_clip->m_channels.size(), g_kInvalidPoseSlot );
            for ( size_t i = 0; i < p_clip->m_channels.size(); ++i )
            {
                const std::string& name = p_clip->m_channels[ i ].m_targetName;
                if ( name.empty() ) continue;

                auto it = p_nameToSlot.find( name );
                if ( it == p_nameToSlot.end() )
                {
                    const auto slot = static_cast<uint32_t>( p_jointNodes.size() );
                    p_jointNodes.push_back( p_root.findByName( name ) );
                    it = p_nameToSlot.emplace( name, slot ).first;
                }
                p_channelSlots[ i ] = it->second;
            }
        }

        void ensureJointCache( TAnimatorComponent& p_ac, TSceneNode& p_root )
        {
            const TLevelStore* store    = p_root.store();
            const uint64_t     topology = store != nullptr ? store->topologyVersion() : 0;

            if ( p_ac.m_jointCacheTopology != 0 && p_ac.m_jointCacheTopology == topology && p_ac.m_clip == p_ac.m_jointsBoundClip &&
                 p_ac.m_fadeFromClip == p_ac.m_jointsBoundFadeClip )
                return;

            p_ac.m_jointNodes.clear();
            p_ac.m_toChannelSlots.clear();
            p_ac.m_fromChannelSlots.clear();

            std::unordered_map<std::string, uint32_t> nameToSlot;
            if ( p_ac.m_clip != nullptr ) nameToSlot.reserve( p_ac.m_clip->m_channels.size() );

            bindClipChannels( p_root, p_ac.m_clip, nameToSlot, p_ac.m_jointNodes, p_ac.m_toChannelSlots );
            bindClipChannels( p_root, p_ac.m_fadeFromClip, nameToSlot, p_ac.m_jointNodes, p_ac.m_fromChannelSlots );

            p_ac.m_jointsBoundClip     = p_ac.m_clip;
            p_ac.m_jointsBoundFadeClip = p_ac.m_fadeFromClip;
            p_ac.m_jointCacheTopology  = topology;
        }

        void writePoseIndexed( const std::vector<TSceneNode*>& p_joints, const TAnimationSystem::TJointPose* p_from,
                               const std::vector<TAnimationSystem::TJointPose>& p_to, float p_weight )
        {
            const float  w = std::clamp( p_weight, 0.0f, 1.0f );
            const size_t n = p_joints.size();

            for ( size_t i = 0; i < n; ++i )
            {
                TSceneNode* joint = p_joints[ i ];
                if ( joint == nullptr ) continue;

                const TAnimationSystem::TJointPose* a = ( p_from != nullptr ) ? &p_from[ i ] : nullptr;
                const TAnimationSystem::TJointPose& b = p_to[ i ];

                const bool hasT = ( a && a->m_hasT ) || b.m_hasT;
                const bool hasR = ( a && a->m_hasR ) || b.m_hasR;
                const bool hasS = ( a && a->m_hasS ) || b.m_hasS;
                if ( !hasT && !hasR && !hasS ) continue;

                if ( hasT )
                {
                    const glm::vec3 ta = ( a && a->m_hasT ) ? a->m_t : ( b.m_hasT ? b.m_t : joint->m_transform.translation() );
                    const glm::vec3 tb = b.m_hasT ? b.m_t : ta;
                    joint->m_transform.setTranslation( ( w <= 0.0f ) ? ta : ( w >= 1.0f ) ? tb : glm::mix( ta, tb, w ) );
                }
                if ( hasR )
                {
                    const glm::quat ra = ( a && a->m_hasR ) ? a->m_r : ( b.m_hasR ? b.m_r : joint->m_transform.rotation() );
                    const glm::quat rb = b.m_hasR ? b.m_r : ra;
                    joint->m_transform.setRotation( ( w <= 0.0f ) ? ra : ( w >= 1.0f ) ? rb : glm::normalize( glm::slerp( ra, rb, w ) ) );
                }
                if ( hasS )
                {
                    const glm::vec3 sa = ( a && a->m_hasS ) ? a->m_s : ( b.m_hasS ? b.m_s : joint->m_transform.scale() );
                    const glm::vec3 sb = b.m_hasS ? b.m_s : sa;
                    joint->m_transform.setScale( ( w <= 0.0f ) ? sa : ( w >= 1.0f ) ? sb : glm::mix( sa, sb, w ) );
                }
            }
        }

    }  // namespace

    void TAnimationSystem::componentCreated( TSceneNode& p_node, TComponent& p_component )
    {
        auto& ac           = dynamic_cast<TAnimatorComponent&>( p_component );
        ac.invalidateJointCache();
        m_animators[ &ac ] = &p_node;
    }

    void TAnimationSystem::componentDestroyed( TSceneNode& /*p_node*/, TComponent& p_component )
    {
        auto& ac = dynamic_cast<TAnimatorComponent&>( p_component );
        m_animators.erase( &ac );
    }

    void TAnimationSystem::update( float p_dt )
    {
        for ( auto& [ ac, node ] : m_animators )
        {
            // Hot path: rebind/null clip borrows when assets were replaced or cleared.
            if ( m_assets != nullptr ) ( void ) ac->rebind( *m_assets );

            // Evaluate even when stopped so bool/request transitions can start playback.
            if ( ac->m_stateMachine.m_enabled )
            {
                const TAnimState* next = nullptr;
                float             fade = 0.25f;
                if ( ac->m_stateMachine.evaluate( next, fade ) && next != nullptr ) ac->applyState( *next, fade, true );
            }

            if ( !ac->m_playing || ac->m_clip == nullptr ) continue;

            if ( ac->m_clip->m_channels.empty() && ( ac->m_fadeFromClip == nullptr || ac->m_fadeFromClip->m_channels.empty() ) ) continue;

            advanceClipTime( ac->m_clip, ac->m_time, ac->m_speed, ac->m_looping, ac->m_playing, p_dt );

            if ( ac->m_fadeFromClip != nullptr )
            {
                bool fadePlaying = true;
                advanceClipTime( ac->m_fadeFromClip, ac->m_fadeFromTime, ac->m_fadeFromSpeed, ac->m_fadeFromLooping, fadePlaying, p_dt );

                if ( ac->m_crossfadeDuration > 0.0f )
                {
                    ac->m_crossfadeElapsed += p_dt;
                    ac->m_blendWeight = std::clamp( ac->m_crossfadeElapsed / ac->m_crossfadeDuration, 0.0f, 1.0f );
                }
                else
                    ac->m_blendWeight = 1.0f;

                if ( ac->m_blendWeight >= 1.0f ) ac->clearCrossfade();
            }

            ensureJointCache( *ac, *node );

            const size_t slotCount = ac->m_jointNodes.size();
            m_toPose.assign( slotCount, {} );
            sampleClipIndexed( *ac->m_clip, ac->m_time, ac->m_toChannelSlots, m_toPose );

            if ( ac->m_fadeFromClip != nullptr )
            {
                m_fromPose.assign( slotCount, {} );
                sampleClipIndexed( *ac->m_fadeFromClip, ac->m_fadeFromTime, ac->m_fromChannelSlots, m_fromPose );
                writePoseIndexed( ac->m_jointNodes, m_fromPose.data(), m_toPose, ac->m_blendWeight );
            }
            else
                writePoseIndexed( ac->m_jointNodes, nullptr, m_toPose, 1.0f );
        }
    }
}  // namespace Tomos
