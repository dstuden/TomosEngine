#pragma once

#include <functional>
#include <memory>
#include <nlohmann/json.hpp>
#include <string>
#include <unordered_map>
#include <vector>

#include "Tomos/core/scene/TSceneNode.hh"
#include "Tomos/core/scene/TSceneResourceBag.hh"
#include "Tomos/systems/TComponent.hh"
#include "Tomos/systems/asset/TAssetSystem.hh"
#include "Tomos/util/reflect/TReflectResolve.hh"

namespace Tomos
{
    class TVkGpu;

    struct TComponentResolveCtx
    {
        TAssetSystem&      m_assets;
        TSceneResourceBag& m_bag;
        TVkGpu*            m_gpu = nullptr;

        std::unordered_map<uint64_t, TSceneNode*>* m_nodesById = nullptr;

        const TLevelStore* m_store = nullptr;

        std::vector<TPendingSkinnedJoints>* m_pendingSkinned     = nullptr;
        std::vector<TPendingNodeHandle>*    m_pendingNodeHandles = nullptr;
    };

    struct TComponentTypeInfo
    {
        std::string                                                                                m_type;
        std::string                                                                                m_label;
        std::function<std::unique_ptr<TComponent>()>                                               m_create;
        std::function<bool( const TComponent& )>                                                   m_matches;
        std::function<nlohmann::json( const TComponent&, const TComponentResolveCtx& )>            m_save;
        std::function<std::unique_ptr<TComponent>( const nlohmann::json&, TComponentResolveCtx& )> m_load;
    };

    class TComponentRegistry
    {
    public:
        static TComponentRegistry& get();

        void registerType( TComponentTypeInfo p_info );

        [[nodiscard]] const std::vector<TComponentTypeInfo>& types() const { return m_types; }
        [[nodiscard]] const TComponentTypeInfo*              find( const std::string& p_type ) const;

        [[nodiscard]] std::string typeOf( const TComponent& p_component ) const;

        [[nodiscard]] nlohmann::json              saveComponent( const TComponent& p_component, const TComponentResolveCtx& p_ctx ) const;
        [[nodiscard]] std::unique_ptr<TComponent> loadComponent( const nlohmann::json& p_json, TComponentResolveCtx& p_ctx ) const;

        [[nodiscard]] std::unique_ptr<TComponent> createDefault( const std::string& p_type ) const;

        // After wireNodeHandles: refresh TSkinJoint::m_node from handles.
        static void wireSkinnedJoints( std::vector<TPendingSkinnedJoints>& p_pending, TLevelStore* p_store );

        // p_fallbackRoot: keep external refs when remapping a duplicated subtree.
        static void wireNodeHandles( std::vector<TPendingNodeHandle>& p_pending, const std::unordered_map<uint64_t, TSceneNode*>& p_byId,
                                     TSceneNode* p_fallbackRoot = nullptr );

    private:
        TComponentRegistry() = default;
        void                                    ensureDefaults();
        std::vector<TComponentTypeInfo>         m_types;
        std::unordered_map<std::string, size_t> m_byType;
        bool                                    m_defaultsRegistered = false;
    };
}  // namespace Tomos
