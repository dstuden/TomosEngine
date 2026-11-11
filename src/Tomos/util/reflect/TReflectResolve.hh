#pragma once

#include <cstdint>
#include <unordered_map>
#include <vector>

#include "Tomos/util/memory/THandle.hh"

namespace Tomos
{
    class TLevelStore;
    class TSceneNode;
    class TAssetSystem;
    class TSceneResourceBag;
    class TVkGpu;
    class TSkinnedMeshComponent;

    // Filled during loadFields; wired after the node tree exists (scene load / duplicate).
    struct TPendingNodeHandle
    {
        TNodeHandle* m_slot   = nullptr;
        uint64_t     m_nodeId = 0;
    };

    // Skinned meshes whose joint handles need m_node refreshed after wireNodeHandles.
    struct TPendingSkinnedJoints
    {
        TSkinnedMeshComponent* m_component = nullptr;
    };
}  // namespace Tomos

namespace Tomos::Reflect
{
    // Context for field codecs (TNodeHandle <-> node id) and post-load rebind.
    struct TFieldResolveCtx
    {
        const TLevelStore*                               m_store              = nullptr;
        const std::unordered_map<uint64_t, TSceneNode*>* m_nodesById          = nullptr;
        std::vector<TPendingNodeHandle>*                 m_pendingNodeHandles = nullptr;

        TAssetSystem*                       m_assets         = nullptr;
        TSceneResourceBag*                  m_bag            = nullptr;
        TVkGpu*                             m_gpu            = nullptr;
        std::vector<TPendingSkinnedJoints>* m_pendingSkinned = nullptr;
    };
}  // namespace Tomos::Reflect
