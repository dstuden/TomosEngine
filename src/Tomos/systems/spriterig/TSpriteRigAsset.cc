#include "Tomos/systems/spriterig/TSpriteRigAsset.hh"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <nlohmann/json.hpp>
#include <stdexcept>

#include "Tomos/core/scene/TSceneResourceBag.hh"
#include "Tomos/gpu/vulkan/TVkImage.hh"
#include "Tomos/util/logger/TLogger.hh"
#include "Tomos/util/reflect/TReflectFields.hh"

namespace Tomos
{
    std::unique_ptr<TSpriteRigAsset> TSpriteRigAsset::load( const std::filesystem::path& p_path, TSceneResourceBag& p_bag, TVkGpu& p_gpu )
    {
        std::ifstream file( p_path );
        if ( !file.is_open() )
        {
            TLOG_WARN() << "[TSpriteRigAsset] could not open '" << p_path.string() << "'";
            return nullptr;
        }

        TRigDesc desc;
        try
        {
            const nlohmann::json j = nlohmann::json::parse( file );
            if ( !j.is_object() ) throw std::runtime_error( "root is not an object" );
            Reflect::loadFields( desc, j );
        }
        catch ( const std::exception& e )
        {
            TLOG_ERROR() << "[TSpriteRigAsset] failed to parse '" << p_path.string() << "': " << e.what();
            return nullptr;
        }

        auto rig    = std::make_unique<TSpriteRigAsset>();
        rig->m_path = p_path;
        std::error_code ec;
        rig->m_writeTime    = std::filesystem::last_write_time( p_path, ec );
        rig->m_groundOffset = desc.m_groundOffset;
        const float ppu     = std::max( desc.m_pixelsPerUnit, 1e-3f );

        float maxExtent = 0.0f;
        for ( const auto& [ name, part ] : desc.m_parts )
        {
            const TRigPoseDesc*         facings[ 3 ] = { &part.m_down, &part.m_side, &part.m_up };
            std::array<TRigPartPose, 3> poses{};
            for ( size_t f = 0; f < 3; ++f )
            {
                const TRigPoseDesc& pd   = *facings[ f ];
                TRigPartPose&       pose = poses[ f ];
                pose.m_pivot             = pd.m_pivot;
                pose.m_offset            = pd.m_offset;
                pose.m_rotation          = pd.m_rot;
                pose.m_layer             = pd.m_layer;
                pose.m_size              = pd.m_size;
                if ( !pd.m_image.empty() ) pose.m_image = p_bag.loadImage( p_gpu, pd.m_image, TTexAddr::Clamp, false );
                if ( pose.m_image != nullptr && pd.m_size == glm::vec2( 0.0f ) )
                    pose.m_size = glm::vec2( static_cast<float>( pose.m_image->width() ), static_cast<float>( pose.m_image->height() ) ) / ppu;
                maxExtent = std::max( maxExtent, glm::length( pose.m_offset ) + std::max( pose.m_size.x, pose.m_size.y ) );
            }
            rig->m_partNames.push_back( name );
            rig->m_parts.push_back( poses );
        }

        rig->m_sideOnly = std::ranges::none_of( rig->m_parts, []( const std::array<TRigPartPose, 3>& p_poses )
                                                { return p_poses[ 0 ].m_size != glm::vec2( 0.0f ) || p_poses[ 2 ].m_size != glm::vec2( 0.0f ); } );

        float maxOffset = 0.0f;
        for ( const auto& [ name, cd ] : desc.m_clips )
        {
            TRigClip clip;
            clip.m_length = std::max( cd.m_length, 1e-3f );
            clip.m_loop   = cd.m_loop;
            clip.m_tracks.resize( rig->m_parts.size() );
            for ( const auto& [ partName, keys ] : cd.m_tracks )
            {
                const auto part = std::find( rig->m_partNames.begin(), rig->m_partNames.end(), partName );
                if ( part == rig->m_partNames.end() )
                {
                    TLOG_WARN() << "[TSpriteRigAsset] '" << p_path.string() << "' clip '" << name << "': unknown part '" << partName << "'";
                    continue;
                }
                auto& track = clip.m_tracks[ static_cast<size_t>( part - rig->m_partNames.begin() ) ];
                for ( const TRigKeyDesc& kd : keys )
                {
                    track.push_back( { kd.m_t, kd.m_offset, kd.m_rot, kd.m_scale } );
                    maxOffset = std::max( maxOffset, glm::length( kd.m_offset ) );
                }
                std::sort( track.begin(), track.end(), []( const TRigKey& p_a, const TRigKey& p_b ) { return p_a.m_t < p_b.m_t; } );
            }
            rig->m_clips.emplace( name, std::move( clip ) );
        }

        rig->m_radius = std::max( maxOffset + maxExtent, 0.5f );
        return rig;
    }

    const TRigClip* TSpriteRigAsset::clip( const std::string& p_name ) const
    {
        const auto it = m_clips.find( p_name );
        return it != m_clips.end() ? &it->second : nullptr;
    }

    TRigKey TSpriteRigAsset::sample( const TRigClip& p_clip, size_t p_part, float p_time ) const
    {
        if ( p_part >= p_clip.m_tracks.size() || p_clip.m_tracks[ p_part ].empty() ) return {};
        const auto& keys = p_clip.m_tracks[ p_part ];

        const float t = p_clip.m_loop ? std::fmod( std::fmod( p_time, p_clip.m_length ) + p_clip.m_length, p_clip.m_length )
                                      : std::clamp( p_time, 0.0f, p_clip.m_length );
        if ( t <= keys.front().m_t ) return keys.front();
        if ( t >= keys.back().m_t )
        {
            if ( !p_clip.m_loop || keys.size() == 1 ) return keys.back();
            const TRigKey& a    = keys.back();
            const TRigKey& b    = keys.front();
            const float    span = p_clip.m_length - a.m_t + b.m_t;
            const float    u    = span > 1e-6f ? ( t - a.m_t ) / span : 0.0f;
            return { t, glm::mix( a.m_offset, b.m_offset, u ), glm::mix( a.m_rotation, b.m_rotation, u ), glm::mix( a.m_scale, b.m_scale, u ) };
        }

        const auto     hi   = std::upper_bound( keys.begin(), keys.end(), t, []( float p_t, const TRigKey& p_k ) { return p_t < p_k.m_t; } );
        const TRigKey& b    = *hi;
        const TRigKey& a    = *( hi - 1 );
        const float    span = b.m_t - a.m_t;
        const float    u    = span > 1e-6f ? ( t - a.m_t ) / span : 0.0f;
        return { t, glm::mix( a.m_offset, b.m_offset, u ), glm::mix( a.m_rotation, b.m_rotation, u ), glm::mix( a.m_scale, b.m_scale, u ) };
    }
}  // namespace Tomos
