#pragma once

#include <functional>
#include <memory>
#include <nlohmann/json.hpp>
#include <string>
#include <string_view>
#include <typeindex>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "Tomos/core/scene/TSceneNode.hh"
#include "Tomos/core/scene/TSceneResourceBag.hh"
#include "Tomos/systems/TComponent.hh"
#include "Tomos/systems/asset/TAssetSystem.hh"
#include "Tomos/util/hash/TStringHash.hh"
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
        std::type_index                                                                                 m_typeIndex = typeid( void );
        std::function<std::unique_ptr<TComponent>()>                                               m_create;
        std::function<nlohmann::json( const TComponent&, const TComponentResolveCtx& )>            m_save;
        std::function<std::unique_ptr<TComponent>( const nlohmann::json&, TComponentResolveCtx& )> m_load;
        std::function<bool( TComponent& )>                                                              m_editFields;
        std::function<void( const TComponent&, const TAssetSystem&, std::unordered_set<std::string>& )> m_collectAssets;
    };

    void collectMeshAssets( const TComponent& p_component, const TAssetSystem& p_assets, std::unordered_set<std::string>& p_used );
    void collectAnimatorAssets( const TComponent& p_component, const TAssetSystem& p_assets, std::unordered_set<std::string>& p_used );

    class TComponentRegistry
    {
    public:
        static TComponentRegistry& get();

        void registerType( TComponentTypeInfo p_info );

        [[nodiscard]] const std::vector<TComponentTypeInfo>& types() const { return m_types; }
        [[nodiscard]] const TComponentTypeInfo*              find( std::string_view p_type ) const;

        [[nodiscard]] const TComponentTypeInfo* infoOf( const TComponent& p_component ) const;
        [[nodiscard]] std::string_view          typeOf( const TComponent& p_component ) const;

        [[nodiscard]] nlohmann::json              saveComponent( const TComponent& p_component, const TComponentResolveCtx& p_ctx ) const;
        [[nodiscard]] std::unique_ptr<TComponent> loadComponent( const nlohmann::json& p_json, TComponentResolveCtx& p_ctx ) const;

        [[nodiscard]] std::unique_ptr<TComponent> createDefault( std::string_view p_type ) const;

        // After wireNodeHandles: refresh TSkinJoint::m_node from handles.
        static void wireSkinnedJoints( std::vector<TPendingSkinnedJoints>& p_pending, TLevelStore* p_store );

        // p_fallbackRoot: keep external refs when remapping a duplicated subtree.
        static void wireNodeHandles( std::vector<TPendingNodeHandle>& p_pending, const std::unordered_map<uint64_t, TSceneNode*>& p_byId,
                                     TSceneNode* p_fallbackRoot = nullptr );

    private:
        TComponentRegistry() = default;
        void                                        ensureDefaults();
        std::vector<TComponentTypeInfo>             m_types;
        TStringMap<size_t>                          m_byType;
        std::unordered_map<std::type_index, size_t> m_byTypeIndex;
        bool                                        m_defaultsRegistered = false;
    };
}  // namespace Tomos
