"""DX11 call tracer. Run from the repository root with x64 vcvars64.

build SOURCE --configuration Debug|Release [--mutant NAME] --out DIR   (tool lock msbuild)
run DIR [--case NAME] [--max N] [--total SECONDS] [--against BEFORE] --out RESULTS
compare BEFORE AFTER [--source DIR]

SOURCE is a tree with flashgui/. Its library sources are compiled unchanged from a private copy; seam.h is
force-included instead of editing call sites. --mutant changes one line of that copy, and compare has to notice it.
--source refuses an AFTER that was not recorded from exactly these files with the present harness.
"""

import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys


here = Path(__file__).resolve().parent
sys.path.insert(0, str(here.parent))
import desktop_batch

root = here.parents[1]
units = ('cases.cpp', 'trace.cpp', 'guards.cpp')
harness = ('run.py', 'test_run.py', *units, 'trace.h', 'seam.h', 'methods.inl')
# the test runner is ours, not part of the library under test, so the current one is used with every source
support = ('runner.cpp', 'test.h', 'owned_process.h', 'desktop_batch.h', 'graphics_card.h')
statuses = ('passed', 'found', 'skipped', 'failed', 'error')

# cases that must end at a call which a hosted context may not make
violations = {'rules_external': ('CreateDeferredContext', 'initialize_dx11'), 'rules_frame': ('CreateRenderTargetView', 'begin_frame')}
free = {'create_device': 'D3D11CreateDevice', 'create_device_and_chain': 'D3D11CreateDeviceAndSwapChain', 'create_device12': 'D3D12CreateDevice',
	'create_factory': 'CreateDXGIFactory', 'create_factory1': 'CreateDXGIFactory1', 'create_factory2': 'CreateDXGIFactory2',
	'create_composition': 'DCompositionCreateDevice', 'create_composition2': 'DCompositionCreateDevice2', 'register_class': 'RegisterClassExW',
	'create_window': 'CreateWindowExW', 'destroy_window': 'DestroyWindow', 'show_window': 'ShowWindow', 'set_cursor': 'SetCursor', 'set_window_long': 'SetWindowLongPtrW',
	'set_window_long_a': 'SetWindowLongPtrA',
	'create_event': 'CreateEventW', 'create_thread': 'CreateThread', 'wait': 'WaitForSingleObject', 'sleep': 'Sleep'}

# a call the hooks cannot see would make a clean trace meaningless
unseen = re.compile(r'\b(WaitForSingleObjectEx|WaitForMultipleObjects\w*|MsgWait\w+|SignalObjectAndWait|SleepEx|CreateEvent(?:A|Ex\w*)|'
	r'CreateWindow(?:A|ExA)|RegisterClass(?:A|W|ExA)|SetWindowLong(?:A|W)|SetWindowsHook\w*|D3D11On12CreateDevice|D3D12GetInterface|'
	r'DCompositionCreateDevice3|DXGIGetDebugInterface1?|CreateDXGIFactory\d?_|_beginthread\w*|CreateRemoteThread\w*|PeekMessage\w*|'
	r'GetMessage[AW]?|DispatchMessage\w*|GetAsyncKeyState|GetKeyState|GetCursorPos|SetCursor\w*|ShowCursor|ClipCursor|LoadLibrary\w*|'
	r'GetProcAddress|jthread|std::thread|std::async|sleep_for|sleep_until)\s*[({]')

# name: (file, pattern, replacement). the hosted backend has some of the same lines, and no trace here reaches it
mutants = {
	'blend': ('dx11_pipeline.cpp', r'\n[^\n]*->OMSetBlendState\([^\n]*', ''),
	'order': ('dx11_pipeline.cpp', r'(\n[^\n]*->RSSetState\([^\n]*)(\n[^\n]*->RSSetViewports\([^\n]*)', r'\2\1'),
	'stride': ('dx11_pipeline.cpp', r'(strides\[\] = \{ )2 \* sizeof\(float\)', r'\g<1>4 * sizeof(float)'),
	'scissor': ('dx11_pipeline.cpp', r'if \(scissor != bound_scissor\)', 'if (true)'),
	'first': ('dx11_pipeline.cpp', r'(\bDrawIndexedInstanced\((?:6, draw_count, 0|indexed \? draw\.index_count : 6, draw_count, draw\.first_index), 0, )draw\.first_instance\);',
		r'\g<1>draw.first_instance + (draw.first_instance == 1));'),
	'release': ('dx11_pipeline.cpp', r'(\n\s*m_instances\.Reset\(\);)(.*?)(\n\s*m_projection\.Reset\(\);)', r'\3\2\1'),
	'growth': ('dx11_pipeline.cpp', r'size_t\(64 \* 1024\)', 'size_t(65 * 1024)'),
	'message': ('dx11_backend.cpp', r'"upload the instances"', '"upload instances"'),
	'constants': ('dx11_pipeline.cpp', r'(XMMatrixOrthographicOffCenterLH\([^;]*, )1\.f\)', r'\g<1>2.f)'),
	'counter': ('dx11_pipeline.cpp', r'\+\+stats->m_texture_binds', 'stats->m_texture_binds += 2'),
}


def digest(path):
	return hashlib.sha256(path.read_bytes()).hexdigest()


def strip(text):
	return re.sub(r'/\*.*?\*/', '', re.sub(r'//[^\n]*', '', text), flags=re.S)


def observed():
	"""Every method name the hooks know."""
	text = (here / 'methods.inl').read_text(encoding='utf-8') + (here / 'trace.cpp').read_text(encoding='utf-8')
	return set(re.findall(r'\b(?:OBSERVE|FORBID)\(I\w+, (\w+)\)', text))


def census(name, text, known):
	"""Free functions that bypass seam.h, and methods no hook knows on COM pointers of the DX11 sources."""
	code = strip(text)
	missed = set(unseen.findall(code))
	if name == 'flashgui/win32_input.cpp': # the modifiers of a message that the host passes on, only read
		missed.discard('GetKeyState')
	if name in ('flashgui/renderer.cpp', 'flashgui/dx12_custody.cpp'): # GetDpiForWindow, and DX12 only
		missed.discard('GetProcAddress')
	if name == 'flashgui/window.cpp': # answers WM_SETCURSOR of the library's own window, which a hosted context never has
		missed -= {'SetCursor'}
	if name == 'flashgui/window_control.cpp': # setters and messages of the library's own window
		missed -= {'GetCursorPos'}
	if name == 'flashgui/window_frame.cpp': # asks for calls that older windows versions lack, none of them for a hosted context
		missed -= {'GetProcAddress', 'LoadLibraryExW'}
	if name == 'flashgui/frame_pacer.cpp': # end_frame waits only for an owned swapchain
		missed -= {'MsgWaitForMultipleObjectsEx'}
	if re.fullmatch(r'flashgui/(dx11_\w+|hosted\w*)\.(cpp|h)', name):
		missed |= {method for method in re.findall(r'->\s*([A-Z]\w+)\s*\(', code) if method not in known}
	if missed:
		raise ValueError(f'{name}: native calls the harness cannot observe: {sorted(missed)}')


def fresh(out):
	parts = out.relative_to(root / '_scratch').parts
	if len(parts) < 2 or any(not re.fullmatch('[a-zA-Z0-9_-]+', part) for part in parts) or out.resolve() != out:
		raise ValueError('use a new directory below your own _scratch folder')
	out.mkdir(parents=True, exist_ok=False)


def invoke(command, folder, log, timeout):
	env = dict(os.environ, TMP=str(folder), TEMP=str(folder), CL='', _CL_='', LINK='', _LINK_='')
	with log.open('ab') as output:
		try:
			return subprocess.run(command, cwd=folder, env=env, timeout=timeout, stdin=subprocess.DEVNULL, stdout=output,
				stderr=subprocess.STDOUT).returncode
		except subprocess.TimeoutExpired:
			return None


def save(path, summary):
	with path.open('x', encoding='utf-8', newline='\n') as file:
		json.dump(summary, file, indent=2)
		file.write('\n')


def commands(debug, sources):
	"""Library objects and the guards with the seam, the harness without it."""
	deps = root / 'vcpkg_installed/x64-windows-static'
	mode = ['/MTd', '/Od', '/D_DEBUG'] if debug else ['/MT', '/O2', '/Gy', '/DNDEBUG']
	flags = ['cl', '/nologo', '/c', '/MP2', '/std:c++latest', '/permissive-', '/utf-8', '/EHsc', '/W3', '/WX', '/sdl', *mode,
		'/DNOMINMAX', '/DUNICODE', '/D_UNICODE', '/D_LIB', f'/d1trimfile:{root}\\', '/I', 'source/flashgui', '/I', 'source/flashgui/include',
		'/I', deps / 'include']
	tests = ['/I', 'support', '/I', 'harness']
	link = ['link', '/nologo', '/WX', '/INCREMENTAL:NO', '/OPT:NOICF', f'/LIBPATH:{deps / ("debug/lib" if debug else "lib")}']
	libraries = [f'{name}.lib' for name in ('DirectX-Guids', 'd3d11', 'd3d12', 'dxgi', 'dxguid', 'dcomp', 'd3dcompiler', 'dwrite',
		'user32', 'gdi32', 'advapi32')]
	return [
		[*flags, *tests, '/bigobj', '/Foworker/', 'harness/cases.cpp', 'harness/trace.cpp', 'support/runner.cpp'],
		[*flags, *tests, '/Foworker/', '/FI', 'seam.h', 'harness/guards.cpp'],
		[*flags, '/Folibrary/', 'source/flashgui/shaders/quad_vs.c', 'source/flashgui/shaders/quad_ps.c'],
		[*flags, '/Folibrary/', '/I', '.', '/FI', 'harness/seam.h', *sources],
		[*link, '/OUT:worker.exe', 'worker/*.obj', 'library/*.obj', *libraries],
	]


def mutate(name, files):
	file, pattern, replacement = mutants[name]
	path = f'flashgui/{file}'
	if path not in files:
		raise ValueError(f'mutant {name} needs {path}')
	text, count = re.subn(pattern, replacement, files[path], flags=re.S if name == 'release' else 0)
	if count != 1 or text == files[path]:
		raise ValueError(f'mutant {name} changed {count} places')
	return path, text


def changed_harness(pinned):
	"""What of the harness and the shared runner is not as it was."""
	files = {**{f'harness/{name}': here / name for name in harness}, **{f'support/{name}': here.parent / name for name in support}}
	return [name for name, path in files.items() if digest(path) != pinned.get(name)]


def library_files(source):
	return sorted(path.relative_to(source).as_posix() for path in (source / 'flashgui').rglob('*')
		if path.suffix in ('.cpp', '.h', '.c') and not {'x64', '%AGENT_WORK%'} & set(path.relative_to(source).parts))


def build(args):
	source, out = (root / args.source).resolve(), root / args.out
	fresh(out)
	names = library_files(source)
	inputs, hashes = {}, {}
	summary = dict(configuration=args.configuration, mutant=args.mutant, inputs=inputs, sha256=hashes, stage='copy', exit=2)
	try:
		known = observed()
		texts = {}
		for name in names:
			data = (source / name).read_bytes()
			inputs[name] = hashlib.sha256(data).hexdigest()
			target = out / 'source' / name
			target.parent.mkdir(parents=True, exist_ok=True)
			target.write_bytes(data)
			if re.fullmatch(r'flashgui/(?!shaders|images)[\w/]+\.(cpp|h)', name):
				census(name, data.decode('utf-8-sig'), known)
			if re.fullmatch(r'flashgui/dx11_\w+\.cpp', name):
				texts[name] = data.decode('utf-8').replace('\r\n', '\n')
		if args.mutant:
			name, text = mutate(args.mutant, texts)
			(out / 'source' / name).write_text(text, encoding='utf-8')
			summary['mutated'] = name
		(out / 'harness').mkdir()
		for name in harness:
			shutil.copyfile(here / name, out / 'harness' / name)
			hashes[f'harness/{name}'] = digest(out / 'harness' / name)
		(out / 'support').mkdir()
		for name in support:
			shutil.copyfile(here.parent / name, out / 'support' / name)
			hashes[f'support/{name}'] = digest(out / 'support' / name)
		summary['stage'] = 'compile'
		log = out / 'compiler.log'
		for folder in ('library', 'worker'):
			(out / folder).mkdir()
		sources = [f'source/{name}' for name in names if re.fullmatch(r'flashgui/\w+\.cpp', name)]
		for command in commands(args.configuration == 'Debug', sources):
			if invoke(command, out, log, 300) != 0:
				raise ValueError('build failed or timed out; see compiler.log')
		hashes['worker.exe'] = digest(out / 'worker.exe')
		changed = [name for name, pin in inputs.items() if digest(source / name) != pin]
		if changed:
			raise ValueError(f'the source changed during the build: {changed}')
		summary.update(stage='built', exit=0)
	finally:
		save(out / 'build.json', summary)
	print(args.configuration, args.mutant or 'unchanged', 'built, no worker launched')
	return 0


def expected_finding(case):
	if case in violations:
		return violations[case]
	if case == 'guard_unobserved_interface':
		return 'unobserved_interface', 'guard'
	if case.startswith('guard_free_'):
		return free[case.removeprefix('guard_free_')], 'guard'
	if case.startswith('guard_'):
		return case.rsplit('_', 1)[1], 'guard'
	return None


def judge(case, code, log, trace):
	"""passed or found if the evidence is exactly what the case has to leave behind, otherwise why not."""
	lines = trace.splitlines()
	bad = [word for word in ('untracked', 'opaque', 'unknown_iid') if re.search(rf'\b{word}\b', trace)]
	if bad:
		return 'error', f'the trace has {", ".join(bad)} entries'
	finding = expected_finding(case)
	if code == 3 and f'SKIP {case}: ' in log:
		return 'skipped', ''
	if finding:
		line = f'FINDING case={case} call={finding[0]} scope={finding[1]} native=not_called'
		return ('found', '') if code == 42 and lines[-1:] == [line] and log.splitlines()[-1:] == [line] else ('failed', f'exit {code}, expected {line}')
	if code == 0 and lines[-1:] == ['END'] and f'PASS {case}\n' in log and not re.search(r'^(FINDING|UNSAFE|D3D11 #)', log, re.M):
		return 'passed', ''
	return 'failed', f'exit {code}: ' + ' | '.join(line for line in log.splitlines() if re.match('UNSAFE|FAIL|FINDING|D3D11 #|HRESULT', line))[:600]


def needs(case):
	"""A wrong device ends with REFUSED and exit 5, never with a window."""
	return 'device' if case == 'rules_allowed' or case.startswith('guard_') and not case.startswith('guard_IDXGISwapChain') else 'window'


def pins(harness):
	return {name: pin for name, pin in harness.items() if name != 'worker.exe'}


def usable(before, built):
	"""The kept recording that this build can be compared with. Debug and Release write the same traces."""
	folder = (root / before).resolve()
	side = json.loads((folder / 'summary.json').read_text(encoding='utf-8'))
	if not side['complete'] or side['exit'] != 0 or side['mutant']:
		raise ValueError(f'{before}: not a complete green run')
	if {path.stem: digest(path) for path in folder.glob('*.trace')} != {row['case']: row['sha256'] for row in side['results']}:
		raise ValueError(f'{before}: traces changed since the run')
	if pins(side['harness']) != pins(built['sha256']):
		raise ValueError(f'{before} was recorded by another harness, record it once more')
	return side


def report(found, total):
	for name, reason in found.items():
		print(name, reason)
	print(f'traces={total} identical={total - len(found)} different={len(found)}')
	return 1 if found else 0


def run(args):
	folder, out = (root / args.build).resolve(), root / args.out
	built = json.loads((folder / 'build.json').read_text(encoding='utf-8'))
	if built['exit'] != 0 or digest(folder / 'worker.exe') != built['sha256']['worker.exe']:
		raise ValueError('incomplete or changed build')
	changed = changed_harness(built['sha256'])
	if changed:
		raise ValueError(f'harness changed since the build: {", ".join(changed)}')
	listed = subprocess.run([folder / 'worker.exe', '--list'], capture_output=True, text=True, timeout=30, check=True).stdout.split()
	possible = [case for case in listed if not args.case or case in args.case]
	matrix = possible[:args.max]
	if args.case and len(possible) != len(args.case):
		raise ValueError('unknown case')
	before = usable(args.against, built) if args.against else None # before anything is started
	fresh(out)
	results = []
	summary = dict(configuration=built['configuration'], mutant=built['mutant'], inputs=built['inputs'], harness=built['sha256'],
		complete=not args.case and len(matrix) == len(possible), results=results, exit=2)
	try:
		with desktop_batch.c_batch(folder / 'worker.exe', out, len(matrix), limit=120, total=args.total) as batch:
			for case in matrix:
				log, trace = out / f'{case}.log', out / f'{case}.trace'
				code = batch.run(case, needs(case))
				text = trace.read_text(encoding='utf-8') if trace.is_file() else ''
				status, reason = judge(case, code, desktop_batch.without_adapters(log.read_text(encoding='utf-8', errors='replace').replace('\r\n', '\n')), text)
				results.append(dict(case=case, status=status, exit=code, lines=text.count('\n'), sha256=digest(trace) if trace.is_file() else None, reason=reason))
				if status not in ('passed', 'found') or args.case:
					print(built['configuration'], case, status, reason, flush=True)
		found = {row['status'] for row in results}
		summary['exit'] = 1 if found & {'failed', 'error'} else 3 if 'skipped' in found else 0
	finally:
		for status in statuses:
			summary[status] = sum(row['status'] == status for row in results)
		save(out / 'summary.json', summary)
		with (out / 'traces.sha256').open('x', encoding='ascii', newline='\n') as file:
			for path in sorted(out.glob('*.trace')):
				file.write(f'{digest(path)}  {path.name}\n')
		print(' '.join(f'{key}={summary[key]}' for key in (*statuses, 'exit')), 'traces', digest(out / 'traces.sha256'))
	if before and summary['exit'] == 0:
		found, total = differences(root / args.against, out, [row['case'] for row in results])
		return report(found, total)
	return summary['exit']


def differences(before, after, only=None):
	"""Names of the traces that differ or exist on one side only, each with its first differing line."""
	names = {f'{case}.trace' for case in only} if only else {path.name for folder in (before, after) for path in folder.glob('*.trace')}
	if not names:
		raise ValueError('no traces')
	found = {}
	for name in sorted(names):
		sides = [folder / name for folder in (before, after)]
		if not all(path.is_file() for path in sides):
			found[name] = 'missing on one side'
			continue
		a, b = [path.read_bytes() for path in sides]
		if a == b:
			continue
		a, b = a.decode().split('\n'), b.decode().split('\n')
		at = next((i for i, pair in enumerate(zip(a, b)) if pair[0] != pair[1]), min(len(a), len(b)))
		found[name] = f'line {at + 1}\n  before: {a[at] if at < len(a) else "(end)"}\n  after:  {b[at] if at < len(b) else "(end)"}'
	return found, len(names)


def stale(side, source):
	"""What a recorded run did not use in its present form."""
	files = {name: digest(source / name) for name in library_files(source)}
	changed = [name for name in sorted(files.keys() | side['inputs'].keys()) if files.get(name) != side['inputs'].get(name)]
	changed += changed_harness(side['harness'])
	return changed + ([f'mutant {side["mutant"]}'] if side['mutant'] else [])


def compare(args):
	before, after = [(root / path).resolve() for path in (args.before, args.after)]
	sides = [json.loads((path / 'summary.json').read_text(encoding='utf-8')) for path in (before, after)]
	if pins(sides[0]['harness']) != pins(sides[1]['harness']):
		raise ValueError('the two sides were recorded by different harnesses')
	if not all(side['complete'] and side['exit'] == 0 for side in sides) and not args.partial:
		raise ValueError('both sides need a complete green run, or --partial')
	if args.source:
		changed = stale(sides[1], (root / args.source).resolve())
		if changed:
			raise ValueError(f'AFTER was not recorded from {args.source}: {changed}')
		print('after matches', args.source)
	inputs = {name for side in sides for name in side['inputs'] if sides[0]['inputs'].get(name) != sides[1]['inputs'].get(name)}
	found, total = differences(before, after)
	print('inputs that differ:', ', '.join(sorted(inputs)) or 'none')
	return report(found, total)


def main(argv=None):
	parser = argparse.ArgumentParser(description=__doc__, allow_abbrev=False, formatter_class=argparse.RawDescriptionHelpFormatter)
	actions = parser.add_subparsers(dest='action', required=True)
	builder = actions.add_parser('build', allow_abbrev=False)
	builder.add_argument('source', type=Path)
	builder.add_argument('--configuration', choices=('Debug', 'Release'), required=True)
	builder.add_argument('--mutant', choices=mutants)
	builder.add_argument('--out', type=Path, required=True)
	runner = actions.add_parser('run', allow_abbrev=False)
	runner.add_argument('build', type=Path)
	runner.add_argument('--case', action='append')
	runner.add_argument('--max', type=int, help='only the first cases')
	runner.add_argument('--total', type=int, default=1800, help='seconds for all cases')
	runner.add_argument('--against', type=Path, metavar='BEFORE', help='kept traces of the accepted state: checked first, then compared, so nobody records it again')
	runner.add_argument('--out', type=Path, required=True)
	comparer = actions.add_parser('compare', allow_abbrev=False)
	comparer.add_argument('before', type=Path)
	comparer.add_argument('after', type=Path)
	comparer.add_argument('--source', type=Path, help='the tree that AFTER claims to be')
	comparer.add_argument('--partial', action='store_true', help='accept runs of single cases or with failures')
	args = parser.parse_args(argv)
	if args.action == 'build':
		if os.environ.get('VSCMD_ARG_TGT_ARCH') != 'x64':
			parser.error('run from an x64 Native Tools command prompt')
		return build(args)
	return run(args) if args.action == 'run' else compare(args)


if __name__ == '__main__':
	try:
		raise SystemExit(main())
	except (OSError, ValueError, subprocess.SubprocessError) as error:
		print(f'FAIL: {error}')
		raise SystemExit(2)
