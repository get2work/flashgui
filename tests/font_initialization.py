"""Run under x64 vcvars: private DirectWrite call faults, real renderer, scripted CPU backend."""

import os
from pathlib import Path
import re
import subprocess
import tempfile


root = Path(__file__).resolve().parents[1]
lib = root / 'flashgui'
tests = root / 'tests'


def section(path, start, end):
	source = path.read_text(encoding='utf-8-sig')
	if source.count(start) != 1 or source.count(end) != 1:
		raise SystemExit(f'cannot isolate {start} in {path.name}')
	return source[source.index(start):source.index(end, source.index(start))]


def main():
	# Only redirect the two calls. Non-null outputs always come from the system.
	source = (lib / 'fonts.cpp').read_text(encoding='utf-8-sig')
	source, factories = re.subn(r'\bDWriteCreateFactory\(', 'create_factory(', source)
	source, collections = re.subn(r'\b(\w+)->GetSystemFontCollection\(', r'get_collection(\1.Get(), ', source)
	if (factories, collections) != (1, 1):
		raise SystemExit('cannot isolate DirectWrite acquisition calls')

	entry = section(lib / 'flashgui.cpp', 'namespace fgui {', '\tstatic bool initialize_dx12_renderer(')
	fixture = section(tests / 'lifecycle_tests.cpp', 'enum class fault', 'void queue_unload()')
	scratch = root / '_scratch/p08-init'
	scratch.mkdir(parents=True, exist_ok=True)
	with tempfile.TemporaryDirectory(dir=scratch) as temp:
		work = Path(temp)
		# Both translation units use the same private variant for inspecting publication and caches.
		header = (lib / 'fonts.h').read_bytes()
		(work / 'fonts.h').write_bytes(header.replace(b'private:', b'public:', 1))
		(work / 'renderer.cpp').write_bytes((lib / 'renderer.cpp').read_bytes())
		code = setup + source + '\n' + entry + '}\nnamespace {\n' + fixture + '}\n' + cases
		(work / 'probe.cpp').write_bytes(code.encode('utf-8'))
		env = dict(os.environ, TMP=temp, TEMP=temp, CL='', _CL_='')
		subprocess.run(['cl', '/nologo', '/std:c++latest', '/permissive-', '/utf-8', '/EHsc', '/W3', '/WX',
			'/DNOMINMAX', '/DUNICODE', '/D_UNICODE', '/I', lib, '/I', tests,
			'/I', root / 'vcpkg_installed/x64-windows-static/include', 'probe.cpp', 'renderer.cpp',
			lib / 'window.cpp', lib / 'window_control.cpp', lib / 'window_frame.cpp', lib / 'frame_pacer.cpp', lib / 'input.cpp', lib / 'win32_input.cpp', lib / 'image_decoder.cpp',
			lib / 'dx12_custody.cpp',
			tests / 'runner.cpp', 'user32.lib', 'dwrite.lib'], cwd=work, env=env, check=True, timeout=120)
		# hidden windows for messages. one process for all, on the private desktop of the batch
		(work / 'cases.txt').write_text(' '.join(re.findall(r'FGUI_TEST\((\w+)\)', cases)) + ' messages\n')
		result = subprocess.run([work / 'probe.exe', '--batch', 'cases.txt', '--out', 'logs'], cwd=work, env=env, timeout=700)
		raise SystemExit(result.returncode)


setup = r'''
#include "pch.h"
#include "include/flashgui.h"
#include "fonts.h"
#include "dx12_custody.h"
#include "frame_pacer.h"
#include "resources.h"
#include "window_frame.h"
#include "test.h"

static_assert(sizeof(void*) == 8);

enum class stage { none, factory, collection };
struct s_fault {
	stage m_stage = stage::none;
	HRESULT m_result = S_OK;
	bool m_null = false;
	int m_factories = 0;
	int m_collections = 0;
};
static s_fault injection;

static HRESULT create_factory(DWRITE_FACTORY_TYPE type, REFIID iid, IUnknown** out) {
	++injection.m_factories;
	const bool inject = injection.m_stage == stage::factory;
	if (inject && injection.m_null)
		*out = nullptr;
	else
		FGUI_CHECK(SUCCEEDED(DWriteCreateFactory(type, iid, out)) && *out);
	return inject ? injection.m_result : S_OK;
}

static HRESULT get_collection(IDWriteFactory2* factory, IDWriteFontCollection** out, BOOL update) {
	++injection.m_collections;
	const bool inject = injection.m_stage == stage::collection;
	if (inject && injection.m_null)
		*out = nullptr;
	else
		FGUI_CHECK(SUCCEEDED(factory->GetSystemFontCollection(out, update)) && *out);
	return inject ? injection.m_result : S_OK;
}
'''

cases = r'''
static void check_failure(s_fault failure) {
	c_scripted_host host;
	auto& trace = host.m_trace;
	const HWND hwnd = window->handle;
	window.reset();
	const auto start = [&] {
		return initialize_renderer<c_scripted_backend>({}, false, hwnd, [&](c_window& target) {
			FGUI_CHECK(target.handle == hwnd && !window && !render);
			return std::make_unique<c_scripted_backend>(trace);
		});
	};
	injection = failure;
	FGUI_CHECK(!start());
	FGUI_CHECK(!render && !window && IsWindow(hwnd));
	FGUI_CHECK(trace.m_shutdowns == 1 && trace.m_destructors == 1 && trace.m_calls.empty());
	FGUI_CHECK(injection.m_factories == 1 && injection.m_collections == (failure.m_stage == stage::collection));
	injection = {};
	FGUI_CHECK(start() && render && window && window->handle == hwnd);
	FGUI_CHECK(injection.m_factories == 1 && injection.m_collections == 1);
	FGUI_CHECK(!render->get_font_families().empty());
	const auto font = render->get_font(L"Verdana", 16);
	FGUI_CHECK(font && render->get_font(L"Verdana", 16) == font);
	render->unload_font(font);
	FGUI_CHECK(trace.m_calls == " atlas create:2 destroy:2 free:2");
	render.reset();
	window.reset();
	FGUI_CHECK(trace.m_shutdowns == 2 && trace.m_destructors == 2 && IsWindow(hwnd));

	// Inspect the failed cache itself, not just a fresh renderer on retry.
	s_trace local;
	c_scripted_backend backend(local);
	c_resources resources;
	c_fonts fonts;
	injection = failure;
	try {
		fonts.initialize(&backend, resources);
		FGUI_CHECK(false);
	} catch (const std::runtime_error&) {}
	FGUI_CHECK(!fonts.m_backend && !fonts.m_resources && !fonts.m_dwrite_factory && !fonts.m_system_fonts);
	const auto lookup = [&] {
		return fonts.get_or_create_font(L"Verdana", DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL, 16);
	};
	FGUI_CHECK(fonts.enumerate_families().empty() && !lookup() && !lookup());
	FGUI_CHECK(fonts.m_key_to_handle.empty() && fonts.m_atlases.empty() && fonts.m_texture_failures.empty());
	FGUI_CHECK(local.m_calls.empty());
	injection = {};
	fonts.initialize(&backend, resources);
	const auto recovered = lookup();
	FGUI_CHECK(!fonts.enumerate_families().empty() && recovered && lookup() == recovered);
	FGUI_CHECK(local.m_calls == " atlas create:2");
	backend.destroy_texture(fonts.unload_font(recovered));
}

// Force an unavailable dependency with a populated cache to catch a guard after the fast path.
FGUI_TEST(unavailable_cached_font) {
	for (auto target : { stage::factory, stage::collection }) {
		s_trace trace;
		c_scripted_backend backend(trace);
		c_resources resources;
		c_fonts fonts;
		injection = { target, S_FALSE, false };
		fonts.initialize(&backend, resources);
		const auto lookup = [&] {
			return fonts.get_or_create_font(L"Verdana", DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL, 16);
		};
		const auto font = lookup();
		FGUI_CHECK(font);
		if (target == stage::factory)
			fonts.m_dwrite_factory.Reset();
		else
			fonts.m_system_fonts.Reset();
		FGUI_CHECK(!lookup());
		backend.destroy_texture(fonts.unload_font(font));
	}
}

FGUI_TEST(factory_failure_null) { check_failure({ stage::factory, E_FAIL, true }); }
FGUI_TEST(factory_failure_output) { check_failure({ stage::factory, E_FAIL, false }); }
FGUI_TEST(factory_success_null) { check_failure({ stage::factory, S_OK, true }); }
FGUI_TEST(collection_failure_null) { check_failure({ stage::collection, E_FAIL, true }); }
FGUI_TEST(collection_failure_output) { check_failure({ stage::collection, E_FAIL, false }); }
FGUI_TEST(collection_success_null) { check_failure({ stage::collection, S_OK, true }); }
'''


if __name__ == '__main__':
	main()
