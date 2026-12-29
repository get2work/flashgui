#pragma once
#include "ui_state.h"

// what controls with a number or a text have in common. for ui_slider.cpp, ui_values.cpp, ui_text*.cpp and ui_notice.cpp
namespace fgui {
	constexpr float ui_label_part = 0.4f; // of a row
	constexpr float ui_width_slack = 1.f / 64.f; // the same width at another place differs in its last bits

	// a label, and its control beside it or, in a narrow row, below it
	struct s_ui_labelled {
		s_rectf m_label{};   // empty without one
		s_rectf m_control{};
		s_rectf m_whole{};
	};
	s_ui_labelled place_labelled(s_ui_state& state, std::string_view label, float least); // least width of the control

	// ui_text.cpp -------------------------------------------------------------------------------------------------

	// of a unit, see ui_edit.h. the same alone as inside of a line as long as there is no kerning. negative: no font
	float unit_width(s_ui_state& state, std::string_view unit, const s_ui_font& font);
	// from x on, however far it reaches. capitals in the middle of bounds
	void draw_line(s_ui_state& state, float x, const s_rectf& bounds, std::string_view line, const s_ui_font& font, ui_color role);
	// as much of the line as has room, never a part of a character
	std::string_view fitting(s_ui_state& state, std::string_view line, const s_ui_font& font, float room);

	// a text in lines of one width. each line is cached by where it begins, so a quiet frame goes through the text once for its key
	class c_ui_wrapped {
	public:
		c_ui_wrapped(s_ui_state& state, std::string_view text, const s_ui_font& font, float room);

		uint32_t count(); // of lines, ask before the first next
		bool next();      // false: that was the last one, or there is no font
		bool done() const noexcept { return m_done; } // m_line is the last one

		std::string_view m_line{}; // a part of the text, without its line break and the blanks before that
		float m_width = 0.f;

	private:
		bool measure(s_ui_text_entry& entry) const;

		s_ui_state& m_state;
		std::string_view m_text;
		s_ui_font m_font;
		float m_room;
		uint64_t m_key;
		size_t m_next = 0;
		bool m_done = false;
	};

	// ui_text_field.cpp -------------------------------------------------------------------------------------------

	bool read_clipboard(const s_ui_config& config, std::string& text);
	bool write_clipboard(const s_ui_config& config, std::string_view text);

	struct s_ui_edit_rules {
		size_t m_limit = ui_edit_limit;
		uint8_t m_number_boxes = 0; // numbers are centred and selected as a whole when opened
		bool m_password = false;
		bool m_history = false;
	};

	/*
	* @brief The edit of one control during its call. For each event: ended, then opened, then typed. The router opens and closes,
	* so several edits can begin and end in one frame.
	*/
	class c_ui_editor {
	public:
		c_ui_editor(s_ui_state& state, const s_ui_item& item, const s_rectf& view, const s_ui_font& font, const s_ui_edit_rules& rules);

		s_ui_edit* edit() const noexcept { return m_edit; } // null: nothing is being edited
		void look_at(const s_rectf& view) noexcept { m_view = view; }
		bool broken() const noexcept { return m_edit && (m_state.m_interrupted || !m_item.m_enabled); } // ask first, then close it

		ui_ending ended(const s_ui_event& event) const noexcept;
		bool opened(const s_ui_event& event) const noexcept;
		bool opened_before() const noexcept; // without an event. ask after the last one
		void open(std::string_view value, const s_ui_event* event);
		void refuse() noexcept; // instead of open
		bool typed(const s_ui_event& event); // the text is another one now
		// ask between ended and opened. told: this call reports an edit already. true: this would begin another one, it comes again
		bool comes_later(const s_ui_event& event, bool told);
		void close() noexcept;
		void finish(); // after all events

		void draw();

	private:
		bool key(const s_input_event& event);
		float aimed_x(const s_ui_event& event) const noexcept;
		void press(const s_ui_event& event);
		void drag_to(size_t at) noexcept;
		void follow();
		bool place_units();
		float line_left() const noexcept;
		size_t boundary_at(float x); // nearest to it
		size_t unit_under(float x);

		s_ui_state& m_state;
		const s_ui_item& m_item;
		s_rectf m_view;
		s_ui_font m_font;
		s_ui_edit_rules m_rules;
		s_ui_edit* m_edit = nullptr;
		const s_ui_event* m_opened_by = nullptr; // in this call
	};

	// ui_values.cpp ----------------------------------------------------------------------------------------------

	inline bool reported(const s_ui_result& result) noexcept { return result.m_committed || result.m_cancelled; }

	// the same grid for both controls, without sending integer limits through float
	struct s_ui_number_range {
		double m_min, m_max, m_step;
		const char* m_unit;
		int m_decimals;
		bool m_exact; // integer bounds and step: no tolerance at the last grid point

		s_ui_number_range(const s_ui_range& range) noexcept
			: m_min(range.m_min), m_max(range.m_max), m_step(range.m_step), m_unit(range.m_unit), m_decimals(range.m_decimals), m_exact(false) {}
		s_ui_number_range(const s_ui_int_range& range) noexcept
			: m_min(range.m_min), m_max(range.m_max), m_step(range.m_step), m_unit(range.m_unit), m_decimals(0), m_exact(true) {}
	};

	bool valid_range(const s_ui_number_range& range) noexcept;
	double on_grid(double value, const s_ui_number_range& range) noexcept; // that starts at the minimum
	s_ui_range whole_range(const s_ui_range& range) noexcept; // for an int. the whole numbers inside, maybe none
	int to_int(double value) noexcept;

	class c_ui_number_text {
	public:
		c_ui_number_text(double value, const s_ui_number_range& range, bool with_unit = true) noexcept;
		std::string_view view() const noexcept { return { m_text, m_size }; }

	private:
		static constexpr size_t digits = 64; // the largest float has 39, and six decimals
		char m_text[digits + 32]{};
		size_t m_size = 0;
	};

	// limits as wide as they get, with the padding of a box
	float value_box_width(s_ui_state& state, const s_ui_number_range& range, const s_ui_font& font);

	// the numbers of one control: one, or the two ends of a range that never cross
	struct s_ui_numbers {
		double m_values[2]{}; // floats as the double that is equal to them, or ints
		uint8_t m_count = 1;
		bool m_whole = false; // ints, no float in between

		double rounded(double value) const noexcept { return m_whole ? value : static_cast<double>(static_cast<float>(value)); }
		double limited(uint8_t index, double value) const noexcept; // by the other end
		bool differs(uint8_t index, double other) const noexcept { return m_values[index] != other && !(m_values[index] != m_values[index] && other != other); }
	};

	// ui_slider.cpp ----------------------------------------------------------------------------------------------

	// where a press changes a number: on a track, or on the two signs of a stepper
	struct s_ui_number_places {
		s_rectf m_track{};
		s_rectf m_minus{}, m_plus{}; // empty for a track
	};

	/*
	* @brief Changes numbers by pointer and keys during the call of their control.
	*/
	class c_ui_number_drag {
	public:
		c_ui_number_drag(s_ui_state& state, const s_ui_item& item, const s_ui_number_range& range, const s_ui_number_places& places, s_ui_numbers& numbers, s_ui_result& result);
		void take(const s_ui_event& event);
		void finish();
		bool active() const noexcept { return m_drag.m_id != 0; } // the pointer holds something
		bool changing() const noexcept { return m_drag.m_id || m_step.m_id; }
		void let_go();  // commits what goes on, before another edit of the control begins
		void abandon(); // cancels it, and the control has neither pointer nor keyboard any more. for a range that is none
		void escape(const s_ui_event& event); // what the router does for one that has not got the whole keyboard
		uint8_t used() const noexcept; // the blade that a key moves
		void use(uint8_t blade) noexcept;
		s_pointf aimed(const s_ui_event& event) const noexcept; // where a press or release was on the control when it was drawn

	private:
		ui_role role() const noexcept;
		uint8_t blade_of(const s_ui_change& change) const noexcept;
		uint8_t sign_at(s_pointf position) const noexcept;
		uint8_t older_key(const s_ui_event& event) const noexcept;
		bool press(const s_ui_event& event); // false: that ended something, so it has to come again
		void follow(float x);
		void key(uint8_t key);
		void end_step();
		bool accepts(const s_input_event& event) const noexcept;
		void silence(uint8_t key, const s_ui_event& event) noexcept;
		void commit(s_ui_change& change);
		void cancel(s_ui_change& change);

		s_ui_state& m_state;
		const s_ui_item& m_item;
		s_ui_number_range m_range;
		const s_ui_number_places& m_places;
		s_ui_numbers& m_numbers;
		s_ui_result& m_result;
		s_ui_change m_drag{}, m_step{};
	};

	// ui_values.cpp again

	/*
	* @brief Typing into the one or two boxes of a control. They are places of the control like its track, with its id, so all of it is
	* one Tab stop. For Enter and digits on the focused control its record needs keys_text. Only a press inside a box starts typing.
	*/
	class c_ui_number_typing {
	public:
		static constexpr uint8_t no_box = 2;

		c_ui_number_typing(s_ui_state& state, const s_ui_item& item, const s_ui_number_range& range, const s_rectf& low, const s_rectf& high, uint8_t count);

		void add_boxes(); // right after add_item, for a track or a stepper with signs
		void begin(s_ui_result& result); // before the first event
		void take(const s_ui_event& event, s_ui_numbers& numbers, c_ui_number_drag& drag, s_ui_result& result); // for the drag as well
		void finish(s_ui_numbers& numbers, s_ui_result& result);
		void abandon(c_ui_number_drag& drag, s_ui_result& result); // instead of all three, for a range that is none

		uint8_t box() const noexcept { return m_editor.edit() ? m_editor.edit()->m_box : no_box; } // that is typed in
		uint8_t box_at(s_pointf position) const noexcept;
		uint8_t pointed(const c_ui_number_drag& drag) const noexcept; // the box that the pointer is on or began in
		void describe(s_ui_paint& face) const noexcept; // while its box is typed in
		void draw(uint8_t box, double value, ui_color ink); // the text

	private:
		void open(uint8_t box, double value, const s_ui_event& event);
		void end(ui_ending ending, s_ui_numbers& numbers, s_ui_result& result);
		s_rectf view(uint8_t box) const noexcept;

		s_ui_state& m_state;
		const s_ui_item& m_item;
		s_ui_number_range m_range;
		s_rectf m_boxes[2];
		uint8_t m_count;
		c_ui_editor m_editor;
	};

	void allow_typing(s_ui_state& state, const s_ui_item& item); // right after add_item

	// slider and range slider. in ui_slider.cpp
	s_ui_result number_row(s_ui_state& state, const c_ui_key& key, std::string_view label, s_ui_numbers& numbers, const s_ui_number_range& range);
}
