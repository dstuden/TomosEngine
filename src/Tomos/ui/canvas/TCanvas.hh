#pragma once

#include <cstdint>
#include <glm/vec2.hpp>
#include <glm/vec4.hpp>
#include <string_view>
#include <vector>

namespace Tomos
{
    class TVkImage;
    class TFont;

    struct TCanvasMargins
    {
        float m_left   = 0.0f;
        float m_top    = 0.0f;
        float m_right  = 0.0f;
        float m_bottom = 0.0f;
    };

    struct TCanvasVertex
    {
        float    m_x{}, m_y{};
        float    m_u{}, m_v{};
        float    m_r{ 1.0f }, m_g{ 1.0f }, m_b{ 1.0f }, m_a{ 1.0f };
        uint32_t m_tex{};  // bindless texture slot, filled by assignTextureSlots()
    };

    // Immediate screen-space draw list for one frame (pixel space, top-left origin).
    class TCanvas
    {
    public:
        void begin( float p_width, float p_height );
        void end();

        void clear();

        [[nodiscard]] float width() const { return m_width; }
        [[nodiscard]] float height() const { return m_height; }
        [[nodiscard]] bool  recording() const { return m_recording; }

        void rect( float p_x, float p_y, float p_w, float p_h, const glm::vec4& p_color );

        void image( const TVkImage* p_tex, float p_x, float p_y, float p_w, float p_h, const glm::vec4& p_tint = glm::vec4( 1.0f ),
                    const glm::vec2& p_uvMin = glm::vec2( 0.0f ), const glm::vec2& p_uvMax = glm::vec2( 1.0f ) );

        void imageRotated( const TVkImage* p_tex, float p_cx, float p_cy, float p_w, float p_h, float p_radians, const glm::vec4& p_tint = glm::vec4( 1.0f ),
                           const glm::vec2& p_uvMin = glm::vec2( 0.0f ), const glm::vec2& p_uvMax = glm::vec2( 1.0f ) );

        void nineSlice( const TVkImage* p_tex, float p_x, float p_y, float p_w, float p_h, const TCanvasMargins& p_margins,
                        const glm::vec4& p_tint = glm::vec4( 1.0f ), float p_borderScale = 1.0f );

        void text( const TFont& p_font, std::string_view p_text, float p_x, float p_y, float p_pxSize, const glm::vec4& p_color = glm::vec4( 1.0f ) );

        struct TBatch
        {
            const TVkImage* m_texture = nullptr;
            uint32_t        m_firstVertex{};
            uint32_t        m_vertexCount{};
        };

        [[nodiscard]] const std::vector<TCanvasVertex>& vertices() const { return m_vertices; }
        [[nodiscard]] const std::vector<TBatch>&        batches() const { return m_batches; }

        // Fill m_tex for every vertex, one p_slotFor lookup per batch.
        template<typename F>
        void assignTextureSlots( F&& p_slotFor )
        {
            for ( const TBatch& b : m_batches )
            {
                const uint32_t slot = p_slotFor( b.m_texture );
                for ( uint32_t i = 0; i < b.m_vertexCount; ++i ) m_vertices[ b.m_firstVertex + i ].m_tex = slot;
            }
        }

        // White 1x1 used by rect(); set by backend before begin().
        void                          setWhiteTexture( const TVkImage* p_white ) { m_white = p_white; }
        [[nodiscard]] const TVkImage* whiteTexture() const { return m_white; }

    private:
        void pushQuad( const TVkImage* p_tex, float p_x0, float p_y0, float p_x1, float p_y1, float p_x2, float p_y2, float p_x3, float p_y3, float p_u0,
                       float p_v0, float p_u1, float p_v1, const glm::vec4& p_color );
        void pushAxisQuad( const TVkImage* p_tex, float p_x, float p_y, float p_w, float p_h, float p_u0, float p_v0, float p_u1, float p_v1,
                           const glm::vec4& p_color );
        void ensureBatch( const TVkImage* p_tex );

        float                      m_width{};
        float                      m_height{};
        bool                       m_recording = false;
        const TVkImage*            m_white     = nullptr;
        std::vector<TCanvasVertex> m_vertices;
        std::vector<TBatch>        m_batches;
    };
}  // namespace Tomos
