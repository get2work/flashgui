#pragma once
#include <Windows.h>
#include <dwrite.h>
#include <DirectXMath.h>
#include <chrono>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "draw_list.h"
#include "drawing.h"
#include "frame_pacing.h"
#include "frame_stats.h"
#include "handles.h"
#include "path.h"
#include "vec2.h"

namespace fgui {
	class c_backend;
	class c_draw_batch;
	class c_fonts;
	class c_frame_pacer;
	class c_input;
	class c_resources;
	class c_window;

	/*
	* @brief Fixed pixel dimensions, 1..16384 each. Premultiplied RGBA8 UNORM, one sample and one mip.
	*/
	struct s_target_desc {
		uint32_t m_width = 0, m_height = 0;
	};

	class c_renderer {
	public:
		/*
		* @param backend - an initialized backend, owned by the renderer from here on.
		* @brief Borrows the default input and the default window, if present, at construction.
		*/
		explicit c_renderer(std::unique_ptr<c_backend> backend);

		/*
		* @param backend - an initialized backend, transferred to the renderer.
		* @param target - window to track, must outlive the renderer.
		* @param source - input to publish each frame, must outlive the renderer.
		* @param config - shared image, font and target capacity, throws if outside 1..254.
		*/
		c_renderer(std::unique_ptr<c_backend> backend, c_window& target, c_input& source, s_context_config config = {});

		~c_renderer();

		void initialize();

		void begin_frame();
		void end_frame();
		void post_present();

		// drops an open frame without drawing it, for an exception between begin_frame and end_frame, an external swapchain can
		// be resized right after. no gpu wait, unless an image or font was unloaded in that frame: its texture is freed here,
		// which waits for the queue. on any thread as soon as no other one is in a call of this renderer, so it also ends a frame
		// that a thread left open which goes on with other work
		void abandon_frame();

		void wait_for_gpu();

		// around a resize of a swapchain the caller owns: release before ResizeBuffers, create after it
		void release_resources();
		void create_resources();

		/*
		* @param scale - target pixels per logical unit, 0.25 through 8 inclusive.
		* @brief Render thread only. Apply at the next begin_frame to descriptors, local paths and float clips.
		* @return false for an invalid scale, leaving the previous request intact.
		*/
		bool set_dpi_scale(float scale) noexcept;

		/*
		* @brief Read the bound window's DPI at each begin_frame, falling back to 1 if unavailable.
		* Does not change DPI awareness. A valid set_dpi_scale returns to fixed scaling.
		*/
		void use_window_dpi() noexcept;

		/*
		* @return Scale frozen at the last begin_frame, initially 1.
		*/
		float dpi_scale() const noexcept;

		/*
		* @return Logical size of the current target, the one from begin_frame outside a target scope. Zero without a target.
		*/
		s_pointf target_size() const noexcept;

		/*
		* @param client - raw client pixels, without a pixel-centre offset.
		* @brief Map the current client area to the frame target, then undo dpi_scale().
		* Assume a 1:1 client/target ratio if unavailable. Invalid points return zero.
		*/
		s_pointf client_to_logical(s_pointf client) const noexcept;

		/*
		* @brief Convert this renderer's published mouse position without changing the input state.
		*/
		s_pointf logical_mouse_position() const noexcept;

		/*
		* @return The input this renderer publishes at begin_frame, the same object from construction on: fgui::input for the
		* global renderer, get_input() for one of a context. Before initialization there is no renderer, ask those.
		*/
		c_input& input() const noexcept;

		// draws outside a frame are ignored. colours are straight alpha, filled shapes cover their pixels exactly at integer
		// positions. a negative size spans pos + size..pos (an image is mirrored along that axis), a stroke width <= 0 draws nothing
		void draw_quad(vec2i pos, vec2i size, DirectX::XMFLOAT4 clr, float rotation = 0.f);
		// the stroke lies inside pos..pos+size
		void draw_quad_outline(vec2i pos, vec2i size, DirectX::XMFLOAT4 clr, float width = 1.f, float rotation = 0.f);
		// round caps. odd widths run through the endpoint pixels' centres (both drawn), even widths along the grid lines
		void draw_line(vec2i start, vec2i end, DirectX::XMFLOAT4 clr, float width = 1.f);
		// the ellipse inscribed in pos..pos+size, angle rotates it about the centre
		void draw_circle(vec2i pos, vec2i size, DirectX::XMFLOAT4 clr, float angle = 0.f);
		void draw_circle_outline(vec2i pos, vec2i size, DirectX::XMFLOAT4 clr, float angle = 0.f, float width = 1.f);

		/*
		* @param text - utf-8, '\n' starts a new line and '\t' goes to the next stop of four spaces.
		* @param pos - top-left of the first line box, the baseline sits the font's ascent below it.
		* @brief Codepoints outside U+0020..U+00FF or missing from the font draw as '?'.
		*/
		void draw_text(std::string_view text, vec2i pos, const wchar_t* font_family, int px_size, DirectX::XMFLOAT4 clr, DWRITE_FONT_WEIGHT = DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE = DWRITE_FONT_STYLE_NORMAL);
		void draw_text(std::string_view text, vec2i pos, font_handle font, DirectX::XMFLOAT4 clr);
		void draw_triangle(vec2i p1, vec2i p2, vec2i p3, DirectX::XMFLOAT4 clr);
		void draw_image(image_handle img, vec2i pos, vec2i size, DirectX::XMFLOAT4 tint = { 1.f, 1.f, 1.f, 1.f });

		/*
		* @param desc - logical units, straight RGBA, clockwise rotation about the snapped centre.
		* @brief Record during an open frame. Invalid draws are ignored. Coordinates and positive stroke
		* widths are limited to 2^20 pixels in magnitude. Boxes and ellipses normalize reversed axes.
		*/
		void draw_quad_desc(const s_fill_desc& desc);
		void draw_circle_desc(const s_fill_desc& desc);

		/*
		* @param desc - an inward stroke, one logical unit wide by default.
		* @brief Outline the box or its inscribed ellipse.
		*/
		void draw_quad_outline_desc(const s_outline_desc& desc);
		void draw_circle_outline_desc(const s_outline_desc& desc);

		/*
		* @param desc - fill, optional fade to a second color and optional border in one draw.
		* @brief Colors fade premultiplied. Negative or nonfinite radii and border widths ignore the whole draw.
		*/
		void draw_rounded_quad_desc(const s_rounded_quad_desc& desc);

		/*
		* @param desc - endpoints and width in logical units, unsnapped by default.
		* @brief Round caps. Coincident endpoints draw a dot.
		*/
		void draw_line_desc(const s_line_desc& desc);

		/*
		* @param desc - three vertices in either winding.
		* @brief Fill a nondegenerate triangle.
		*/
		void draw_triangle_desc(const s_triangle_desc& desc);

		/*
		* @param child - applied before the enclosing transform. Each frame and layer starts at identity.
		* @brief Render thread only. Only draw_local_triangle_desc, draw_local_path and client_to_local use this stack, never clips.
		* @return false outside a drawable frame or for an invalid child, product or inverse. No push then or on allocation failure.
		*/
		bool push_local_transform(const s_affine2d& child);

		/*
		* @brief Undo one successful push in this frame and layer. Extra calls do nothing.
		*/
		void pop_local_transform() noexcept;

		/*
		* @param desc - local vertices, transformed before DPI and snapping. Either winding.
		*/
		void draw_local_triangle_desc(const s_triangle_desc& desc);

		/*
		* @param mesh - clockwise triangles with exact vertex bounds, as from fill_path or stroke_path. Copied during the call.
		* @param color - straight RGBA for the whole mesh. No snapping or analytic antialiasing.
		* @brief draw_path uses device pixels. draw_local_path applies the local transform and DPI to logical vertices.
		* Input and device coordinates are limited to +/-2097152. Both use the current layer and root scissor.
		* @return false without recording for invalid or collapsed geometry, invalid color, no drawable frame,
		* an empty clip, upload overflow or allocation failure.
		*/
		bool draw_path(const s_path_mesh& mesh, const s_color& color);
		bool draw_local_path(const s_path_mesh& mesh, const s_color& color);

		/*
		* @param client - raw client pixels as for client_to_logical, without draw snapping.
		* @param out - receives the local point on success. The caller tests the shape.
		* @return false outside a drawable frame or its current half-open device scissor, or on conversion failure.
		*/
		bool client_to_local(s_pointf client, s_pointf& out) const noexcept;

		/*
		* @param desc - a live image from this renderer, directed bounds, straight tint and optionally a part of the image.
		* @brief Mirror on each reversed axis before rotating clockwise about the snapped centre. Nonfinite angles are ignored with the draw.
		*/
		void draw_image_desc(const s_image_desc& desc);

		/*
		* @param desc - a live image and its margins, in directed logical bounds.
		* @brief Stretch the edges and centre. Invalid input ignores the whole draw.
		*/
		void draw_nine_slice(const s_nine_slice_desc& desc);

		/*
		* @param text - utf-8, with the same layout and fallback as draw_text.
		* @param desc - family, logical em size, logical top-left, straight RGBA and weight.
		* @brief Snap the origin to whole target pixels. Both calls use the frozen scale and require
		* pixels = floor(double(size) * double(scale) + 0.5) in [1,512]. Size 15.f at 1.3f gives 19, not 20.
		* Measurement can also create an atlas. Cached sizes survive scale changes; use the original
		* pixel count and weight with get_font to retrieve the face for unload_font. Each weight has its own atlas.
		*/
		void draw_text_desc(std::string_view text, const s_text_desc& desc);

		/*
		* @return Logical line box extent, or zero for an invalid descriptor or unavailable font.
		*/
		s_pointf measure_text_desc(std::string_view text, const s_text_desc& desc) const;

		/*
		* @param out - receives the font's metrics at the frozen scale, unchanged on failure.
		* @brief Can create an atlas like measure_text_desc.
		* @return false for an invalid descriptor or unavailable font.
		*/
		bool get_text_metrics(const s_text_desc& desc, s_text_metrics& out) const;

		/*
		* @param batch - from flashgui/draw_batch.h. Not kept: change, draw again or destroy it right afterwards.
		* @param offset - logical units, rounded to whole target pixels. The batch moves in one piece, nothing in it shifts.
		* @param opacity - 0 to 1, multiplied into every color. Items that overlap show through each other then.
		* @brief Draws all visible items here, in the order of the other draws, inside of the current clip and layer. The first draw,
		* another scale and another renderer convert everything, later ones only what changed. Can create atlases like draw_text_desc.
		* Ignored where draws are, and for an offset beyond 2^20 pixels or another opacity. An exception leaves the frame as it was.
		*/
		void draw_batch(c_draw_batch& batch, s_pointf offset = {}, float opacity = 1.f);

		// size of the box draw_text fills from pos: widest line's pen advance by line count * line height
		vec2f measure_text(std::string_view text, font_handle font) const;
		vec2f measure_text(std::string_view text, const wchar_t* font_family, int px_size, DWRITE_FONT_WEIGHT weight = DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE style = DWRITE_FONT_STYLE_NORMAL) const;
		
		// Clip rect stack for scrollable panels, nested clips intersect with their parent
		void push_clip_rect(vec2i pos, vec2i size);

		/*
		* @param bounds - half-open logical edges, independent of draw snapping.
		* @brief Keep pixel centres inside both bounds and parent. Invalid or reversed bounds
		* push an empty clip. Pair with pop_clip_rect in the same frame.
		*/
		void push_clip_rect_f(s_rectf bounds);
		void pop_clip_rect();

		/*
		* @param order - what follows lies above lower orders. Equal orders keep their call order.
		* @brief Starts with a full clip and identity transform. Layers nest, the outer order does not limit the inner one. Draws
		* before the first layer stay below all. Ignored where draws are. std::bad_alloc leaves everything as it was.
		*/
		void begin_layer(uint32_t order);

		/*
		* @brief Goes on in the enclosing layer, or in order 0, restoring clips and local transforms. An extra call does
		* nothing. After std::bad_alloc the layer is still open.
		*/
		void end_layer();

		/*
		* @brief Puts everything since the first begin_layer in order, later draws lie above it. end_frame does it if nobody
		* did. std::bad_alloc leaves the frame open and as it was, also from end_frame: call again or abandon_frame.
		*/
		void merge_layers();

		/*
		* @param desc - fixed pixel dimensions, independent of DPI.
		* @brief Hosted only, outside a frame. Uses one resource slot until destroyed.
		* @return An empty handle on failure.
		*/
		target_handle create_target(const s_target_desc& desc);

		/*
		* @brief Invalidate immediately. An open scope still needs end_target and recorded uses keep the texture.
		* @return false for anything but a live target of this renderer.
		*/
		bool destroy_target(target_handle target);

		/*
		* @brief Once at the start of a hosted frame, before any draws, clips, transforms or layers. Not inside a native pass.
		* Clear to transparent even without draws. Keep the frame's DPI scale. Pair success with end_target before ending
		* the frame, otherwise end_frame abandons it and throws. end_frame_hosted returns failure instead. The D3D12 ticket
		* still needs a report.
		*/
		bool begin_target(target_handle target);

		/*
		* @brief Merge the target's layers and restore the host target with full clip and identity transform.
		* @return false without an open target. On allocation failure the scope stays open for retry or abandonment.
		*/
		bool end_target();

		/*
		* @param bounds - directed logical edges as for an image.
		* @param tint - straight RGBA.
		* @return true if recorded. Only the target ended in this frame can be sampled, and only while still live.
		*/
		bool draw_target(target_handle target, s_rectf bounds, s_color tint = {});

		// Load a straight alpha RGBA image (4 bytes per pixel) and return a handle for drawing, 0 on failure
		image_handle load_image(const uint8_t* rgba_pixels, uint32_t width, uint32_t height);

		// decodes to RGBA, 0 (logged) when the file cannot be read or decoded
		image_handle load_image(const std::string& path);

		// an encoded image (png, jpg, ...) in memory, 0 (logged) when it cannot be decoded
		image_handle load_image_from_memory(const unsigned char* img_data, int img_size);

		/*
		* @param img - a live image from this renderer, otherwise ignored.
		* @brief Invalidates all copies immediately. Earlier draws keep the texture until submit or discard.
		* Outside a frame, texture destruction is requested immediately and may block.
		*/
		void unload_image(image_handle img);

		/*
		* @brief Render thread only.
		* @return Width and height in pixels as loaded, zero for an image that is not live.
		*/
		s_pointf image_size(image_handle img) const noexcept;

		// 0 for a missing family, size_px <= 0, glyphs not fitting a 4096x4096 atlas, or no free identity or texture.
		// build failures are remembered; texture failures retry after a backend free, not a queued unload
		font_handle get_font(std::wstring_view family,
			int size_px,
			DWRITE_FONT_WEIGHT weight = DWRITE_FONT_WEIGHT_NORMAL,
			DWRITE_FONT_STYLE style = DWRITE_FONT_STYLE_NORMAL);

		/*
		* @param font - a live font from this renderer, otherwise ignored.
		* @brief Invalidates all copies immediately. Recorded glyphs retain the atlas texture like unload_image.
		*/
		void unload_font(font_handle font);

		/*
		* @brief Render thread only. True only for a live resource of this renderer and kind.
		*/
		bool is_valid(image_handle img) const noexcept;
		bool is_valid(font_handle font) const noexcept;
		bool is_valid(target_handle target) const noexcept;

		/*
		* @brief Render thread only. Counts logical resources and queued releases, not GPU residency.
		*/
		s_resource_stats get_resource_stats() const noexcept;

		std::vector<std::wstring> get_font_families() const;

		int get_fps() const;

		/*
		* @param enabled - collect frame statistics, off by default.
		* @brief Render thread only. Takes effect at the next begin_frame, never mid-frame.
		* Pending GPU samples may arrive after re-enabling, identified by their original frame IDs.
		*/
		void set_frame_stats(bool enabled);

		/*
		* @param out - receives the latest finished profiled frame, unchanged on failure.
		* @brief Render thread only. Never waits for GPU results. A disabled begin clears the snapshot.
		* @return false until a profiled frame ends or is abandoned.
		*/
		bool get_frame_stats(s_frame_stats& out) const;

		/*
		* @brief Render thread only, applies from the next end_frame or wait on. In every mode as given, also for a window of yours.
		* @return false for a rate that is neither 0 nor within 0.1 to 10000, the old pacing stays.
		*/
		bool set_frame_pacing(const s_frame_pacing& pacing) noexcept;
		const s_frame_pacing& frame_pacing() const noexcept;

		/*
		* @param seconds - how long the picture stays as it is: s_ui_output::m_redraw_after. 0: it moves. Negative: until something
		* happens. NaN counts as 0.
		* @brief Before end_frame, for this frame only: nothing new to see, so the next one may wait that long. A message to the window
		* or wake ends it. After one the next three frames come without it, because a ui can need them to show what changed. Input
		* that does not come from the window has to call wake. A lost device is only noticed by the next frame.
		*/
		void redraw_after(float seconds) noexcept;

		/*
		* @return Seconds until the next frame is due, 0: now. Negative: not before something happens, or the window was closed. For a
		* host with a loop of its own and for frame_wait::manual. Render thread only, never waits.
		*/
		float time_to_next_frame() const noexcept;

		/*
		* @brief From any thread while the renderer exists: there is something new to show. m_max_fps still holds.
		* Call it also after you destroyed a window of yours on another thread than this one's, nothing else would end a rest.
		*/
		void wake() noexcept;
	private:

		enum shape_type : int {
			quad				= 0,
			quad_outline		= 1,
			circle				= 2,
			circle_outline		= 3,
			line				= 4,
			text_quad			= 5,
			triangle			= 6,
			image_quad			= 7,
			rounded_quad		= 8,
			indexed_path		= 9, // unit transform, no vertex margin and full coverage in the pixel shader's fallback
			linear_image_quad	= 10,
			nearest_image_quad	= 11
		};

		c_renderer(std::unique_ptr<c_backend> backend, c_window* target, c_input& source, s_context_config config);
		c_window* target_window() const noexcept; // null for a destroyed one if the backend knows, ask again after each call to it
		void update_target_rect();
		bool map_client(s_pointf client, const s_rect* clip, double& x, double& y) const noexcept;
		bool local_frame() const noexcept;
		size_t local_root() const noexcept;
		void push_instance(const s_shape_instance& instance, texture_handle texture = 0);
		void record_box(shape_type type, s_rectf bounds, const s_color& color, pixel_snap snap, float width, float rotation);
		bool record_path(const s_path_mesh& mesh, const s_color& color, double scale, const s_affine2d* local);
		void start_run(uint32_t order);

		// what changed since the last draw, or everything for another renderer or scale
		void build_batch(c_draw_batch& batch);
		void build_item(c_draw_batch& batch, uint32_t index);

		enum class drain : uint8_t { none, forgotten, ended, abandoned };
		void finish_frame(drain action);
		void swap_target() noexcept;

		// destroys the texture now, or after this frame's submit while a frame is open
		void release_texture(texture_handle texture);
		void destroy_released_textures();

		image_handle create_image(const uint8_t* rgba_pixels, uint32_t width, uint32_t height);

		// premultiplies in place, then uploads
		image_handle upload_image(uint8_t* rgba_pixels, uint32_t width, uint32_t height);

		// immediate mode, rebuilt every frame and handed to the backend in end_frame
		s_draw_list m_draw_list;
		std::vector<s_pointf> m_path_points; // transformed vertices until the whole mesh passes validation

		// skips drawing and submission during resize, quarantine or interrupted cleanup
		bool m_skip_frame = false;
		bool m_resize_frame = false; // the reason was a new size
		bool m_ended = false; // the last frame went through end_frame

		bool m_frame_open = false; // until cpu cleanup completes
		drain m_drain = drain::none;
		std::vector<texture_handle> m_released_textures; // unloaded while a frame was open, destroyed after its submit

		float m_requested_scale = 1.f; // zero selects the window's dpi
		float m_dpi_scale = 1.f;

		s_rect m_target_rect; // whole render target, the scissor while no clip is pushed
		std::vector<s_rect> m_clip_stack; // each entry is already intersected with the one below it, a layer's first is the target

		struct s_transform {
			s_affine2d m_forward, m_inverse;
		};
		std::vector<s_transform> m_transforms;

		struct s_layer {
			uint32_t m_order;
			size_t m_clips; // of the enclosing layer
			size_t m_transforms;
		};
		std::vector<s_layer> m_layers; // open ones

		// commands between two layer switches
		struct s_layer_run {
			uint32_t m_first;
			uint32_t m_end;
			uint32_t m_order;
		};
		std::vector<s_layer_run> m_layer_runs; // since the first layer or the last merge
		std::vector<s_draw_cmd> m_merged_cmds; // changes places with the draw list's
		std::vector<uint32_t> m_joined_paths; // redundant paint instances after sorting

		s_draw_list m_producer; // holds the empty root list while recording the target
		s_rect m_other_rect;
		texture_handle m_target_texture = 0; // retained until submit or discard
		bool m_target_open = false;
		bool m_scope_started = false; // even after a pop or an empty layer merge

		uint32_t m_frame_count = 0; // Total frame count this second
		int m_fps = 0; // FPS value
		std::chrono::steady_clock::time_point m_last_fps_update; // Last time FPS was updated

		friend struct s_backend_access;
		friend class c_draw_batch; // names its items by shape_type
		c_window* const m_window;
		c_input& m_input;
		std::unique_ptr<c_backend> m_backend;
		std::unique_ptr<c_resources> m_resources;
		std::unique_ptr<c_fonts> m_fonts; // borrows the backend and the resource table
		std::shared_ptr<c_frame_pacer> m_pacer; // shared with the window, the globals can be reset in any order
	};
}
