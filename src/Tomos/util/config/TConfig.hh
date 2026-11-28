#pragma once

#include <concepts>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <nlohmann/json.hpp>
#include <ranges>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

#include "Tomos/core/window/TWindowMode.hh"
#include "Tomos/gpu/TGpuEnums.hh"
#include "Tomos/util/hash/TStringHash.hh"
#include "Tomos/util/logger/TLogger.hh"
#include "Tomos/util/reflect/TReflectEnum.hh"
#include "Tomos/util/reflect/TReflectFields.hh"

namespace Tomos
{
    struct TConfigField
    {
        std::string                                  m_name;
        std::string                                  m_category;
        std::string                                  m_description;
        std::function<void( const nlohmann::json& )> m_loadFunc;
        std::function<void( nlohmann::json& )>       m_saveFunc;
    };

    const inline std::string g_defaultCategory = "General";

    class TBaseConfig
    {
        friend class TConfigManager;

    public:
        virtual ~TBaseConfig() = default;

        void addField( std::string_view p_name, TConfigField&& p_field ) { m_fields.insert_or_assign( std::string( p_name ), std::move( p_field ) ); }

        auto getByCategory()
        {
            std::map<std::string, std::vector<TConfigField*>> categorized;
            for ( auto& field : m_fields | std::views::values )
            {
                categorized[ field.m_category ].push_back( &field );
            }
            return categorized;
        }

    protected:
        void load( const nlohmann::json& p_data )
        {
            for ( auto& field : m_fields | std::views::values )
            {
                field.m_loadFunc( p_data );
            }
        }

        [[nodiscard]] nlohmann::json serialize() const
        {
            nlohmann::json out = nlohmann::json::object();
            for ( const auto& field : m_fields | std::views::values )
            {
                field.m_saveFunc( out );
            }
            return out;
        }

    protected:
        std::map<std::string, TConfigField> m_fields;
    };

    template<typename T>
    class TProperty
    {
    public:
        T m_value;

        TProperty( TBaseConfig* p_parent, std::string_view p_name, T p_defaultValue, std::string_view p_category = g_defaultCategory,
                   std::string_view p_description = {} ) : m_value( std::move( p_defaultValue ) )
        {
            const std::string name( p_name );
            TConfigField      field{ name, std::string( p_category ), std::string( p_description ) };
            field.m_loadFunc = [ this, name ]( const nlohmann::json& p_j ) { load( p_j, name ); };
            field.m_saveFunc = [ this, name ]( nlohmann::json& p_j ) { save( p_j, name ); };
            p_parent->addField( name, std::move( field ) );
        }

        TProperty( const TProperty& )            = delete;
        TProperty& operator=( const TProperty& ) = delete;
        TProperty( TProperty&& )                 = delete;
        TProperty& operator=( TProperty&& )      = delete;
        ~TProperty()                             = default;

        operator const T&() const { return m_value; }  // NOLINT(google-explicit-constructor)

        TProperty& operator=( const T& p_newValue )
        {
            m_value = p_newValue;
            return *this;
        }

        T* operator->() { return &m_value; }

    private:
        void load( const nlohmann::json& p_j, std::string_view p_name )
        {
            const auto it = p_j.find( p_name );
            if ( it == p_j.end() ) return;
            if constexpr ( std::is_enum_v<T> )
            {
                if ( it->is_string() ) m_value = Reflect::enumParseLowerOr<T>( it->template get_ref<const std::string&>(), m_value );
            }
            else
            {
                m_value = it->template get<T>();
            }
        }

        void save( nlohmann::json& p_j, std::string_view p_name ) const
        {
            if constexpr ( std::is_enum_v<T> )
                p_j[ p_name ] = std::string( Reflect::enumNameLower( m_value ) );
            else
                p_j[ p_name ] = m_value;
        }
    };

    class TEngineConfig : public TBaseConfig
    {
    public:
        TProperty<unsigned int>   m_windowWidth{ this, "windowWidth", 1280, "Video", "Width of window" };
        TProperty<unsigned int>   m_windowHeight{ this, "windowHeight", 720, "Video", "Height of window" };
        TProperty<std::string>    m_windowTitle{ this, "windowTitle", "Tomos Engine", "General", "Window Title" };
        TProperty<TWindowMode>    m_windowMode{ this, "windowMode", TWindowMode::Windowed, "Video", "windowed | borderless | exclusive" };
        TProperty<TPresentPolicy> m_presentMode{ this, "presentMode", TPresentPolicy::Mailbox, "Video", "fifo | mailbox | immediate" };
        TProperty<unsigned int>   m_msaa{ this, "msaa", 4, "Video", "MSAA samples: 1 | 2 | 4 | 8 (clamped to device support)" };
        TProperty<float>          m_masterVolume{ this, "masterVolume", 1.0f, "Audio", "Master bus volume, 0..1" };
    };

    class TConfigManager
    {
    public:
        template<typename T>
        T& load( std::string_view p_path )
        {
            static_assert( std::is_base_of_v<TEngineConfig, T>, "T must derive from TEngineConfig" );

            m_path           = p_path;
            m_instance       = std::make_unique<T>();
            m_raw            = nlohmann::json::object();
            m_loadedFromFile = false;
            m_sections.clear();

            std::ifstream file( m_path );
            if ( file.is_open() )
            {
                try
                {
                    nlohmann::json data = nlohmann::json::parse( file );
                    if ( data.is_object() ) m_raw = std::move( data );
                    m_instance->load( m_raw );
                    m_loadedFromFile = true;
                }
                catch ( const std::exception& e )
                {
                    TLOG_ERROR() << "Failed to parse config file: " << e.what();
                }
            }
            return static_cast<T&>( *m_instance );
        }

        void save() const
        {
            if ( !m_instance ) return;
            nlohmann::json out = m_raw;
            out.update( m_instance->serialize() );
            for ( const auto& [ key, section ] : m_sections ) out[ key ] = section->save();

            std::ofstream file( m_path );
            if ( file.is_open() )
            {
                file << out.dump( 4 );
            }
        }

        template<typename T>
        T& get()
        {
            return static_cast<T&>( *m_instance );
        }

        template<typename T>
            requires std::is_aggregate_v<T> && std::default_initializable<T>
        T& section( std::string_view p_key )
        {
            if ( const auto it = m_sections.find( p_key ); it != m_sections.end() ) return dynamic_cast<TSection<T>&>( *it->second ).m_value;

            auto entry = std::make_unique<TSection<T>>();
            if ( const auto raw = m_raw.find( p_key ); raw != m_raw.end() ) Reflect::loadFields( entry->m_value, *raw );
            T& value = entry->m_value;
            m_sections.emplace( std::string( p_key ), std::move( entry ) );
            return value;
        }

        [[nodiscard]] bool               loadedFromFile() const { return m_loadedFromFile; }
        [[nodiscard]] const std::string& path() const { return m_path; }

    private:
        struct TSectionBase
        {
            virtual ~TSectionBase() = default;

            [[nodiscard]] virtual nlohmann::json save() const = 0;
        };

        template<typename T>
        struct TSection final : TSectionBase
        {
            T m_value{};

            [[nodiscard]] nlohmann::json save() const override { return Reflect::saveFields( m_value ); }
        };

        std::unique_ptr<TBaseConfig>              m_instance;
        nlohmann::json                            m_raw = nlohmann::json::object();
        TStringMap<std::unique_ptr<TSectionBase>> m_sections;
        std::string                               m_path;
        bool                                      m_loadedFromFile = false;
    };
}  // namespace Tomos
