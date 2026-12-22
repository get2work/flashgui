#include "test.h"
#include <flashgui/win32_input.h>
#include "../flashgui/ansi_input.h"

#include <cstdio>
#include <future>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace {
	constexpr wchar_t hiragana_a = L'\u3042';
	constexpr UINT japanese_cp = 932;

	UINT layout_cp(HKL layout) {
		DWORD cp = 0;
		const LCID locale = MAKELCID(LOWORD(reinterpret_cast<UINT_PTR>(layout)), SORT_DEFAULT);
		FGUI_CHECK(GetLocaleInfoW(locale, LOCALE_IDEFAULTANSICODEPAGE | LOCALE_RETURN_NUMBER,
			reinterpret_cast<LPWSTR>(&cp), sizeof(cp) / sizeof(wchar_t)) != 0);
		return cp;
	}

	std::string encode(UINT cp) {
		char bytes[4]{};
		const int length = WideCharToMultiByte(cp, 0, &hiragana_a, 1, bytes, sizeof(bytes), nullptr, nullptr);
		FGUI_CHECK(length > 0);
		std::printf("U+3042 %s %u:", cp == CP_ACP ? "CP_ACP" : "CP", cp == CP_ACP ? GetACP() : cp);
		for (int i = 0; i < length; ++i)
			std::printf(" %02X", static_cast<unsigned char>(bytes[i]));
		std::printf("\n");
		return { bytes, static_cast<size_t>(length) };
	}

	std::wstring decode(UINT cp, WPARAM packed) {
		const char bytes[] = { static_cast<char>(LOBYTE(packed)), static_cast<char>(HIBYTE(packed)) };
		wchar_t text[2]{};
		const int length = MultiByteToWideChar(cp, 0, bytes, packed > 0xff ? 2 : 1, text, 2);
		FGUI_CHECK(length > 0);
		return { text, static_cast<size_t>(length) };
	}

	struct s_message {
		DWORD m_thread = 0;
		HKL m_layout = nullptr;
		WPARAM m_wparam = 0;
		int m_count = 0;
	};

	thread_local s_message received;

	LRESULT CALLBACK host_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) {
		if (msg != WM_CHAR)
			return DefWindowProcA(hwnd, msg, wparam, lparam);

		received.m_thread = GetWindowThreadProcessId(hwnd, nullptr);
		received.m_layout = GetKeyboardLayout(received.m_thread);
		received.m_wparam = wparam;
		++received.m_count;
		return 0;
	}

	struct s_delivery {
		s_message m_message;
		std::wstring m_text;
	};

	struct s_trace {
		DWORD m_thread = GetCurrentThreadId();
		bool m_active = false;
		s_delivery m_unicode, m_packed, m_lead, m_trail;
	};

	class c_host {
		const HINSTANCE m_module = GetModuleHandleW(nullptr);
		const char* const m_name = "flashgui_ansi_test";

	public:
		HWND m_hwnd = nullptr;

		c_host() {
			WNDCLASSA wc{};
			wc.hInstance = m_module;
			wc.lpszClassName = m_name;
			wc.lpfnWndProc = host_proc;
			if (!m_module || !RegisterClassA(&wc))
				throw std::runtime_error("RegisterClassA failed");
			m_hwnd = CreateWindowExA(0, m_name, nullptr, 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, m_module, nullptr);
		}

		c_host(const c_host&) = delete;
		c_host& operator=(const c_host&) = delete;
		~c_host() {
			if (m_hwnd)
				DestroyWindow(m_hwnd);
			UnregisterClassA(m_name, m_module);
		}
	};

	class c_worker_layout {
		const HKL m_initial = GetKeyboardLayout(0);

	public:
		c_worker_layout() = default;
		c_worker_layout(const c_worker_layout&) = delete;
		c_worker_layout& operator=(const c_worker_layout&) = delete;
		~c_worker_layout() { restore(); }

		bool activate(HKL layout) const {
			return m_initial == layout || (ActivateKeyboardLayout(layout, 0) && GetKeyboardLayout(0) == layout);
		}

		bool restore() const {
			return GetKeyboardLayout(0) == m_initial || (ActivateKeyboardLayout(m_initial, 0) && GetKeyboardLayout(0) == m_initial);
		}
	};

	s_trace probe(HKL layout, BYTE lead, BYTE trail) {
		s_trace trace;
		c_host host;
		const HWND hwnd = host.m_hwnd;
		if (!hwnd || IsWindowUnicode(hwnd))
			throw std::runtime_error("missing ANSI message-only window");

		fgui::c_input target;
		fgui::c_win32_input source(hwnd, target);
		if (!source.capture_input(true) || IsWindowUnicode(hwnd))
			throw std::runtime_error("ANSI capture failed");

		// only this disposable window thread, only a layout already loaded
		c_worker_layout worker;
		trace.m_active = worker.activate(layout);
		if (trace.m_active) {
			const auto send = [&](bool unicode, WPARAM value) {
				received = {};
				if (unicode)
					SendMessageW(hwnd, WM_CHAR, value, 0);
				else
					SendMessageA(hwnd, WM_CHAR, value, 0);
				target.begin_frame();
				s_delivery delivery{ received, target.state().text_input };
				target.end_frame();
				return delivery;
			};
			trace.m_unicode = send(true, hiragana_a);
			trace.m_packed = send(false, MAKEWORD(lead, trail));
			trace.m_lead = send(false, lead);
			trace.m_trail = send(false, trail);
		}
		if (!worker.restore())
			throw std::runtime_error("worker layout restoration failed");
		if (!source.capture_input(false))
			throw std::runtime_error("ANSI capture teardown failed");
		return trace;
	}

	void verify(HKL layout, const std::string& acp) {
		const UINT reported = layout_cp(layout);
		const UINT cp = reported ? reported : GetACP();
		const auto bytes = GetACP() == japanese_cp ? acp : encode(japanese_cp);
		FGUI_CHECK(bytes == "\x82\xa0");
		const auto native = encode(cp);
		FGUI_CHECK(native.size() == 1 || native == bytes);

		const HKL runner = GetKeyboardLayout(0);
		std::packaged_task<s_trace()> job([&] { return probe(layout, static_cast<BYTE>(bytes[0]), static_cast<BYTE>(bytes[1])); });
		auto result = job.get_future();
		std::thread(std::move(job)).join();
		FGUI_CHECK(GetKeyboardLayout(0) == runner);
		const auto trace = result.get();
		if (!trace.m_active)
			FGUI_SKIP("loaded layout unavailable on isolated window thread");

		const auto check = [&](const char* path, const s_delivery& delivery) {
			const auto& msg = delivery.m_message;
			FGUI_CHECK(msg.m_count == 1 && msg.m_thread == trace.m_thread && msg.m_layout);
			std::printf("%s tid=%lu HKL=%p layout_cp=%u effective_cp=%u WM_CHAR=0x%02llX low-first:",
				path, msg.m_thread, static_cast<void*>(msg.m_layout), layout_cp(msg.m_layout), cp, msg.m_wparam);
			for (WPARAM word = msg.m_wparam; word; word >>= 8)
				std::printf(" %02X", LOBYTE(word));
			std::printf(" ->%s", delivery.m_text.empty() ? " empty" : "");
			for (wchar_t ch : delivery.m_text)
				std::printf(" U+%04X", static_cast<unsigned>(ch));
			std::printf("\n");
			FGUI_CHECK(msg.m_layout == layout);
			return msg.m_wparam;
		};
		const auto converted = check("SendMessageW", trace.m_unicode);
		FGUI_CHECK(check("A packed", trace.m_packed) == 0xa082);
		FGUI_CHECK(check("A lead", trace.m_lead) == 0x82);
		FGUI_CHECK(check("A trail", trace.m_trail) == 0xa0);

		// for a layout without an ANSI page, test provider fallback on explicit A bytes
		if (reported)
			FGUI_CHECK(converted == (native.size() == 1 ? static_cast<WPARAM>(static_cast<BYTE>(native[0])) : 0xa082));
		FGUI_CHECK(converted > 0 && converted <= 0xffff);
		FGUI_CHECK(trace.m_unicode.m_text == decode(cp, converted));
		if (cp == japanese_cp) {
			FGUI_CHECK(native == bytes);
			if (reported)
				FGUI_CHECK(trace.m_unicode.m_text == L"\u3042");
			FGUI_CHECK(trace.m_packed.m_text == L"\u3042");
			FGUI_CHECK(trace.m_lead.m_text.empty());
			FGUI_CHECK(trace.m_trail.m_text == L"\u3042");
		} else {
			FGUI_CHECK(native != bytes && trace.m_unicode.m_text != L"\u3042");
			FGUI_CHECK(trace.m_packed.m_text == decode(cp, 0xa082));
			FGUI_CHECK(trace.m_lead.m_text == decode(cp, 0x82));
			FGUI_CHECK(trace.m_trail.m_text == decode(cp, 0xa0));
			FGUI_CHECK(!trace.m_lead.m_text.empty() && trace.m_trail.m_text != L"\u3042");
		}
	}

	std::vector<HKL> loaded_layouts() {
		const int count = GetKeyboardLayoutList(0, nullptr);
		FGUI_CHECK(count > 0);
		std::vector<HKL> layouts(count);
		const int copied = GetKeyboardLayoutList(count, layouts.data());
		FGUI_CHECK(copied > 0);
		layouts.resize(copied);
		for (HKL layout : layouts)
			std::printf("loaded HKL=%p layout_cp=%u\n", static_cast<void*>(layout), layout_cp(layout));
		return layouts;
	}
}

#ifdef FGUI_ANSI_JP
FGUI_TEST(ansi_acp_932) {
	const auto acp = encode(CP_ACP);
	if (GetACP() != japanese_cp)
		FGUI_SKIP("ja-JP activeCodePage did not yield process ACP 932");
	for (HKL layout : loaded_layouts()) {
		CPINFO info{};
		const UINT cp = layout_cp(layout);
		if (cp && GetCPInfo(cp, &info) && info.MaxCharSize == 1)
			return verify(layout, acp);
	}
	FGUI_SKIP("no loaded single-byte layout for the rv5 mismatch");
}

FGUI_TEST(ansi_layout_fallback) {
	const auto acp = encode(CP_ACP);
	if (GetACP() != japanese_cp)
		FGUI_SKIP("ja-JP activeCodePage did not yield process ACP 932");
	for (HKL layout : loaded_layouts())
		if (!layout_cp(layout))
			return verify(layout, acp);
	FGUI_SKIP("no loaded layout reporting ANSI code page zero");
}
#else
namespace {
	void check_dbcs(std::optional<UINT> reported, UINT acp) {
		using fgui::detail::decode_ansi_char;
		const auto packed = decode_ansi_char(0xa082, 0, reported, acp);
		FGUI_CHECK(packed.m_length == 1 && packed.m_text[0] == hiragana_a && !packed.m_lead_byte);

		const auto lead = decode_ansi_char(0x82, 0, reported, acp);
		FGUI_CHECK(lead.m_length == 0 && static_cast<BYTE>(lead.m_lead_byte) == 0x82);
		const auto trail = decode_ansi_char(0xa0, lead.m_lead_byte, reported, acp);
		FGUI_CHECK(trail.m_length == 1 && trail.m_text[0] == hiragana_a && !trail.m_lead_byte);

		// a packed message replaces a pending lead rather than completing it
		const auto replaced = decode_ansi_char(0xa082, lead.m_lead_byte, reported, acp);
		FGUI_CHECK(replaced.m_length == 1 && replaced.m_text[0] == hiragana_a && !replaced.m_lead_byte);
	}

	void check_single_byte(std::optional<UINT> reported, UINT acp) {
		using fgui::detail::decode_ansi_char;
		const auto packed = decode_ansi_char(0xa082, 0, reported, acp);
		FGUI_CHECK(packed.m_length == 2 && !packed.m_lead_byte);
		FGUI_CHECK(packed.m_text[0] == L'\u201a' && packed.m_text[1] == L'\u00a0');

		const auto first = decode_ansi_char(0x82, 0, reported, acp);
		FGUI_CHECK(first.m_length == 1 && first.m_text[0] == L'\u201a' && !first.m_lead_byte);
		const auto second = decode_ansi_char(0xa0, first.m_lead_byte, reported, acp);
		FGUI_CHECK(second.m_length == 1 && second.m_text[0] == L'\u00a0' && !second.m_lead_byte);
	}
}

FGUI_TEST(ansi_decode_932) {
	check_dbcs(japanese_cp, 1252);
}

FGUI_TEST(ansi_decode_1252) {
	check_single_byte(1252, japanese_cp);
}

FGUI_TEST(ansi_decode_fallback) {
	check_dbcs(0, japanese_cp);
	check_dbcs(std::nullopt, japanese_cp);
	check_single_byte(0, 1252);
	check_single_byte(std::nullopt, 1252);
}

FGUI_TEST(ansi_japanese_layout) {
	const auto acp = encode(CP_ACP);
	if (GetACP() == japanese_cp)
		FGUI_SKIP("inverse control requires process ACP other than 932");
	for (HKL layout : loaded_layouts())
		if (layout_cp(layout) == japanese_cp)
			return verify(layout, acp);
	FGUI_SKIP("no loaded Japanese layout (CP 932)");
}
#endif
