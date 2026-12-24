#include "pch.h"
#include "fonts.h"
#include "resources.h"

using namespace fgui;
using Microsoft::WRL::ComPtr;

static void log_font_failure(const s_font_key& key, const wchar_t* why) {
	const std::wstring msg = L"[flashgui] Failed to build font atlas for " + key.family + L" w=" + std::to_wstring(key.weight) +
		L" s=" + std::to_wstring(key.style) + L" sz=" + std::to_wstring(key.size_px) + L": " + why + L"\n";
	OutputDebugStringW(msg.c_str());
	std::wcerr << msg;
}

void c_fonts::initialize(c_backend* backend, c_resources& resources) {
	if (m_resources)
		throw std::logic_error("Font cache already initialized");

	ComPtr<IDWriteFactory2> factory;
	if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory2), &factory)) || !factory)
		throw std::runtime_error("Failed to create DirectWrite factory");

	ComPtr<IDWriteFontCollection> system_fonts;
	if (FAILED(factory->GetSystemFontCollection(&system_fonts, FALSE)) || !system_fonts)
		throw std::runtime_error("Failed to get DirectWrite system font collection");

	m_dwrite_factory = std::move(factory);
	m_system_fonts = std::move(system_fonts);
	m_backend = backend;
	m_resources = &resources;
}

std::vector<std::wstring> c_fonts::enumerate_families() const {

	std::vector<std::wstring> out;

	if (!m_system_fonts)
		return out;

	UINT32 count = m_system_fonts->GetFontFamilyCount();

	out.reserve(count);

	for (UINT32 i = 0; i < count; i++) {
		ComPtr<IDWriteFontFamily> fam;
		ComPtr<IDWriteLocalizedStrings> names;
		if (FAILED(m_system_fonts->GetFontFamily(i, &fam)) || FAILED(fam->GetFamilyNames(&names)))
			continue;

		// the english name is the one FindFamilyName matches everywhere
		UINT32 locale = 0;
		BOOL found = FALSE;
		if (FAILED(names->FindLocaleName(L"en-us", &locale, &found)) || !found)
			locale = 0;

		UINT32 length = 0;
		if (FAILED(names->GetStringLength(locale, &length)))
			continue;

		std::wstring name(size_t(length) + 1, L'\0');
		if (FAILED(names->GetString(locale, name.data(), length + 1)))
			continue;

		name.resize(length);
		out.push_back(std::move(name));
	}

	return out;
}

font_handle c_fonts::get_or_create_font(std::wstring_view family,
	DWRITE_FONT_WEIGHT weight,
	DWRITE_FONT_STYLE style,
	int size_px) {
	if (!m_backend || !m_dwrite_factory || !m_system_fonts || !m_resources)
		return 0;

	const s_font_key_view view{ family, weight, style, size_px };

	auto it = m_key_to_handle.find(view);
	if (it != m_key_to_handle.end())
		return m_resources->resolve(it->second) ? it->second : font_handle{};

	// before rasterizing, and not remembered as a failure of this font
	if (!m_backend->accepts_uploads())
		return 0;

	// a freed texture may be the slot those fonts were missing. unload_font and unload_image free theirs only after the
	// open frame, so a font asked for in that frame is retried from the next one
	const uint32_t frees = m_backend->texture_free_count();
	if (frees != m_seen_frees) {
		m_seen_frees = frees;
		m_texture_failures.clear();
	}

	if (m_texture_failures.contains(view))
		return 0;

	// not cached as a failure, a slot may free up any time
	const font_handle fh = m_resources->candidate<font_handle>();
	if (!fh) {
		if (!m_capacity_logged) {
			m_capacity_logged = true;
			const wchar_t* msg = L"[flashgui] No free image or font slots (logged once)\n";
			OutputDebugStringW(msg);
			std::wcerr << msg;
		}
		return 0;
	}

	// built on the side, a failed font takes no slot
	s_font_atlas atlas;
	atlas.key = { std::wstring(family), weight, style, size_px };

	std::vector<uint8_t> atlas_data;

	// remembered for good, so a draw loop does not rebuild and log it every frame
	if (const wchar_t* error = rasterize_atlas(atlas, atlas_data)) {
		log_font_failure(atlas.key, error);
		m_key_to_handle.emplace(std::move(atlas.key), font_handle(0));
		return 0;
	}

	// stage both allocating inserts before creating a texture; only a committed handle can resolve
	const auto index = m_resources->index(fh);
	const auto [key, added] = m_key_to_handle.emplace(atlas.key, fh);
	if (!added)
		return 0;

	const auto rollback = [&] {
		m_atlases.erase(index);
		m_key_to_handle.erase(key);
	};
	try {
		auto [entry, inserted] = m_atlases.try_emplace(index, std::move(atlas));
		if (!inserted) {
			m_key_to_handle.erase(key);
			return 0;
		}

		auto& staged = entry->second;
		staged.texture = m_backend->create_texture(static_cast<uint32_t>(staged.atlas_w), static_cast<uint32_t>(staged.atlas_h), atlas_data.data());
		m_resources->commit(fh, staged.texture);
		if (m_resources->resolve(fh))
			return fh;

		if (m_backend->accepts_uploads()) {
			log_font_failure(staged.key, L"no texture, retried once a texture is freed");
			m_texture_failures.insert(std::move(staged.key));
		}
	} catch (...) {
		rollback();
		throw;
	}
	rollback();
	return 0;
}

const wchar_t* c_fonts::rasterize_atlas(s_font_atlas& atlas, std::vector<uint8_t>& atlas_data) const {
	if (atlas.key.size_px <= 0)
		return L"the size has to be at least 1 px";

	// find family -> font -> fontface
	UINT32 index = 0;
	BOOL exists = FALSE;
	if (FAILED(m_system_fonts->FindFamilyName(atlas.key.family.c_str(), &index, &exists)) || !exists)
		return L"the family is not installed";

	ComPtr<IDWriteFontFamily> family;
	ComPtr<IDWriteFont> font;
	ComPtr<IDWriteFontFace> font_face;
	if (FAILED(m_system_fonts->GetFontFamily(index, &family)) ||
		FAILED(family->GetFirstMatchingFont(atlas.key.weight, DWRITE_FONT_STRETCH_NORMAL, atlas.key.style, &font)) ||
		FAILED(font->CreateFontFace(&font_face)))
		return L"DirectWrite could not open the font";

	DWRITE_FONT_METRICS metrics;
	font_face->GetMetrics(&metrics);

	// key.size_px is the em size in pixels; ceil so accents and descenders stay inside the line box
	const float scale = (float)atlas.key.size_px / (float)metrics.designUnitsPerEm;
	atlas.ascent = int(std::ceil(metrics.ascent * scale));
	atlas.line_height = atlas.ascent + int(std::ceil(metrics.descent * scale)) + int(std::lround(metrics.lineGap * scale));
	atlas.m_cap_height = metrics.capHeight * scale;

	constexpr uint32_t glyph_count = s_font_atlas::last_codepoint - s_font_atlas::first_codepoint + 1;

	std::array<UINT32, glyph_count> codepoints;
	for (uint32_t i = 0; i < glyph_count; ++i)
		codepoints[i] = s_font_atlas::first_codepoint + i;

	std::array<UINT16, glyph_count> glyph_indices{};
	std::array<DWRITE_GLYPH_METRICS, glyph_count> glyph_metrics{};
	if (FAILED(font_face->GetGlyphIndices(codepoints.data(), glyph_count, glyph_indices.data())) ||
		FAILED(font_face->GetDesignGlyphMetrics(glyph_indices.data(), glyph_count, glyph_metrics.data(), FALSE)))
		return L"DirectWrite could not read the glyph metrics";

	constexpr int pad = 1;
	constexpr const wchar_t* too_big = L"the glyphs do not fit a 4096x4096 atlas";
	static_assert(s_font_atlas::max_size == 4096);

	// the design ink boxes come close to the rasterised ones: a font failing here would fail the packing below too, and
	// is turned away before glyphs that size are rasterised
	double ink_area = 0.0;
	for (uint32_t i = 0; i < glyph_count; ++i) {
		if (glyph_indices[i] == 0)
			continue;

		const DWRITE_GLYPH_METRICS& gm = glyph_metrics[i];
		const double w = (std::max)(0.0, (double(gm.advanceWidth) - gm.leftSideBearing - gm.rightSideBearing) * scale);
		const double h = (std::max)(0.0, (double(gm.advanceHeight) - gm.topSideBearing - gm.bottomSideBearing) * scale);
		if (w + 2 * pad > s_font_atlas::max_size || h + 2 * pad > s_font_atlas::max_size)
			return too_big;

		if (w > 0.0 && h > 0.0)
			ink_area += (w + pad) * (h + pad);
	}

	if (ink_area > double(s_font_atlas::max_size) * s_font_atlas::max_size)
		return too_big;

	// one coverage byte per pixel and glyph, packed once every size is known
	std::array<std::vector<uint8_t>, glyph_count> bitmaps;

	for (uint32_t i = 0; i < glyph_count; ++i) {
		s_font_glyph_info& gi = atlas.glyphs[i];
		gi.advance = glyph_metrics[i].advanceWidth * scale;

		// missing from the font, filled with '?' below
		if (glyph_indices[i] == 0)
			continue;

		DWRITE_GLYPH_RUN glyph_run = {};
		glyph_run.fontFace = font_face.Get();
		glyph_run.fontEmSize = static_cast<FLOAT>(atlas.key.size_px);
		glyph_run.glyphCount = 1;
		glyph_run.glyphIndices = &glyph_indices[i];

		// grayscale antialiasing hands back one coverage byte per pixel through the ALIASED_1x1 texture
		ComPtr<IDWriteGlyphRunAnalysis> analysis;
		RECT bounds{ 0, 0, 0, 0 };
		// a glyph lost here would leave a font that draws nothing
		if (FAILED(m_dwrite_factory->CreateGlyphRunAnalysis(&glyph_run, nullptr, DWRITE_RENDERING_MODE_NATURAL_SYMMETRIC,
			DWRITE_MEASURING_MODE_NATURAL, DWRITE_GRID_FIT_MODE_ENABLED, DWRITE_TEXT_ANTIALIAS_MODE_GRAYSCALE, 0.f, 0.f, &analysis)) ||
			FAILED(analysis->GetAlphaTextureBounds(DWRITE_TEXTURE_ALIASED_1x1, &bounds)))
			return L"DirectWrite could not rasterise a glyph";

		const int w = bounds.right - bounds.left;
		const int h = bounds.bottom - bounds.top;
		if (w <= 0 || h <= 0)
			continue; // blank glyph

		if (w + 2 * pad > s_font_atlas::max_size || h + 2 * pad > s_font_atlas::max_size)
			return too_big;

		bitmaps[i].resize(size_t(w) * size_t(h));
		if (FAILED(analysis->CreateAlphaTexture(DWRITE_TEXTURE_ALIASED_1x1, &bounds, bitmaps[i].data(), static_cast<UINT>(bitmaps[i].size()))))
			return L"DirectWrite could not rasterise a glyph";

		// bounds are relative to the pen on the baseline
		gi.w = w;
		gi.h = h;
		gi.bearing_x = bounds.left;
		gi.bearing_y = bounds.top;
	}

	// shelf packing with a 1px gap around every glyph, retried on a bigger atlas until everything fits
	std::array<std::pair<int, int>, glyph_count> cells{};

	auto pack = [&](int size) {
		int x = pad, y = pad, shelf_h = 0;
		for (uint32_t i = 0; i < glyph_count; ++i) {
			const s_font_glyph_info& gi = atlas.glyphs[i];
			if (bitmaps[i].empty())
				continue;

			if (x + gi.w + pad > size) {
				x = pad;
				y += shelf_h + pad;
				shelf_h = 0;
			}
			if (x + gi.w + pad > size || y + gi.h + pad > size)
				return false;

			cells[i] = { x, y };
			x += gi.w + pad;
			shelf_h = (std::max)(shelf_h, gi.h);
		}
		return true;
	};

	int atlas_size = 128;
	while (!pack(atlas_size)) {
		atlas_size *= 2;
		if (atlas_size > s_font_atlas::max_size)
			return too_big;
	}

	atlas.atlas_w = atlas_size;
	atlas.atlas_h = atlas_size;
	atlas_data.assign(size_t(atlas_size) * size_t(atlas_size) * 4ull, 0);

	for (uint32_t i = 0; i < glyph_count; ++i) {
		s_font_glyph_info& gi = atlas.glyphs[i];
		if (bitmaps[i].empty())
			continue;

		const auto [cx, cy] = cells[i];
		for (int gy = 0; gy < gi.h; ++gy) {
			for (int gx = 0; gx < gi.w; ++gx) {
				// premultiplied white, the shader reads the coverage from alpha
				const uint8_t coverage = bitmaps[i][size_t(gy) * gi.w + gx];
				const size_t idx = (size_t(cy + gy) * atlas_size + size_t(cx + gx)) * 4ull;
				atlas_data[idx + 0] = coverage;
				atlas_data[idx + 1] = coverage;
				atlas_data[idx + 2] = coverage;
				atlas_data[idx + 3] = coverage;
			}
		}

		gi.u0 = float(cx) / float(atlas_size);
		gi.v0 = float(cy) / float(atlas_size);
		gi.u1 = float(cx + gi.w) / float(atlas_size);
		gi.v1 = float(cy + gi.h) / float(atlas_size);
	}

	const s_font_glyph_info fallback = atlas.glyph('?');
	for (uint32_t i = 0; i < glyph_count; ++i) {
		if (glyph_indices[i] == 0)
			atlas.glyphs[i] = fallback;
	}

	return nullptr;
}

const s_font_atlas* c_fonts::find_atlas(font_handle fh) const {
	if (!m_resources || !m_resources->resolve(fh))
		return nullptr;

	auto it = m_atlases.find(m_resources->index(fh));
	if (it == m_atlases.end() || !it->second.texture)
		return nullptr;
	return &it->second;
}

texture_handle c_fonts::unload_font(font_handle fh) {
	if (!m_resources || !m_resources->resolve(fh))
		return 0;

	auto it = m_atlases.find(m_resources->index(fh));
	if (it == m_atlases.end())
		return 0;

	const texture_handle texture = m_resources->remove(fh);

	m_key_to_handle.erase(it->second.key);
	m_atlases.erase(it);
	m_capacity_logged = false;

	return texture;
}
