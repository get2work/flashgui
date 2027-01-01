#pragma once
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>

#include "drawing.h"
#include "handles.h"
#include "ui_style.h"

// the optional ui. flashgui.h does not include this header, and a program that never uses it links none of its code.
// serialize every call with the renderer it draws through. every text and list is read during its call only, temporaries are fine
namespace fgui {
	class c_renderer;
	struct s_input_event;
	struct s_ui_state;

	/*
	* @brief Names a control inside its scope, never by its visible text. Text and numbers never collide.
	*/
	class c_ui_key {
	public:
		constexpr c_ui_key(std::string_view name) noexcept : m_name(name) {}
		constexpr c_ui_key(const char* name) noexcept : m_name(name ? name : "") {}
		c_ui_key(std::nullptr_t) = delete;
		c_ui_key(const std::string& name) noexcept : m_name(name) {}

		template <typename t, std::enable_if_t<(std::is_integral_v<t> || std::is_enum_v<t>) && !std::is_same_v<t, bool>, int> = 0>
		constexpr c_ui_key(t number) noexcept : m_number(static_cast<uint64_t>(number)), m_is_number(true) {}

		// only good while the program runs, another version of the library can calculate it differently
		constexpr uint64_t hash(uint64_t scope) const noexcept {
			uint64_t h = (scope ^ (m_is_number ? 0x9e3779b97f4a7c15ull : 0xcbf29ce484222325ull)) * 0x100000001b3ull;
			if (m_is_number) {
				for (int i = 0; i < 8; ++i)
					h = (h ^ ((m_number >> (i * 8)) & 0xff)) * 0x100000001b3ull;
			} else {
				for (const char c : m_name)
					h = (h ^ static_cast<uint8_t>(c)) * 0x100000001b3ull;
			}
			return h ? h : 1; // 0 means nobody
		}

		constexpr std::string_view name() const noexcept { return m_name; } // empty for a number
		constexpr uint64_t number() const noexcept { return m_number; }
		constexpr bool is_number() const noexcept { return m_is_number; }

	private:
		std::string_view m_name{};
		uint64_t m_number = 0;
		bool m_is_number = false;
	};

	/*
	* @brief Borrows any contiguous list of texts for one call: an array, std::vector<std::string>, { "a", "b" }.
	* Only as an argument: in c_ui_items items{ "a", "b" }; the texts are gone at the semicolon.
	*/
	class c_ui_items {
	public:
		constexpr c_ui_items(std::initializer_list<std::string_view> items) noexcept
			: m_data(items.begin()), m_count(items.size()), m_get(&get<std::string_view>) {}

		template <typename t, typename t_item = std::remove_cv_t<std::remove_pointer_t<decltype(std::data(std::declval<const t&>()))>>,
			std::enable_if_t<std::is_convertible_v<const t_item&, std::string_view>, int> = 0>
		constexpr c_ui_items(const t& items) noexcept : m_data(std::data(items)), m_count(std::size(items)), m_get(&get<t_item>) {}

		constexpr size_t size() const noexcept { return m_count; }
		std::string_view operator[](size_t index) const { return m_get(m_data, index); }

	private:
		template <typename t_item>
		static std::string_view get(const void* data, size_t index) { return static_cast<const t_item*>(data)[index]; }

		const void* m_data = nullptr;
		size_t m_count = 0;
		std::string_view (*m_get)(const void*, size_t) = nullptr;
	};

	enum class ui_role : uint8_t {
		none, button, checkbox, toggle, radio_group, slider, range_slider, stepper, combo, list, text_field, color, keybind,
		tab_list, nav_list, tree_item, menu_item, group, window, popup, scroll_area, table,
		viewport // slider keys, left or right drag, vertical wheel before scrolling
	};

	/*
	* @brief What happened to a control in this frame. No conversion to bool: changed and activated are different questions.
	*/
	struct s_ui_result {
		bool m_changed = false;   // the value is another one than before the call, also while a drag goes on
		bool m_committed = false; // the edit ended and its value stands. once per edit, save here. a call reports one, what follows it waits a frame
		bool m_cancelled = false; // the edit ended and the value is the one from before it. m_changed tells whether that moved it
		bool m_activated = false; // a click, Space or Enter. two within one frame are reported as one. of a text field: it was Enter
		bool m_context = false;   // the right button went down and up on it, or the menu key: open a popup with m_at_pointer
		bool m_hovered = false;
		bool m_focused = false;
	};

	/*
	* @brief One control, placed by the layout and routed. For controls of your own. Compute what decides about sizes also when
	* it is not visible.
	*/
	struct s_ui_item {
		uint64_t m_id = 0;        // 0: a duplicate key or no room, drawn but never reacts
		s_rectf m_bounds{};
		bool m_visible = true;    // false: scrolled out, call the behavior and skip the drawing
		bool m_enabled = true;
		bool m_hovered = false;
		bool m_active = false;    // holds the pointer
		bool m_focused = false;
		bool m_show_focus = false; // the focus came from the keyboard, draw ui_part::focus
		float m_hover = 0.f, m_press = 0.f; // 0 to 1, moved by s_ui_motion, for s_ui_paint
	};

	/*
	* @brief How much of a row one cell gets. All tracks are known before the first child, so one pass is enough.
	* @param max - upper limit in logical units for content and flex. Negative or nonfinite: no limit. The minimum wins.
	*/
	struct s_ui_track {
		enum class kind : uint8_t { fixed, content, flex };

		kind m_kind = kind::flex;
		float m_size = 1.f; // fixed: units. flex: weight
		float m_min = 0.f;
		float m_max = -1.f;

		static constexpr s_ui_track fixed(float size) noexcept { return { kind::fixed, size, size }; }
		// what the child asked for in the last frame, at least min in the first. at most four per row
		static constexpr s_ui_track content(float min = 24.f) noexcept { return { kind::content, 0.f, min }; }
		static constexpr s_ui_track content(float min, float max) noexcept { return { kind::content, 0.f, min, max }; }
		static constexpr s_ui_track flex(float weight = 1.f, float min = 0.f) noexcept { return { kind::flex, weight, min }; }
		static constexpr s_ui_track flex(float weight, float min, float max) noexcept { return { kind::flex, weight, min, max }; }
	};

	/*
	* @brief Ends what it opened when it leaves the C++ scope, also after an exception. Never draws, never throws. False: skip the
	* content. Give it a name: if (auto settings = ui.window(..)). End scopes in reverse order, which block scopes do by themselves, and
	* before end_frame. One that comes too late or twice does nothing.
	*/
	class [[nodiscard]] c_ui_scope {
	public:
		c_ui_scope() noexcept = default;
		~c_ui_scope() { close(); }
		c_ui_scope(c_ui_scope&& other) noexcept;
		c_ui_scope& operator=(c_ui_scope&&) = delete;
		c_ui_scope(const c_ui_scope&) = delete;
		c_ui_scope& operator=(const c_ui_scope&) = delete;

		explicit operator bool() const& noexcept { return m_state != nullptr; }
		explicit operator bool() const&& = delete; // it would be closed again before the content
		void close() noexcept;

	private:
		friend struct s_ui_state;
		c_ui_scope(s_ui_state& state, uint32_t depth, uint32_t serial) noexcept : m_state(&state), m_depth(depth), m_serial(serial) {}

		s_ui_state* m_state = nullptr;
		uint32_t m_depth = 0;
		uint32_t m_serial = 0; // one that was closed already must not close another in its place
	};

	enum class ui_check : uint8_t { off, on, mixed };
	enum class ui_align : uint8_t { start, center, end };
	enum class ui_level : uint8_t { info, success, warning, error };
	enum class ui_cursor : uint8_t { arrow, hand, text, resize };

	struct s_ui_label_desc {
		ui_color m_color = ui_color::text_primary;
		ui_align m_align = ui_align::start;
		bool m_small = false;
		bool m_semibold = false;
		bool m_wrap = false; // otherwise one line, cut with ".." and the full text as tooltip
	};

	enum class ui_plot_kind : uint8_t { line, bars };

	struct s_ui_plot_range {
		float m_min = 0.f, m_max = 1.f;
	};

	struct s_ui_plot_desc {
		ui_plot_kind m_kind = ui_plot_kind::line;
		float m_height = 80.f; // logical units, at least a row
		std::optional<s_ui_plot_range> m_range{}; // empty: finite sample limits, including zero for bars
	};

	struct s_ui_plot_result {
		bool m_has_data = false; // visible plot with finite samples and a valid range
		s_ui_plot_range m_range{}; // when m_has_data. equal ends: constant, drawn at the centre
		bool m_hovered = false; // over a finite sample, by x, also when clipped by the range
		size_t m_index = 0; // when m_hovered, in the original array
		float m_value = 0.f;
	};

	struct s_ui_window_desc {
		s_rectf* m_placement = nullptr; // your variable, read at begin and written while the user moves or resizes. null: kept here
		bool* m_open = nullptr;         // adds a close button. false: nothing is drawn and the scope is false
		s_pointf m_min_size{ 240.f, 160.f };
		bool m_title_bar = true;
		bool m_movable = true;          // by the title bar
		bool m_resizable = true;        // by the lower right corner
		bool m_fill_target = false;     // as large as the render target, without rim and round corners. never moves and stays below all other windows
	};

	struct s_ui_group_desc {
		int m_column = 0;           // inside columns(), counted from 0. fewer columns: the rest continues in the last one
		bool m_collapsible = true;
		bool m_open = true;         // only until the user changed it
	};

	struct s_ui_button_desc {
		bool m_primary = false;
	};

	/*
	* @brief Range of a slider or stepper. A value off the grid is shown on it, but only written when the user moves it. An int
	* value moves by at least 1 and shows no decimals. Float limits and steps can lose precision beyond 2^24.
	*/
	struct s_ui_range {
		float m_min = 0.f;
		float m_max = 1.f;
		float m_step = 0.f;         // 0: free. arrow keys then move a hundredth of the range
		const char* m_unit = "";    // ascii or utf-8, drawn after the value
		int m_decimals = -1;        // -1: what m_step needs, 2 without a step. at most 6

		constexpr s_ui_range() noexcept = default;
		constexpr s_ui_range(float min, float max, float step = 0.f, const char* unit = "", int decimals = -1) noexcept
			: m_min(min), m_max(max), m_step(step), m_unit(unit), m_decimals(decimals) {}

		// { 0, count }. as floats that would be a narrowing conversion
		template <typename t, typename t_step = t, std::enable_if_t<std::is_integral_v<t> && std::is_arithmetic_v<t_step>, int> = 0>
		constexpr s_ui_range(t min, t max, t_step step = {}, const char* unit = "", int decimals = -1) noexcept
			: m_min(static_cast<float>(min)), m_max(static_cast<float>(max)), m_step(static_cast<float>(step)), m_unit(unit), m_decimals(decimals) {}
	};

	/*
	* @brief Limits of an integer range slider. Minimum below maximum, positive steps from the minimum.
	* Use distinct variables in ascending order. Space switches ends.
	*/
	struct s_ui_int_range {
		int m_min = 0;
		int m_max = 1;
		int m_step = 1;
		const char* m_unit = "";
	};

	struct s_ui_text_field_desc {
		std::string_view m_hint{};
		std::string_view m_error{};   // not empty: error border and this text below the field
		uint32_t m_max_bytes = 256;   // at most 4096. a longer value is shown but cannot be edited
		bool m_live = false;          // writes the value with every key, for a search field. escape still restores it
		bool m_password = false;      // mask the value, no copy or cut. not secure storage
	};

	/*
	* @brief A key with modifiers, recorded and shown. Whether it is down is for the application to ask.
	*/
	struct s_ui_shortcut {
		uint8_t m_key = 0;       // virtual key, also VK_MBUTTON and VK_XBUTTON1/2. 0: none
		uint8_t m_modifiers = 0; // input_modifier bits

		friend constexpr bool operator==(const s_ui_shortcut& a, const s_ui_shortcut& b) noexcept {
			return a.m_key == b.m_key && a.m_modifiers == b.m_modifiers;
		}
		friend constexpr bool operator!=(const s_ui_shortcut& a, const s_ui_shortcut& b) noexcept { return !(a == b); }
	};

	struct s_ui_shortcut_text {
		char m_text[64]{};
		uint8_t m_size = 0;
		operator std::string_view() const noexcept { return { m_text, m_size }; }
	};

	s_ui_shortcut_text shortcut_text(s_ui_shortcut shortcut) noexcept; // "Ctrl + K", "None"

	struct s_ui_keybind_desc {
		// false refuses the shortcut: the box says so for a moment and goes on recording. null accepts all
		bool (*m_accept)(s_ui_shortcut shortcut, void* user) = nullptr;
		void* m_user = nullptr;
		bool m_clearable = true; // Backspace or Delete alone removes it
	};

	struct s_ui_nav_item {
		std::string_view m_label{};
		image_handle m_icon{}; // white, tinted
	};

	/*
	* @brief Borrowed for table(). Nonzero, unique keys survive changes of order. find returns the current index or -1
	* for missing or ambiguous keys. A cell need only live until the next callback. Do not change the model during the call.
	*/
	struct s_ui_table_source {
		int m_count = 0;
		void* m_user = nullptr;
		uint64_t (*m_key)(void* user, int row) = nullptr;
		int (*m_find)(void* user, uint64_t key) = nullptr;
		std::string_view (*m_cell)(void* user, int row, int column) = nullptr;
		/*
		* @param edge - 0 through m_count inclusive. Not called on an empty source.
		* @return Cumulative logical height before edge, from zero to total. Each row spans at least one target pixel
		* and at most 65536 logical units. At most 4096 rows may intersect the clipped viewport.
		* @brief Optional random access for variable rows. Null uses the snapped item height. Supply an updated index
		* each call. Only sampled offsets are checked. Errors report bad_table and suppress body actions.
		*/
		double (*m_row_offset)(void* user, int edge) = nullptr;
	};

	struct s_ui_table_column {
		std::string_view m_label{};
		float m_width = 0.f; // logical units. zero shares the remaining width with the other zeros
		ui_align m_align = ui_align::start;
		bool m_sortable = false;
	};

	struct s_ui_table_sort {
		int m_column = -1; // -1: no sort
		bool m_descending = false;
	};

	struct s_ui_table_desc {
		const s_ui_table_column* m_columns = nullptr;
		int m_count = 0; // columns, 1..8. keep their order stable for this table key
		int m_visible_rows = 6; // viewport height in snapped m_item units, 1..64
		s_ui_table_sort m_sort{};
		std::string_view m_empty = "No rows";
	};

	struct s_ui_table_result : s_ui_result {
		s_ui_table_sort m_request{}; // a header was activated. the caller decides whether to sort
	};

	struct s_ui_tree_desc {
		int m_depth = 0;
		bool* m_open = nullptr;     // null: a leaf, no triangle
		ui_check* m_check = nullptr;
		std::string_view m_note{};  // "2/3"
	};

	struct s_ui_popup_desc { // where it opens is decided once, by the first popup() after open_popup
		float m_width = 0.f;        // 0: what the content asked for
		bool m_at_pointer = false;  // for a right click. otherwise, and after the menu key, below the control, above it if there is no room
		bool m_modal = false;       // centered, dims the rest, an outside press does not close it
	};

	struct s_ui_menu_item_desc {
		std::string_view m_shortcut{}; // only drawn
		bool m_checked = false;
	};

	/*
	* @brief What the ui wants from the host, valid from end_frame to the next begin_frame.
	*/
	struct s_ui_output {
		bool m_wants_mouse = false;    // the pointer is over the ui or held by it, or a popup is open
		bool m_wants_keyboard = false; // a control has the focus, or a popup is open
		bool m_wants_text = false;     // a text field is being edited
		ui_cursor m_cursor = ui_cursor::arrow;
		float m_redraw_after = -1.f;   // seconds until the ui looks different without input. 0: at once, negative: never
		uint64_t m_lost_id = 0;        // a drag or edit that ended because its control was not called. its value stays as last written
	};

	enum class ui_problem : uint8_t {
		none,
		duplicate_id,    // the second control is drawn but does not react, a second window or popup is left out
		row_too_wide,    // m_needed against m_available
		entries_full,    // s_ui_config::m_max_entries controls in one frame, 32 windows, 8 popups or 64 open scopes
		frame_misuse,    // two begin_frame in one renderer frame, a control outside a frame or window, a scope open at end_frame,
		                 // or a renderer with another input than last time
		popup_not_drawn, // open_popup without a popup() of that key in the same scope
		bad_range,       // minimum not below maximum, or not finite. an int takes the whole numbers in it, up to its own limits also from an
		                 // infinite one, and needs two of them
		bad_table        // invalid dimensions, missing callbacks or a row key that does not round trip
	};

	struct s_ui_problem {
		ui_problem m_problem = ui_problem::none;
		uint64_t m_id = 0;
		char m_key[40]{}; // cut
		float m_needed = 0.f, m_available = 0.f;
	};

	struct s_ui_stats {
		uint32_t m_items = 0;
		uint32_t m_entries = 0;      // kept from frame to frame
		uint32_t m_texts = 0;        // cached measurements
		uint32_t m_measured = 0;     // measurements made in this frame. 0 when nothing changed
		uint32_t m_transitions = 0;
		uint32_t m_problem_count = 0; // of this frame, the first eight are kept
	};

	struct s_ui_config {
		uint32_t m_max_entries = 4096; // 16..1048576, others are moved to the nearer end

		// null uses the windows clipboard. get appends utf-8 and returns false if there is no text
		bool (*m_get_clipboard)(std::string& text, void* user) = nullptr;
		bool (*m_set_clipboard)(std::string_view text, void* user) = nullptr;
		void* m_clipboard_user = nullptr;

		/*
		* @brief Match a prefix in a focused list_box or open combo. False: cycle by one initial. True: up to 32 UTF-8
		* scalars, less than 750 ms between matched text events. A repeated initial cycles. Space is not a letter.
		* Ignores case for ASCII and Latin-1 capitals only. No normalization. A combo only highlights until confirmation.
		*/
		bool m_typeahead = false;
	};

	/*
	* @brief One user interface: focus, open popups, scroll offsets, windows and style. Use one per window. Several do not share
	* anything. It owns no gpu object and keeps neither the renderer nor the input between frames, so it survives a shutdown.
	*/
	class c_ui_context {
	public:
		explicit c_ui_context(const s_ui_config& config = {});
		~c_ui_context();
		c_ui_context(const c_ui_context&) = delete;
		c_ui_context& operator=(const c_ui_context&) = delete;

		// frame ---------------------------------------------------------------------------------------------------

		/*
		* @param renderer - with an open frame, borrowed until end_frame together with its input.
		* @param elapsed_seconds - since the last call, for transitions, tooltips and notifications.
		* Must advance while output().m_redraw_after is 0: with 0 every time a fade never ends and the host never sleeps.
		* @brief Routes this frame's events to the controls of the last one. Call it in every renderer frame, also in one that is
		* skipped: otherwise a release is lost. A frame that was never ended, or missed ones, cancel what was going on.
		* A window has its own context: two renderers in turn cancel each other's edits.
		*/
		void begin_frame(c_renderer& renderer, float elapsed_seconds);

		/*
		* @brief Draws tooltip and notifications, puts windows and popups in order and drops what was not called. What the
		* application draws after it lies on top. Throws std::bad_alloc if the drawing order could not be recorded, the ui stays usable.
		*/
		void end_frame();

		const s_ui_output& output() const noexcept;

		/*
		* @param index - in c_input::events() of the frame.
		* @return true if the ui took the event, so the host should ignore it. Valid from begin_frame on.
		*/
		bool event_used(size_t index) const noexcept;

		/*
		* @param item - from item or item_at in this frame.
		* @param index - in c_input::events(), as for event_used.
		* @return true only for events routed to this enabled item, including a captured release outside it. Call before end_frame.
		* A viewport owns vertical wheel events over it. For delayed keys use next_viewport_event instead.
		*/
		bool event_owned(const s_ui_item& item, size_t index) const noexcept;

		/*
		* @param item - enabled item in this frame, before end_frame.
		* @param cursor - start at zero per item and frame. Advances over delayed input first.
		* @param out - owned mouse down, move or up in client pixels, or cancel (shared loss or this item's Escape).
		* A viewport captures the first left or right press until its release or cancellation, with no right-click menu.
		* @return false when no more events match.
		*/
		bool next_pointer_event(const s_ui_item& item, size_t& cursor, s_input_event& out) const noexcept;

		/*
		* @param item - enabled viewport in this frame, before end_frame.
		* @param cursor - start at zero per viewport and frame.
		* @param out - pointer events as above, navigation key down/up and vertical wheel, in order. Wheel never waits.
		* @return false when no more events match. Use instead of combining next_pointer_event with current input indices.
		*/
		bool next_viewport_event(const s_ui_item& item, size_t& cursor, s_input_event& out) const noexcept;

		const s_ui_stats& stats() const noexcept;
		s_ui_problem problem(size_t index) const noexcept; // below both m_problem_count and 8

		// style ---------------------------------------------------------------------------------------------------

		/*
		* @brief Applies at the next begin_frame. Changes neither focus nor values. The family name is copied. Colors that a theme
		* leaves out, and a scroll bar or room for notifications that cannot be, are replaced; style() has what counts.
		* List, navigation and radio pitches outside 1/16..65536 logical units use their defaults, also in overrides.
		* Popup row counts are limited to 1..2^24. Nonfinite values in a style use the defaults for these metrics.
		* Keep painters and their user data alive until the replacement takes effect.
		*/
		void set_style(const s_ui_style& style);
		const s_ui_style& style() const noexcept; // the last set_style, without overrides
		const s_ui_style& current_style() const noexcept; // active at the last begin_frame, with all open overrides
		const s_color& color(ui_color role) const noexcept;
		const s_ui_metrics& metrics() const noexcept;

		/*
		* @brief Copies theme, metrics, motion and painters for this scope. The family stays that of the frame: use set_style to
		* change it. Painters and their user data are borrowed until close. Tooltips and notices draw at end_frame without overrides.
		*/
		c_ui_scope override_style(const s_ui_style& style);

		/*
		* @param painter - replaces all painters, including per-part bindings. Null uses the built-in look for every part.
		* @param user - borrowed until the scope closes.
		*/
		c_ui_scope override_painter(ui_painter painter, void* user = nullptr);
		c_ui_scope override_color(ui_color role, const s_color& color);
		// refuses nonfinite values without opening a scope
		c_ui_scope override_metric(float s_ui_metrics::* metric, float value);

		/*
		* @param when - false opens a scope without an effect.
		* @param reason - copied, for the tooltip of everything inside. An empty one keeps that of the scope around it.
		*/
		c_ui_scope disabled(bool when = true, std::string_view reason = {});
		c_ui_scope disabled(const char* reason, std::string_view = {}) = delete; // a text would only count as true

		// containers ----------------------------------------------------------------------------------------------

		c_ui_scope push_id(c_ui_key key);
		c_ui_scope window(c_ui_key key, std::string_view title, const s_ui_window_desc& desc = {});

		/*
		* @param count - 1..4. Fewer if a column would get narrower than s_ui_metrics::m_column_min.
		*/
		c_ui_scope columns(int count);
		c_ui_scope group(c_ui_key key, std::string_view title, const s_ui_group_desc& desc = {});

		/*
		* @param tracks - 1..8. One child per cell, further children start the next line with the same tracks.
		*/
		c_ui_scope row(c_ui_key key, std::initializer_list<s_ui_track> tracks);

		/*
		* @param tracks - of the children between the label and the check box at the right end, 1..6.
		* @param result - optional, of the check box. Only the label and the box react, never the children's cells.
		*/
		c_ui_scope check_row(c_ui_key key, std::string_view label, bool& value, std::initializer_list<s_ui_track> tracks, s_ui_result* result = nullptr);

		/*
		* @param height - 0 takes the rest of the window, at least two rows.
		*/
		c_ui_scope scroll_area(c_ui_key key, float height = 0.f);

		// controls ------------------------------------------------------------------------------------------------
		// a label left of the control if there is room, else above it. an empty label leaves the whole cell to the control

		void label(std::string_view text, const s_ui_label_desc& desc = {});
		void section(std::string_view text); // small text and a thin line
		void space(float height); // on top of the gap that is there anyway. a cell of its own in a row. not above 0: no height
		void progress(float fraction, std::string_view label = {});
		void badge(std::string_view text, ui_color color = ui_color::status_info);

		/*
		* @param samples - count equally spaced values, borrowed only for this call. Null or count zero: empty.
		* @param desc - explicit limits must be finite and increasing, else bad_range and no data.
		* @brief Read-only. Nonfinite values break the line. Dense columns keep both extremes. No Tab stop or capture.
		*/
		s_ui_plot_result plot(c_ui_key key, const float* samples, size_t count, const s_ui_plot_desc& desc = {});

		s_ui_result button(c_ui_key key, std::string_view label, const s_ui_button_desc& desc = {});
		s_ui_result checkbox(c_ui_key key, std::string_view label, bool& value);
		s_ui_result checkbox(c_ui_key key, std::string_view label, ui_check& value); // mixed becomes on

		/*
		* @brief Like checkbox, with the check before the label. The whole row toggles the value.
		*/
		s_ui_result leading_checkbox(c_ui_key key, std::string_view label, bool& value);
		s_ui_result toggle(c_ui_key key, std::string_view label, bool& value);

		// an index outside the items shows no selection and stays as it is until the user picks one
		s_ui_result radio(c_ui_key key, int& index, const c_ui_items& items);
		s_ui_result combo(c_ui_key key, std::string_view label, int& index, const c_ui_items& items);
		// a right click chooses the entry as well, so that a menu for m_context is about index
		s_ui_result list_box(c_ui_key key, int& index, const c_ui_items& items, int visible_rows = 6);
		/*
		* @param selected - the row key, zero or absent for no selection. Written only by a user choice.
		* @param source - externally indexed rows, with logarithmic offset probes when heights vary.
		* @brief Keyed rows with a pinned header. Sorting is a request, not a change to the source or selection.
		*/
		s_ui_table_result table(c_ui_key key, uint64_t& selected, const s_ui_table_source& source, const s_ui_table_desc& desc);
		s_ui_result tabs(c_ui_key key, int& index, const c_ui_items& items);
		s_ui_result nav_list(c_ui_key key, int& index, const s_ui_nav_item* items, size_t count);

		s_ui_result slider(c_ui_key key, std::string_view label, float& value, const s_ui_range& range = {});
		s_ui_result slider(c_ui_key key, std::string_view label, int& value, const s_ui_range& range);
		s_ui_result range_slider(c_ui_key key, std::string_view label, float& low, float& high, const s_ui_range& range = {});
		s_ui_result range_slider(c_ui_key key, std::string_view label, int& low, int& high, const s_ui_int_range& range);
		s_ui_result stepper(c_ui_key key, std::string_view label, float& value, const s_ui_range& range);
		s_ui_result stepper(c_ui_key key, std::string_view label, int& value, const s_ui_range& range);

		/*
		* @brief Edits a copy. Enter, Tab or a press elsewhere commits it, Escape drops it. See the limits in the ui guide: one line,
		* moves by code points, no ime window, U+0020 to U+00FF drawn.
		*/
		s_ui_result text_field(c_ui_key key, std::string_view label, std::string& value, const s_ui_text_field_desc& desc = {});
		s_ui_result color_field(c_ui_key key, std::string_view label, s_color& value, bool alpha = true);
		s_ui_result keybind(c_ui_key key, std::string_view label, s_ui_shortcut& value, const s_ui_keybind_desc& desc = {});

		/*
		* @return true once per press, with exactly these modifiers. The press counts as used then, so asking again gives false.
		* A modifier alone counts when it is let go of, if no other key or button was held or pressed meanwhile: never with Ctrl + C or
		* during a drag. It does not count as used. False for a key or button that the ui has: something is typed or recorded, what has the
		* focus is typed into next, a dialog is open, the pointer is over the ui.
		* @brief Ask after keybind, between begin_frame and end_frame. Only frames with begin_frame see a press, so a hidden ui needs
		* them too. AltGr is Ctrl + Alt, also where it writes a letter.
		*/
		bool shortcut_pressed(s_ui_shortcut shortcut);

		/*
		* @return m_activated: the row was opened or closed, or a leaf without a check box was clicked. m_changed: *desc.m_check.
		*/
		s_ui_result tree_row(c_ui_key key, std::string_view label, const s_ui_tree_desc& desc = {});

		// over everything else ------------------------------------------------------------------------------------

		/*
		* @brief Needs the same scope as popup(), which must then be called in every frame. Closes every open popup that does not
		* enclose the call. To ask back from a menu, open the question outside of the menu:
		*   if (auto menu = ui.popup("menu")) ask = ui.menu_item("delete", "Delete").m_activated;
		*   if (ask) ui.open_popup("confirm");
		*   if (auto confirm = ui.popup("confirm", modal)) ..
		*/
		void open_popup(c_ui_key key);
		c_ui_scope popup(c_ui_key key, const s_ui_popup_desc& desc = {});
		void close_popup(); // the innermost one that is being drawn
		s_ui_result menu_item(c_ui_key key, std::string_view label, const s_ui_menu_item_desc& desc = {}); // closes its popup

		void tooltip(std::string_view text); // for the control or label before it, on hover and keyboard focus. 512 bytes are kept
		// also outside a frame. a heading without anything to see is the level in english, a text without anything to see is only shown
		// with a heading of its own. 512 bytes of the text are kept, 128 of the heading
		void notify(ui_level level, std::string_view text, float seconds = 3.5f, std::string_view heading = {});
		bool dismiss_notice() noexcept; // remove the most recent, false if none
		void clear_notices() noexcept;

		// controls of your own ------------------------------------------------------------------------------------

		/*
		* @param size - 0 takes the width of the cell, or the height of a row.
		* @brief Takes the next cell, registers it for the pointer, Tab and the keys of its role.
		*/
		s_ui_item item(c_ui_key key, ui_role role, s_pointf size = {});

		/*
		* @param bounds - logical edges from the content origin, including in a scrolled area. In a row, relative to
		* the current cell (the first before any child). Empty or nonfinite: no item.
		* @brief Routes like item without taking a cell or adding to measured content. Reserve any space separately.
		* @return Use m_bounds for drawing: it includes the origin and scroll offset.
		*/
		s_ui_item item_at(c_ui_key key, ui_role role, const s_rectf& bounds);

		s_ui_result button_behavior(const s_ui_item& item);

		/*
		* @param track - its left edge is the minimum, its right edge the maximum.
		*/
		s_ui_result slider_behavior(const s_ui_item& item, const s_rectf& track, float& value, const s_ui_range& range);

		/*
		* @brief One line in the middle of bounds by the height of its capitals, cut with ".." if it does not fit.
		*/
		void draw_text(const s_rectf& bounds, std::string_view text, const s_ui_label_desc& desc = {});
		s_pointf measure(std::string_view text, const s_ui_label_desc& desc = {}); // cached
		void paint(const s_ui_paint& paint);         // through the style's painter
		void paint_default(const s_ui_paint& paint);
		c_renderer& renderer() const noexcept;       // only between begin_frame and end_frame

	private:
		friend struct s_ui_access;
		std::unique_ptr<s_ui_state> m_state;
	};
}
