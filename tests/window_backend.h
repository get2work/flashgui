#pragma once
#include "test.h"
#include <flashgui.h>
#include "../flashgui/backend.h"
#include "../flashgui/resources.h"

#include <imm.h>
#include <cmath>
#include <cstdio>
#include <functional>
#include <memory>
#include <sstream>
#include <string>
#include <string_view>
#include <type_traits>

#pragma comment(lib, "imm32.lib")

namespace fgui::tests {
	// goes on after a check that failed, so that one run on a desktop tells all of them with their values. done() fails the case.
	// FGUI_CHECK stays for what the rest of the case cannot do without
	class c_findings {
	public:
		explicit c_findings(std::string where = {}) : m_where(std::move(where)) {}

		void at(std::string where) { m_where = std::move(where); } // which round of a loop

		template <typename t_got, typename t_wanted>
		void same(const t_got& got, const t_wanted& wanted, const char* what, const char* file, int line) {
			bool equal = false;
			if constexpr (std::is_same_v<t_got, RECT>)
				equal = EqualRect(&got, &wanted) != FALSE;
			else
				equal = got == static_cast<t_got>(wanted);
			if (!equal)
				tell(what, "is " + text(got) + ", not " + text(static_cast<t_got>(wanted)), file, line);
		}

		void close(float got, float wanted, const char* what, const char* file, int line) {
			if (!(std::abs(got - wanted) <= 1.f))
				tell(what, "is " + text(got) + ", not " + text(wanted), file, line);
		}

		// error: GetLastError right after the expression, which began with 0
		void holds(bool passed, DWORD error, const char* what, const char* file, int line) {
			if (!passed)
				tell(what, "is false, last error " + std::to_string(error), file, line);
		}

		size_t count() const { return m_count; }
		void done(const char* file, int line) const {
			check(!m_count, (std::to_string(m_count) + " findings, all in the log. the first: " + m_first).c_str(), file, line);
		}

	private:
		template <typename t>
		static std::string text(const t& value) {
			std::ostringstream out;
			if constexpr (std::is_same_v<t, RECT>)
				out << '(' << value.left << ", " << value.top << ", " << value.right << ", " << value.bottom << ')';
			else if constexpr (std::is_enum_v<t>)
				out << static_cast<int>(value);
			else
				out << value;
			return out.str();
		}

		void tell(std::string_view what, const std::string& values, std::string_view file, int line) {
			const auto finding = std::string(file.substr(file.find_last_of("/\\") + 1)) + ':' + std::to_string(line) + ": " +
				(m_where.empty() ? "" : "[" + m_where + "] ") + std::string(what) + ' ' + values;
			std::printf("FOUND %s\n", finding.c_str()); // now, the rest of the case can crash
			if (!m_count++)
				m_first = finding;
		}

		std::string m_where, m_first;
		size_t m_count = 0;
	};

#define FGUI_SAME(found, got, wanted) (found).same((got), (wanted), #got, __FILE__, __LINE__)
#define FGUI_CLOSE(found, got, wanted) (found).close((got), (wanted), #got, __FILE__, __LINE__)
#define FGUI_HOLDS(found, expression) \
	do { \
		SetLastError(ERROR_SUCCESS); \
		const bool fgui_passed = static_cast<bool>(expression); \
		(found).holds(fgui_passed, GetLastError(), #expression, __FILE__, __LINE__); \
	} while (false)
#define FGUI_DONE(found) (found).done(__FILE__, __LINE__)

	// no graphics device. it says what c_renderer told it, and pretends to present
	class c_shown_backend final : public c_backend {
	public:
		void begin_frame() override {
			m_frame_result = {};
			m_saw_resize = m_window_resized;
			m_saw_paced = m_paced;
			if (m_on_begin)
				m_on_begin();
		}
		void submit(const s_draw_list&) override {}
		void end_frame() override {
			if (m_presents)
				m_frame_result.m_present = frame_present::presented;
			if (m_on_end)
				m_on_end();
		}
		void abandon_frame() override {}
		void post_present() override {}
		texture_handle create_texture(uint32_t, uint32_t, const uint8_t*) override { return m_next_texture++; }
		void destroy_texture(texture_handle) override {}
		uint32_t texture_free_count() const override { return 0; }
		void release_resources() override {}
		void resize(uint32_t, uint32_t) override {}
		void wait_for_gpu() override {}
		void shutdown() override {}
		uint32_t get_width() const override { return 800; }
		uint32_t get_height() const override { return 600; }
		bool is_device_lost() const override { return false; }
		void set_vsync(bool) override {}

		void skip(bool skipped) { m_stopped = skipped; }
		void fail_resize() { m_resize_retry.failed(1, 1, GetTickCount64()); }

		std::function<void()> m_on_begin, m_on_end; // stand for a message that windows delivers inside ResizeBuffers or Present
		bool m_presents = true;
		bool m_saw_resize = false, m_saw_paced = false; // of the last frame

	private:
		texture_handle m_next_texture = 2;
	};

	inline c_shown_backend& shown_backend(const c_context& context) {
		auto* const backend = dynamic_cast<c_shown_backend*>(s_backend_access::get(context.get_renderer()));
		FGUI_CHECK(backend);
		return *backend;
	}

	// windows waits 2 s for its text service, which a private desktop lacks, on nearly every activation. before the first window of
	// the thread, later it does nothing
	inline void disable_text_service() { ImmDisableIME(0); }

	/*
	* @param desc - null for the fixed window of initialize(buffer_count).
	* @param hwnd - null to create a window, else that of a host.
	*/
	inline bool start_shown(c_context& context, const s_window_desc* desc, HWND hwnd = nullptr) {
		if (!hwnd)
			disable_text_service();
		return s_backend_access::start_window(context, desc, hwnd, [](c_window&) -> std::unique_ptr<c_backend> {
			auto backend = std::make_unique<c_shown_backend>();
			backend->set_mode(render_mode::standalone);
			return backend;
		});
	}
}
