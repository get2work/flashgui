#pragma once
#include <stdint.h>
#include <dwrite_2.h>
#include <wrl/client.h>
#include <array>
#include <string>
#include <string_view>
#include <vector>
#include <unordered_map>
#include <unordered_set>

#include "backend.h"
#include "include/flashgui/handles.h"
using Microsoft::WRL::ComPtr;

namespace fgui {

	struct s_font_glyph_info {
		float u0, v0, u1, v1; // ink rect in the atlas
		int w, h;             // ink size in pixels, 0 for blank glyphs like the space
		int bearing_x;        // pen position -> ink left
		int bearing_y;        // baseline -> ink top, negative above the baseline
		float advance;        // pen advance in pixels, kept fractional
	};

	// lookups take this so a family given as wchar_t* never builds a std::wstring
	struct s_font_key_view {
		std::wstring_view family;
		DWRITE_FONT_WEIGHT weight = DWRITE_FONT_WEIGHT_NORMAL;
		DWRITE_FONT_STYLE style = DWRITE_FONT_STYLE_NORMAL;
		int size_px = 16;

		bool operator==(const s_font_key_view&) const = default;
	};

	struct s_font_key {
		std::wstring family;
		DWRITE_FONT_WEIGHT weight = DWRITE_FONT_WEIGHT_NORMAL;
		DWRITE_FONT_STYLE style = DWRITE_FONT_STYLE_NORMAL;
		int size_px = 16;

		operator s_font_key_view() const noexcept { return { family, weight, style, size_px }; }
	};

	struct s_font_key_hash {
		using is_transparent = void;

		size_t operator()(const s_font_key_view& k) const noexcept {
			size_t h = std::hash<std::wstring_view>{}(k.family);
			h ^= (size_t)k.weight + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
			h ^= (size_t)k.style + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
			h ^= (size_t)k.size_px + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
			return h;
		}
	};

	struct s_font_key_equal {
		using is_transparent = void;

		bool operator()(const s_font_key_view& a, const s_font_key_view& b) const noexcept { return a == b; }
	};

	struct s_font_atlas {
		static constexpr uint32_t first_codepoint = 0x20;
		static constexpr uint32_t last_codepoint = 0xFF;
		static constexpr int max_size = 4096; // atlas edge in pixels, a font whose glyphs do not fit fails

		s_font_key key;
		std::array<s_font_glyph_info, last_codepoint - first_codepoint + 1> glyphs{}; // codepoints the font lacks hold a copy of '?'
		int ascent = 0;      // line top -> baseline, pixels
		int line_height = 0; // ascent + descent + line gap, pixels
		texture_handle texture = 0; // only built fonts get an atlas entry
		int atlas_w = 0;
		int atlas_h = 0;

		// codepoints outside the table fall back to '?'
		const s_font_glyph_info& glyph(uint32_t codepoint) const {
			if (codepoint < first_codepoint || codepoint > last_codepoint)
				codepoint = '?';
			return glyphs[codepoint - first_codepoint];
		}
	};

	// DirectWrite rasterisation and glyph metrics on the cpu, the atlas texture goes through the backend
	class c_fonts
	{
	public:
		c_fonts() = default;

		void initialize(c_backend* backend);

		std::vector<std::wstring> enumerate_families() const;

		// returns non-zero font_handle on success, 0 on failure. a font that cannot be built (missing family, size <= 0, glyphs
		// too big for the atlas) is remembered and logged once. one that got no texture is retried after the backend frees one
		font_handle get_or_create_font(std::wstring_view family,
			DWRITE_FONT_WEIGHT weight,
			DWRITE_FONT_STYLE style,
			int size_px);

		// a built font, nullptr for unknown or failed handles
		const s_font_atlas* find_atlas(font_handle fh) const;

		// forgets the font, the handle may be handed out again. returns its atlas texture for the caller to destroy once
		// no frame draws with it, 0 for an unknown handle
		texture_handle unload_font(font_handle fh);

	private:
		// fills the glyph table and the rgba atlas pixels, no gpu work. nullptr on success, otherwise why the font cannot be built
		const wchar_t* rasterize_atlas(s_font_atlas& atlas, std::vector<uint8_t>& atlas_data) const;
		font_handle allocate_handle() const; // 0 when all m_max_fonts are in use

		ComPtr<IDWriteFactory2> m_dwrite_factory; // 2 for grayscale antialiasing
		ComPtr<IDWriteFontCollection> m_system_fonts;

		std::unordered_map<s_font_key, font_handle, s_font_key_hash, s_font_key_equal> m_key_to_handle; // 0 = cannot be built
		std::unordered_map<font_handle, s_font_atlas> m_atlases;

		// built but got no texture (all slots in use), dropped whenever the backend's texture_free_count moves past m_seen_frees
		std::unordered_set<s_font_key, s_font_key_hash, s_font_key_equal> m_texture_failures;
		uint32_t m_seen_frees = 0;

		c_backend* m_backend = nullptr;

		font_handle m_max_fonts = texture_capacity; // every font holds a texture, so no more can exist
		bool m_capacity_logged = false;
	};

} // namespace fgui
