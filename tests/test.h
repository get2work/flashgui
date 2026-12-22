#pragma once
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
