#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "draw_list.h"
#include "drawing.h"
#include "handles.h"

namespace fgui {
	/*
	* @brief Names one item of a c_draw_batch, in the module that made it. A copy of the batch also takes the ids from before the copy,
	* each for its own item. Those made after it only fit the batch that made them. Never reused. Empty by default.
	*/
	class c_batch_item {
	public:
		constexpr c_batch_item() noexcept = default;
		explicit constexpr operator bool() const noexcept { return m_list != 0; }
		friend constexpr bool operator==(const c_batch_item& a, const c_batch_item& b) noexcept {
			return a.m_list == b.m_list && a.m_index == b.m_index;
		}
		friend constexpr bool operator!=(const c_batch_item& a, const c_batch_item& b) noexcept { return !(a == b); }

	private:
		friend class c_draw_batch;
		constexpr c_batch_item(uint32_t list, uint32_t index) noexcept : m_list(list), m_index(index) {}

		uint32_t m_list = 0;
		uint32_t m_index = 0;
	};

	/*
	* @brief Draws that are described once and repeated with c_renderer::draw_batch. Keeps its own copy of what it is given, and what
	* the renderer made of it, so later frames skip the layout of text and the conversion to pixels. Owns nothing of the gpu and
	* borrows no renderer: fill it before the initialization, keep it through a shutdown, destroy it at any time.
	* One thread at a time. Filling needs no renderer, so another thread can do it and hand the batch over.
	*/
	class c_draw_batch {
	public:
		c_draw_batch() noexcept;
		c_draw_batch(const c_draw_batch& other); // takes the ids that other has now, not those of its later items
		c_draw_batch& operator=(const c_draw_batch& other); // the same, the ids of what was in here become invalid
		c_draw_batch(c_draw_batch&& other) noexcept; // leaves other empty, the ids move along
		c_draw_batch& operator=(c_draw_batch&& other) noexcept;
		~c_draw_batch() = default;

		/*
		* @param desc - as for draw_quad_desc and the others, in logical units from the origin of the batch.
		* @brief Lies above everything added before. Nothing is checked here: what the draw calls would ignore draws nothing, see
		* missing_items. std::bad_alloc leaves the batch as it was, also from the set_ calls. add_ throws std::length_error
		* if there is no id left.
		*/
		c_batch_item add_quad(const s_fill_desc& desc);
		c_batch_item add_circle(const s_fill_desc& desc);
		c_batch_item add_quad_outline(const s_outline_desc& desc);
		c_batch_item add_circle_outline(const s_outline_desc& desc);
		c_batch_item add_rounded_quad(const s_rounded_quad_desc& desc);
		c_batch_item add_line(const s_line_desc& desc);
		c_batch_item add_triangle(const s_triangle_desc& desc);
		c_batch_item add_image(const s_image_desc& desc);
		c_batch_item add_nine_slice(const s_nine_slice_desc& desc);
		c_batch_item add_text(std::string_view text, const s_text_desc& desc); // both strings are copied

		/*
		* @brief Replaces the item in its place, only this one is converted again. Clip and visibility stay.
		* @return false if the id is not one of this batch or names another kind of item, then nothing changed.
		*/
		bool set_quad(c_batch_item item, const s_fill_desc& desc);
		bool set_circle(c_batch_item item, const s_fill_desc& desc);
		bool set_quad_outline(c_batch_item item, const s_outline_desc& desc);
		bool set_circle_outline(c_batch_item item, const s_outline_desc& desc);
		bool set_rounded_quad(c_batch_item item, const s_rounded_quad_desc& desc);
		bool set_line(c_batch_item item, const s_line_desc& desc);
		bool set_triangle(c_batch_item item, const s_triangle_desc& desc);
		bool set_image(c_batch_item item, const s_image_desc& desc);
		bool set_nine_slice(c_batch_item item, const s_nine_slice_desc& desc);
		bool set_text(c_batch_item item, std::string_view text, const s_text_desc& desc);
		bool set_text(c_batch_item item, std::string_view text); // costs next to nothing if it is the same text

		/*
		* @brief A hidden item keeps its place and can be shown again.
		* @return false for an id that is not one of this batch.
		*/
		bool set_visible(c_batch_item item, bool visible) noexcept;

		/*
		* @param item - id from an add_ call.
		* @brief Removes one item from future draws of this batch. Other ids, paint order and open clips stay.
		* @return false for an empty, foreign or already removed id. On success this batch refuses the id from now on.
		*/
		bool remove(c_batch_item item) noexcept;

		/*
		* @param bounds - as for push_clip_rect_f, from the origin of the batch. Moves with it.
		* @brief For the items added until pop_clip. Nested clips intersect, and at each draw the renderer's clip is added.
		*/
		void push_clip(s_rectf bounds);
		void pop_clip() noexcept; // an extra call does nothing

		/*
		* @brief Removes all items and clips and keeps the memory. Every id from before becomes invalid.
		*/
		void clear() noexcept;
		void reserve(size_t items);

		size_t size() const noexcept { return m_items.size(); }
		bool empty() const noexcept { return m_items.empty(); }

		/*
		* @return How many visible items had nothing to draw with in the last draw_batch: an unloaded image, a font that is not
		* available, or values that the draw calls ignore as well. Empty texts and what lies outside of the clip do not count.
		*/
		uint32_t missing_items() const noexcept { return m_built.m_missing; }

	private:
		friend class c_renderer;

		struct s_text {
			s_text(std::string_view text, const s_text_desc& desc);

			std::string m_text;
			std::wstring m_family;
			s_text_desc m_desc; // its m_family is null in here, a copy of the batch would leave it dangling
		};

		// c_renderer::shape_type of its instances, a glyph is text_quad
		struct s_item {
			std::variant<s_fill_desc, s_outline_desc, s_rounded_quad_desc, s_line_desc, s_triangle_desc, s_image_desc, s_text, s_nine_slice_desc> m_desc;
			uint32_t m_type;
			uint32_t m_list = 0; // m_list of the batch that added it
			uint32_t m_index = 0; // original number within that list, even after a removal
			font_handle m_font{}; // of a text that was laid out
		};

		// changed: listed in m_changed. a text stays so until its font is available
		enum class item_state : uint8_t { changed, ready, missing };

		// what a draw reads of each item, apart from the descriptors because it walks through all of them
		struct s_range {
			s_rectf m_area{}; // target pixels that it can touch
			uint32_t m_first = 0;
			uint32_t m_count = 0;
			uint32_t m_room = 0; // a longer text moves to the end, a shorter one stays
			uint32_t m_clip = 0; // index + 1, 0 for none
			texture_handle m_texture = 0;
			item_state m_state = item_state::changed;
			bool m_visible = true;
		};

		struct s_clip {
			s_rectf m_bounds;
			uint32_t m_parent; // like s_range::m_clip, always an earlier one
			size_t m_users = 0; // items and immediate child clips
		};

		// for one renderer and scale at a time
		struct s_built {
			uint64_t m_owner = 0; // of its resource table, which no other renderer ever has. 0: nothing is built
			uint64_t m_removals = 0; // of that table when textures were looked up last
			float m_scale = 0.f;
			uint32_t m_missing = 0;
			size_t m_live = 0; // instances that items draw. the others are room to spare
			std::vector<s_shape_instance> m_instances; // target pixels without the offset
			std::vector<s_rect> m_clips; // the same, already intersected with their parents
		};

		c_batch_item add(s_item&& item);
		bool set(c_batch_item item, s_item&& value);
		uint32_t find(c_batch_item item) const noexcept;
		void trim_clip(uint32_t clip) noexcept;
		void mark_changed(uint32_t index);
		void swap(c_draw_batch& other) noexcept;

		uint32_t m_list; // in the ids of the items added from now on. new for every batch, copy and clear
		uint32_t m_next = 0;
		uint32_t m_open_clip = 0;
		std::vector<s_item> m_items;
		std::vector<s_range> m_ranges; // one per item
		std::vector<s_clip> m_clips;
		std::vector<uint32_t> m_changed; // indices to build at the next draw, each once
		s_built m_built;
	};
}
