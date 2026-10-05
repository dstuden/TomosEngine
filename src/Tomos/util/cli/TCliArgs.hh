#pragma once

#include <string>
#include <vector>

namespace Tomos
{
    class TCliArgs
    {
    public:
        void addFlag( const std::string& p_long, bool* p_out, const std::string& p_help = {}, const std::string& p_short = {} );

        void addOption( const std::string& p_long, std::string* p_out, const std::string& p_help = {}, const std::string& p_short = {} );
        void addOption( const std::string& p_long, int* p_out, const std::string& p_help = {}, const std::string& p_short = {} );
        void addOption( const std::string& p_long, unsigned int* p_out, const std::string& p_help = {}, const std::string& p_short = {} );

        // Parses argv[1..). Supports --flag, --opt value, --opt=value, and -abc bundled short flags.
        // Returns false on unknown arg or missing/invalid value.
        bool parse( int p_argc, char** p_argv );

        [[nodiscard]] bool               helpRequested() const { return m_helpRequested; }
        [[nodiscard]] std::string        helpText( const std::string& p_programName ) const;
        [[nodiscard]] const std::string& error() const { return m_error; }

    private:
        enum class ValueKind
        {
            Flag,
            String,
            Int,
            UInt
        };

        struct Entry
        {
            std::string   m_long;
            std::string   m_short;
            std::string   m_help;
            ValueKind     m_kind      = ValueKind::Flag;
            bool*         m_boolOut   = nullptr;
            std::string*  m_stringOut = nullptr;
            int*          m_intOut    = nullptr;
            unsigned int* m_uintOut   = nullptr;
        };

        void   addEntry( Entry p_entry );
        Entry* findLong( const std::string& p_name );
        Entry* findShort( char p_name );
        bool   assignValue( Entry& p_entry, const std::string& p_value );
        void   ensureHelpEntry();

        std::vector<Entry> m_entries;
        std::string        m_error;
        bool               m_helpRequested  = false;
        bool               m_helpRegistered = false;
    };
}  // namespace Tomos
