#include "desktop_batch.h"

// the rules of desktop_batch.h without a process. desktop_batch.py runs the parent with real children
using namespace fgui::tests;

FGUI_TEST(batch_needs) {
	FGUI_CHECK(needs_of("batch_needs") == needs::nothing && needs_of("self_test_pass") == needs::nothing);
	FGUI_CHECK(needs_of("gpu_external_dx11") == needs::window && needs_of("input_edges") == needs::messages);
	// a case that nobody has entered yet gets a desktop
	FGUI_CHECK(needs_of("no_such_case") == needs::window && needs_of("") == needs::window);
	// the exact name counts more than what begins like it
	FGUI_CHECK(needs_of("ui_look_dx11") == needs::device && needs_of("ui_look_new") == needs::device && needs_of("ui_new_case") == needs::nothing);
}

FGUI_TEST(batch_judge) {
	const auto ending = [](const std::string& log, DWORD code) { return judge("a", log, code, false, 60); };
	FGUI_CHECK(ending("PASS a\nTotal: 1", 0).m_outcome == outcome::passed);
	FGUI_CHECK(ending("PASS ab\nTotal: 1", 0).m_outcome == outcome::crashed && ending("", 0).m_exit == 1);
	const auto failed = ending("FAIL a: x.cpp:1: b\nTotal: 1", 1);
	FGUI_CHECK(failed.m_outcome == outcome::failed && failed.m_exit == 1 && failed.m_reason == "x.cpp:1: b");
	FGUI_CHECK(ending("SKIP a: x.cpp:1: b\n", 3).m_outcome == outcome::skipped && ending("SKIP a: b\n", 3).m_exit == 3);
	// two threads that abort together end with 3 as well
	FGUI_CHECK(ending("Test runner aborted\n", 3).m_outcome == outcome::crashed);
	FGUI_CHECK(ending("Test runner aborted\n", 4).m_exit == 4 && ending("ISOLATED\nTest runner aborted\n", 4).m_exit == 1);
	FGUI_CHECK(ending("ISOLATED\n", 0xc0000005).m_reason == "exception: missing isolated result, exit 3221225477");
	FGUI_CHECK(ending("FAIL a exceeded 60 seconds\n", 1).m_outcome == outcome::failed);
	FGUI_CHECK(ending("REFUSED CreateWindowExW, called by a.exe\n", 5).m_outcome == outcome::refused);
	FGUI_CHECK(judge("a", "PASS a\n", 0, true, 60).m_reason == "exception: owned child failed to exit within 60 seconds");

	// only an owned worker promises a short log without errors
	const std::string error = "[flashgui] x\nPASS a\n", flood = std::string(9000, 'x') + "\nPASS a\n";
	FGUI_CHECK(ending(error, 0).m_outcome == outcome::passed && ending("ISOLATED\n" + error, 0).m_outcome == outcome::failed);
	FGUI_CHECK(ending(flood, 0).m_outcome == outcome::passed && ending("ISOLATED\n" + flood, 0).m_outcome == outcome::failed);
}

FGUI_TEST(batch_trouble) {
	const auto says = [](const char* log, bool injected = false) {
		const char* const found = trouble(log, injected);
		return std::string(found ? found : "");
	};
	FGUI_CHECK(says("HRESULT 0x887A0005: Present\n") == "a device was removed");
	FGUI_CHECK(says("a\nHRESULT 0x80004005: Present\n") == "Present failed");
	FGUI_CHECK(says("FAIL a: b.cpp:1: count == 2\n").empty() && says("FAIL a_present: b.cpp:1: count == 2\n").empty() && says("Present = 0x00000000\n").empty() && says("").empty());
	// a failed case with any other answer than S_OK, where the check itself does not say Present. as gpu_fixture.cpp prints it
	FGUI_CHECK(says("HRESULT 0x087a0001: Present\nFAIL a: gpu_fixture.cpp:1: hr == S_OK || covered\n") == "Present failed");
	FGUI_CHECK(says("reference Present(TEST)=0x087a0001\n") == "Present failed");
	FGUI_CHECK(says("FAIL a: b.cpp:1: m_swapchain->Present(0, 0) == S_OK\n") == "Present failed");
	FGUI_CHECK(says("FAIL a: b.cpp:1: render && !is_device_lost()\n") == "a device was lost");
	// the library prints them as decimal numbers, with a sign or without
	FGUI_CHECK(says("[flashgui] Failed to present, HRESULT: -2005270523\n") == "a device was removed");
	FGUI_CHECK(says("[flashgui] x, HRESULT: 2289696775\n") == "a device was removed");
	FGUI_CHECK(says("REFUSED the graphics card: D3D12CreateDevice on x\n") == "a test asked for the graphics card");

	// a harness that fakes failures says so in the log. everything else in it is as real as elsewhere
	FGUI_CHECK(says("INJECT case=a\nremoval=0x887a0005\nFAIL a: b.cpp:1: !is_device_lost()\n", true).empty());
	FGUI_CHECK(says("synthetic E_FAIL before Reset\nowned native Present=0x087a0001\n", true).empty());
	FGUI_CHECK(says("INJECT case=a\nowned native Present=0x887a0001\n", true) == "Present failed");
	FGUI_CHECK(says("removal=0x887a0005\nRESIZE case=a injected=0\n", true) == "a device was removed");
	FGUI_CHECK(says("FAIL a: b.cpp:1: !is_device_lost()\n", true) == "a device was lost");
}

FGUI_TEST(batch_restart) {
	const auto minutes = [](ULONGLONG count) { return count * 60 * one_second; };
	const s_process_start session{ 1, minutes(100) };
	FGUI_CHECK(!restarted_lately({ 2, minutes(100) + one_second }, session, minutes(101)));
	FGUI_CHECK(restarted_lately({ 2, minutes(200) }, session, minutes(205)) && !restarted_lately({ 2, minutes(200) }, session, minutes(211)));
	FGUI_CHECK(s_process_start({ 2, 5 }) != s_process_start({ 2, 6 }) && s_process_start({ 2, 5 }) != s_process_start({ 3, 5 }));
}

FGUI_TEST(batch_lines) {
	const auto one = c_batch::parse("gpu_hosted_dx11 device", needs::window), many = c_batch::parse("  a\tb  c ", needs::nothing);
	FGUI_CHECK(one.m_names == "gpu_hosted_dx11" && one.m_needs == needs::device);
	FGUI_CHECK(many.m_names == "a b c" && many.m_needs == needs::nothing && c_batch::parse("", needs::window).m_names.empty());
	bool refused = false;
	try {
		c_batch::parse("a \"--case", needs::nothing);
	} catch (const std::runtime_error&) {
		refused = true;
	}
	FGUI_CHECK(refused);
}

// Critical_DWM without a new dwm.exe is what a frozen desktop leaves
FGUI_TEST(batch_reports) {
	const std::set<std::wstring> before{ L"Kernel_141_a", L"Critical_DWM_b" };
	FGUI_CHECK(new_report(before, before).empty() && new_report(before, {}).empty() && new_report({}, {}).empty());
	FGUI_CHECK(new_report(before, { L"Kernel_1a8_c" }) == L"Kernel_1a8_c"); // fewer than before, but a new one
	bool refused = false;
	try {
		find_reports(L"no such folder");
	} catch (const std::runtime_error&) {
		refused = true;
	}
	FGUI_CHECK(refused);
}

// a loop of single cases would create a desktop for each
FGUI_TEST(batch_loops) {
	std::string text;
	for (int i = 0; i < 29; ++i)
		text += "2026-12-23 14:00:00.000 start single t=" + std::to_string(5000 + i) + " pid=1\r\n2026-12-23 14:00:00.000 end\r\n";
	FGUI_CHECK(!c_batch::too_many(text, 5100) && !c_batch::too_many("", 5100));
	text += "2026-12-23 14:00:00.000 start single t=5029 pid=1\r\n";
	FGUI_CHECK(c_batch::too_many(text, 5100) && !c_batch::too_many(text, 5601) && !c_batch::too_many(text, 9000));
}
