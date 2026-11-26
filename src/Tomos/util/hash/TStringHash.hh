#pragma once

#include <cstddef>
#include <functional>
#include <string>
#include <string_view>
#include <unordered_map>

namespace Tomos
{
    struct TStringHash
    {
        using is_transparent = void;

        [[nodiscard]] size_t operator()( std::string_view p_s ) const noexcept { return std::hash<std::string_view>{}( p_s ); }
    };

    template<class V>
    using TStringMap = std::unordered_map<std::string, V, TStringHash, std::equal_to<>>;
}  // namespace Tomos
