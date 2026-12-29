#pragma once
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string_view>
#include <vector>

#include "drawing.h"

namespace fgui {
	enum class text_alignment : uint8_t { leading, center, trailing };
	enum class text_affinity : uint8_t { leading, trailing };

	struct s_text_layout_options {
		std::wstring_view m_family = L"Segoe UI";
		std::wstring_view m_locale = L"en-US";
		float m_size = 16.f;
		float m_wrap_width = 0.f; // zero: no soft wraps, align to the widest line
		text_alignment m_alignment = text_alignment::leading;
		bool m_rtl = false; // paragraph direction
	};

	struct s_text_line {
		uint32_t m_begin, m_end; // includes any hard break
		float m_top, m_height, m_baseline; // baseline from line top
	};

	struct s_text_cluster {
		uint32_t m_begin, m_end;
		float m_width;
		bool m_rtl, m_newline;
	};

	struct s_text_run {
		uint32_t m_begin, m_end;
		float m_x, m_baseline, m_size;
		uint32_t m_bidi_level, m_face; // face id local to this layout
		std::vector<uint16_t> m_glyphs;
		std::vector<float> m_advances;
	};

	struct s_text_hit {
		uint32_t m_byte;
		text_affinity m_affinity;
	};

	struct s_text_caret {
		float m_x, m_top, m_height;
	};

	struct s_text_bitmap {
		int32_t m_left = 0, m_top = 0;
		uint32_t m_width = 0, m_height = 0;
		std::vector<uint8_t> m_rgba;
	};

	/*
	* @brief Immutable DirectWrite layout. One thread at a time. All geometry in DIPs from the layout top left,
	* ranges in original UTF-8 bytes [begin, end). Lines and clusters in logical order, runs in draw order.
	*/
	class c_text_layout {
	public:
		/*
		* @param text - up to 65535 bytes, malformed subparts replaced with U+FFFD. Inputs borrowed for this call only.
		* @param options - system fonts and fallback, family 1..255 and locale 1..84 UTF-16 units, no embedded nulls.
		* Em size 1..512, wrap width 0..1048576.
		* @return null on failure. width is the wrap width or natural width including trailing spaces, before overhang.
		*/
		static std::unique_ptr<c_text_layout> create(std::string_view text, const s_text_layout_options& options = {}) noexcept;
		~c_text_layout();
		c_text_layout(const c_text_layout&) = delete;
		c_text_layout& operator=(const c_text_layout&) = delete;

		float width() const noexcept;
		float height() const noexcept;
		const std::vector<s_text_line>& lines() const noexcept;
		const std::vector<s_text_cluster>& clusters() const noexcept;
		const std::vector<s_text_run>& runs() const noexcept;

		/* @return Nearest cluster edge, including outside the text, or nullopt on failure. */
		std::optional<s_text_hit> hit_test(float x, float y) const noexcept;

		/*
		* @param affinity - leading of the next cluster or trailing of the previous at a wrap or bidi boundary.
		* @return nullopt for non-cluster boundaries or failure. A hard break ends on the next line.
		*/
		std::optional<s_text_caret> caret(size_t byte, text_affinity affinity = text_affinity::leading) const noexcept;

		/*
		* @param begin, end - ordered DirectWrite cluster edges in UTF-8 bytes.
		* @param out - up to 65535 positive-area DIP boxes, split at wraps and bidi runs. Empty ranges succeed.
		* @return false with empty output on invalid input or failure.
		*/
		bool selection_rects(size_t begin, size_t end, std::vector<s_rectf>& out) const noexcept;

		/*
		* @brief Move between cluster edges, top to bottom, left to right, then by increasing byte at ties.
		* Keep both affinities at distinct positions, including soft wraps. Coincident affinities share a stop.
		* @return nullopt at the visual limit, for an invalid hit or on failure.
		*/
		std::optional<s_text_hit> previous_visual(s_text_hit from) const noexcept;
		std::optional<s_text_hit> next_visual(s_text_hit from) const noexcept;

		/*
		* @param scale - pixels per DIP (1/16..16). Reuse the layout at a different scale without reflow.
		* @param out - straight white RGBA for load_image, layout box rounded out plus ink overhang. Add left/top
		* to the origin in pixels; divide offset and size by scale to draw in DIPs. Minimum width one pixel.
		* @return false with empty output on failure. Limits: 4096 pixels per side, 1024 per em, 32 MiB of run masks.
		*/
		bool rasterize(s_text_bitmap& out, float scale = 1.f) const noexcept;

	private:
		struct s_layout;
		explicit c_text_layout(std::string_view text);
		std::unique_ptr<s_layout> m_layout;
	};
}
