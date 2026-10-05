#include "Tomos/util/cli/TCliArgs.hh"

#include <charconv>
#include <sstream>

namespace Tomos
{
    namespace
    {
        std::string stripDashes( const std::string& p_name )
        {
            if ( p_name.starts_with( "--" ) ) return p_name.substr( 2 );
            if ( p_name.starts_with( '-' ) && p_name.size() == 2 ) return p_name.substr( 1 );
            return p_name;
        }

        bool looksLikeOption( const std::string& p_arg ) { return p_arg.starts_with( '-' ) && p_arg != "-"; }
    }  // namespace

    void TCliArgs::ensureHelpEntry()
    {
        if ( m_helpRegistered ) return;
        m_helpRegistered = true;

        Entry help;
        help.m_long    = "help";
        help.m_short   = "h";
        help.m_help    = "Show this help and exit";
        help.m_kind    = ValueKind::Flag;
        help.m_boolOut = &m_helpRequested;
        m_entries.push_back( std::move( help ) );
    }

    void TCliArgs::addEntry( Entry p_entry )
    {
        ensureHelpEntry();

        p_entry.m_long  = stripDashes( p_entry.m_long );
        p_entry.m_short = stripDashes( p_entry.m_short );

        if ( p_entry.m_long.empty() ) return;
        if ( findLong( p_entry.m_long ) != nullptr ) return;
        if ( !p_entry.m_short.empty() && findShort( p_entry.m_short[ 0 ] ) != nullptr )
        {
            p_entry.m_short.clear();
        }

        m_entries.push_back( std::move( p_entry ) );
    }

    void TCliArgs::addFlag( const std::string& p_long, bool* p_out, const std::string& p_help, const std::string& p_short )
    {
        Entry e;
        e.m_long    = p_long;
        e.m_short   = p_short;
        e.m_help    = p_help;
        e.m_kind    = ValueKind::Flag;
        e.m_boolOut = p_out;
        addEntry( std::move( e ) );
    }

    void TCliArgs::addOption( const std::string& p_long, std::string* p_out, const std::string& p_help, const std::string& p_short )
    {
        Entry e;
        e.m_long      = p_long;
        e.m_short     = p_short;
        e.m_help      = p_help;
        e.m_kind      = ValueKind::String;
        e.m_stringOut = p_out;
        addEntry( std::move( e ) );
    }

    void TCliArgs::addOption( const std::string& p_long, int* p_out, const std::string& p_help, const std::string& p_short )
    {
        Entry e;
        e.m_long   = p_long;
        e.m_short  = p_short;
        e.m_help   = p_help;
        e.m_kind   = ValueKind::Int;
        e.m_intOut = p_out;
        addEntry( std::move( e ) );
    }

    void TCliArgs::addOption( const std::string& p_long, unsigned int* p_out, const std::string& p_help, const std::string& p_short )
    {
        Entry e;
        e.m_long    = p_long;
        e.m_short   = p_short;
        e.m_help    = p_help;
        e.m_kind    = ValueKind::UInt;
        e.m_uintOut = p_out;
        addEntry( std::move( e ) );
    }

    TCliArgs::Entry* TCliArgs::findLong( const std::string& p_name )
    {
        for ( auto& e : m_entries )
        {
            if ( e.m_long == p_name ) return &e;
        }
        return nullptr;
    }

    TCliArgs::Entry* TCliArgs::findShort( char p_name )
    {
        for ( auto& e : m_entries )
        {
            if ( !e.m_short.empty() && e.m_short[ 0 ] == p_name ) return &e;
        }
        return nullptr;
    }

    bool TCliArgs::assignValue( Entry& p_entry, const std::string& p_value )
    {
        switch ( p_entry.m_kind )
        {
            case ValueKind::Flag:
                m_error = "internal: flag does not take a value";
                return false;
            case ValueKind::String:
                if ( p_entry.m_stringOut ) *p_entry.m_stringOut = p_value;
                return true;
            case ValueKind::Int:
            {
                int         parsed = 0;
                const char* begin  = p_value.data();
                const char* end    = begin + p_value.size();
                auto [ ptr, ec ]   = std::from_chars( begin, end, parsed );
                if ( ec != std::errc{} || ptr != end )
                {
                    m_error = "invalid integer for --" + p_entry.m_long + ": " + p_value;
                    return false;
                }
                if ( p_entry.m_intOut ) *p_entry.m_intOut = parsed;
                return true;
            }
            case ValueKind::UInt:
            {
                unsigned int parsed = 0;
                const char*  begin  = p_value.data();
                const char*  end    = begin + p_value.size();
                auto [ ptr, ec ]    = std::from_chars( begin, end, parsed );
                if ( ec != std::errc{} || ptr != end )
                {
                    m_error = "invalid unsigned integer for --" + p_entry.m_long + ": " + p_value;
                    return false;
                }
                if ( p_entry.m_uintOut ) *p_entry.m_uintOut = parsed;
                return true;
            }
        }
        return false;
    }

    bool TCliArgs::parse( int p_argc, char** p_argv )
    {
        ensureHelpEntry();
        m_error.clear();
        m_helpRequested = false;

        for ( int i = 1; i < p_argc; ++i )
        {
            const std::string arg = p_argv[ i ] ? p_argv[ i ] : "";

            if ( arg.starts_with( "--" ) )
            {
                std::string name = arg.substr( 2 );
                std::string value;
                bool        hasInline = false;

                const auto eq = name.find( '=' );
                if ( eq != std::string::npos )
                {
                    value     = name.substr( eq + 1 );
                    name      = name.substr( 0, eq );
                    hasInline = true;
                }

                Entry* entry = findLong( name );
                if ( entry == nullptr )
                {
                    m_error = "unknown option: --" + name;
                    return false;
                }

                if ( entry->m_kind == ValueKind::Flag )
                {
                    if ( hasInline )
                    {
                        m_error = "option --" + name + " does not take a value";
                        return false;
                    }
                    if ( entry->m_boolOut ) *entry->m_boolOut = true;
                    continue;
                }

                if ( !hasInline )
                {
                    if ( i + 1 >= p_argc || looksLikeOption( p_argv[ i + 1 ] ? p_argv[ i + 1 ] : "" ) )
                    {
                        m_error = "option --" + name + " requires a value";
                        return false;
                    }
                    value = p_argv[ ++i ];
                }

                if ( !assignValue( *entry, value ) ) return false;
                continue;
            }

            if ( arg.starts_with( '-' ) && arg.size() > 1 )
            {
                // Short options / bundled flags: -h, -abc
                for ( size_t c = 1; c < arg.size(); ++c )
                {
                    Entry* entry = findShort( arg[ c ] );
                    if ( entry == nullptr )
                    {
                        m_error = std::string( "unknown option: -" ) + arg[ c ];
                        return false;
                    }

                    if ( entry->m_kind == ValueKind::Flag )
                    {
                        if ( entry->m_boolOut ) *entry->m_boolOut = true;
                        continue;
                    }

                    // Value-taking short option: remaining chars or next argv
                    std::string value;
                    if ( c + 1 < arg.size() )
                    {
                        value = arg.substr( c + 1 );
                    }
                    else
                    {
                        if ( i + 1 >= p_argc || looksLikeOption( p_argv[ i + 1 ] ? p_argv[ i + 1 ] : "" ) )
                        {
                            m_error = std::string( "option -" ) + arg[ c ] + " requires a value";
                            return false;
                        }
                        value = p_argv[ ++i ];
                    }

                    if ( !assignValue( *entry, value ) ) return false;
                    break;  // rest of cluster consumed as value
                }
                continue;
            }

            m_error = "unexpected argument: " + arg;
            return false;
        }

        return true;
    }

    std::string TCliArgs::helpText( const std::string& p_programName ) const
    {
        std::ostringstream out;
        out << "Usage: " << p_programName << " [options]\n\nOptions:\n";

        // Include auto-help even if const and ensureHelpEntry wasn't called via add*.
        const bool hasHelp = [ this ]
        {
            for ( const auto& e : m_entries )
                if ( e.m_long == "help" ) return true;
            return false;
        }();

        auto writeEntry = [ & ]( const Entry& e )
        {
            std::string names = "  --" + e.m_long;
            if ( !e.m_short.empty() ) names += ", -" + e.m_short;
            if ( e.m_kind != ValueKind::Flag ) names += " <value>";

            out << names;
            if ( names.size() < 28 )
                out << std::string( 28 - names.size(), ' ' );
            else
                out << '\n' << std::string( 28, ' ' );
            out << e.m_help << '\n';
        };

        for ( const auto& e : m_entries ) writeEntry( e );

        if ( !hasHelp )
        {
            Entry help;
            help.m_long  = "help";
            help.m_short = "h";
            help.m_help  = "Show this help and exit";
            help.m_kind  = ValueKind::Flag;
            writeEntry( help );
        }

        if ( !m_error.empty() ) out << "\nError: " << m_error << '\n';

        return out.str();
    }
}  // namespace Tomos
