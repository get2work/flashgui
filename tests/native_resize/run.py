"""DX12 resize controls for the merged source of 2026-12-22 or, as history, night2. Run at the root with x64 vcvars64."""

import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import sys


here = Path(__file__).resolve().parent
sys.path.insert(0, str(here.parent))
import desktop_batch

root = here.parents[1]
manifest_sha256 = '0250a328beafd1a8dea8aa934e50e51ceeb55896e6142164bcf7d3b9043c41b9'
archives = {
	'Debug': '448f06e7410969b59b92bd313559c65ae40b815f522964488d4eabecfd7ffc7f',
	'Release': '14fecd623cbaf63edd40bf5f9167557995033f34de613f0753b3e14673263c0c',
}


# the present runner, not that of the frozen source: it keeps the workers off the graphics card
support = [here.parent / name for name in ('runner.cpp', 'desktop_batch.h', 'graphics_card.h', 'test.h')]

# the accepted source with phase 3 slice 1a, which left these modes as they were
merged = dict(folder='merge1', manifest='3dc354eda99f212c0f3bac38b752f37e46beb7eb7415ba8e4d58676024f9f573', count=262, archives={
	'Debug': '65f412c14e53d19a754c160440793f7f1bb2dc20f74e82700825dca221c7faa2',
	'Release': 'd6bad48a2f174219ad90a9c08f8a13ac953d481de3a59fe11ddc1b2684033a67',
})


def read(path):
	if path.resolve(strict=True) != path or not path.is_file():
		raise ValueError(f'missing or redirected file: {path.name}')
	return path.read_bytes()


def digest(path):
	return hashlib.sha256(read(path)).hexdigest()


def profile(source, reviewed=None):
	"""The pins of a source. reviewed: the manifest digest of another frozen candidate, whose archives are recorded instead of pinned."""
	if reviewed:
		if (source.name != 'source' or source.parent.parent != root / '_scratch' or source.parent.name in ('night2', merged['folder']) or
			not re.fullmatch('[a-f0-9]{64}', reviewed)):
			raise ValueError('a reviewed candidate needs its own _scratch/<label>/source and a lowercase SHA-256')
		return dict(folder=source.parent.name, manifest=reviewed, count=None,
			archives={name: digest(source / 'x64' / name / 'flashgui.lib') for name in archives})
	if source == root / '_scratch' / merged['folder'] / 'source':
		return merged
	return dict(folder='night2', manifest=manifest_sha256, count=105, archives=archives)


def verify(source, configuration, reviewed=None):
	pins = profile(source, reviewed)
	if source != root / '_scratch' / pins['folder'] / 'source' or source.resolve(strict=True) != source:
		raise ValueError('expected the preserved _scratch/merge1/source or _scratch/night2/source copy')
	manifest = read(source.parent / 'inputs.tsv')
	if hashlib.sha256(manifest).hexdigest() != pins['manifest']:
		raise ValueError('unreviewed inputs.tsv')
	inputs = set()
	for row in manifest.decode('utf-8').splitlines():
		name, expected = row.split('\t')
		path = source / name
		if not path.is_relative_to(source) or '..' in path.parts or digest(path) != expected:
			raise ValueError(f'changed input: {name}')
		inputs.add(path)
	if len(inputs) != (pins['count'] or len(manifest.splitlines())):
		raise ValueError(f'expected {pins["count"]} distinct inputs')
	# an extra local include can shadow a pinned header without changing its hash
	for directory in {path.parent for path in inputs}:
		for path in directory.iterdir():
			if path not in inputs and not path.is_dir():
				raise ValueError(f'unreviewed input: {path.name}')
	archive = source / 'x64' / configuration / 'flashgui.lib'
	# test harnesses were added to the merged tree after its build, the archive has only the library
	newest = max(path.stat().st_mtime_ns for path in inputs if pins['folder'] == 'night2' or path.is_relative_to(source / 'flashgui'))
	if digest(archive) != pins['archives'][configuration] or archive.stat().st_mtime_ns < newest:
		raise ValueError(f'stale or changed {configuration} archive')
	return archive


def prepare(out):
	scratch = root / '_scratch'
	parts = out.relative_to(scratch).parts
	if not parts or parts[0].lower() in ('night2', merged['folder']) or any(
		not re.fullmatch(r'[a-zA-Z0-9_-][a-zA-Z0-9_.-]*', part) or part.endswith('.') for part in parts):
		raise ValueError('use a new output directory under _scratch outside the preserved sources')
	if out.resolve() != out:
		raise ValueError('redirected output path')
	out.mkdir(parents=True, exist_ok=False)
	work = out / 'work'
	work.mkdir()
	return work


def compiler(source, work, archive, debug, worker, units):
	lib = source / 'flashgui'
	tests = source / 'tests'
	deps = root / 'vcpkg_installed/x64-windows-static'
	flags = ['/MTd', '/Od', '/D_DEBUG'] if debug else ['/MT', '/O2', '/DNDEBUG']
	if worker == 'owned_probe':
		flags.append('/DFLASHGUI_TEST_OWNED_PIXELS')
	link = ['/OPT:NOICF', '/OPT:NOREF'] if debug else ['/LTCG']
	return ['cl', '/nologo', '/std:c++latest', '/permissive-', '/utf-8', '/EHsc', '/W3', '/WX', '/sdl',
		*flags, '/DNOMINMAX', '/DUNICODE', '/D_UNICODE', '/I', work, '/I', here, '/I', lib, '/I', lib / 'include',
		'/I', tests, '/I', deps / 'include', here / f'{worker}.cpp', support[0], *units, '/link', *link, archive,
		f'/LIBPATH:{deps / ("debug/lib" if debug else "lib")}', 'DirectX-Guids.lib', 'd3d11.lib', 'd3d12.lib',
		'dxgi.lib', 'dxguid.lib', 'dcomp.lib', 'd3dcompiler.lib', 'dwrite.lib', 'user32.lib', 'gdi32.lib']


def invoke(command, work, log, timeout):
	env = dict(os.environ, TMP=str(work), TEMP=str(work), CL='', _CL_='', LINK='', _LINK_='')
	with log.open('xb') as output:
		try:
			return subprocess.run(command, cwd=work, env=env, timeout=timeout,
				stdout=output, stderr=subprocess.STDOUT).returncode
		except subprocess.TimeoutExpired:
			return None


reasons = {
	'rtv_heap': 'Failed to create RTV heap, HRESULT: -2147467259',
	'vector_growth': 'bad allocation',
	'slot_allocator': 'Failed to create command allocator',
	'slot_list': 'Failed to create command list',
	'slot_close': 'Failed to close the new command list',
	'slot_fence': 'Failed to create fence',
	'slot_heap': 'Failed to create upload heap',
	'slot_map': 'Failed to create upload heap',
	'slot_event': 'Failed to create fence event',
	'vs_blob': 'Failed to create a shader blob, HRESULT: 0x80004005',
	'ps_blob': 'Failed to create a shader blob, HRESULT: 0x80004005',
	'root_serialize': 'D3D12SerializeRootSignature(build_safe) failed',
	'root_create': 'CreateRootSignature(build_safe) failed',
	'input_layout': 'bad allocation',
	'input_layout_copy': 'bad allocation',
	'graphics_pso': 'Failed to create graphics pipeline state',
}


def fault_lines(case, count, pipeline=False):
	site = case.removeprefix('shutdown_').removeprefix('regrow_').removeprefix('combined_')
	if '_owned_' in site:
		site, suffix = site.split('_owned_', 1)
		if suffix.split('_')[0] != str(count):
			return None
		if site == 'assign':
			lines = ['inject assign']
			reason = 'bad allocation'
		elif re.fullmatch('get[0-2]', site) and int(site[-1]) < count:
			lines = [f'inject GetBuffer({site[-1]})']
			reason = f'Failed to get back buffer {site[-1]}, HRESULT: -2147467259'
		else:
			return None
	else:
		if site not in reasons:
			return None
		fmt = 87 if count == 2 or case.startswith('combined_') else 28
		lines = [f'inject={site} count={count} format={fmt}']
		reason = reasons[site]
		if site.startswith('root_'):
			lines.append('Failed to create root signature: ' + reason)
		if site == 'graphics_pso':
			lines.append('CreateGraphicsPipelineState failed, HRESULT: -2147467259')
		# since hosted slice D the layout is allocated inside the function whose failure create_pipeline reports
		if site in ('graphics_pso', 'input_layout_copy') or (pipeline and site == 'input_layout'):
			lines.append('Failed to create PSO for triangles: ' + reason)
	return lines + ['[flashgui] Failed to recreate the render targets: ' + reason]


def shutdown_lines(case, partial):
	"""What surrounds the fault block of an owned worker that ends without a retry."""
	site = case.removeprefix('shutdown_').split('_owned_')[0]
	gets = 0 if site == 'assign' else int(site[-1])
	end = 'abandon' if case == 'shutdown_get0_owned_2' else 'end'
	return ['flush=release value=6', f'skipped {end} generation=1 assigned={int(site != "assign")} gets={gets} reused_rtv_prefix={gets if partial else 0}',
		'flush=shutdown value=7', 'teardown complete caller=alive']


def classify(case, expected_slots, code, text, pipeline=False):
	if code is None:
		return 'timeout'
	lines = text.splitlines()
	markers = [line for line in lines if re.search(r'\b(PASS|FAIL|SKIP|RESIZE|UNSAFE)\b|\bTotal:', line)]
	if code == 1 and len(markers) == 1 and re.fullmatch('UNSAFE .+', markers[0]):
		return 'unsafe'
	if code not in (0, 1, 3) or expected_slots not in (2, 3) or 'UNSAFE' in text:
		return 'error'
	if len(markers) != (2 if code == 3 else 3) or lines[-len(markers):] != markers:
		return 'error'
	passed, failed, skipped = int(code == 0), int(code == 1), int(code == 3)
	if markers[-1] != f'Total: 1, passed: {passed}, failed: {failed}, skipped: {skipped}':
		return 'error'
	healthy = case.startswith('healthy_')
	trace = lines[:-len(markers)]
	if not healthy and not skipped:
		expected = fault_lines(case, expected_slots, pipeline)
		if not expected or expected[0] not in trace:
			return 'error'
		start = trace.index(expected[0])
		if trace[start:start + len(expected)] != expected:
			return 'error'
		around = trace[max(start - 1, 0):start] + [line for line in trace[start + len(expected):] if line]
		del trace[start:start + len(expected)]
	# only the exact fault block may contain a diagnostic
	diagnostic = r'\[flashgui\]|\b(inject|fail|failed|warn|warning|error|HRESULT|mismatch|exception|fatal)\b|(?:D3D|DXGI) #'
	if re.search(diagnostic, '\n'.join(trace), re.I):
		return 'error'
	if skipped:
		return 'skipped' if re.fullmatch(fr'SKIP {case}: [^:]+:[0-9]+: \S.*', markers[-2]) else 'error'
	match = re.fullmatch(f'RESIZE case={case} injected=([01]) partial=([01]) blocked=([01]) '
		r'retry=(verified|false_ready|rejected|shutdown) slots=([0-3])', markers[0])
	if not match:
		return 'error'
	injected, partial, blocked, retry, slots = match.groups()
	owned = '_owned_' in case
	shutdown = case.startswith('shutdown_')
	if injected != ('0' if healthy else '1') or blocked != injected or shutdown != (retry == 'shutdown'):
		return 'error'
	if int(slots) != (expected_slots if retry == 'verified' else 0):
		return 'error'
	if (healthy or owned) and not shutdown and retry != 'verified':
		return 'error'
	if owned and shutdown and around != shutdown_lines(case, partial == '1'):
		return 'error'
	red = partial == '1' or retry in ('false_ready', 'rejected')
	if failed:
		file = 'owned_probe.cpp' if owned else 'probe.cpp'
		check = '!t.m_partial' if owned else '!partial' if shutdown else '!partial && safe && verified == next.BufferCount'
		pattern = fr'FAIL {case}: {re.escape(file)}:[1-9][0-9]*: {re.escape(check)}'
		return 'failed' if red and not healthy and re.fullmatch(pattern, markers[-2]) else 'error'
	if red or markers[-2] != f'PASS {case}':
		return 'error'
	return 'passed'


def run(args, matrix, module):
	source = root / args.source
	archive = verify(source, args.configuration, args.reviewed_inputs)
	pins = profile(source, args.reviewed_inputs)
	out = root / args.out
	work = prepare(out)
	worker = 'owned_probe' if args.owned else 'probe'
	results, unexpected = [], []
	pipeline = (source / 'flashgui/dx12_pipeline.cpp').is_file()
	hashes = {'inputs.tsv': pins['manifest'], 'flashgui.lib': pins['archives'][args.configuration]}
	summary = dict(source=pins['folder'], configuration=args.configuration, owned=args.owned, selected=matrix, sha256=hashes, results=results,
		unexpected=unexpected, exit=1)
	try:
		hashes.update({f'../{path.name}': digest(path) for path in support})
		for name in ('run.py', 'owned_instrument.py' if args.owned else 'instrument.py', f'{worker}.cpp'):
			hashes[name] = digest(here / name)
		if (here / f'{worker}.h').exists():
			hashes[f'{worker}.h'] = digest(here / f'{worker}.h')
		units = module.instrument(source, work)
		for path in work.rglob('*'):
			if path.is_file():
				hashes[path.relative_to(out).as_posix()] = digest(path)
		exe = work / f'{worker}.exe'
		if exe.exists():
			raise ValueError('unexpected prebuilt probe')
		command = compiler(source, work, archive, args.configuration == 'Debug', worker, units)
		log = out / 'compiler.log'
		summary['compiler_exit'] = invoke(command, work, log, 120)
		hashes[log.name] = digest(log)
		if summary['compiler_exit'] != 0:
			raise ValueError('build failed or timed out; see compiler.log')
		verify(source, args.configuration, args.reviewed_inputs)
		if not exe.stat().st_size:
			raise ValueError('empty worker executable')
		hashes[f'work/{exe.name}'] = digest(exe)
		with desktop_batch.c_batch(exe, out, len(matrix), limit=75, folder=work, injected=True) as batch:
			for case in matrix:
				if digest(exe) != hashes[f'work/{exe.name}']:
					raise ValueError('worker executable changed')
				log = out / f'{case}.log'
				code = batch.run(case)
				hashes[log.name] = digest(log)
				text = desktop_batch.without_adapters(log.read_text(encoding='utf-8', errors='replace'))
				status = classify(case, 2 if case in module.FORMAT_CASES else 3, code, text, pipeline)
				markers = [line for line in text.splitlines() if line.startswith(('RESIZE', 'UNSAFE'))]
				results.append(dict(case=case, status=status, exit=code, log=log.name, markers=markers))
				print(args.configuration, case, status, flush=True)
				# a red that turns green, or fails in another way, needs a review just like a new red
				if status in ('passed', 'failed') and hasattr(module, 'expected'):
					found = re.search(r'partial=(.) .*retry=(\w+)', markers[0]).groups()
					if found != module.expected(case):
						unexpected.append(case)
						print(f'{case}: expected partial, retry = {module.expected(case)}', flush=True)
				if code not in (0, 1, 3):
					break
		passed = sum(r['status'] == 'passed' for r in results)
		skipped = sum(r['status'] == 'skipped' for r in results)
		failed = len(results) - passed - skipped
		summary.update(passed=passed, failed=failed, skipped=skipped, not_run=len(matrix) - len(results))
		print(f'passed={passed} failed={failed} skipped={skipped} not_run={summary["not_run"]} unexpected={len(unexpected)}')
		summary['exit'] = 2 if unexpected else 1 if failed or len(results) != len(matrix) else 3 if skipped else 0
		return summary['exit']
	finally:
		with (out / 'summary.json').open('x', encoding='utf-8') as file:
			json.dump(summary, file, indent=2)
			file.write('\n')


def main(argv=None):
	parser = argparse.ArgumentParser(description=__doc__, allow_abbrev=False)
	parser.add_argument('source', type=Path)
	parser.add_argument('--configuration', choices=archives, required=True)
	parser.add_argument('--out', type=Path, required=True)
	parser.add_argument('--owned', action='store_true', help='run the separate owned-buffer controls')
	parser.add_argument('--reviewed-inputs', metavar='SHA256', help='digest of inputs.tsv of another frozen candidate')
	parser.add_argument('--case')
	args = parser.parse_args(argv)
	if args.owned:
		import owned_instrument as module
	else:
		import instrument as module
	cases = module.CASES
	if not cases or len(set(cases)) != len(cases) or not module.FORMAT_CASES.issubset(cases) or any(
		not re.fullmatch('[a-z][a-z0-9_]*', name) for name in cases):
		parser.error('invalid case matrix')
	if args.case is not None and args.case not in cases:
		parser.error('choose --case from: ' + ', '.join(cases))
	if os.environ.get('VSCMD_ARG_TGT_ARCH') != 'x64':
		parser.error('run from an x64 Native Tools command prompt')
	return run(args, [args.case] if args.case else cases, module)


if __name__ == '__main__':
	try:
		raise SystemExit(main())
	except (OSError, ValueError) as error:
		raise SystemExit(f'FAIL: {error}')
