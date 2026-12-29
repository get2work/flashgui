"""Stage the CPU resize controls from reviewed sources. Never build or run the fixture."""

import argparse
import ast
from hashlib import sha256
from pathlib import Path
import re


here = Path(__file__).resolve().parent
root = here.parents[1]
handwritten = ('driver.cpp', 'cases.inc', 'binding.inc', 'dependencies.inc', 'stats.inc', 'build.cmd')
configurations = ('Debug', 'Release')

# Whole inputs, including the code between extracted spans. Only checkout CRLF is normalized.
baseline = {
	'dx12_backend.cpp': '555f56e2425bbfdfb2d56593292c9bf6b2c5aa4bcc466edce35386a0d7485e6b',
	'dx12_backend.h': '7e0f04acefd51c2f1e881817c9ff552d3161a5db3b16aac745913756dbf58c48',
	'flashgui.cpp': '57faa8219d2d4d72b895f7f6a588c072b1497968af3d03feef09c8fdced2c0c4',
	'backend.h': '200a0585b1695d327b153ee35d7d089643d2e3c7c92b8ff6a0b7447e9d226d1d',
	'dx12_custody.h': '67c63bcdbb0fd54bd09fdc16ae214f9ad3b8586df03bb7e1c77ddd53e5fc51cc',
	'dx12_custody.cpp': '289a0af12706a0dd1575c04f8925295adcd8df798cf7326b1841f6388d508819',
	'dx12_frame_resource.h': 'b9a0fd1c3b5eb043195b2efe6df0cbdd4943642640504d6ca78a68b94b490f79',
	'include/flashgui/handles.h': '1b8a59ef6412a802a05f3e2a466bdfb52262d9dd5f32197a0670f71466659b71',
	'include/flashgui/window.h': '1915b1248621c1d7aead13158773e2333707046d721dda066a3a0bd06b243be1',
	'window.cpp': '0c9f026822afb423e8cb1dc0f33426e9066c6cbc24b462e06bf84b1a2d72d482',
	'renderer.cpp': '7d96314b0ec0d74f889309e30e576ebd3cd4a1e6f0a8891e5dfedc804574f5b9',
	'tests/runner.cpp': 'b43fc86c4638b832a66643bac0c494c26dbf91a14f796c22cf6287e86641239e',
}
v2 = {
	'backend.h': '92f07b2eb4697388fda023236592e19f7b1bf9115ed574810aaff54017ec142e',
	'include/flashgui/handles.h': 'aca12146a0e328722a2aa0cb02730923a82a73c5619d4ac358b37f7d1fc0b9dd',
	'dx12_backend.cpp': '3e2041b8555b08b43002cf75dd7cb519860d05a477d1e5662018ee59b8a769e2',
	'dx12_backend.h': '57ca305d9e23b24698aa93292454e386020a6a4ce0f45f64f7bfe6ca2305b34d',
	'flashgui.cpp': '713fcbcf14a06310f2bc616ff2d37ad0386bd0ebb653c025fe8f0416b5a92508',
	'renderer.cpp': '539995f8e33bbf9da4c1097239405ab48ca65e564cc9386da91415e0924061f7',
}
live_renderer = '08c10707e29480d7714cb634a769e252a9dd66b4639cca6b3912d7421a92ef60'
v2_renderer = '4836d2ccd0df6bd92165e8b5960b82d05b643dbe6b3a0d0ccab0ab25deca1bab'
candidate_inventory = 'abed57f7d58fab137d2ffb097937d19ca4bb0553569168bb011932d5e1b47152'


def digest(data):
	return sha256(data).hexdigest()


def read(path):
	if path.resolve(strict=True) != path or not path.is_file():
		raise ValueError(f'redirected or invalid input: {path.name}')
	return path.read_bytes()


def candidate_files(directory):
	files = {}
	pending = [directory]
	while pending:
		for path in pending.pop().iterdir():
			if path.resolve(strict=True) != path:
				raise ValueError('redirected candidate input')
			if path.is_dir():
				pending.append(path)
			else:
				files[path.relative_to(directory).as_posix()] = read(path)
	rows = ''.join(f'{name}\t{digest(data)}\n' for name, data in sorted(files.items()))
	if len(files) != 129 or digest(rows.encode()) != candidate_inventory:
		raise ValueError('expected the reviewed 129-file candidate')
	return files


class c_source:
	def __init__(self, name, data):
		self.m_name = name
		self.m_lines = data.decode('utf-8-sig').splitlines(keepends=True)

	def anchor(self, prefix):
		hits = [i for i, line in enumerate(self.m_lines) if line.lstrip().startswith(prefix)]
		if len(hits) != 1:
			raise ValueError(f'{self.m_name}: expected one {prefix!r}, found {len(hits)}')
		return hits[0]

	def span(self, first, last=None):
		start = self.anchor(first)
		end = self.anchor(last) if last else start
		if start > end:
			raise ValueError(f'{self.m_name}: reversed span {first} ... {last}')
		# Pinned definitions close at the opening line's indentation. Leave WM_SIZE's case label behind.
		if first == 'case WM_SIZE:':
			start += 1
			end = start
		line = self.m_lines[end]
		if line.endswith('{\n'):
			indent = line[:len(line) - len(line.lstrip())]
			close = '};\n' if line.lstrip().startswith(('class ', 'struct ', 'enum ')) else '}\n'
			end = self.m_lines.index(indent + close, end + 1)
		return ''.join(self.m_lines[start:end + 1]) + '\n'


def sources(candidate=None):
	files = candidate_files(candidate) if candidate else None
	result = {}
	for name, expected in baseline.items():
		rel = name if name.startswith('tests/') else 'flashgui/' + name
		if files is None:
			data = read(root / rel).replace(b'\r\n', b'\n')
		else:
			data = files[rel]
			expected = v2.get(name, expected)
		if digest(data) != expected:
			raise ValueError('unreviewed source: ' + rel)
		result[name] = c_source(name, data)
	return result


def shared(src, paired=None):
	def renderer(first, last=None):
		text = src['renderer.cpp'].span(first, last)
		if paired is not None and text != paired['renderer.cpp'].span(first, last):
			raise ValueError('renderer span differs: ' + first)
		return text

	backend = src['backend.h'].span
	custody = src['dx12_custody.h'].span
	account = src['dx12_custody.cpp'].span
	header = src['dx12_backend.h'].span
	window = src['include/flashgui/window.h'].span
	frame = src['dx12_frame_resource.h'].span
	retry = backend('class c_resize_retry {')
	common = ''.join([
		src['tests/runner.cpp'].span('static void crash_without_dialogs()'),
		src['include/flashgui/handles.h'].span('enum class context_failure ', 'enum class capacity_limit '),
		backend('enum class frame_recording ', 'struct s_frame_result {'), retry, backend('class c_wait_budget {'),
		custody('struct s_byte_account {'), custody('struct s_byte_charge {'),
		account('static UINT64 rejections =', 'static capacity_limit last_rejection ='),
		account('static bool retained_full()', 'bool s_byte_account::admit('),
		header('struct s_backend_desc {', 'struct s_context_failure {'),
		'struct c_window {\n', window('bool needs_resize()', 'void resize_complete()'),
		window('HWND handle =', 'UINT height ='), window('void set_size('), window('std::atomic<bool> m_needs_resize '),
		'bool m_minimized = false; void publish_state(bool) {}\nLRESULT message(WPARAM wparam, LPARAM lparam) {\n',
		src['window.cpp'].span('case WM_SIZE:'), '}};\n', frame('struct s_fence_event {'),
		src['dx12_backend.cpp'].span('static void throw_on_failure(', 'static void report_failure('),
	])
	base = ''.join([
		'struct c_backend {\n', backend('virtual ~c_backend()'), backend('virtual void begin_frame()'),
		backend('virtual void abandon_frame()'), backend('virtual void release_resources()'),
		backend('virtual void resize('), backend('virtual c_wait_budget share_waits()'),
		backend('virtual bool window_gone()', 'virtual bool is_device_lost()'),
		backend('const s_frame_result& frame_result()', 'const s_frame_result& last_finish_failure()'),
		backend('bool stopped()'), backend('bool resize_failing()'),
		backend('s_frame_result m_frame_result{', 's_frame_stats* frame_stats()'),
		'#include "stats.inc"\n};\n', renderer('void c_backend::resize_fits()'),
	])
	members = ''.join([
		custody('ComPtr<ID3D12Device> device;', 'ComPtr<ID3D12CommandQueue> cmd_queue;'),
		custody('std::vector<s_frame_resource> frame_resources;', 'ComPtr<ID3D12Resource> frame_target;'),
		custody('ComPtr<ID3D12DescriptorHeap> srv_heap;'), custody('ComPtr<ID3D12Fence> upload_fence;', 's_fence_event upload_event;'),
		custody('UINT64 m_last_issue =', 'UINT64 m_target_bytes ='),
		header('s_backend_desc backend_desc;', 'bool m_host_window_dead ='),
		header('IDXGISwapChain3* swapchain =', 'static constexpr size_t initial_upload_size ='),
		header('uint32_t rtv_descriptor_size =', 'bool targets_ready ='), header('DXGI_FORMAT dxgiformat =', 'UINT num_quality_levels ='),
		header('UINT swapchain_flags =', 'bool shut_down ='), header('void begin_frame()'), header('void abandon_frame()'),
		header('void release_resources()', 'void resize('), header('uint32_t get_width()', 'bool is_device_lost()'),
		header('bool window_gone()'), header('bool host_window_alive()'), header('void create_rtv_heap()'),
		header('void create_targets()'), header('bool wait_for_upload()'), header('bool flush_queue()', 'bool frame_failed('),
		header('D3D12_CPU_DESCRIPTOR_HANDLE get_rtv_handle('), header('c_window& m_window;'),
		header('bool m_contained =', 's_custody_entry* m_custody ='), header('void resize_targets(', 's_context_failure m_first_failure;'),
		header('bool uncertain()', 'bool recoverable()'), header('void close_latch(', 'DWORD wait_once('),
		header('DWORD await_wake('), header('bool prove(', 'bool counters_left('),
		header('UINT64 next_upload_value()', 'bool signal_upload('), header('UINT64 resource_size(', 'void require_room('),
	])
	# Only begin/finish differ. Compile both reviewed bodies rather than patching either one.
	resources = renderer('void c_renderer::release_resources()', 'void c_renderer::create_resources()')

	def frame_renderer(source, expected):
		span = source['renderer.cpp'].span
		text = resources + span('void c_renderer::begin_frame()') + span('void c_renderer::abandon_frame()', 'void c_renderer::finish_frame(')
		if digest(text.encode()) != expected:
			raise ValueError('renderer span differs: frame')
		return text

	includes = {
		'common.inc': common,
		'base.inc': base + 'bool fence_proven(ID3D12Device*, ID3D12Fence*, UINT64, UINT64*) noexcept;\n',
		'members.inc': members,
		'frame.inc': frame('HRESULT reset(ID3D12PipelineState*'),
		'proof.inc': account('bool fgui::fence_proven('),
		'renderer.inc': frame_renderer(src, live_renderer),
	}
	if paired is not None:
		includes['v2_renderer.inc'] = frame_renderer(paired, v2_renderer)
	return includes, retry, base


def track(src, candidate=False):
	header = src['dx12_backend.h'].span
	backend = src['dx12_backend.cpp'].span
	context = src['flashgui.cpp'].span
	extra = ''
	if candidate:
		extra = header('bool keep_window_size()') + header('uint32_t m_resize_width =', 'bool acquire_targets()')
	return ''.join([
		'struct c_dx12_backend : c_backend, s_byte_account {\n#include "members.inc"\n', extra,
		'#include "dependencies.inc"\n};\n', backend('void c_dx12_backend::create_rtv_heap()'),
		backend('void c_dx12_backend::create_targets()'),
		backend('bool c_dx12_backend::drain_targets()' if candidate else 'void c_dx12_backend::release_resources()',
			'void c_dx12_backend::resize_targets('),
		backend('bool c_dx12_backend::frame_failed(', 'void c_dx12_backend::latch_and_throw('),
		backend('DWORD c_dx12_backend::wait_once(', 'DWORD c_dx12_backend::await_wake('),
		backend('bool c_dx12_backend::prove(', 'bool c_dx12_backend::prove_slot('),
		backend('bool c_dx12_backend::counters_left('),
		backend('static void quarantine_frame(', 'void c_dx12_backend::begin_frame()'),
		backend('bool c_dx12_backend::signal_upload(', 'void c_dx12_backend::charge_descriptors('),
		'#include "binding.inc"\n', context('void release_swapchain_buffers(c_context&'),
		context('static bool recreate_targets('), context('bool recreate_swapchain_buffers(c_context&'), '#include "cases.inc"\n',
	])


def faults(data):
	# Read the literals, not an import from a search path or a cached .pyc. Reject duplicate keys.
	groups = {}
	for node in ast.parse(data, 'mutations.py').body:
		if isinstance(node, ast.Expr) and isinstance(node.value, ast.Constant) and isinstance(node.value.value, str):
			continue
		if not (isinstance(node, ast.Assign) and len(node.targets) == 1 and isinstance(node.targets[0], ast.Name)
				and isinstance(node.value, ast.Dict)):
			raise ValueError('expected literal mutation tables')
		name = node.targets[0].id
		table = ast.literal_eval(node.value)
		if not table or name in groups or len(table) != len(node.value.keys):
			raise ValueError(f'empty or duplicate mutations: {name}')
		groups[name] = table
	if groups.keys() != {'mutations', 'retry_faults'}:
		raise ValueError('expected mutations and retry_faults')
	return groups['mutations'], groups['retry_faults']


def mutants(candidate, retry, base, tables):
	result = {}
	reserved = {Path(path).stem for path in handwritten}
	reserved.update(('before', 'candidate', 'common', 'members', 'base', 'frame', 'renderer', 'v2_renderer', 'proof', 'tracks'))
	for index, table in enumerate(tables):
		text = retry if index else candidate
		for name, pair in table.items():
			if (not isinstance(name, str) or not re.fullmatch('[a-z][a-z0-9_]*', name) or name in reserved or
					name in result or device_name(name)):
				raise ValueError(f'invalid mutation name: {name}')
			if not (isinstance(pair, tuple) and len(pair) == 2 and all(isinstance(s, str) and s.strip() for s in pair)):
				raise ValueError(f'invalid mutation pair: {name}')
			old, new = pair
			if old == new or old not in text or text.find(old) != text.rfind(old):
				raise ValueError(f'expected one changed mutation site: {name}')
			changed = text.replace(old, new, 1)
			# Only a faulty retry shadows both the shared retry class and its owning backend base.
			result[name] = changed + base + candidate if index else changed
	return result


def device_name(part):
	return re.fullmatch(r'(?i)(con|prn|aux|nul|com[0-9]|lpt[0-9])', part.partition('.')[0])


def scratch(path):
	path = root / path
	parts = path.relative_to(root / '_scratch').parts
	if not parts or any(not re.fullmatch('[a-zA-Z0-9_-][a-zA-Z0-9_.-]*', part) or part.endswith('.')
			or part.lower() == '_scratch' or device_name(part) for part in parts) or path.resolve() != path:
		raise ValueError('expected a direct path below _scratch')
	return path


def inputs(candidate):
	before = sources()
	path = scratch(candidate) if candidate else None
	after = sources(path) if path else None
	includes, retry, base = shared(before, after)
	tracks = {'before': track(before)}
	files = {name: read(here / name).replace(b'\r\n', b'\n') for name in handwritten}
	files['build.cmd'] = files['build.cmd'].replace(b'\n', b'\r\n')
	manifest = ['before']
	if after is not None:
		manifest = ['candidate ' + path.relative_to(root).as_posix(), 'inventory ' + candidate_inventory]
		tracks['candidate'] = track(after, True)
		if digest(tracks['candidate'].encode()) != '0fa3e63b7b9cce939bc642a5889ac4524f760c588a67e6e4789f3982aaa5d912':
			raise ValueError('candidate extraction differs from reviewed spans')
		data = read(here / 'mutations.py').replace(b'\r\n', b'\n')
		tracks.update(mutants(tracks['candidate'], retry, base, faults(data)))
		registered = set(re.findall(r'^\s*RUN\((\w+),', files['driver.cpp'].decode(), re.MULTILINE))
		if registered != tracks.keys():
			raise ValueError(f'driver/track mismatch: {sorted(registered ^ tracks.keys())}')
		manifest.append(digest(data) + ' mutations.py')
	unit = ''
	for name, content in tracks.items():
		includes[name + '.inc'] = content
		if name == 'candidate':
			unit += '#define FGUI_RESIZE_CANDIDATE 1\n'
		unit += f'namespace {name} {{\n#include "{name}.inc"\n}}\n'
	includes['tracks.inc'] = unit
	files.update((name, content.encode()) for name, content in includes.items())
	for name, expected in baseline.items():
		rel = name if name.startswith('tests/') else 'flashgui/' + name
		manifest.append(f'{expected} {v2.get(name, expected)} {rel}' if candidate else f'{expected} {rel}')
	manifest.append(digest(read(here / 'prepare.py').replace(b'\r\n', b'\n')) + ' prepare.py')
	manifest.extend(f'{digest(data)} {name}' for name, data in files.items())
	files['inputs.txt'] = ('\n'.join(manifest) + '\n').encode()
	return files


def prepare(out, candidate=None):
	out = scratch(out)
	if candidate and scratch(candidate) in out.parents:
		raise ValueError('do not stage in the candidate')
	files = inputs(candidate)
	out.mkdir(parents=True, exist_ok=False)
	for name, data in files.items():
		with (out / name).open('xb') as stream:
			stream.write(data)
	return files


def verify(out, configuration):
	# Never trust a staged checksum list. Recreate the complete set, including the list, from the checkout.
	out = scratch(out)
	mode = read(out / 'inputs.txt').partition(b'\n')[0].decode()
	candidate = Path(mode[len('candidate '):]) if mode.startswith('candidate ') else None
	files = inputs(candidate)
	other = next(name for name in configurations if name != configuration)
	allowed = {other + suffix for suffix in ('.obj', '.exe', '.imports', '.log')}
	for path in out.iterdir():
		if path.name not in files and (path.name not in allowed or not path.is_file() or path.resolve() != path):
			raise ValueError(f'unexpected or stale build input: {path.name}')
	for name, data in files.items():
		if read(out / name) != data:
			raise ValueError(f'changed build input: {name}')
	return files


def imports(report):
	lines = [line.strip().lower() for line in report.splitlines() if line.strip()]
	header = b'image has the following dependencies:'
	if lines.count(header) != 1 or lines[lines.index(header) + 1:lines.index(header) + 3] != [b'kernel32.dll', b'summary']:
		raise ValueError('expected only KERNEL32.dll in dumpbin /dependents')


def main():
	parser = argparse.ArgumentParser(description=__doc__, allow_abbrev=False)
	mode = parser.add_mutually_exclusive_group(required=True)
	mode.add_argument('--out', type=Path, help='fresh directory below _scratch')
	mode.add_argument('--verify', choices=configurations, help=argparse.SUPPRESS)
	mode.add_argument('--imports', choices=configurations, help=argparse.SUPPRESS)
	parser.add_argument('--candidate', type=Path, help='reviewed 129-file v2 tree below _scratch')
	args = parser.parse_args()
	if args.candidate and not args.out:
		parser.error('--candidate requires --out')
	try:
		if args.imports:
			imports(read(scratch(Path.cwd()) / (args.imports + '.imports')))
			return
		if args.out:
			files = prepare(args.out, args.candidate)
		else:
			files = verify(Path.cwd(), args.verify)
		label = 'before + candidate and mutants' if 'candidate.inc' in files else 'before only'
		print(f'{label}; inputs.txt SHA-256 {digest(files["inputs.txt"])}')
	except (OSError, SyntaxError, TypeError, ValueError) as error:
		parser.error(str(error))


if __name__ == '__main__':
	main()
