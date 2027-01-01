#pragma once
#include "include/flashgui/input.h"
#include "include/flashgui/renderer.h"
#include "include/flashgui/ui.h"
#include "ui_capture_state.h"
#include "ui_edit.h"
#include "ui_layout_state.h"
#include "ui_notice_state.h"
#include "ui_paint.h"
#include "ui_popup_state.h"

#include <bitset>
#include <cfloat>
#include <chrono>
#include <exception>
#include <vector>

// what the ui's source files share. nothing outside of ui*.cpp includes it, apart from tests
namespace fgui {
	// next to the ids of controls, as the owner of an event or key
	constexpr uint64_t ui_nobody = 0;       // the host may have it
	constexpr uint64_t ui_used = ~0ull;     // the ui took it, but no control gets it

	// layers of the renderer. 0 is the application. windows that do not fill the target take 2 and up from back to front: those
	// that appear in a frame lie above the 32 that the frame started with
	constexpr uint16_t filled_window_order = 1;
	constexpr uint16_t first_window_order = 2;
	constexpr uint16_t first_popup_order = 100;
	constexpr uint16_t tooltip_order = 200;
	constexpr uint16_t notice_order = 201;

	constexpr uint32_t ui_window_limit = 32;
	constexpr uint32_t ui_scope_limit = 64;
	constexpr uint32_t ui_track_limit = 16;
	constexpr uint32_t ui_problem_limit = 8;
	constexpr size_t ui_tip_limit = 512;     // bytes of a tooltip
	constexpr size_t ui_reason_limit = 1024; // of all open disabled scopes together
	constexpr size_t ui_family_limit = 64;

	// a control and a scope with the same key are two things: button("options") and popup("options")
	constexpr uint64_t scope_hash(const c_ui_key& key, uint64_t outer) noexcept { return key.hash(outer ^ 0x5bd1e9955bd1e995ull); }

	// an item that was not called is dropped first when room is needed, a row after two frames, the others last
	enum class ui_entry : uint8_t { item, row, group, scroll, table };

	enum ui_entry_flag : uint8_t {
		entry_open = 1,
		entry_by_user = 2, // entry_open is the user's choice, not the caller's
		entry_measured = 4,
		entry_narrow = 8 // the content of a scroll area made room for the bar
	};

	struct s_ui_entry {
		uint64_t m_id = 0; // 0: free
		uint32_t m_frame = 0; // last call
		ui_entry m_kind = ui_entry::item;
		uint8_t m_flags = 0;
		uint16_t m_spare = 0; // scroll: 1/64 units at the end of the content where nothing is, see overflows
		// group: body height. row: widths of content tracks. scroll: offset, content height, view height, asked width
		float m_values[4]{}; // choice item: pressed index plus one, then the two choice metrics
	};
	static_assert(sizeof(s_ui_entry) == 32);

	enum ui_key_group : uint16_t {
		keys_activate = 1, // space and enter
		keys_horizontal = 2,
		keys_vertical = 4,
		keys_page = 8,     // page up and down, home, end
		keys_text = 16,    // only for what edits text: a press or Tab on it opens s_ui_state::m_exclusive
		keys_letters = 32  // text events without that, for a list that jumps
	};
	uint16_t keys_of(ui_role role) noexcept;

	enum ui_record_flag : uint8_t {
		record_enabled = 1,
		record_tab_stop = 2, // also what a press can focus
		record_press = 4,    // takes the buttons. without it a press on the record belongs to nobody
		record_chrome = 8,   // of a container, wins over its content wherever it lies. Tab into the container starts behind it
		record_arrows = 16,  // neighbours with this flag and the same parent are one group for the arrow keys
		record_drag = 32,    // a track or a sign takes the focus but does not open the value box
		record_password = 64,
		record_table = 128 // scroll area with the exact offset in s_ui_table_view
	};

	// one or more per control, window and scroll area, in call order. only one of an id is a tab stop. events go to those of
	// the last finished frame, because that is what the user saw
	struct s_ui_record {
		uint64_t m_id = 0;
		uint64_t m_parent = 0;  // enclosing scroll area, window or popup
		uint64_t m_surface = 0; // the window or popup it lies in. filled windows share an order, so that does not tell
		s_rectf m_bounds{};
		s_rectf m_hit{};       // bounds inside the clips, empty if scrolled out
		float m_scrolled = 0.f; // scroll area: the offset it was drawn with, an event can have changed that of its entry
		uint16_t m_order = 0;  // layer
		uint16_t m_keys = 0;
		ui_role m_role = ui_role::none;
		uint8_t m_flags = 0;
	};

	// the others also end what a held key does
	constexpr bool ends_buttons_only(input_cancel reason) noexcept {
		return reason == input_cancel::capture_loss || reason == input_cancel::lost_release;
	}

	enum class ui_ending : uint8_t { none, commit, cancel };

	// one event of this frame and what became of it. controls go through all of them in order: those with their id as the
	// owner are theirs, m_ended and m_opened can be on somebody else's, and a cancel concerns everybody
	struct s_ui_event {
		s_input_event m_input{};
		uint64_t m_owner = ui_nobody;
		uint64_t m_ended = 0;  // this event ended the exclusive keyboard of that control
		uint64_t m_opened = 0; // and then opened it for this one, a field. Tab selects everything
		s_pointf m_position{}; // logical
		ui_ending m_ending = ui_ending::none;
		bool m_inside = false; // mouse_up: over its owner
		bool m_alone = false;  // key_up: of a modifier, and nothing else was pressed since its press
		bool m_password = false; // the destination when routed, even when the event waits
		bool m_drag_end = false; // last press or move before its popup closed

		// a press or release that waits still means what it was aimed at, wherever that is by then
		s_rectf m_from{};      // its owner as it was drawn, see hold_back
		s_pointf m_aim{};      // and the place on it
		int m_row = -1;        // of a list and its like, with the hash of its text. -1: none. see read_choice
		uint64_t m_row_name = 0; // for a table: the actual row key of a click
	};

	struct s_ui_typeahead {
		uint64_t m_id = 0, m_row_name = 0;
		uint32_t m_frame = 0;
		int m_at = -1, m_count = 0;
		std::chrono::steady_clock::time_point m_time{};
		char32_t m_letters[32]{};
		size_t m_size = 0;
	};

	// one change of a value, from the press or the first key to its end. see s_ui_state::take
	struct s_ui_change {
		uint64_t m_id = 0;
		double m_start = 0.; // comes back on cancel, also an int that no float can hold
		double m_share = 0.; // where the pointer puts the blade on its track, not rounded to steps. beyond the ends below 0 or above 1
		float m_grab = 0.f;  // pointer minus middle of the blade
		float m_down = 0.f;  // where the pointer went down
		float m_left = 0.f, m_right = 0.f; // of the track that m_grab is for
		bool m_moved = false; // a blade that was only touched keeps its value
		bool m_closed = false; // a later loss of focus cannot cancel a drag whose popup has closed
		uint8_t m_key = 0;
		ui_role m_role = ui_role::none;
		bool m_whole = false;
	};

	// gets every key and text event. for records with keys_text the router opens it by a press, Tab, Enter or text, and ends it
	// by Enter, Tab, Escape or a press elsewhere: the control cannot do that, later events of the same frame go elsewhere.
	// so another field can be open, and be called first, before the one whose edit ended. an ended edit belongs to its field
	// until that is called in the same frame, and has to be kept apart from the new one. after the frame it is lost.
	// a shortcut capture is set by its control and ends by Escape, a cancel, a press elsewhere, or by its control. losing only
	// the mouse is a cancel if one of its buttons is down
	struct s_ui_exclusive {
		uint64_t m_id = 0;
		bool m_capture = false; // takes Tab, Enter and the buttons 1 to 4 as well
		uint8_t m_buttons = 0;  // of those, that are down. set by the router
	};

	// something that is moved by its corner, see dragged
	struct s_ui_grab {
		uint64_t m_id = 0;
		s_pointf m_offset{};
	};

	// what the pointer or the keyboard focus is on. the text is a copy, nobody keeps a string_view beyond its call
	struct s_ui_tip {
		uint64_t m_id = 0; // 0: none in this frame
		bool m_pointed = false; // the pointer is on it, that counts more than the focus
		s_rectf m_bounds{};
		size_t m_size = 0;
		char m_text[ui_tip_limit]{}; // the reason of a disabled scope first, on its own line
	};

	struct s_ui_window {
		uint64_t m_id = 0;
		uint32_t m_frame = 0;
		uint16_t m_order = 0;
		bool m_filled = false; // as large as the target, never in front of the others
		bool m_placed = false;
		s_rectf m_bounds{};   // as dragged, not rounded
	};

	struct s_ui_layout {
		float m_left = 0.f, m_right = 0.f;
		float m_start = 0.f, m_cursor = 0.f;
		float m_gap = 0.f;       // before the next row
		float m_limit = 0.f;     // where the visible part would end without scrolling
		float m_padding = 0.f;   // of the scroll area, below its content
		float m_edge = 0.f;      // up to here nothing lies beside m_right, that is where the bar of an area goes
		float m_space_top = 0.f, m_space_end = 0.f; // of the last space()
		float m_asked = -1.f;    // widest natural width of what was placed, see ask_width. negative: nobody wants to know
		s_ui_layout_cells m_cells{};
		s_rectf m_clip{};
		s_rectf m_thumb{};       // of the scroll area, painted at its end. as wide as the lane that it moves in. empty: none
		uint64_t m_parent = 0;   // for records, like the next two
		uint64_t m_surface = 0;
		uint16_t m_order = 0;    // 0: outside of every window

		// the control before, for tooltip() and open_popup(). set by add_item with a key, so pieces of a control take the one with
		// an id. id 0 with bounds: a label, or a control that does not react. empty bounds: none, as at the start of a window or
		// popup. after their end it is the one from before them again
		uint64_t m_named = 0;
		s_rectf m_named_bounds{};
	};

	enum class ui_scope : uint8_t { id, disabled, color, metric, style, group, row, columns, scroll }; // window and popup: scroll, with a layer

	// how things were before the scope, and what its end has to write down
	struct s_ui_open_scope {
		ui_scope m_kind = ui_scope::id;
		bool m_has_clip = false;
		bool m_has_layer = false;
		ui_color m_role{};
		uint32_t m_serial = 0; // a c_ui_scope closes only the one it was made for
		uint64_t m_id = 0;     // its entry
		uint64_t m_outer_id = 0;
		s_ui_layout m_outer{};
		float s_ui_metrics::* m_metric = nullptr;
		float m_metric_value = 0.f;
		s_color m_color{};
		size_t m_reason = 0, m_reason_size = 0;
	};

	struct s_ui_track_slot {
		uint64_t m_id = 0;
		uint32_t m_frame = 0;
		bool m_hovered = false, m_pressed = false; // where it goes
		s_ui_transition m_transition{};
	};

	// extent, or the three font metrics. a cut text keeps how many bytes fit
	struct s_ui_text_entry {
		uint64_t m_key = 0;
		uint32_t m_frame = 0;
		uint32_t m_bytes = 0;
		float m_values[3]{};
	};

	struct s_ui_font {
		float m_size = 0.f;
		uint16_t m_weight = 400;
	};

	// the hits in the last picture. a float scroll offset would lose row boundaries at the far end
	constexpr int ui_table_rows = 64;
	struct s_ui_table_hit {
		uint64_t m_key = 0;
		float m_top = 0.f, m_bottom = 0.f;
	};

	struct s_ui_table_view {
		uint64_t m_area = 0, m_anchor = 0;
		double m_offset = 0., m_limit = 0., m_wheel = 0.;
		float m_pitch = 0.f, m_top = 0.f;
		int m_first = 0; // first row after snapping, before an enclosing clip
		double m_anchor_top = 0., m_anchor_height = 0.; // unsnapped, for variable heights
		double m_inset = 0.; // hidden part of that row
		size_t m_begin = 0, m_end = 0; // variable rows in the frame's hits
		bool m_enabled = false;
		uint64_t m_keys[ui_table_rows + 1]{}; // including a partial row

		uint64_t key_at(float y, const std::vector<s_ui_table_hit>& hits) const noexcept {
			if (m_anchor_height) {
				size_t first = m_begin, end = m_end;
				while (first < end) {
					const size_t mid = first + (end - first) / 2;
					if (y < hits[mid].m_bottom)
						end = mid;
					else
						first = mid + 1;
				}
				return first < m_end && y >= hits[first].m_top ? hits[first].m_key : 0;
			}
			for (int i = 0; i <= ui_table_rows; ++i)
				if (y < m_top + static_cast<float>(i + 1) * m_pitch)
					return y >= m_top ? m_keys[i] : 0;
			return 0;
		}
	};

	struct s_ui_state {
		s_ui_state(c_ui_context& ui, const s_ui_config& config);

		// ui.cpp --------------------------------------------------------------------------------------------------

		void begin_frame(c_renderer& renderer, float elapsed_seconds);
		void end_frame();
		void report(ui_problem problem, uint64_t id, const c_ui_key& key, float needed = 0.f, float available = 0.f);
		bool ready(const c_ui_key& key); // inside of a window, reported otherwise

		// the reference is valid until the next touch. null: the id was called before in this frame, or nothing is free
		s_ui_entry* touch(uint64_t id, ui_entry kind, const c_ui_key& key);
		s_ui_entry* find(uint64_t id) noexcept;
		bool called(uint64_t id) noexcept; // in this frame

		// null if all are open. what is in it is what was before. take hand_out() at once: what throws afterwards then closes it
		s_ui_open_scope* open(ui_scope kind);
		c_ui_scope hand_out() noexcept { return c_ui_scope(*this, m_depth - 1, m_scopes[m_depth - 1].m_serial); } // the one opened last
		c_ui_scope refuse(ui_problem problem, const c_ui_key& key);
		void close_to(uint32_t depth) noexcept;
		void close_top() noexcept;

		// id 0 gives an item that never reacts. hit is what takes the pointer, still without the clip. keys and flags come from the
		// role, a control may change them in m_records.back() if the item has an id
		s_ui_item add_item(uint64_t id, ui_role role, const s_rectf& bounds, const s_rectf& hit, bool password = false);
		s_ui_item add_item(const c_ui_key& key, ui_role role, const s_rectf& bounds, const s_rectf& hit, bool password = false);
		void add_record(const s_ui_record& record); // fills in parent, surface, order and hit
		bool visible(const s_rectf& bounds) const noexcept;
		std::optional<s_pointf> choice_metrics(ui_role role) const noexcept;

		// a click, space or enter, counted
		uint32_t activations(const s_ui_item& item) const noexcept;
		s_ui_result look_at(const s_ui_item& item) const noexcept; // hover, focus and context, the same for every control

		// for a text that is cut, or explains. kept if the pointer is on it or on the control, or the control has the ring. id 0: a
		// text without a control
		void name_tooltip(uint64_t id, const s_rectf& bounds, std::string_view text);
		s_ui_transition transition(const s_ui_item& item); // by elapsed time, towards what the item shows. add_item puts it there
		void redraw_after(float seconds) noexcept;

		void paint(const s_ui_paint& paint);
		void paint_focus(const s_ui_item& item, const s_rectf& bounds);

		// ui_route.cpp --------------------------------------------------------------------------------------------

		void route();
		void interrupt() noexcept; // everything that is held ends without activating or committing
		void end_exclusive(s_ui_event& event, ui_ending ending) noexcept;
		void forget_keys() noexcept;
		void watch_modifiers(s_ui_event& event) noexcept; // ui_keybind.cpp
		bool scroll_by_key(uint64_t area, uint8_t key) noexcept; // page up and down, home, end. false: it has nothing to scroll
		void order_windows() noexcept; // fixes the layers of this frame
		s_ui_window* active_window() noexcept; // of those on the screen, for Tab. null: none
		void settle_owners(); // end of the frame: whatever was not called loses pointer, keyboard and focus. then what the host gets
		void discard_input(uint64_t id) noexcept; // the key now names an incompatible control
		void release(uint64_t id) noexcept; // the same for one control, that is disabled
		void set_focus(uint64_t id, bool by_keyboard) noexcept;
		void move_focus(bool back); // Tab
		void reveal(const std::vector<s_ui_record>& records, const s_ui_record& target);
		const s_ui_record* top_record(const std::vector<s_ui_record>& records, s_pointf position) const noexcept;

		// how a control works on m_drag or m_step: it takes its own at the start of the call and stores it in m_next_drag or
		// m_next_step if it goes on. in one frame another control can end its change and this one begin, in either order. what
		// nobody took is lost at the end of the frame
		s_ui_change take(s_ui_change& change, uint64_t id) noexcept;
		uint8_t held_key(uint64_t id) const noexcept; // an arrow, page, home or end key that belongs to it, or 0
		void silence_keys(uint64_t id) noexcept;      // those that belong to it

		// where something that is dragged by origin belongs, false if nobody holds it
		bool dragged(uint64_t id, s_pointf origin, s_pointf& out) noexcept;

		// ui_basic.cpp --------------------------------------------------------------------------------------------

		// the check box of a row, that has got its item already: takes the clicks and keys, paints box and ring, and the band if more
		// than the box reacts. texts are drawn by the caller
		s_ui_result check_at(const s_ui_item& item, const s_rectf& box, ui_check& value);

		// ui_layout.cpp -------------------------------------------------------------------------------------------

		s_rectf place(float height);       // the next row or cell. every control calls it once, and first
		s_rectf place_below(float height); // one more line in the same cell, for what does not fit beside a label
		// the same for the control of the label that place gave a row. of that only line is left, and the control is closer to its
		// label than to what is above and below them
		s_rectf place_under(s_rectf& label, float line, float height);
		float label_line() const noexcept; // for a text alone
		float row_height() const noexcept; // fits a control with its focus ring
		s_rectf centred(const s_rectf& row, float height) const noexcept;
		float snap(float units) const noexcept; // to target pixels, for what moves as a whole

		// every control says how wide it would like to be, also a culled one, if somebody wants to know: a content track or a
		// popup without a width sets m_layout.m_asked to 0. measure only then, and after place, which begins a new cell
		bool asks_width() const noexcept { return m_layout.m_asked >= 0.f; }
		void ask_width(float width) noexcept;

		// from close_top, with m_layout back to the outer one. incomplete: an exception, sizes say nothing
		void end_cells(const s_ui_open_scope& scope, const s_ui_layout& inner, bool complete) noexcept; // row and columns

		// ui_text.cpp --------------------------------------------------------------------------------------------

		void check_fonts() noexcept;
		s_ui_font font(const s_ui_label_desc& desc) const noexcept;
		s_pointf measure(std::string_view text, const s_ui_font& font);
		// one line. if it had to be cut, the whole text is offered as the tooltip of the control
		void draw_text(uint64_t id, const s_rectf& bounds, std::string_view text, const s_ui_font& font, ui_color role, ui_align align);

		// ui_window.cpp -------------------------------------------------------------------------------------------

		// changes the layout to what is inside. right is the end of the content, the bar lies between it and the edge of the view.
		// false: a duplicate or no room, it does not scroll and end_scroll gets id 0
		bool begin_scroll(uint64_t id, const c_ui_key& key, const s_rectf& view, float padding, float right, s_ui_table_view* table = nullptr);
		bool overflows(const s_ui_entry& area, float height) const noexcept; // is there more than free space to scroll to
		// what the bar needs beyond that, never more than about half of the content. it gives way by that much while there is a bar
		float missing_lane(float room, double width = DBL_MAX) const noexcept;
		void end_scroll(uint64_t id, const s_ui_layout& inner) noexcept;
		void end_group(const s_ui_open_scope& scope, const s_ui_layout& inner, bool complete) noexcept;

		// ui_notice.cpp -------------------------------------------------------------------------------------------

		void draw_notices(); // in end_frame, outside of every window. m_tip is final

		c_ui_context& m_ui;
		c_renderer* m_renderer = nullptr; // both only between begin_frame and end_frame
		c_input* m_input = nullptr;
		bool m_in_frame = false;
		int m_exceptions = 0;       // that were on their way at begin_frame
		uint32_t m_frame = 0;
		uint32_t m_last_frame = 0;  // the last one that was finished
		float m_elapsed = 0.f;
		float m_scale = 1.f;
		s_pointf m_target{};

		s_ui_style m_style{};       // with the overrides that are open
		s_ui_style m_base_style{};  // as set, m_style gets it at the next begin_frame
		std::vector<s_ui_style> m_saved_styles; // only open style and painter overrides
		bool m_has_new_style = false;
		bool m_rescaled = false;    // another scale, font or metrics than in the last frame. what is held is grabbed anew where it is now
		wchar_t m_family[ui_family_limit]{}, m_base_family[ui_family_limit]{};

		s_ui_config m_config{};
		std::vector<s_ui_entry> m_entries; // open addressing, twice as large as m_max_entries and never full
		uint32_t m_max_entries = 0;
		uint32_t m_entry_count = 0;
		uint32_t m_full_frame = 0;  // making room was in vain
		std::vector<s_ui_text_entry> m_texts; // open addressing, at most half full
		uint32_t m_text_count = 0;
		bool m_texts_swept = false;
		uint64_t m_text_owner = 0, m_font_removals = 0;

		std::vector<s_ui_record> m_records; // of this frame
		std::vector<s_ui_record> m_last;    // of the last finished one
		std::vector<s_ui_table_view> m_tables, m_last_tables; // one per table, swapped with the records
		std::vector<s_ui_table_hit> m_table_hits, m_last_table_hits;
		uint64_t m_table_press[2]{}; // row keys at left and right press
		s_ui_table_view* last_table(uint64_t area) noexcept {
			for (auto& table : m_last_tables)
				if (table.m_area == area)
					return &table;
			return nullptr;
		}
		std::vector<s_ui_event> m_events;
		size_t m_first_event = 0;  // the ones before are not from this frame's input
		bool m_has_password_input = false;
		bool m_has_owned = false;  // some event has a control as its owner, ended or opened something, or was a cancel
		std::vector<s_ui_event> m_delayed; // for the next frame, see c_router::pass and postpone. bounded by begin_frame

		// events
		const void* m_input_seen = nullptr; // only compared
		uint64_t m_input_frame = 0;
		uint64_t m_next_order = 0;
		bool m_interrupted = false; // this frame started with interrupt

		// pointer
		s_pointf m_pointer{}; // one sample per frame, for hover, drag and drawing
		vec2i m_pointer_client{}; // the same in pixels
		s_pointf m_last_pointer{}; // of the frame before, in the units of this one
		bool m_has_pointer = false;
		uint64_t m_hover = 0;
		uint64_t m_hover_surface = 0;
		uint64_t m_press = 0;        // drag owner, normally the left button
		uint64_t m_right_press = 0;
		uint8_t m_viewport_button = 0; // while m_press: bit of a viewport drag, zero for other controls
		uint8_t m_ui_buttons = 0;    // that went down over the ui
		uint8_t m_host_buttons = 0;  // that are held but not ours
		s_ui_grab m_grab{}, m_next_grab{};     // the second is for the next frame
		s_ui_change m_drag{}, m_next_drag{};   // by the pointer
		s_ui_change m_step{}, m_next_step{};   // by a held key

		// keyboard
		uint64_t m_focus = 0;
		bool m_focus_ring = false;
		bool m_active = true;        // Tab without a focus is ours. a press outside of the ui gives it to the host
		bool m_touched = false;      // the last press was on the ui. until then page keys without a focus are the host's
		s_ui_typeahead m_typeahead{};
		s_ui_exclusive m_exclusive{};
		uint64_t m_key_owners[256]{}; // from the down to the up
		std::bitset<256> m_silent_keys; // whose control lost them. the repeats do nothing, a list with the focus does not walk
		uint8_t m_held_key = 0;       // the newest that can change a value, for Escape. 0: none

		s_ui_window m_windows[ui_window_limit]{}; // the last one on the screen is active. in this order from back to front, but filled ones
		uint32_t m_window_count = 0;
		uint16_t m_top_order = 0;

		s_ui_open_scope m_scopes[ui_scope_limit]{};
		uint32_t m_depth = 0;
		uint32_t m_serial = 0;
		uint64_t m_scope_id = 0;
		uint32_t m_disabled = 0;
		char m_reasons[ui_reason_limit]{}; // of the open disabled scopes, one after the other
		size_t m_reason = 0, m_reason_size = 0; // the one that counts
		s_ui_tip m_tip{};
		s_ui_layout m_layout{};
		std::exception_ptr m_thrown{}; // at the end of a scope, which is a destructor
		void throw_late(); // the next call and end_frame do

		s_ui_track_slot m_tracks[ui_track_limit]{};

		// one per slice, each in a header of its own
		s_ui_popup_state m_popups{};
		s_ui_edit_state m_edit{};
		s_ui_capture_state m_capture{};
		s_ui_notice_state m_notices{};

		s_ui_problem m_problems[ui_problem_limit]{};
		s_ui_stats m_stats{};
		s_ui_output m_output{};
#ifdef _DEBUG
		uint64_t m_reported[32]{}; // each problem goes to the debug output once
		uint32_t m_reported_count = 0;
#endif
	};

	// ids of parts that no caller names, like the title bar of a window
	enum class ui_piece : uint8_t {
		title = 1, close, body, thumb,
		corner,                    // resizes a window
		value, value_high,         // boxes of a slider or stepper that can be typed in
		minus, plus,
		blade, blade_high,
		popup,                     // of a combo or color field
		swatch,
		lane                       // beside the thumb of a scrollbar
	};
	constexpr uint64_t piece_id(uint64_t owner, ui_piece piece) noexcept { return c_ui_key(piece).hash(~owner); }

	// for tests, like s_backend_access
	struct s_ui_access {
		static s_ui_state& state(c_ui_context& ui) noexcept { return *ui.m_state; }
	};
}
