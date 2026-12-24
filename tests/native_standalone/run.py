"""DX12 standalone fault controls. Run from the repository root with x64 vcvars64.

build SOURCE --configuration Debug|Release [--control NAME] --out DIR   (tool lock msbuild)
run DIR [--step 1..5] [--case NAME] [--max N] [--total SECONDS] --out RESULTS
watchdog DIR --out RESULTS                                              (about 75 s, also provokes three crashes)

SOURCE is the preserved _scratch/upload-candidate/source. The library sources are compiled unchanged from a private
copy; seam.h is force-included instead of editing call sites. For a candidate give another _scratch/<label>/source copy
and the independently reviewed SHA-256 of its inputs.tsv with --reviewed-inputs, and run it with --step: 1 and 2 are the
steps of slice 1a, 3, 4 and 5 mean after that step of slice 1b. Each one includes the cases before it.
--control patches the private copy with a stand-in from control.py.
"""

import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import sys

import control
import expected
import judge


here = Path(__file__).resolve().parent
sys.path.insert(0, str(here.parent))
import desktop_batch

root = here.parents[1]
baseline = root / '_scratch/upload-candidate/source'
manifest = '1a84887840b4fac71b29e345d9c598b8ddc690961f5a67d532e5c1cb7e957f19'
worker_units = ('cases.cpp', 'trace.cpp', 'vtable.cpp')
harness = ('run.py', 'judge.py', 'expected.py', 'control.py', 'control.h', 'test_run.py', *worker_units, 'trace.h', 'seam.h', 'vtable.h',
	'module.cpp', 'module.h', 'baseline.json', 'healthy.trace', 'exit_legacy.trace', 'exit_context.trace')
# the test runner is ours, not part of the library under test, so the current one is used with every source
support = ('runner.cpp', 'test.h', 'owned_process.h', 'desktop_batch.h', 'graphics_card.h')
traced = ('healthy', 'exit_legacy', 'exit_context')
# cases that must end unsafe: exit code and last line
rescues = {'watchdog': (43, 'UNSAFE case=watchdog site=watchdog opened the gate'), 'watchdog_hang': (43, 'UNSAFE case=watchdog_hang site=watchdog'),
	'crash_abort': (4, 'Test runner aborted'), 'crash_assert': (4, ''), 'crash_copy': (4, 'Test runner aborted')}

# a call the hooks cannot see would make a clean trace meaningless
unseen = re.compile(r'\b(WaitForSingleObjectEx|WaitForMultipleObjects\w*|MsgWait\w+|SignalObjectAndWait|CreateEvent(?:A|Ex\w*)|'
	r'CreateDXGIFactory1?|D3D12GetInterface|D3D11CreateDeviceAndSwapChain|SetThreadpoolWait\w*|RegisterWaitForSingleObject|NtClose|'
	r'DestroyWindowEx|ShowWindowAsync|AnimateWindow|SetWindowPos|SetWindowLongA|SetWindowLongPtrA|(?:Set|Reset|Pulse)Event|TryAcquireSRWLock\w+|LoadLibrary\w*|'
	r'FreeLibraryAndExitThread|this_thread::(?:get_id|sleep_\w+|yield)|SleepEx|SleepConditionVariable\w+|SwitchToThread|WaitOnAddress)\s*\(')
seen = {'CreateCommandQueue', 'CreateCommandAllocator', 'CreateCommandList', 'CreateFence', 'CreateCommittedResource',
	'CreateDescriptorHeap', 'CreateRootSignature', 'CreateGraphicsPipelineState', 'CreateShaderResourceView', 'CreateQueryHeap',
	'CreateSwapChainForHwnd', 'CopyBufferRegion', 'ResolveQueryData', 'Present', 'ResizeBuffers'}
# composition mode is not run, RTVs are read while recording, ComPtr::CopyTo goes through the hooked AddRef or QueryInterface
unused = {'CreateSwapChainForComposition', 'CreateTargetForHwnd', 'CreateVisual', 'CreateRenderTargetView', 'CopyTo'}
# records into a host's lists with calls the hooks do not know. so it is not linked, nor are the entry points that need it:
# a library window that reaches either one does not build
hosted = 'flashgui/dx12_hosted_backend.cpp'
hosted_only = (hosted, 'flashgui/hosted.cpp')


def read(path):
	if path.resolve(strict=True) != path or not path.is_file():
		raise ValueError(f'missing or redirected file: {path.name}')
	return path.read_bytes()


def digest(path):
	return hashlib.sha256(read(path)).hexdigest()


def census(name, text):
	if name == hosted:
		return
	code = re.sub(r'/\*.*?\*/', '', re.sub(r'//.*', '', text), flags=re.S)
	missed = set(unseen.findall(code))
	if name == 'flashgui/win32_input.cpp': # subclasses a host's window, never one of the library's own
		missed.discard('SetWindowLongPtrA')
	if name == 'flashgui/window_control.cpp': # setters and descriptors, the cases use the fixed window
		missed -= {'SetWindowPos'}
	if name == 'flashgui/window_frame.cpp': # asks for calls that older windows versions lack
		missed -= {'LoadLibraryExW'}
	if name == 'flashgui/frame_pacer.cpp': # the cases switch the pacing off
		missed -= {'MsgWaitForMultipleObjectsEx', 'SetEvent'}
	methods = set(re.findall(r'(?:->|\.)\s*((?:Create|Copy|Resolve|Present|ResizeBuffers|Execute(?:Bundle|Indirect))\w*)\s*\(', code))
	if 'D3D12' not in code: # DirectWrite has Create methods too
		methods = {method for method in methods if not method.startswith('Create')}
	missed |= methods - seen - unused
	if missed:
		raise ValueError(f'{name}: native calls the harness cannot observe: {sorted(missed)}')


def verify(source, reviewed=None):
	"""Pinned relative input names, digests and the reviewed manifest."""
	if source.resolve(strict=True) != source:
		raise ValueError('redirected source')
	if reviewed is None and source != baseline:
		raise ValueError('expected the preserved _scratch/upload-candidate/source copy')
	if reviewed is not None and (source == baseline or source.name != 'source' or source.parent.parent != root / '_scratch' or
		not re.fullmatch('[a-f0-9]{64}', reviewed)):
		raise ValueError('reviewed inputs require a distinct _scratch/<label>/source copy and a lowercase SHA-256')
	data = read(source.parent / 'inputs.tsv')
	if hashlib.sha256(data).hexdigest() != (reviewed or manifest):
		raise ValueError('unreviewed inputs.tsv')
	inputs = {}
	for row in data.decode('utf-8').splitlines():
		name, pin = row.split('\t')
		path = source / name
		if name in inputs or '..' in path.parts or not path.is_relative_to(source) or digest(path) != pin:
			raise ValueError(f'changed input: {name}')
		inputs[name] = pin
	if reviewed is None and len(inputs) != 107:
		raise ValueError('expected 107 distinct inputs')
	return inputs


def drift(inputs):
	"""Inputs whose live copy differs from the pinned one, for the report only."""
	return sorted(name for name, pin in inputs.items() if not (root / name).is_file() or digest(root / name) != pin)


def library_units(inputs):
	left_out = hosted_only if hosted in inputs else ()
	return [name for name in inputs if re.fullmatch(r'flashgui/\w+\.cpp', name) and name not in left_out], left_out


def fresh(out):
	scratch = root / '_scratch'
	parts = out.relative_to(scratch).parts
	preserved = r'night2|p03final|upload-.*|night-.*|completion-.*|standalone-(?:final|red|v2|v3|v4|v5|harness-.*)'
	if len(parts) < 2 or re.fullmatch(preserved, parts[0], re.I) or any(not re.fullmatch('[a-zA-Z0-9_-]+', part) for part in parts):
		raise ValueError('use a new directory below your own _scratch folder')
	if out.resolve() != out:
		raise ValueError('redirected output path')
	out.mkdir(parents=True, exist_ok=False)


def invoke(command, folder, log, timeout):
	env = dict(os.environ, TMP=str(folder), TEMP=str(folder), CL='', _CL_='', LINK='', _LINK_='')
	with log.open('ab') as output:
		try:
			return subprocess.run(command, cwd=folder, env=env, timeout=timeout, stdin=subprocess.DEVNULL,
				stdout=output, stderr=subprocess.STDOUT).returncode
		except subprocess.TimeoutExpired:
			return None


def save(path, summary):
	with path.open('x', encoding='utf-8', newline='\n') as file:
		json.dump(summary, file, indent=2)
		file.write('\n')
	with path.with_suffix('.sha256').open('x', encoding='ascii', newline='\n') as file:
		file.write(f'{digest(path)}  {path.name}\n')


def personal(data):
	"""Whether a binary names this checkout or the user's profile."""
	data = data.lower()
	return any(text.lower().encode(code) in data for text in (str(root), str(root).replace('\\', '/'), str(Path.home()))
		for code in ('ascii', 'utf-16-le'))


def abilities(text):
	"""Compile switches for the cases, from the public calls that the candidate's flashgui.h declares."""
	calls = dict(FGUI_HAS_RECOVERY='try_recover', FGUI_HAS_LIMITS='set_retention_limit')
	return [f'/D{switch}' for switch, call in calls.items() if re.search(fr'\b{call}\s*\(', re.sub(r'//.*|/\*[\s\S]*?\*/', '', text))]


def commands(debug, units, defines, switches=()):
	"""Library objects with the seam, harness objects without it, then the worker and the second linked copy."""
	deps = root / 'vcpkg_installed/x64-windows-static'
	mode = ['/MTd', '/Od', '/D_DEBUG'] if debug else ['/MT', '/O2', '/Gy', '/DNDEBUG']
	jobs = min(4, max(1, int(os.environ.get('PINNED_WORKERS') or 4)))
	flags = ['cl', '/nologo', '/c', f'/MP{jobs}', '/std:c++latest', '/permissive-', '/utf-8', '/EHsc', '/W3', '/WX', '/sdl', *mode,
		'/DNOMINMAX', '/DUNICODE', '/D_UNICODE', '/D_LIB', f'/d1trimfile:{root}\\', '/I', 'source/flashgui', '/I', 'source/flashgui/include',
		'/I', deps / 'include']
	link = ['link', '/nologo', '/WX', '/INCREMENTAL:NO', '/OPT:NOICF', f'/LIBPATH:{deps / ("debug/lib" if debug else "lib")}']
	libraries = [f'{name}.lib' for name in ('DirectX-Guids', 'd3d11', 'd3d12', 'dxgi', 'dxguid', 'dcomp', 'd3dcompiler', 'dwrite',
		'user32', 'gdi32', 'advapi32')]
	return [
		[*flags, *switches, '/Foworker/', '/I', 'support', *(f'harness/{name}' for name in worker_units), 'support/runner.cpp'],
		[*flags, *switches, '/Fomodule/', 'harness/module.cpp'],
		[*flags, '/Folibrary/', 'source/flashgui/shaders/quad_vs.c', 'source/flashgui/shaders/quad_ps.c'],
		[*flags, *defines, '/Folibrary/', '/I', '.', '/FI', 'harness/seam.h', *units],
		[*link, '/OUT:worker.exe', '/IMPLIB:worker.lib', 'worker/*.obj', 'library/*.obj', *libraries],
		[*link, '/DLL', '/OUT:copy.dll', 'module/*.obj', 'library/*.obj', 'worker.lib', *libraries],
	]


def build(args):
	source, out = root / args.source, root / args.out
	inputs = verify(source, args.reviewed_inputs)
	if args.control and args.reviewed_inputs:
		raise ValueError('--control patches the pinned baseline only')
	fresh(out)
	hashes = {}
	summary = dict(configuration=args.configuration, baseline=args.reviewed_inputs is None and not args.control, control=args.control,
		source=source.relative_to(root).as_posix(), manifest=args.reviewed_inputs or manifest, live_drift=drift(inputs), sha256=hashes,
		stage='copy', exit=2)
	try:
		patches = control.edits if args.control else {}
		for name in [name for name in inputs if name.startswith('flashgui/')]:
			data = read(source / name)
			if hashlib.sha256(data).hexdigest() != inputs[name]:
				raise ValueError(f'changed input: {name}')
			target = out / 'source' / name
			target.parent.mkdir(parents=True, exist_ok=True)
			if re.search(r'\.(cpp|h)$', name) and re.match(r'flashgui/(?!dx11|images|shaders)', name):
				census(name, data.decode('utf-8-sig'))
			if name in patches:
				text = patches[name](data.decode('utf-8-sig').replace('\r\n', '\n'))
				data = (control.damage(text, args.control) if name == control.damaged else text).encode('utf-8')
			target.write_bytes(data)
			hashes[f'source/{name}'] = hashlib.sha256(data).hexdigest()
		if args.control:
			(out / 'source/flashgui/control.h').write_bytes(read(here / 'control.h'))
			hashes['source/flashgui/control.h'] = digest(out / 'source/flashgui/control.h')
		(out / 'harness').mkdir()
		for name in harness:
			(out / 'harness' / name).write_bytes(read(here / name))
			hashes[f'harness/{name}'] = digest(out / 'harness' / name)
		(out / 'support').mkdir()
		for name in support:
			(out / 'support' / name).write_bytes(read(root / 'tests' / name))
			hashes[f'support/{name}'] = digest(out / 'support' / name)
		names, left_out = library_units(inputs)
		if not names:
			raise ValueError('no library sources')
		units = [f'source/{name}' for name in names]
		summary['not_linked'] = left_out
		summary['stage'] = 'compile'
		log = out / 'compiler.log'
		for folder in ('library', 'worker', 'module'):
			(out / folder).mkdir()
		switches = abilities(read(out / 'source/flashgui/include/flashgui.h').decode('utf-8-sig'))
		for command in commands(args.configuration == 'Debug', units, control.defines[args.control] if args.control else [], switches):
			if invoke(command, out, log, 300) != 0:
				if left_out and re.search(rb'\bLNK(2001|2019)\b', read(log)):
					raise ValueError(f'the library window needs {" or ".join(left_out)}; see compiler.log')
				raise ValueError('build failed or timed out; see compiler.log')
		hashes['compiler.log'] = digest(log)
		for name in ('worker.exe', 'copy.dll'):
			if personal(read(out / name)):
				raise ValueError(f'{name} contains a personal path')
			hashes[name] = digest(out / name)
		verify(source, args.reviewed_inputs)
		summary.update(stage='built', exit=0)
	finally:
		save(out / 'build.json', summary)
	print(args.configuration, 'built, no worker launched; live drift:', ', '.join(summary['live_drift']) or 'none')
	return 0


def load(folder):
	"""The build record and a check that nothing changed since."""
	recorded = read(folder / 'build.json')
	if read(folder / 'build.sha256').decode('ascii') != f'{hashlib.sha256(recorded).hexdigest()}  build.json\n':
		raise ValueError('changed build.json')
	built = json.loads(recorded)
	if built['exit'] != 0:
		raise ValueError('incomplete build')

	def check():
		for name, pin in built['sha256'].items():
			if digest(folder / name) != pin:
				raise ValueError(f'changed artifact: {name}')
		for name in harness:
			if digest(here / name) != built['sha256'][f'harness/{name}']:
				raise ValueError(f'harness changed since the build: {name}')

	check()
	return built, hashlib.sha256(recorded).hexdigest(), check


def trace_problem(trace, name, pinned, step):
	reference = read(here / f'{name}.trace')
	if pinned:
		return judge.order_problem(judge.without_limits(trace).decode('ascii').splitlines(), reference.decode('ascii').splitlines())
	return judge.order_problem(judge.native_order(trace), judge.native_order(reference)) or (judge.unasked_proof(trace) if step >= 2 else None)


def run(args):
	folder, out = root / args.build, root / args.out
	built, build_digest, check = load(folder)
	pinned = built['baseline']
	if pinned == (args.step is not None):
		raise ValueError('--step is for a candidate or a stand-in: the pinned library is judged case by case' if pinned else
			'a candidate needs --step')
	possible = [name for name in expected.selected(args.step or 2) if not built['control'] or name not in expected.counted]
	matrix = [args.case] if args.case else possible[:args.max]
	if not set(matrix) <= set(possible):
		raise ValueError('choose --case from: ' + ', '.join(possible))
	recorded = json.loads(read(here / 'baseline.json'))
	fresh(out)
	results, hashes = [], {'build.json': build_digest}
	summary = dict(configuration=built['configuration'], baseline=pinned, control=built['control'], step=args.step,
		manifest=built['manifest'], selected=matrix, results=results, sha256=hashes, stage='worker', exit=2)
	try:
		with desktop_batch.c_batch(folder / 'worker.exe', out, len(matrix), limit=75, total=args.total) as batch:
			for case in matrix:
				log, trace = out / f'{case}.log', out / f'{case}.trace'
				code = batch.run(case)
				text = desktop_batch.without_adapters(read(log).decode('utf-8', errors='replace'))
				step = args.step or expected.cases[case].step
				status, reasons = judge.classify(case, step, code, text)
				hashes[log.name] = digest(log)
				if trace.is_file():
					hashes[trace.name] = digest(trace)
					problem = trace_problem(read(trace), case, pinned, step) if case in traced and status == 'passed' else None
					if problem:
						status, reasons = 'error' if pinned else 'red', [f'native call order: {problem}']
					problem = judge.unbounded_wait(read(trace)) if status == 'passed' and step >= 3 else None
					if problem:
						status, reasons = 'red', [problem]
				elif status not in ('unsafe', 'timeout', 'crash', 'error', 'skipped'):
					status, reasons = 'error', ['no call trace']
				if pinned and status not in ('unsafe', 'timeout', 'crash', 'error', 'skipped'):
					problem = judge.baseline_problem(case, status, code, text, recorded)
					if problem:
						status, reasons = 'error', [*reasons, problem]
				results.append(dict(case=case, step=expected.cases[case].step, status=status, exit=code, log=log.name, reasons=reasons,
					markers=[line for line in text.splitlines() if judge.marked.match(line)]))
				print(built['configuration'], case, status, '; '.join(reasons) if status not in ('red',) or not pinned else '', flush=True)
				# an unproven end leaves nothing to compare the next case with
				if status in ('unsafe', 'timeout', 'crash'):
					break
		check()
		found = {row['status'] for row in results}
		complete = len(results) == len(matrix)
		if built['control'] in control.caught and not args.case:
			# a broken stand-in that nobody notices is a hole in the harness
			reds = {row['case'] for row in results if row['status'] == 'red'}
			summary['unnoticed'] = sorted(set(control.caught[built['control']]) - reds)
			if summary['unnoticed']:
				found.add('error')
				print('NOT NOTICED by', ', '.join(summary['unnoticed']))
		summary.update(stage='complete' if complete else 'stopped', exit=2 if found & {'unsafe', 'timeout', 'crash', 'error'} or not complete
			else 1 if found & {'red', 'unreached'} else 3 if 'skipped' in found else 0)
		return summary['exit']
	finally:
		for status in judge.statuses:
			summary[status] = sum(row['status'] == status for row in results)
		summary['not_run'] = len(matrix) - len(results)
		save(out / 'summary.json', summary)
		print(' '.join(f'{key}={summary[key]}' for key in (*judge.statuses, 'not_run', 'exit')))


def watchdog(args):
	"""Every way a broken worker ends must be unsafe and never a red or a skip, and the record says so."""
	folder, out = root / args.build, root / args.out
	built, build_digest, check = load(folder)
	fresh(out)
	results, hashes = [], {'build.json': build_digest}
	summary = dict(configuration=built['configuration'], results=results, sha256=hashes, exit=2)
	try:
		with desktop_batch.c_batch(folder / 'worker.exe', out, len(rescues), limit=75) as batch:
			for case, (want, last) in rescues.items():
				log = out / f'{case}.log'
				code = batch.run(case)
				text = desktop_batch.without_adapters(read(log).decode('utf-8', errors='replace'))
				lines = text.splitlines()
				# in Release the assertion is compiled out and the abort behind it ends the worker
				ends = lines[-1:] == [last] if last else judge.crashed(None, text)
				ok = code == want and ends and judge.classify('healthy', 1, code, text)[0] in ('unsafe', 'timeout') and not any(
					line.startswith(('FINDING', 'DRAINED', 'VERDICT', 'PASS', 'SKIP')) for line in lines)
				hashes[log.name] = digest(log)
				results.append(dict(case=case, exit=code, last=lines[-1] if lines else '', expected=ok))
				print(built['configuration'], case, f'exit={code}', 'as expected' if ok else 'UNEXPECTED', flush=True)
		check()
		summary['exit'] = 0 if all(row['expected'] for row in results) else 2
		return summary['exit']
	finally:
		save(out / 'summary.json', summary)


def main(argv=None):
	parser = argparse.ArgumentParser(description=__doc__, allow_abbrev=False, formatter_class=argparse.RawDescriptionHelpFormatter)
	actions = parser.add_subparsers(dest='action', required=True)
	builder = actions.add_parser('build', allow_abbrev=False)
	builder.add_argument('source', type=Path)
	builder.add_argument('--configuration', choices=('Debug', 'Release'), required=True)
	builder.add_argument('--reviewed-inputs', metavar='SHA256')
	builder.add_argument('--control', choices=control.defines)
	builder.add_argument('--out', type=Path, required=True)
	runner = actions.add_parser('run', allow_abbrev=False)
	runner.add_argument('build', type=Path)
	runner.add_argument('--step', type=int, choices=expected.steps)
	runner.add_argument('--case')
	runner.add_argument('--max', type=int, help='only the first cases')
	runner.add_argument('--total', type=int, default=3600, help='seconds for all cases')
	runner.add_argument('--out', type=Path, required=True)
	rescuer = actions.add_parser('watchdog', allow_abbrev=False)
	rescuer.add_argument('build', type=Path)
	rescuer.add_argument('--out', type=Path, required=True)
	args = parser.parse_args(argv)
	if args.action == 'build':
		if os.environ.get('VSCMD_ARG_TGT_ARCH') != 'x64':
			parser.error('run from an x64 Native Tools command prompt')
		return build(args)
	return run(args) if args.action == 'run' else watchdog(args)


if __name__ == '__main__':
	try:
		raise SystemExit(main())
	except (OSError, ValueError) as error:
		print(f'FAIL: {error}')
		raise SystemExit(2)
