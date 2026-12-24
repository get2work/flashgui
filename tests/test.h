#pragma once
#include <cstddef>
#include <string_view>

namespace fgui::tests {
	struct s_case {
		std::string_view m_name;
		void (*m_run)();
	};

	struct s_registration {
		s_case m_case;
		const s_registration* m_next;

		s_registration(std::string_view name, void (*run)()) noexcept;
	};

	// what a case asks windows for, see case_needs.cpp. messages: windows that only get messages, no device. shown: a window on the
	// desktop of whoever sits there. only by name and with FGUI_SHOW=1
	enum class needs { nothing, messages, device, window, shown };

	// the real graphics card is closed for every case. FGUI_HARDWARE=1 opens it for these: may runs on warp otherwise, needs is skipped
	enum class card_use { never, may, needs };

	struct s_need {
		std::string_view m_name; // with a * at the end every name that begins like it. the longest one counts
		needs m_needs;
		card_use m_card = card_use::never;
	};

	// a program has one table or none. without a row a case gets a private desktop
	struct s_needs_table {
		s_needs_table(const s_need* rows, size_t count) noexcept;
	};

	needs needs_of(std::string_view name) noexcept;
	card_use card_of(std::string_view name) noexcept;
	void forbid_skips() noexcept; // from now on a skip is a failure

	void check(bool passed, const char* expression, const char* file, int line);
	[[noreturn]] void skip(std::string_view reason, const char* file, int line);
}

// keep duplicate names diagnosable even within one translation unit
#define FGUI_TEST_IMPL(name, line) \
	static void fgui_test_##line(); \
	static const ::fgui::tests::s_registration fgui_registration_##line{ name, fgui_test_##line }; \
	static void fgui_test_##line()
#define FGUI_TEST_EXPAND(name, line) FGUI_TEST_IMPL(name, line)
#define FGUI_TEST(name) FGUI_TEST_EXPAND(#name, __LINE__)
#define FGUI_CHECK(expression) ::fgui::tests::check(static_cast<bool>(expression), #expression, __FILE__, __LINE__)
#define FGUI_SKIP(reason) ::fgui::tests::skip((reason), __FILE__, __LINE__)
