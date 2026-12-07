#pragma once

#include <algorithm>
#include <concepts>
#include <cstdint>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

#include "Tomos/core/ecs/TECS.hh"
#include "Tomos/systems/TComponent.hh"
#include "Tomos/util/memory/TArenaAllocator.hh"
#include "Tomos/util/memory/TFrameAllocator.hh"
#include "Tomos/util/memory/THandle.hh"
#include "Tomos/util/memory/TLevelStore.hh"
#include "Tomos/util/transform/TTransform.hh"

namespace Tomos
{
    // Pooled graph node, or the unpooled TScene root. Children/components are store-owned.
    class TSceneNode
    {
    public:
        uint64_t    m_id   = 0;
        std::string m_name = "<unnamed>";
        TTransform  m_transform;
        bool        m_dynamic = true;
        // Not saved (with its subtree); the owner rebuilds it after a load.
        bool m_transient = false;

        TSceneNode();
        explicit TSceneNode( std::string p_name );
        virtual ~TSceneNode();

        TSceneNode( const TSceneNode& )            = delete;
        TSceneNode& operator=( const TSceneNode& ) = delete;

        void addChild( TSceneNode* p_child );

        void removeChild( TSceneNode* p_child );

        void clearChildren();

        // No-op if p_newParent is null, self, or a descendant.
        void reparent( TSceneNode* p_newParent );

        [[nodiscard]] TSceneNode* getParent() const { return m_parent; }
        [[nodiscard]] TSceneNode& root()
        {
            TSceneNode* n = this;
            while ( n->m_parent != nullptr ) n = n->m_parent;
            return *n;
        }
        [[nodiscard]] const std::vector<TSceneNode*>& getChildren() const { return m_children; }
        [[nodiscard]] TNodeHandle                     handle() const { return m_handle; }
        [[nodiscard]] TLevelStore*                    store() const { return m_store; }

        // Prefer for physics/editor; getGlobalMatrix() only after computeTransforms.
        [[nodiscard]] glm::mat4 worldMatrix() const;
        [[nodiscard]] glm::vec3 worldPosition() const { return glm::vec3( worldMatrix()[ 3 ] ); }

        TSceneNode*       findById( uint64_t p_id );
        const TSceneNode* findById( uint64_t p_id ) const;

        TSceneNode*       findByName( std::string_view p_name );
        const TSceneNode* findByName( std::string_view p_name ) const;

        template<std::predicate<TSceneNode&> Fn>
        void visitSubtree( Fn&& p_fn )
        {
            auto walk = [ & ]( auto& p_stack )
            {
                p_stack.push_back( this );
                while ( !p_stack.empty() )
                {
                    TSceneNode* node = p_stack.back();
                    p_stack.pop_back();
                    if ( !p_fn( *node ) ) continue;
                    for ( TSceneNode* child : node->m_children )
                        if ( child != nullptr ) p_stack.push_back( child );
                }
            };

            if ( TFrameAllocator* fa = TFrameAllocator::current() )
            {
                TArenaVector<TSceneNode*> stack( TArenaAllocator<TSceneNode*>( fa->arena() ) );
                walk( stack );
                return;
            }
            std::vector<TSceneNode*> stack;
            walk( stack );
        }

        [[nodiscard]] bool attachedTo( const TECS& p_ecs ) const { return m_ecs == &p_ecs; }

        void setId( uint64_t p_id );

        static uint64_t allocateId();
        static void     noteAllocatedId( uint64_t p_id );

        template<typename T, typename... Args>
        T& emplaceComponent( Args&&... p_args )
        {
            static_assert( std::is_base_of_v<TComponent, T>, "T must derive from TComponent" );
            if ( m_store == nullptr ) throw std::runtime_error( "emplaceComponent requires a level store (use TScene::createNode)" );
            T* comp = m_store->createComponent<T>( std::forward<Args>( p_args )... );
            m_components.push_back( comp );
            if ( m_ecs != nullptr ) m_ecs->registerComponent( *this, *comp );
            return *comp;
        }

        void addComponent( std::unique_ptr<TComponent> p_component );

        template<typename T>
        void addComponent( std::unique_ptr<T> p_component )
        {
            static_assert( std::is_base_of_v<TComponent, T>, "T must derive from TComponent" );
            addComponent( std::unique_ptr<TComponent>( std::move( p_component ) ) );
        }

        template<typename T>
        void removeComponent( T* p_component )
        {
            static_assert( std::is_base_of_v<TComponent, T>, "T must derive from TComponent" );
            if ( m_ecs != nullptr ) m_ecs->destroyComponent( *this, *p_component );
            m_components.erase( std::remove( m_components.begin(), m_components.end(), static_cast<TComponent*>( p_component ) ), m_components.end() );
            if ( m_store != nullptr ) m_store->destroyComponent( p_component );
        }

        template<typename T>
        T& getComponent()
        {
            for ( TComponent* c : m_components )
            {
                if ( auto* ptr = dynamic_cast<T*>( c ) ) return *ptr;
            }
            throw std::runtime_error( "Component not found on node: " + m_name );
        }

        template<typename T>
        T* findComponent()
        {
            for ( TComponent* c : m_components )
            {
                if ( auto* ptr = dynamic_cast<T*>( c ) ) return ptr;
            }
            return nullptr;
        }

        [[nodiscard]] const std::vector<TComponent*>& getComponents() const { return m_components; }

        std::string tree() const;

    protected:
        void attachComponents( TECS& p_ecs );
        void detachComponents();

        TLevelStore* m_store = nullptr;

    private:
        friend class TLevelStore;
        friend class TScene;

        bool isDescendantOf( const TSceneNode* p_ancestor ) const;

        TECS*                    m_ecs    = nullptr;
        TSceneNode*              m_parent = nullptr;
        TNodeHandle              m_handle{};
        std::vector<TSceneNode*> m_children;
        std::vector<TComponent*> m_components;
    };
}  // namespace Tomos
