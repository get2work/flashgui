#include "pch.h"
#include "ui_values.h"
#include <cmath>
#include <cstring>

using namespace fgui;

namespace {
	constexpr float picker_side = 276.f;   // of the popup, with an alpha bar
	constexpr float least_square = 96.f;
	constexpr float marker_size = 14.f;
	constexpr float bar_marker_reach = 2.f; // past both sides of the bar
	constexpr float key_step = 0.01f;       // ten of them for a page
	constexpr size_t hex_limit = 16;        // bytes that can be typed, a pasted one can have blanks around it
	constexpr size_t channel_count = 4;

	// keys in the popup, in the order of Tab
	enum class picker_part : uint8_t { square, hue, alpha, old, hex, channel, none = 255 };
	constexpr picker_part areas[] = { picker_part::square, picker_part::hue, picker_part::alpha };

	uint64_t part_id(uint64_t popup, picker_part part, size_t index = 0) {
		return c_ui_key(static_cast<size_t>(part) + index).hash(popup);
	}

	float limited(float v) { return v > 0.f ? (std::min)(v, 1.f) : 0.f; } // nan too
	uint8_t to_byte(float channel) { return static_cast<uint8_t>(limited(channel) * 255.f + 0.5f); }

	// what is shown as this byte already stays as it is
	void set_byte(float& channel, uint8_t byte) {
		if (to_byte(channel) != byte)
			channel = static_cast<float>(byte) / 255.f;
	}

	// a host that keeps bytes gives them back in its own way
	bool same_hue_bytes(const s_color& a, const s_color& b) {
		return to_byte(a.m_r) == to_byte(b.m_r) && to_byte(a.m_g) == to_byte(b.m_g) && to_byte(a.m_b) == to_byte(b.m_b);
	}

	bool same(const s_color& a, const s_color& b) { return std::memcmp(&a, &b, sizeof(s_color)) == 0; } // a nan is itself

	float& channel_of(s_color& color, size_t index) {
		float* const channels[channel_count] = { &color.m_r, &color.m_g, &color.m_b, &color.m_a };
		return *channels[index];
	}

	s_color color_of(const s_ui_hsv& hsv) {
		const auto channel = [&](float shift) {
			const float pure = limited(std::abs(std::fmod(hsv.m_hue * 6.f + shift, 6.f) - 3.f) - 1.f);
			return hsv.m_value * (1.f - hsv.m_saturation * (1.f - pure));
		};
		return { channel(0.f), channel(4.f), channel(2.f) };
	}

	// what the color does not tell is as before
	s_ui_hsv hsv_of(const s_color& color, s_ui_hsv before) {
		const float r = limited(color.m_r), g = limited(color.m_g), b = limited(color.m_b);
		const float most = (std::max)({ r, g, b }), spread = most - (std::min)({ r, g, b });
		before.m_value = most;
		if (most > 0.f)
			before.m_saturation = spread / most;
		if (spread > 0.f) {
			const float hue = (most == r ? (g - b) / spread : most == g ? 2.f + (b - r) / spread : 4.f + (r - g) / spread) / 6.f;
			before.m_hue = hue < 0.f ? hue + 1.f : hue;
		}
		return before;
	}

	class c_hex_text {
	public:
		c_hex_text(const s_color& color, bool alpha) {
			constexpr char digits[] = "0123456789ABCDEF";
			for (const float channel : { color.m_r, color.m_g, color.m_b, color.m_a }) {
				if (m_size == 7 && !alpha)
					break;
				const uint8_t byte = to_byte(channel);
				m_text[m_size++] = digits[byte >> 4];
				m_text[m_size++] = digits[byte & 15];
			}
		}
		std::string_view view() const { return { m_text, m_size }; }

	private:
		char m_text[9] = { '#' };
		size_t m_size = 1;
	};

	struct s_hex {
		uint8_t m_bytes[channel_count]{};
		size_t m_count = 0;   // 3 or 4, 0: no color
		bool m_wrong = false; // nothing that is added makes it one
	};

	s_hex parse_hex(std::string_view text) {
		const size_t first = text.find_first_not_of(' '), last = text.find_last_not_of(' ');
		text = first == text.npos ? std::string_view() : text.substr(first, last - first + 1);
		if (!text.empty() && text[0] == '#')
			text.remove_prefix(1);

		s_hex result;
		if (text.size() > 2 * channel_count) {
			result.m_wrong = true;
			return result;
		}
		for (size_t i = 0; i < text.size(); ++i) {
			const char c = text[i];
			const int digit = c >= '0' && c <= '9' ? c - '0' : c >= 'A' && c <= 'F' ? c - 'A' + 10 : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
			if (digit < 0) {
				result.m_wrong = true;
				return result;
			}
			result.m_bytes[i / 2] = static_cast<uint8_t>(result.m_bytes[i / 2] << 4 | digit);
		}
		if (text.size() == 6 || text.size() == 8)
			result.m_count = text.size() / 2;
		return result;
	}

	float hex_width(s_ui_state& state, bool alpha) {
		return std::ceil(state.measure(alpha ? "#DDDDDDDD" : "#DDDDDD", { state.m_style.m_metrics.m_text }).m_x); // the widest one, so nothing moves
	}

	// sizes of the popup and its parts
	struct s_picker_sizes {
		float m_padding = 0.f, m_gap = 0.f, m_control = 0.f;
		float m_square = 0.f, m_bar = 0.f;
		float m_width = 0.f, m_height = 0.f; // of all, with the padding

		s_picker_sizes(const s_ui_metrics& metrics, bool alpha)
			: m_padding((std::max)(metrics.m_panel_padding, metrics.m_scrollbar)), m_gap(metrics.m_control_gap), m_control(metrics.m_control) {
			const float below = 3.f * m_padding + 2.f * m_control + m_gap;
			m_square = (std::max)(picker_side - below, least_square);
			m_bar = (std::max)((below - 4.f * m_padding) * 0.5f, metrics.m_blade_height);
			m_width = m_square + m_bar + 3.f * m_padding + (alpha ? m_bar + m_padding : 0.f);
			m_height = m_square + below;
		}
	};

	class c_picker {
	public:
		c_picker(s_ui_state& state, uint64_t popup, s_ui_picker& picker, s_color& value, bool alpha, s_ui_result& result);
		void run(s_pointf origin, const s_picker_sizes& sizes, bool closing); // its popup is open
		void drop(); // its popup is gone with everything that was held

	private:
		bool holds() const { return m_dragged != picker_part::none || m_stepped != picker_part::none; }
		uint64_t id(picker_part part, size_t index = 0) const { return part_id(m_popup, part, index); }
		s_ui_item& item(picker_part part) { return m_items[static_cast<size_t>(part)]; }

		void look();
		void write(const s_color& color);
		void begin_change();
		void end_change();
		void let_go();
		void cancel();
		bool left(uint64_t control) const;
		void end_step(size_t channel, bool back);
		void postpone(s_ui_event& event);
		void forget_postponed();

		s_pointf share_of(picker_part part) const;
		void set_share(picker_part part, s_pointf share);
		s_pointf place_of(const s_rectf& area, s_pointf share) const;
		void press(picker_part part, s_pointf position);
		void follow(s_pointf position);
		void key(picker_part part, uint8_t key);
		void restore();
		picker_part part_of(uint64_t owner);
		void take(const s_ui_event& event);

		void edit_areas(bool closing);
		void edit_hex(const s_rectf& box, bool closing);
		void end_hex(c_ui_editor& editor, ui_ending ending);
		void edit_channel(size_t index, const s_rectf& cell, bool closing);
		void set_channel(size_t index, s_ui_numbers& number, double start, const s_ui_result& outcome);
		void end_typing();
		void paint_areas();
		void paint_swatch(const s_rectf& bounds, s_color color, const s_ui_item* item);

		s_ui_state& m_state;
		uint64_t m_popup;
		s_ui_picker& m_picker;
		s_color& m_value;
		bool m_alpha;
		s_ui_result& m_result;
		s_ui_item m_items[4]{}; // square, bars and old color
		picker_part m_dragged = picker_part::none, m_stepped = picker_part::none; // by the pointer, by a held key
	};

	c_picker::c_picker(s_ui_state& state, uint64_t popup, s_ui_picker& picker, s_color& value, bool alpha, s_ui_result& result)
		: m_state(state), m_popup(popup), m_picker(picker), m_value(value), m_alpha(alpha), m_result(result) {
		for (const auto part : areas) {
			if (state.take(state.m_drag, id(part)).m_id)
				m_dragged = part;
			if (state.take(state.m_step, id(part)).m_id)
				m_stepped = part;
		}
		if (!alpha) {
			// switched off under a change of it
			end_step(channel_count - 1, true);
			if (m_dragged == picker_part::alpha || m_stepped == picker_part::alpha) {
				value.m_a = picker.m_start.m_a;
				cancel();
			}
		}
		look();
	}

	void c_picker::look() {
		if (!same_hue_bytes(m_value, m_picker.m_seen))
			m_picker.m_hsv = hsv_of(m_value, m_picker.m_hsv);
		m_picker.m_seen = m_value;
	}

	// a color without alpha keeps the one that the application gave it
	void c_picker::write(const s_color& color) {
		const float alpha = m_value.m_a;
		m_value = color;
		if (!m_alpha)
			m_value.m_a = alpha;
	}

	void c_picker::begin_change() {
		if (holds())
			return;
		m_picker.m_start = m_value;
		m_picker.m_start_hsv = m_picker.m_hsv;
	}

	void c_picker::end_change() {
		if (!holds())
			m_result.m_committed |= !same(m_value, m_picker.m_start);
	}

	// the popup closes, nobody will hear of the release
	void c_picker::let_go() {
		if (!holds())
			return;
		m_dragged = m_stepped = picker_part::none;
		end_change();
	}

	void c_picker::cancel() {
		if (!holds())
			return;
		m_dragged = m_stepped = picker_part::none;
		write(m_picker.m_start);
		m_picker.m_hsv = m_picker.m_start_hsv;
		m_picker.m_seen = m_value;
		m_result.m_cancelled = true;
	}

	// the focus went elsewhere while its key is held. an Escape before that still counts
	bool c_picker::left(uint64_t control) const {
		return m_state.m_focus != control && std::none_of(m_state.m_events.begin(), m_state.m_events.end(), [control](const s_ui_event& event) {
			return event.m_owner == control && event.m_input.m_type == input_event_type::key_down && event.m_input.m_key == VK_ESCAPE;
		});
	}

	// of a channel by a held key
	void c_picker::end_step(size_t channel, bool back) {
		const auto step = m_state.take(m_state.m_step, id(picker_part::channel, channel));
		if (!step.m_id)
			return;
		const auto start = static_cast<float>(step.m_start / 255.);
		float& now = channel_of(m_value, channel);
		m_result.m_cancelled |= back;
		if (back)
			now = start;
		else
			m_result.m_committed |= now != start && now == now;
	}

	// what follows a commit or a cancel within a frame is the next change, and begins with the next frame
	void c_picker::postpone(s_ui_event& event) {
		// the router can have put something there
		auto& delayed = m_state.m_delayed;
		const auto place = std::find_if(delayed.begin(), delayed.end(), [&](const s_ui_event& other) { return other.m_input.m_order > event.m_input.m_order; });
		auto& later = *delayed.insert(place, event);
		later.m_ended = later.m_opened = 0; // that was in this frame
		m_state.redraw_after(0.f);
		event.m_owner = ui_used;
	}

	void c_picker::forget_postponed() {
		auto& delayed = m_state.m_delayed;
		delayed.erase(std::remove_if(delayed.begin(), delayed.end(), [&](const s_ui_event& event) {
			return std::any_of(std::begin(areas), std::end(areas), [&](picker_part part) { return id(part) == event.m_owner; });
		}), delayed.end());
	}

	// lost with frames that the ui did not see, or closed by the application after the last call, or by another one before this one
	void c_picker::drop() {
		const bool lost = m_state.m_interrupted;
		// closed after the last call, settle_owners has let go of the drag already
		if (std::exchange(m_picker.m_held, false) && !lost && !holds() && m_picker.m_frame == m_state.m_last_frame)
			end_change();
		if (lost)
			cancel();
		else
			let_go();
		for (size_t i = 0; i < channel_count; ++i)
			end_step(i, lost);
		if (!lost)
			end_typing();
	}

	// of boxes that are not drawn any more
	void c_picker::end_typing() {
		s_ui_item box;
		const auto done = [&](size_t part) {
			m_state.touch(box.m_id, ui_entry::item, c_ui_key(part)); // or it is reported as lost
			m_state.release(box.m_id);
		};
		box.m_id = id(picker_part::hex);
		c_ui_editor editor(m_state, box, {}, {}, {});
		if (editor.edit()) {
			end_hex(editor, ui_ending::commit);
			done(static_cast<size_t>(picker_part::hex));
		}
		for (size_t i = 0; i < (m_alpha ? 4u : 3u); ++i) {
			box.m_id = id(picker_part::channel, i);
			const s_ui_range range{ 0, 255, 1 };
			c_ui_number_typing typing(m_state, box, range, {}, {}, 1);
			if (typing.box() == c_ui_number_typing::no_box)
				continue;
			s_ui_numbers number{ { static_cast<double>(channel_of(m_value, i)) * 255. } };
			const double start = number.m_values[0];
			s_ui_result outcome;
			typing.finish(number, outcome); // without the focus it ends
			set_channel(i, number, start, outcome);
			done(static_cast<size_t>(picker_part::channel) + i);
		}
	}

	s_pointf c_picker::share_of(picker_part part) const {
		const auto& hsv = m_picker.m_hsv;
		switch (part) {
		case picker_part::square: return { hsv.m_saturation, 1.f - hsv.m_value };
		case picker_part::hue: return { 0.f, hsv.m_hue };
		default: return { 0.f, 1.f - limited(m_value.m_a) };
		}
	}

	void c_picker::set_share(picker_part part, s_pointf share) {
		const float x = limited(share.m_x), y = limited(share.m_y);
		auto& hsv = m_picker.m_hsv;
		if (part == picker_part::alpha) {
			set_byte(m_value.m_a, to_byte(1.f - y));
		} else {
			if (part == picker_part::hue) {
				hsv.m_hue = y;
			} else {
				hsv.m_saturation = x;
				hsv.m_value = 1.f - y;
			}
			auto picked = color_of(hsv);
			for (size_t i = 0; i < 3; ++i)
				set_byte(channel_of(m_value, i), to_byte(channel_of(picked, i)));
		}
		// rounded to bytes it has another hue than the one that was picked
		m_picker.m_seen = m_value;
	}

	s_pointf c_picker::place_of(const s_rectf& area, s_pointf share) const {
		return { area.m_left + share.m_x * static_cast<float>(area.width()), area.m_top + share.m_y * static_cast<float>(area.height()) };
	}

	void c_picker::press(picker_part part, s_pointf position) {
		if (std::exchange(m_dragged, picker_part::none) != picker_part::none)
			end_change();
		begin_change();
		m_dragged = part;

		auto& picker = m_picker;
		picker.m_area = item(part).m_bounds;
		picker.m_share = share_of(part);
		picker.m_down = position;
		picker.m_moved = false;
		const auto place = place_of(picker.m_area, picker.m_share);
		picker.m_grab = { position.m_x - place.m_x, position.m_y - place.m_y };

		// like a blade: a marker that was only touched stays. a press on another picture than this one says nothing
		const bool touched = part == picker_part::square ? std::hypot(picker.m_grab.m_x, picker.m_grab.m_y) <= marker_size * 0.5f
			: std::abs(picker.m_grab.m_y) <= m_state.m_style.m_metrics.m_blade_width * 0.5f;
		if (m_state.m_rescaled || touched)
			return;
		picker.m_grab = {};
		picker.m_moved = true;
		follow(position);
	}

	void c_picker::follow(s_pointf position) {
		auto& picker = m_picker;
		picker.m_moved |= position.m_x != picker.m_down.m_x || position.m_y != picker.m_down.m_y;
		const float width = static_cast<float>(picker.m_area.width()), height = static_cast<float>(picker.m_area.height());
		if (!picker.m_moved || width <= 0.f || height <= 0.f)
			return;
		picker.m_share = { (position.m_x - picker.m_grab.m_x - picker.m_area.m_left) / width, (position.m_y - picker.m_grab.m_y - picker.m_area.m_top) / height };
		set_share(m_dragged, picker.m_share);
	}

	// up and down go where the marker goes. on a bar the other two do the same, more is to the right
	void c_picker::key(picker_part part, uint8_t key) {
		if (m_dragged != picker_part::none)
			return;
		begin_change();
		m_stepped = part;

		auto share = share_of(part);
		const float right = part == picker_part::alpha ? -key_step : key_step;
		float& across = part == picker_part::square ? share.m_x : share.m_y;
		switch (key) {
		case VK_LEFT: across -= right; break;
		case VK_RIGHT: across += right; break;
		case VK_UP: share.m_y -= key_step; break;
		case VK_DOWN: share.m_y += key_step; break;
		case VK_PRIOR: share.m_y -= 10.f * key_step; break;
		case VK_NEXT: share.m_y += 10.f * key_step; break;
		case VK_HOME: across = 0.f; break;
		case VK_END: across = 1.f; break;
		default: break;
		}
		set_share(part, share);
	}

	// what a click on the old color does
	void c_picker::restore() {
		let_go();
		const auto before = m_value;
		write(m_picker.m_old);
		look();
		m_result.m_committed |= !same(m_value, before);
	}

	picker_part c_picker::part_of(uint64_t owner) {
		for (const auto part : { picker_part::square, picker_part::hue, picker_part::alpha, picker_part::old })
			if (item(part).m_id && item(part).m_id == owner)
				return part;
		return picker_part::none;
	}

	void c_picker::take(const s_ui_event& event) {
		const auto& input = event.m_input;
		if (input.m_type == input_event_type::cancel) {
			if (m_dragged != picker_part::none || !ends_buttons_only(input.m_cancel))
				cancel();
			return;
		}
		const auto part = part_of(event.m_owner);
		if (part == picker_part::none || input.m_button)
			return;
		if (part == picker_part::old) {
			if (input.m_type == input_event_type::key_down ? !input.m_repeat && (input.m_key == VK_SPACE || input.m_key == VK_RETURN) : input.m_type == input_event_type::mouse_up && event.m_inside)
				restore();
			return;
		}
		switch (input.m_type) {
		case input_event_type::mouse_down:
			press(part, event.m_position);
			break;
		case input_event_type::mouse_up:
			if (m_dragged != part)
				break;
			follow(event.m_position);
			m_dragged = picker_part::none;
			end_change();
			break;
		case input_event_type::key_down:
			if (input.m_key == VK_ESCAPE)
				cancel();
			else if (input.m_key >= VK_PRIOR && input.m_key <= VK_DOWN)
				key(part, input.m_key);
			break;
		case input_event_type::key_up:
			if (m_stepped == part && !m_state.held_key(event.m_owner)) {
				m_stepped = picker_part::none;
				end_change();
			}
			break;
		default:
			break;
		}
	}

	void c_picker::edit_areas(bool closing) {
		auto& picker = m_picker;
		if (m_dragged != picker_part::none) {
			// the area moved, not the pointer
			const auto& area = item(m_dragged).m_bounds;
			if (m_state.m_rescaled || std::memcmp(&area, &picker.m_area, sizeof(area))) {
				picker.m_area = area;
				picker.m_down = m_state.m_last_pointer;
				const auto place = place_of(area, picker.m_share);
				picker.m_grab = { picker.m_down.m_x - place.m_x, picker.m_down.m_y - place.m_y };
				picker.m_moved = false;
			}
		}
		if (m_state.m_interrupted || m_state.m_disabled)
			cancel();
		for (size_t i = 0; i < channel_count; ++i)
			if (left(id(picker_part::channel, i)))
				end_step(i, false);

		if (m_state.m_has_owned && !m_state.m_disabled) {
			const auto is_box = [&](uint64_t owner) {
				for (size_t i = static_cast<size_t>(picker_part::hex); i < static_cast<size_t>(picker_part::channel) + channel_count; ++i)
					if (part_id(m_popup, picker_part::square, i) == owner)
						return true;
				return false;
			};
			// the boxes are called after this, but what they got first counts first
			bool waits = false;
			for (auto& event : m_state.m_events) {
				waits |= event.m_ended || is_box(event.m_owner);
				if (event.m_input.m_type == input_event_type::cancel)
					forget_postponed();
				else if ((waits || reported(m_result)) && part_of(event.m_owner) != picker_part::none) {
					postpone(event);
					continue;
				}
				take(event);
			}
		}
		// without the press it was closed and opened again since then, and m_next_drag can be another one's
		const bool pressed = m_dragged != picker_part::none && m_state.m_press == id(m_dragged);
		const bool ended = m_dragged != picker_part::none && !pressed && !waits(m_state, id(m_dragged));
		if (pressed)
			follow(m_state.m_pointer);

		if (closing || ended || (m_dragged == picker_part::none && m_stepped != picker_part::none && left(id(m_stepped))))
			let_go();
		if (m_dragged != picker_part::none)
			m_state.m_next_drag.m_id = id(m_dragged);
		if (m_stepped != picker_part::none)
			m_state.m_next_step.m_id = id(m_stepped);
		picker.m_held = holds();
	}

	void c_picker::end_hex(c_ui_editor& editor, ui_ending ending) {
		const auto& edit = *editor.edit();
		const auto typed = parse_hex(edit.m_line.m_text);
		if (ending == ui_ending::cancel || (edit.m_changed && !typed.m_count)) {
			m_result.m_cancelled = true;
		} else if (edit.m_changed) {
			const auto before = m_value;
			for (size_t i = 0; i < (m_alpha ? typed.m_count : 3); ++i)
				set_byte(channel_of(m_value, i), typed.m_bytes[i]);
			look();
			m_result.m_committed |= !same(m_value, before);
		}
		editor.close();
	}

	void c_picker::edit_hex(const s_rectf& box, bool closing) {
		const auto& metrics = m_state.m_style.m_metrics;
		auto view = box;
		view.m_left += metrics.m_control_padding;
		view.m_right = (std::max)(view.m_right - metrics.m_control_padding, view.m_left);
		const s_ui_font font{ metrics.m_text };
		const auto item = m_state.add_item(c_ui_key(picker_part::hex), ui_role::text_field, box, box);

		s_ui_edit_rules rules;
		rules.m_limit = hex_limit;
		c_ui_editor editor(m_state, item, view, font, rules);
		const auto open = [&](const s_ui_event& event) {
			editor.open(c_hex_text(m_value, m_alpha).view(), &event);
			// a character more would be too much, so by a key all of it is replaced
			auto& line = editor.edit()->m_line;
			if (event.m_input.m_type != input_event_type::mouse_down)
				line.select(0, line.m_text.size());
		};

		if (editor.broken())
			end_hex(editor, ui_ending::cancel);
		if (m_state.m_has_owned)
			for (const auto& event : m_state.m_events) {
				if (const auto ending = editor.ended(event); ending != ui_ending::none)
					end_hex(editor, ending);
				if (editor.comes_later(event, reported(m_result)))
					continue;
				if (editor.opened(event))
					open(event);
				editor.typed(event);
			}
		if (editor.opened_before())
			editor.open(c_hex_text(m_value, m_alpha).view(), nullptr);
		if (closing && editor.edit()) { // by the application, the router knows nothing of it
			end_hex(editor, ui_ending::commit);
			m_state.release(item.m_id);
		}
		editor.finish();
		if (item.m_hovered || item.m_active)
			m_state.m_output.m_cursor = ui_cursor::text;

		s_ui_paint face;
		face.m_part = ui_part::field;
		face.m_bounds = box;
		face.m_hover = item.m_hover;
		face.m_press = item.m_press;
		face.m_enabled = item.m_enabled;
		face.m_editing = editor.edit() != nullptr;
		face.m_error = editor.edit() && parse_hex(editor.edit()->m_line.m_text).m_wrong;
		m_state.paint(face);
		if (editor.edit())
			editor.draw();
		else
			m_state.draw_text(item.m_id, view, c_hex_text(m_value, m_alpha).view(), font, item.m_enabled ? ui_color::text_primary : ui_color::text_disabled, ui_align::start);
		m_state.paint_focus(item, box);
	}

	// a number that is shown already changes nothing, and gives back what lay behind it
	void c_picker::set_channel(size_t index, s_ui_numbers& number, double start, const s_ui_result& outcome) {
		float& channel = channel_of(m_value, index);
		double& now = number.m_values[0];
		if (to_byte(static_cast<float>(now / 255.)) == to_byte(static_cast<float>(start / 255.)))
			now = start;
		m_result.m_cancelled |= outcome.m_cancelled;
		m_result.m_committed |= outcome.m_committed && number.differs(0, start);
		if (number.differs(0, static_cast<double>(channel) * 255.)) {
			channel = static_cast<float>(now / 255.);
			look();
		}
	}

	// typed, or stepped by the arrow keys
	void c_picker::edit_channel(size_t index, const s_rectf& cell, bool closing) {
		constexpr std::string_view names[channel_count] = { "R", "G", "B", "A" };
		const s_ui_font font{ m_state.m_style.m_metrics.m_text };
		auto box = cell, name = cell;
		box.m_left += (std::max)(m_state.measure("G", font).m_x, m_state.measure("R", font).m_x) + m_state.m_style.m_metrics.m_control_gap * 0.5f;
		name.m_right = box.m_left;

		const auto item = m_state.add_item(c_ui_key(static_cast<size_t>(picker_part::channel) + index), ui_role::stepper, box, box);
		allow_typing(m_state, item);
		// not rounded, so that Escape gives back also what lies between two bytes
		s_ui_numbers number{ { static_cast<double>(channel_of(m_value, index)) * 255. } };
		const double start = m_state.m_step.m_id && m_state.m_step.m_id == item.m_id ? m_state.m_step.m_start : number.m_values[0];
		s_ui_result outcome;
		const s_ui_range range{ 0, 255, 1 };
		const s_ui_number_places places; // no track, a press types
		c_ui_number_typing typing(m_state, item, range, box, {}, 1);
		c_ui_number_drag drag(m_state, item, range, places, number, outcome);
		typing.begin(outcome);
		if (m_state.m_has_owned)
			for (auto& event : m_state.m_events) {
				// aimed at the box of the last frame, this one can lie elsewhere
				if (item.m_id && event.m_owner == item.m_id && event.m_input.m_type == input_event_type::mouse_down && !box.contains(event.m_position))
					event.m_position = { (box.m_left + box.m_right) * 0.5f, (box.m_top + box.m_bottom) * 0.5f };
				typing.take(event, number, drag, outcome);
			}
		drag.finish();
		typing.finish(number, outcome);
		if (closing) {
			outcome.m_committed |= m_state.take(m_state.m_next_step, item.m_id).m_id != 0;
			m_state.release(item.m_id);
		}
		set_channel(index, number, start, outcome);

		const auto ink = item.m_enabled ? ui_color::text_primary : ui_color::text_disabled;
		s_ui_paint face;
		face.m_part = ui_part::field;
		face.m_bounds = box;
		face.m_hover = item.m_hover;
		face.m_press = item.m_press;
		face.m_enabled = item.m_enabled;
		if (typing.box() == 0)
			typing.describe(face);
		m_state.paint(face);
		m_state.draw_text(0, name, names[index], font, item.m_enabled ? ui_color::text_secondary : ui_color::text_disabled, ui_align::start);
		typing.draw(0, on_grid(number.m_values[0], range), ink);
		m_state.paint_focus(item, box);
	}

	void c_picker::paint_areas() {
		const auto& metrics = m_state.m_style.m_metrics;
		auto opaque = m_value;
		opaque.m_a = 1.f;
		for (const auto part : areas) {
			const auto& area = item(part);
			if (area.m_bounds.empty())
				continue;

			const bool square = part == picker_part::square;
			s_ui_paint face;
			face.m_part = square ? ui_part::picker_square : ui_part::picker_bar;
			face.m_bounds = area.m_bounds;
			face.m_value = part == picker_part::alpha ? 1.f : 0.f;
			face.m_hover = area.m_hover;
			face.m_press = area.m_press;
			face.m_enabled = area.m_enabled;
			face.m_color = square ? color_of({ m_picker.m_hsv.m_hue, 1.f, 1.f }) : opaque;
			m_state.paint(face);

			const auto place = place_of(area.m_bounds, share_of(part));
			const float high = square ? marker_size * 0.5f : metrics.m_blade_width * 0.5f;
			face.m_part = ui_part::picker_marker;
			face.m_value = square ? 0.f : 1.f;
			face.m_color = opaque;
			face.m_inner = square ? s_rectf{} : area.m_bounds;
			face.m_bounds = square ? s_rectf::from_edges(place.m_x - high, place.m_y - high, place.m_x + high, place.m_y + high)
				: s_rectf::from_edges(area.m_bounds.m_left - bar_marker_reach, place.m_y - high, area.m_bounds.m_right + bar_marker_reach, place.m_y + high);
			m_state.paint(face);
			m_state.paint_focus(area, area.m_bounds);
		}
	}

	void c_picker::paint_swatch(const s_rectf& bounds, s_color color, const s_ui_item* item) {
		if (!m_alpha)
			color.m_a = 1.f;
		s_ui_paint face;
		face.m_part = ui_part::swatch;
		face.m_bounds = bounds;
		face.m_color = color;
		face.m_enabled = !m_state.m_disabled;
		if (item) {
			face.m_hover = item->m_hover;
			face.m_press = item->m_press;
		}
		m_state.paint(face);
		if (item)
			m_state.paint_focus(*item, bounds);
	}

	void c_picker::run(s_pointf origin, const s_picker_sizes& sizes, bool closing) {
		const auto rect = [&](float x, float y, float width, float height) {
			return s_rectf::from_edges(origin.m_x + x, origin.m_y + y, origin.m_x + x + width, origin.m_y + y + height);
		};
		const float inside = sizes.m_width - 2.f * sizes.m_padding, bar = sizes.m_square + sizes.m_padding;
		const auto add = [&](picker_part part, ui_role role, const s_rectf& bounds) { item(part) = m_state.add_item(c_ui_key(part), role, bounds, bounds); };
		// sliders for the router: arrow keys, and Escape gives back what they changed
		add(picker_part::square, ui_role::slider, rect(0.f, 0.f, sizes.m_square, sizes.m_square));
		add(picker_part::hue, ui_role::slider, rect(bar, 0.f, sizes.m_bar, sizes.m_square));
		if (m_alpha)
			add(picker_part::alpha, ui_role::slider, rect(bar + sizes.m_bar + sizes.m_padding, 0.f, sizes.m_bar, sizes.m_square));

		const float first = sizes.m_square + sizes.m_padding, second = first + sizes.m_control + sizes.m_gap;
		const float hex = (std::min)(hex_width(m_state, m_alpha) + 2.f * m_state.m_style.m_metrics.m_control_padding + 2.f, inside - sizes.m_gap - 2.f * sizes.m_control);
		const float half = (inside - hex - sizes.m_gap) * 0.5f;
		const auto old = rect(0.f, first, half, sizes.m_control);
		add(picker_part::old, ui_role::button, old);
		if (item(picker_part::old).m_hovered || item(picker_part::old).m_show_focus)
			m_state.name_tooltip(item(picker_part::old).m_id, old, "Back to this color");

		edit_areas(closing);
		edit_hex(rect(inside - hex, first, hex, sizes.m_control), closing);
		const float cells = m_alpha ? 4.f : 3.f, cell = (inside - (cells - 1.f) * sizes.m_gap) / cells;
		for (size_t i = 0; i < (m_alpha ? 4u : 3u); ++i)
			edit_channel(i, rect(static_cast<float>(i) * (cell + sizes.m_gap), second, cell, sizes.m_control), closing);

		// last, with everything that was typed
		paint_areas();
		paint_swatch(rect(half, first, half, sizes.m_control), m_value, nullptr);
		paint_swatch(old, m_picker.m_old, &item(picker_part::old));
	}

	s_ui_picker* find_picker(s_ui_state& state, uint64_t id) {
		for (auto& picker : state.m_capture.m_pickers)
			if (picker.m_id == id)
				return &picker;
		return nullptr;
	}

	// a new one takes the place of what was not called for longer. what closes in this frame may still wait for its call
	s_ui_picker& claim_picker(s_ui_state& state, uint64_t id) {
		if (auto* const known = find_picker(state, id))
			return *known;
		auto& pickers = state.m_capture.m_pickers;
		auto& picker = pickers[pickers[1].m_frame < pickers[0].m_frame];
		picker = {};
		picker.m_id = id;
		return picker;
	}
}

s_ui_result c_ui_context::color_field(c_ui_key key, std::string_view label, s_color& value, bool alpha) {
	auto& state = *m_state;
	if (!state.ready(key))
		return {};

	const auto& metrics = state.m_style.m_metrics;
	const s_ui_font font{ metrics.m_text };
	const float inset = (std::max)((metrics.m_control - metrics.m_swatch_height) * 0.5f, metrics.m_border);
	const float text_left = inset + metrics.m_swatch_width + metrics.m_control_gap;
	const auto places = place_labelled(state, label, text_left + hex_width(state, alpha) + metrics.m_control_padding);
	const auto& box = places.m_control;
	const auto item = state.add_item(key, ui_role::color, box, box);
	state.m_layout.m_named_bounds = places.m_whole;
	auto result = state.look_at(item);
	const auto before = value;

	const uint64_t popup_id = item.m_id ? piece_id(item.m_id, ui_piece::popup) : 0;
	auto* popup = find_popup(state, popup_id);
	result.m_activated = state.activations(item) != 0;
	if (result.m_activated && (!popup || popup->m_closing)) {
		fgui::open_popup(state, popup_id, key, box);
		popup = find_popup(state, popup_id);
		if (popup)
			claim_picker(state, popup_id).m_old = value;
	}
	if (popup) {
		if (!item.m_enabled)
			close_popups(state, static_cast<uint32_t>(popup - state.m_popups.m_open));
		popup->m_anchor = box; // the window can be moved by its owner
		auto& picker = claim_picker(state, popup_id);
		picker.m_frame = state.m_frame;

		const s_picker_sizes sizes(metrics, alpha);
		const float rim = state.snap(metrics.m_border); // like begin_popup
		s_ui_popup_frame frame;
		frame.m_width = sizes.m_width;
		frame.m_height = sizes.m_height - 2.f * rim;
		if (auto opened = begin_popup(state, popup_id, key, frame)) {
			const float padding = sizes.m_padding - rim;
			c_picker(state, popup_id, picker, value, alpha, result).run({ popup->m_view.m_left + padding, state.m_layout.m_start + padding }, sizes, popup->m_closing);
			state.m_layout.m_cursor = state.m_layout.m_start + frame.m_height;
		}
	} else if (auto* const picker = popup_id ? find_picker(state, popup_id) : nullptr) {
		c_picker(state, popup_id, *picker, value, alpha, result).drop();
	}
	result.m_changed = !same(value, before);
	result.m_cancelled &= !result.m_committed; // one call tells of one change, and what is saved is not taken back
	if (!state.visible(places.m_whole))
		return result;

	const auto ink = item.m_enabled ? ui_color::text_primary : ui_color::text_disabled;
	s_ui_paint face;
	face.m_part = ui_part::field;
	face.m_bounds = box;
	face.m_hover = item.m_hover;
	face.m_press = item.m_press;
	face.m_enabled = item.m_enabled;
	face.m_selected = popup && !popup->m_closing;
	state.paint(face);

	face.m_part = ui_part::swatch;
	face.m_bounds = state.centred(box, metrics.m_swatch_height);
	face.m_bounds.m_left = (std::min)(box.m_left + inset, box.m_right);
	face.m_bounds.m_right = (std::min)(face.m_bounds.m_left + metrics.m_swatch_width, box.m_right);
	face.m_color = value;
	if (!alpha)
		face.m_color.m_a = 1.f;
	state.paint(face);

	auto text = box;
	text.m_left += text_left;
	text.m_right -= metrics.m_control_padding * 0.5f;
	state.draw_text(item.m_id, text, c_hex_text(value, alpha).view(), font, ink, ui_align::start);
	state.draw_text(item.m_id, places.m_label, label, font, ink, ui_align::start);
	state.paint_focus(item, box);
	return result;
}
