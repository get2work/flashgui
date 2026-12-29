"""DX12 call tracer. Run from the repository root with x64 vcvars64.

build SOURCE --configuration Debug|Release --out DIR   (tool lock msbuild)
run DIR [--case NAME] [--max N] [--total SECONDS] [--against BEFORE] --out RESULTS
compare BEFORE AFTER --source DIR
mutants DIR BEFORE [--mutant NAME] --out RESULTS

SOURCE is a tree with flashgui/. Its library sources are compiled unchanged from a private copy; seam.h is
force-included instead of editing call sites. compare refuses an AFTER that was not recorded from exactly the present files
of --source with the present harness. mutants changes one line at a time in the copy inside DIR, whose traces BEFORE has,
and compare has to notice each.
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
units = ('cases.cpp', 'trace.cpp')
harness = ('run.py', *units, 'trace.h', 'seam.h', 'methods.inl')
# the test runner is ours, not part of the library under test, so the current one is used with every source
support = ('runner.cpp', 'test.h', 'owned_process.h', 'desktop_batch.h', 'graphics_card.h')
statuses = ('passed', 'skipped', 'failed', 'error')

# a call the hooks cannot see would make a clean trace meaningless
unseen = re.compile(r'\b(WaitForSingleObjectEx|WaitForMultipleObjects\w*|MsgWait\w+|SignalObjectAndWait|SleepEx|SwitchToThread|CreateEvent(?:A|Ex\w*)|'
	r'WaitOnAddress|YieldProcessor|CreateWindow(?:A|ExA)|RegisterClass(?:A|W|ExA)|D3D11On12CreateDevice|D3D12GetInterface|D3D12GetDebugInterface|'
	r'D3D12CreateVersionedRootSignature\w*|DCompositionCreateDevice[23]|DXGIGetDebugInterface1?|CreateDXGIFactory1?|_beginthread\w*|CreateThread|'
	r'CreateRemoteThread\w*|LoadLibrary\w*|GetProcAddress|jthread|std::thread|std::async|sleep_for|sleep_until|ID3D12\w+[1-9]\w*)\s*[({>]')

# name: (pattern, replacement). exactly one place in the DX12 sources, wherever a refactoring moves it
mutants = {
	'order': (r'(\n[^\n]*->RSSetViewports\([^\n]*)(\n[^\n]*->RSSetScissorRects\([^\n]*)', r'\2\1'),
	'constants': (r'(XMMatrixOrthographicOffCenterLH\([^;]*, )1\.0f(\s*\))', r'\g<1>2.0f\2'),
	'table': (r'\? transparent_texture :', '? white_texture :'),
	'barrier': (r'(Transition\(\s*frame_target\.Get\(\),\s*D3D12_RESOURCE_STATE_PRESENT,\s*D3D12_RESOURCE_STATE_RENDER_TARGET)', r'\1, 0'),
	'view': (r'srv_desc\.Texture2D\.MipLevels = 1;', 'srv_desc.Texture2D.MipLevels = UINT(-1);'),
	'bytes': (r'memcpy\(upload_ptr \+ off, data, size_bytes\);', r'\g<0> upload_ptr[off] ^= 1;'),
	'late': (r'const HRESULT close_hr = cmd->Close\(\);', r'if (fr.upload_ptr) fr.upload_ptr[8] ^= 1; \g<0>'),
	'alignment': (r'(?m)^([ \t]*(?:const|static constexpr) size_t alignment = )16;$', r'\g<1>64;'),
	'growth': (r'upload_size \* 2\)', 'upload_size * 3)'),
	'value': (r'(\(std::max\)\(fence_value, m_fence_reserved\)) \+ 1', r'\1 + 2'),
	'signal': (r'(\n\tframe_target\.Reset\(\);)(\n\n[^\n]*\n\tconst HRESULT signal_hr = fr\.signal\([^\n]*)', r'\2\1'),
	'release': (r'(\n\tquad_ib\.Reset\(\);)(\n\tquad_vb\.Reset\(\);)', r'\2\1'),
	'topology': (r'D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST', 'D3D_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP'),
	'first': (r'(\bDrawIndexedInstanced\((?:6, draw_count, 0|indexed \? draw\.index_count : 6, draw_count, draw\.first_index), 0, )draw\.first_instance\);',
		r'\1draw.first_instance / 2);'),
	'scissor': (r'if \(first \|\| draw\.scissor != bound_scissor\)', 'if (true)'),
	'pipeline': (r'\n\s*\.set_cull_none\(\)', '\n'),
	'counter': (r'\+\+stats->m_texture_binds', 'stats->m_texture_binds += 2'),
}
mutant_cases = ('frames_external', 'frames_standalone', 'growth_window', 'replay_window')


def digest(path):
	return hashlib.sha256(path.read_bytes()).hexdigest()


def strip(text):
	return re.sub(r'/\*.*?\*/', '', re.sub(r'//[^\n]*', '', text), flags=re.S)


def observed():
	"""Every method name the hooks know."""
	text = (here / 'methods.inl').read_text(encoding='utf-8') + (here / 'trace.cpp').read_text(encoding='utf-8')
	return set(re.findall(r'\bOBSERVE\(I\w+, (\w+)\)', text))


def traced(name):
	"""The DX12 sources that the four present modes use. The hosted backend has its own tests."""
	return re.fullmatch(r'flashgui/dx12_(?!hosted)\w+\.(cpp|h)', name)


def census(name, text, known):
	"""Free functions that bypass seam.h, and methods no hook knows on COM pointers of the DX12 sources."""
	if re.fullmatch(r'flashgui/(dx11_\w+|hosted\w*|dx12_hosted\w*)\.(cpp|h)', name):
		return
	code = strip(text)
	missed = set(unseen.findall(code))
	if name in ('flashgui/renderer.cpp', 'flashgui/dx12_custody.cpp'): # GetDpiForWindow and the loader's state
		missed.discard('GetProcAddress')
	if name == 'flashgui/window_frame.cpp': # asks for calls that older windows versions lack
		missed -= {'GetProcAddress', 'LoadLibraryExW'}
	if name == 'flashgui/frame_pacer.cpp': # the cases switch the pacing off
		missed -= {'MsgWaitForMultipleObjectsEx'}
	if traced(name):
		missed |= {method for method in re.findall(r'->\s*([A-Z]\w+)\s*\(', code) if method not in known} - {'GetBufferPointer', 'GetBufferSize'}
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


def flags(debug):
	mode = ['/MTd', '/Od', '/D_DEBUG'] if debug else ['/MT', '/O2', '/Gy', '/DNDEBUG']
	return ['cl', '/nologo', '/c', '/MP2', '/std:c++latest', '/permissive-', '/utf-8', '/EHsc', '/W3', '/WX', '/sdl', *mode,
		'/DNOMINMAX', '/DUNICODE', '/D_UNICODE', '/D_LIB', f'/d1trimfile:{root}\\', '/I', 'source/flashgui', '/I', 'source/flashgui/include',
		'/I', root / 'vcpkg_installed/x64-windows-static/include']


def compile_worker(debug, names):
	return [*flags(debug), '/I', 'support', '/I', 'harness', '/bigobj', '/Foworker/', *names]


def compile_library(debug, names):
	return [*flags(debug), '/Folibrary/', '/I', '.', '/FI', 'harness/seam.h', *names]


def link(debug):
	deps = root / 'vcpkg_installed/x64-windows-static'
	libraries = [f'{name}.lib' for name in ('DirectX-Guids', 'd3d11', 'd3d12', 'dxgi', 'dxguid', 'dcomp', 'd3dcompiler', 'dwrite',
		'user32', 'gdi32', 'advapi32')]
	return ['link', '/nologo', '/WX', '/INCREMENTAL:NO', '/OPT:NOICF', f'/LIBPATH:{deps / ("debug/lib" if debug else "lib")}', '/OUT:worker.exe',
		'worker/*.obj', 'library/*.obj', *libraries]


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
	debug = args.configuration == 'Debug'
	summary = dict(configuration=args.configuration, inputs=inputs, sha256=hashes, stage='copy', exit=2)
	try:
		known = observed()
		for name in names:
			data = (source / name).read_bytes()
			inputs[name] = hashlib.sha256(data).hexdigest()
			target = out / 'source' / name
			target.parent.mkdir(parents=True, exist_ok=True)
			target.write_bytes(data)
			if re.fullmatch(r'flashgui/(?!shaders|images)[\w/]+\.(cpp|h)', name):
				census(name, data.decode('utf-8-sig'), known)
		(out / 'harness').mkdir()
		for name in harness:
			shutil.copyfile(here / name, out / 'harness' / name)
			hashes[f'harness/{name}'] = digest(out / 'harness' / name)
		(out / 'support').mkdir()
		for name in support:
			shutil.copyfile(here.parent / name, out / 'support' / name)
			hashes[f'support/{name}'] = digest(out / 'support' / name)
		summary['stage'] = 'compile'
		for folder in ('library', 'worker'):
			(out / folder).mkdir()
		for command in (
				compile_worker(debug, [*(f'harness/{name}' for name in units), 'support/runner.cpp']),
				[*flags(debug), '/Folibrary/', 'source/flashgui/shaders/quad_vs.c', 'source/flashgui/shaders/quad_ps.c'],
				compile_library(debug, [f'source/{name}' for name in names if re.fullmatch(r'flashgui/\w+\.cpp', name)]),
				link(debug)):
			if invoke(command, out, out / 'compiler.log', 600) != 0:
				raise ValueError('build failed or timed out; see compiler.log')
		hashes['worker.exe'] = digest(out / 'worker.exe')
		changed = [name for name, pin in inputs.items() if digest(source / name) != pin]
		if changed:
			raise ValueError(f'the source changed during the build: {changed}')
		summary.update(stage='built', exit=0)
	finally:
		save(out / 'build.json', summary)
	print(args.configuration, 'built, no worker launched')
	return 0


def judge(case, code, log, trace):
	"""passed if the evidence is exactly what a finished case leaves behind, otherwise why not."""
	bad = [word for word in ('untracked', 'opaque', 'unknown_iid') if re.search(rf'\b{word}\b', trace)]
	if bad:
		return 'error', f'the trace has {", ".join(bad)} entries'
	if code == 3 and f'SKIP {case}: ' in log:
		return 'skipped', ''
	if code == 0 and trace.splitlines()[-1:] == ['END'] and f'PASS {case}\n' in log and not re.search(r'^(UNSAFE|D3D12 #)', log, re.M):
		return 'passed', ''
	return 'failed', f'exit {code}: ' + ' | '.join(line for line in log.splitlines() if re.match('UNSAFE|FAIL|D3D12 #|HRESULT', line))[:600]


def built_worker(folder):
	built = json.loads((folder / 'build.json').read_text(encoding='utf-8'))
	if built['exit'] != 0 or digest(folder / 'worker.exe') != built['sha256']['worker.exe']:
		raise ValueError('incomplete or changed build')
	changed = changed_harness(built['sha256'])
	if changed:
		raise ValueError(f'harness changed since the build: {", ".join(changed)}')
	return built


def run_case(batch, case, out):
	log, trace = out / f'{case}.log', out / f'{case}.trace'
	code = batch.run(case)
	text = trace.read_text(encoding='utf-8') if trace.is_file() else ''
	status, reason = judge(case, code, desktop_batch.without_adapters(log.read_text(encoding='utf-8', errors='replace').replace('\r\n', '\n')), text)
	return dict(case=case, status=status, exit=code, lines=text.count('\n'), sha256=digest(trace) if trace.is_file() else None, reason=reason)


def usable(before, built):
	"""The kept recording that this build can be compared with."""
	side = recorded((root / before).resolve())
	if pins(side) != pins(dict(harness=built['sha256'])) or side['configuration'] != built['configuration']:
		raise ValueError(f'{before} was recorded by another harness or in another configuration, record it once more')
	return side


def report(found, total):
	for name, reason in found.items():
		print(name, reason)
	print(f'traces={total} identical={total - len(found)} different={len(found)}')
	return 1 if found else 0


def run(args):
	folder, out = (root / args.build).resolve(), root / args.out
	built = built_worker(folder)
	listed = subprocess.run([folder / 'worker.exe', '--list'], capture_output=True, text=True, timeout=30, check=True).stdout.split()
	possible = [case for case in listed if not args.case or case in args.case]
	matrix = possible[:args.max]
	if args.case and len(possible) != len(args.case):
		raise ValueError('unknown case')
	before = usable(args.against, built) if args.against else None # before anything is started
	fresh(out)
	results = []
	summary = dict(configuration=built['configuration'], inputs=built['inputs'], harness=built['sha256'], complete=not args.case and len(matrix) == len(possible),
		results=results, exit=2)
	try:
		with desktop_batch.c_batch(folder / 'worker.exe', out, len(matrix), limit=120, total=args.total) as batch:
			for case in matrix:
				row = run_case(batch, case, out)
				results.append(row)
				if row['status'] != 'passed' or args.case:
					print(built['configuration'], case, row['status'], row['reason'], flush=True)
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


def recorded(folder):
	"""The summary of a complete green run whose traces are still the ones it left."""
	side = json.loads((folder / 'summary.json').read_text(encoding='utf-8'))
	if not side['complete'] or side['exit'] != 0:
		raise ValueError(f'{folder.name}: not a complete green run')
	left = {path.stem: digest(path) for path in folder.glob('*.trace')}
	if left != {row['case']: row['sha256'] for row in side['results']}:
		raise ValueError(f'{folder.name}: traces changed since the run')
	return side


def pins(side):
	return {name: pin for name, pin in side['harness'].items() if name != 'worker.exe'}


def stale(side, source):
	"""What a recorded run did not use in its present form."""
	files = {name: digest(source / name) for name in library_files(source)}
	changed = [name for name in sorted(files.keys() | side['inputs'].keys()) if files.get(name) != side['inputs'].get(name)]
	return changed + changed_harness(side['harness'])


def compare(args):
	before, after = [(root / path).resolve() for path in (args.before, args.after)]
	if before == after:
		raise ValueError('BEFORE and AFTER are the same recording')
	sides = [recorded(path) for path in (before, after)]
	if pins(sides[0]) != pins(sides[1]):
		raise ValueError('the two sides were recorded by different harnesses')
	if sides[0]['configuration'] != sides[1]['configuration']:
		raise ValueError('the two sides have different configurations')
	changed = stale(sides[1], (root / args.source).resolve())
	if changed:
		raise ValueError(f'AFTER was not recorded from {args.source}: {changed}')
	print('after matches', args.source)
	inputs = {name for side in sides for name in side['inputs'] if sides[0]['inputs'].get(name) != sides[1]['inputs'].get(name)}
	found, total = differences(before, after)
	print('inputs that differ:', ', '.join(sorted(inputs)) or 'none')
	return report(found, total)


def mutate(name, files):
	pattern, replacement = mutants[name]
	places = [(file, *re.subn(pattern, replacement, text)) for file, text in files.items() if re.search(pattern, text)]
	if len(places) != 1 or places[0][2] != 1 or places[0][1] == files[places[0][0]]:
		raise ValueError(f'mutant {name} changes {[(file, count) for file, _, count in places]}')
	return places[0][:2]


def check_mutants(args):
	folder, before, out = (root / args.build).resolve(), (root / args.before).resolve(), root / args.out
	built, side = built_worker(folder), recorded(before)
	if side['inputs'] != built['inputs'] or side['harness'] != built['sha256']:
		raise ValueError('BEFORE was not recorded with this build')
	fresh(out)
	debug = built['configuration'] == 'Debug'
	files = {name: (folder / 'source' / name).read_text(encoding='utf-8') for name in built['inputs'] if traced(name)}
	results = []
	try:
		for name in args.mutant or mutants:
			work = out / name
			work.mkdir()
			changed, text = mutate(name, files)
			for part in ('source', 'harness', 'worker', 'library'):
				shutil.copytree(folder / part, work / part)
			(work / 'source' / changed).write_text(text, encoding='utf-8', newline='\n')
			names, commands = [changed], []
			if changed.endswith('.h'):
				names = [path for path in built['inputs'] if re.fullmatch(r'flashgui/\w+\.cpp', path) and
					'#include "dx12_' in (folder / 'source' / path).read_text(encoding='utf-8-sig')]
				commands.append(compile_worker(debug, ['harness/cases.cpp']))
			commands += [compile_library(debug, [f'source/{path}' for path in names]), link(debug)]
			for command in commands:
				if invoke(command, work, work / 'compiler.log', 600) != 0:
					raise ValueError(f'mutant {name} does not build')
			with desktop_batch.c_batch(work / 'worker.exe', work, len(mutant_cases), limit=120, injected=True) as batch:
				rows = [run_case(batch, case, work) for case in mutant_cases]
			found, _ = differences(before, work, mutant_cases)
			first = next(iter(found.items()), ('', 'NOT REPORTED'))
			results.append(dict(mutant=name, file=changed, reported=sorted(found), first=' '.join(first), cases=rows))
			print(name, changed, f'reported by {len(found)} of {len(mutant_cases)}:', *first, flush=True)
			for part in ('source', 'harness', 'worker', 'library'):
				shutil.rmtree(work / part)
		missed = [row['mutant'] for row in results if not row['reported']]
		print(f'mutants={len(results)} reported={len(results) - len(missed)} missed={missed}')
		return 1 if missed else 0
	finally:
		save(out / 'mutants.json', dict(configuration=built['configuration'], harness=built['sha256'], results=results))


def main(argv=None):
	parser = argparse.ArgumentParser(description=__doc__, allow_abbrev=False, formatter_class=argparse.RawDescriptionHelpFormatter)
	actions = parser.add_subparsers(dest='action', required=True)
	builder = actions.add_parser('build', allow_abbrev=False)
	builder.add_argument('source', type=Path)
	builder.add_argument('--configuration', choices=('Debug', 'Release'), required=True)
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
	comparer.add_argument('--source', type=Path, required=True, help='the tree that AFTER claims to be')
	mutator = actions.add_parser('mutants', allow_abbrev=False)
	mutator.add_argument('build', type=Path)
	mutator.add_argument('before', type=Path)
	mutator.add_argument('--mutant', action='append', choices=mutants)
	mutator.add_argument('--out', type=Path, required=True)
	args = parser.parse_args(argv)
	if args.action in ('build', 'mutants') and os.environ.get('VSCMD_ARG_TGT_ARCH') != 'x64':
		parser.error('run from an x64 Native Tools command prompt')
	return dict(build=build, run=run, compare=compare, mutants=check_mutants)[args.action](args)


if __name__ == '__main__':
	try:
		raise SystemExit(main())
	except (OSError, ValueError, subprocess.SubprocessError) as error:
		print(f'FAIL: {error}')
		raise SystemExit(2)
