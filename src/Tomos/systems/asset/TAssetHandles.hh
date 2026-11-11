#pragma once

#include <cstdint>
#include <string>

#include "Tomos/util/reflect/TReflectAttr.hh"

namespace Tomos
{
    // TAssetSystem owns glTF packages; TSceneResourceBag owns scene textures/audio.
    // Components borrow pointers and rebind after generation() bumps.

    using TResourceGeneration = uint32_t;

    struct TMeshAssetRef
    {
        TOMOS_ANN( Reflect::JsonKey{ "asset" } ) std::string m_assetName;
        uint32_t m_meshIdx     = 0;
        uint32_t m_materialIdx = 0;

        [[nodiscard]] bool empty() const { return m_assetName.empty(); }
    };

    struct TClipAssetRef
    {
        TOMOS_ANN( Reflect::JsonKey{ "asset" } ) std::string m_assetName;
        TOMOS_ANN( Reflect::JsonKey{ "clip" } ) std::string m_clipName;

        [[nodiscard]] bool empty() const { return m_assetName.empty(); }
    };

    // Path + playback options for GIF / animated WebP / video (and static textures via resolveTexture).
    // Flat scene keys (texturePath / animLoop / ...) when the owning field is Reflect::Flatten.
    struct TBagAnimatedTextureRef
    {
        TOMOS_ANN( Reflect::JsonKey{ "texturePath" } ) std::string m_path;
        TOMOS_ANN( Reflect::JsonKey{ "animLoop" } ) bool m_looping    = true;
        TOMOS_ANN( Reflect::JsonKey{ "animPlaying" } ) bool m_playing = true;
        TOMOS_ANN( Reflect::JsonKey{ "animSpeed" } ) float m_speed    = 1.0f;

        [[nodiscard]] bool empty() const { return m_path.empty(); }
    };

    // Scene-bag audio clip identity (pointer is runtime cache on the component).
    struct TBagAudioRef
    {
        TOMOS_ANN( Reflect::JsonKey{ "clipPath" } ) std::string m_path;
        TOMOS_ANN( Reflect::JsonKey{ "clipName" } ) std::string m_name;

        [[nodiscard]] bool empty() const { return m_path.empty(); }
    };
}  // namespace Tomos
