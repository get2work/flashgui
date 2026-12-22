"""Compile and exercise DX11 blocking waits with CPU doubles, not a driver or the profiler."""

import os
from pathlib import Path
import re
import subprocess
import tempfile


root = Path(__file__).resolve().parents[1]


def extract(source, name):
	# Accept only the backend's top-level, tab-indented definitions, not a fallback copy.
	symbol = 'c_dx11_backend::' + name
	pattern = rf'^\w+ {symbol}\([^\n]*\) \{{\r?\n(?:\t[^\n]*\n|\r?\n)*\}}\r?$'
	match = re.search(pattern, source, re.MULTILINE)
	if source.count(symbol) != 1 or not match:
		raise SystemExit(f'cannot isolate a unique definition of {symbol}')
	prefix = source[:match.start()]
	guards = re.findall(r'^\s*#\s*(if(?:n?def)?|endif)\b', prefix, re.MULTILINE)
	if (len(guards) != 2 * guards.count('endif') or prefix.count('/*') != prefix.count('*/')
			or re.search(r'^\s*#', match.group(), re.MULTILINE)):
		raise SystemExit(f'unsupported conditional or comment at {symbol}')
	return match.group()


def run(work, name, methods, expected):
	(work / (name + '.cpp')).write_bytes((stub + methods).encode('utf-8'))
	env = dict(os.environ, TMP=str(work), TEMP=str(work), CL='', _CL_='')
	subprocess.run(['cl', '/nologo', '/std:c++17', '/permissive-', '/utf-8', '/EHsc', '/W4', '/WX',
		name + '.cpp'], cwd=work, env=env, check=True, timeout=60)
	result = subprocess.run([work / (name + '.exe')], cwd=work, env=env, timeout=5,
		stdout=subprocess.PIPE, text=True)
	print(f'{name}: exit {result.returncode}: {result.stdout.strip()}')
	if (result.returncode, result.stdout.strip()) != expected:
		raise SystemExit(f'unexpected {name} result, expected {expected}')


def main():
	source = (root / 'flashgui/dx11_backend.cpp').read_bytes().decode('utf-8')
	callers = ''.join(extract(source, name) + '\n' for name in
		('frame_failed', 'create_texture', 'destroy_texture', 'wait_for_gpu'))
	wait = extract(source, 'flush_queue')
	scratch = root / '_scratch/dx11_wait_policy'
	scratch.mkdir(parents=True, exist_ok=True)
	with tempfile.TemporaryDirectory(dir=scratch) as temp:
		run(Path(temp), 'current', callers + wait, (0, 'passed: idle waits, retention, retry, removal'))
		poll = 'GetData(m_completion_query.Get(), nullptr, 0, 0)'
		if wait.count(poll) != 1:
			raise SystemExit('cannot isolate the blocking event poll for the negative control')
		wrong = wait.replace(poll, 'GetData(m_completion_query.Get(), nullptr, 0, D3D11_ASYNC_GETDATA_DONOTFLUSH)')
		run(Path(temp), 'donotflush', callers + wrong, (17, 'blocked: marker=2 flags=1 pending=3 sleeps=3'))


stub = r'''
#include <d3d11.h>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>

#define check(condition) do { \
	if (!(condition)) { \
		std::fprintf(stderr, "failed: %s\n", #condition); \
		std::exit(1); \
	} \
} while (false)

using texture_handle = uint16_t;
struct s_slot {
	bool m_occupied = false;
	explicit operator bool() const { return m_occupied; }
	void Reset() { m_occupied = false; }
	s_slot* Get() { return this; }
};

// no real resources, statistics, diagnostic output, sleeping or frame teardown.
struct s_stats { unsigned m_gpu_missing, m_gpu_wait_ns, m_pending; };
struct c_stats_timer { explicit c_stats_timer(unsigned*) {} };

class c_dx11_backend {
public:
	bool frame_failed(HRESULT, const char*);
	texture_handle create_texture(uint32_t, uint32_t, const uint8_t*);
	void destroy_texture(texture_handle);
	void wait_for_gpu();
	bool flush_queue();

	static constexpr texture_handle first_texture_slot = 2;
	std::array<s_slot, 4> m_textures{};
	unsigned m_freed_textures = 0;
	bool m_device_lost = false, m_submitted = false;
	s_stats m_gpu_timing{};
	s_stats* frame_stats() { return nullptr; }
	void set_target_size(int) {}
	void abandon_frame() {}
	void OutputDebugStringA(const char*) {}
	HRESULT upload_texture(texture_handle slot, UINT, UINT, const uint8_t*) {
		m_textures[slot].m_occupied = true;
		return S_OK;
	}

	c_dx11_backend* m_device = this;
	c_dx11_backend* m_immediate = this;
	s_slot m_completion_query{ true };
	HRESULT m_result = S_OK;
	bool m_expect_submitted = false;
	unsigned m_marker = 0, m_flushes = 0, m_polls = 0, m_sleeps = 0, m_checks = 0;

	HRESULT GetDeviceRemovedReason() {
		++m_checks;
		return S_OK;
	}
	void End(s_slot* query) {
		check(query == &m_completion_query && m_marker == m_flushes && m_checks);
		++m_marker;
		m_polls = m_sleeps = m_checks = 0;
	}
	void Flush() {
		++m_flushes;
		check(m_flushes == m_marker && !m_polls);
	}
	HRESULT GetData(s_slot* query, void* data, UINT size, UINT flags) {
		check(query == &m_completion_query && !data && !size);
		check(m_marker && m_flushes == m_marker && m_checks == m_polls + 1 && m_sleeps == m_polls);
		check(m_submitted == m_expect_submitted);
		++m_polls;
		check(flags == 0 || flags == D3D11_ASYNC_GETDATA_DONOTFLUSH);
		// only the second marker needs progress after the initial explicit flush.
		if (m_marker != 2 || (m_polls > 1 && !flags))
			return m_result;
		if (m_polls == 4) {
			std::printf("blocked: marker=%u flags=%u pending=%u sleeps=%u\n", m_marker, flags, m_polls - 1, m_sleeps);
			std::exit(17);
		}
		return S_FALSE;
	}
	void Sleep(DWORD ms) {
		++m_sleeps;
		check(ms == 1 && m_marker == 2 && m_polls == m_sleeps);
	}
};

int main() {
	c_dx11_backend idle;
	idle.wait_for_gpu();
	check(idle.m_marker == 1 && idle.m_polls == 1);
	idle.wait_for_gpu();
	check(idle.m_marker == 2 && idle.m_polls == 2 && idle.m_sleeps == 1 && !idle.m_device_lost);

	const uint8_t pixel[4]{};
	for (HRESULT error : { E_FAIL, DXGI_ERROR_DEVICE_REMOVED }) {
		c_dx11_backend backend;
		check(backend.create_texture(1, 1, pixel) == 2);
		backend.m_submitted = backend.m_expect_submitted = true;
		backend.m_result = error;
		backend.destroy_texture(2);
		check(backend.m_marker == 1 && backend.m_polls == 1 && backend.m_submitted);
		backend.m_result = S_OK;
		if (error == E_FAIL) {
			check(!backend.m_device_lost && backend.m_textures[2] && !backend.m_freed_textures);
			check(backend.create_texture(1, 1, pixel) == 3);
			backend.wait_for_gpu();
			check(backend.m_marker == 2 && backend.m_polls == 2 && !backend.m_submitted);
			check(backend.m_textures[2] && !backend.m_freed_textures && !backend.m_device_lost);
			backend.m_expect_submitted = false;
			backend.destroy_texture(2);
			check(backend.m_marker == 3 && !backend.m_textures[2] && backend.m_freed_textures == 1);
		} else {
			check(backend.m_device_lost && !backend.create_texture(1, 1, pixel));
			backend.wait_for_gpu();
			check(backend.m_marker == 1 && backend.m_device_lost);
		}
	}
	std::puts("passed: idle waits, retention, retry, removal");
}

'''


if __name__ == '__main__':
	main()
