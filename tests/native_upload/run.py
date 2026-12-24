"""External DX12 upload controls. Run from the root with x64 vcvars64.

SOURCE is the merged source of 2026-12-22 (_scratch/merge1/source), another frozen candidate with --reviewed-inputs
SHA256 or, as history, the recorded upload-candidate. For a separate verify_clean copy under
_scratch/<new-label>/source, supply both independently reviewed archive hashes
with --reviewed-archives DEBUG_SHA256 RELEASE_SHA256. The same 107-file manifest
is mandatory; this is new evidence, not a replay of the recorded binaries.
"""

import argparse
from functools import cache
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import re
import sys

import instrument


here = Path(__file__).resolve().parent
sys.path.insert(0, str(here.parent))
import desktop_batch

root = here.parents[1]
helper = here.parent / 'native_resize/run.py'
spec = importlib.util.spec_from_file_location('native_resize_launcher', helper)
resize = importlib.util.module_from_spec(spec)
spec.loader.exec_module(resize)

candidate_dir = root / '_scratch/upload-candidate'
candidate_manifest = '1a84887840b4fac71b29e345d9c598b8ddc690961f5a67d532e5c1cb7e957f19'
candidate_archives = {
	'Debug': 'b6288b933db1d6b0bfe4b5fe44ea4373a2f33c492c8e1123b89223cf1faa2954',
	'Release': '8ac9352f0829e29f39b2bcdfe28306655e6074b69c1f547ef93d7b73d3c1d12a',
}

cases = ('healthy', 'update_only', 'allocator_reset', 'list_reset', 'normal_close', 'cleanup_close')
red = frozenset(cases[2:])
statuses = ('passed', 'red', 'unsafe', 'timeout', 'crash', 'error', 'skipped')


def transcript(case):
	if case not in cases:
		raise ValueError('invalid case')
	pair = 'allocator=@allocator list=@list'
	lines = [f'epoch=1 construction Close=S_OK {pair}', f'binding {pair} upload=@upload heap=@heap',
		'[Shader Loader] Bytecode loaded: VS=6536B PS=6592B']
	add = lines.append
	marker = 0

	def proof(site):
		nonlocal marker
		marker += 1
		add(f'proof after={site} queue=@queue fence=@proof Signal=S_OK reread={marker} device=S_OK')

	def signal(kind, value):
		proof('Signal')
		fence = 'upload' if kind == 'flush' else kind
		add(f'{kind} Signal=S_OK fence=@{fence} completed={value}')
		if fence == 'upload':
			add(f'wait completed={value}')

	def prepare(n):
		add(f'prepare ordinal={n} slot={n - 3 if n > 2 else 4294967295}')

	def upload(n, fault=None):
		inject = f'INJECT case={case} upload=6 {pair}'
		prepare(n)
		for obj in ('allocator', 'list'):
			if fault == obj + '_reset':
				add(inject)
				add(f'{obj} Reset=not_called shown=E_FAIL')
				add(f'[flashgui] Failed to reset the upload {obj}, HRESULT: -2147467259')
				return
			add(f'{obj} Reset=S_OK')
		if fault in ('cleanup_close', 'update_only'):
			add(inject)
			add('UpdateSubresources=not_called shown=0')
			add('[flashgui] Failed to record a texture upload, HRESULT: -2147467259')
			add('cleanup Close=S_OK shown=' + ('E_FAIL' if fault == 'cleanup_close' else 'S_OK'))
			return
		add('UpdateSubresources=nonzero' if n > 2 else 'CopyBufferRegion=returned')
		if fault == 'normal_close':
			add(inject)
			add('normal Close=S_OK shown=E_FAIL')
			add('[flashgui] Failed to close the upload list, HRESULT: -2147467259')
			return
		add('normal Close=S_OK shown=S_OK')
		proof('upload')
		signal('upload', n)
		if n > 2:
			add(f'SRV and texture slot={n - 3} resource=@texture{n - 3}')

	def draw(n):
		for kind, value in [('host', n * 2 - 1), ('frame', n), ('host', n * 2)]:
			proof(kind)
			signal(kind, value)
		add(f'readback exact=96x64 draws={n} debug=clean')

	for i in range(1, 6):
		upload(i)
	draw(1)
	proof('preflight')
	add(f'armed case={case} DIRECT upload=5 frame=1 host=2 live=1 free_slot=3')
	if case != 'healthy':
		upload(6, case)
		add('rejected handle=empty candidate=unchanged live=1 pending=0 executed=0 signal=0 wait=0 srv=0 texture=0')
	if case in red:
		prepare(6)
		add(f'UPLOAD case={case} result=would_reuse before=allocator_reset {pair} debug=clean')
		return 42, lines
	upload(6)
	draw(2)
	signal('flush', 7)
	signal('flush', 8)
	signal('host', 5)
	add(f'UPLOAD case={case} result=verified live=2 draws=2 teardown=clean')
	add(f'PASS {case}')
	add('Total: 1, passed: 1, failed: 0, skipped: 0')
	return 0, lines


def matches(actual, expected):
	if len(actual) != len(expected):
		return False
	addresses = {}
	for line, record in zip(actual, expected):
		if '@' not in record:
			if line != record:
				return False
			continue
		match = re.fullmatch(re.sub(r'@\w+', '([0-9A-F]{16})', re.escape(record)), line)
		if not match:
			return False
		for name, value in zip(re.findall(r'@(\w+)', record), match.groups()):
			if not int(value, 16) or addresses.setdefault(name, value) != value:
				return False
	return len(set(addresses.values())) == len(addresses)


@cache
def candidate():
	import expected
	if Path(expected.__file__).resolve() != here / 'expected.py':
		raise ValueError('unexpected transcript module')
	return expected


def classify(case, code, text, before=True):
	if code is None or 'FAIL upload exceeded 60 seconds' in text or 'site=proof timeout' in text:
		return 'timeout'
	if code < 0 or code >= 0x80000000:
		return 'crash'
	if 'UNSAFE' in text or code == 43:
		return 'unsafe'
	if case not in (cases if before else candidate().cases) or not text.endswith('\n'):
		return 'error'
	lines = text.replace('\r\n', '\n')[:-1].split('\n')
	if code == 3 and len(lines) == 2 and re.fullmatch(fr'SKIP {case}: gpu_fixture.cpp:[1-9][0-9]*: '
		r'(WARP adapter unavailable|DX12 WARP device unavailable|DX12 and DXGI debug layers required)', lines[0]) and (
		lines[1] == 'Total: 1, passed: 0, failed: 0, skipped: 1'):
		return 'skipped'
	if not re.fullmatch(r'DX12 WARP Microsoft Basic Render Driver dpi=[1-9][0-9]* D3D layer=1 DXGI layer=1', lines[0]):
		return 'error'
	if not before:
		if code != 0 or 'would_reuse' in text:
			return 'error'
		return 'passed' if candidate().matches(case, lines[1:]) else 'error'
	expected_code, expected = transcript(case)
	if code != expected_code or not matches(lines[1:], expected):
		return 'error'
	return 'red' if code == 42 else 'passed'


def current(source, reviewed_inputs):
	"""Pins of a source since slice 1a, or None for the recorded candidate."""
	if reviewed_inputs or source == root / '_scratch' / resize.merged['folder'] / 'source':
		return resize.profile(source, reviewed_inputs)
	return None


def verify_candidate(source, reviewed=None, reviewed_inputs=None):
	pins = current(source, reviewed_inputs)
	if pins:
		if reviewed is not None:
			raise ValueError('--reviewed-archives belongs to copies of the recorded candidate')
		for config in pins['archives']:
			resize.verify(source, config, reviewed_inputs)
		return pins['archives']
	archives = candidate_archives
	if reviewed is None:
		if source != candidate_dir / 'source':
			raise ValueError('expected the preserved _scratch/upload-candidate/source copy')
	else:
		if (source.name != 'source' or source.parent.parent != root / '_scratch' or
			not re.fullmatch('[a-zA-Z0-9][a-zA-Z0-9_-]*', source.parent.name) or
			source.parent.name.lower() in ('night2', 'upload-candidate')):
			raise ValueError('reviewed archives require a distinct _scratch/<new-label>/source copy')
		if len(reviewed) != 2 or not all(re.fullmatch('[a-f0-9]{64}', pin) for pin in reviewed):
			raise ValueError('expected both reviewed SHA-256 digests (lowercase Debug, Release)')
		if (reviewed[0] == reviewed[1] or any(pin in resize.archives.values() for pin in reviewed) or
			reviewed[0] == candidate_archives['Release'] or reviewed[1] == candidate_archives['Debug']):
			raise ValueError('conflicting archive identities')
		archives = dict(zip(('Debug', 'Release'), reviewed))
	if source.resolve(strict=True) != source:
		raise ValueError('redirected candidate copy')
	manifest = resize.read(source.parent / 'inputs.tsv')
	if hashlib.sha256(manifest).hexdigest() != candidate_manifest:
		raise ValueError('unreviewed candidate inputs.tsv')
	inputs = set()
	for row in manifest.decode('utf-8').splitlines():
		name, digest = row.split('\t')
		path = source / name
		if not path.is_relative_to(source) or '..' in path.parts or resize.digest(path) != digest:
			raise ValueError(f'changed input: {name}')
		inputs.add(path)
	if len(inputs) != 107:
		raise ValueError('expected 107 distinct candidate inputs')
	# reject extra local headers that could shadow a reviewed include
	directories = {path.parent for path in inputs}
	for directory in directories:
		for path in directory.iterdir():
			if path not in inputs and path not in directories and not (path.name == 'x64' and path.is_dir()):
				raise ValueError(f'unreviewed input: {path.name}')
	newest = max(path.stat().st_mtime_ns for path in inputs)
	for config in ('Debug', 'Release'):
		archive = source / 'x64' / config / 'flashgui.lib'
		if resize.digest(archive) != archives[config] or not archive.stat().st_size or archive.stat().st_mtime_ns < newest:
			raise ValueError(f'stale or changed {config} archive')
	return archives


def run(args):
	source = root / args.source
	out = root / args.out
	reviewed = args.reviewed_archives
	reviewed_inputs = getattr(args, 'reviewed_inputs', None)
	if args.before and (reviewed is not None or reviewed_inputs):
		raise ValueError('--reviewed-archives and --reviewed-inputs are candidate only')
	pins = None if args.before else current(source, reviewed_inputs)
	if out.is_relative_to(candidate_dir) or out.is_relative_to(source.parent):
		raise ValueError('use a new output directory outside the preserved source runs')
	available = cases if args.before else candidate().cases
	if not available or len(set(available)) != len(available) or (args.case is not None and args.case not in available):
		raise ValueError('invalid case selection')
	matrix = [args.case] if args.case else list(available)
	work = resize.prepare(out)
	results, hashes = [], {}
	materialization = 'night2' if args.before else pins['folder'] if pins else ('upload-candidate' if reviewed is None else 'reviewed-copy')
	summary = dict(configuration=args.configuration, before=args.before, materialization=materialization,
		build_only=args.build_only, selected=matrix,
		results=results, sha256=hashes, stage='setup', exit=2)
	inputs = {name: here / name for name in ('run.py', 'test_run.py', 'instrument.py', 'probe.cpp', 'probe.h')}
	inputs['../native_resize/run.py'] = helper
	inputs.update({f'../{path.name}': path for path in resize.support})
	if not args.before:
		inputs['expected.py'] = here / 'expected.py'

	def verify():
		if args.before:
			archives = resize.archives
			for config in archives:
				resize.verify(source, config)
		else:
			archives = verify_candidate(source, reviewed, reviewed_inputs)
		for name, path in inputs.items():
			if resize.digest(path) != hashes[name]:
				raise ValueError(f'changed input or artifact: {name}')
		return archives

	def invoke(command, log, timeout):
		try:
			return resize.invoke(command, work, log, timeout)
		finally:
			if log.is_file():
				inputs[log.name] = log
				hashes[log.name] = resize.digest(log)

	try:
		if Path(instrument.__file__).resolve() != inputs['instrument.py']:
			raise ValueError('unexpected instrumentation module')
		hashes.update({name: resize.digest(path) for name, path in inputs.items()})
		archives = verify()
		summary['source'] = source.relative_to(root).as_posix()
		archive = source / 'x64' / args.configuration / 'flashgui.lib'
		hashes['inputs.tsv'] = resize.manifest_sha256 if args.before else pins['manifest'] if pins else candidate_manifest
		hashes.update({f'x64/{config}/flashgui.lib': value for config, value in archives.items()})
		summary['stage'] = 'instrument'
		try:
			for name in ('probe.cpp', 'probe.h'):
				with (work / name).open('xb') as copy:
					copy.write(resize.read(inputs[name]))
			units = instrument.instrument(source, work, before=args.before)
		finally:
			for path in sorted(work.iterdir()):
				name = f'work/{path.name}'
				inputs[name] = path
				hashes[name] = resize.digest(path)
		if any(hashes[f'work/{name}'] != hashes[name] for name in ('probe.cpp', 'probe.h')):
			raise ValueError('changed staged worker')
		expected = ['flashgui.cpp', 'dx12_backend.cpp', 'gpu_fixture.cpp'] + ['dx12_custody.cpp'] * bool(pins)
		if units != [work / name for name in expected]:
			raise ValueError('unexpected implementation units')
		exe = work / 'probe.exe'
		if os.path.lexists(exe):
			raise ValueError('unexpected prebuilt worker')
		summary['stage'] = 'compile'
		resize.here = work
		command = resize.compiler(source, work, archive, args.configuration == 'Debug', 'probe', units)
		# __FILE__ and diagnostics should not depend on an absolute checkout path.
		command = [os.path.relpath(arg, work) if isinstance(arg, Path) else arg for arg in command]
		summary['compiler_exit'] = invoke(command, out / 'compiler.log', 120)
		if summary['compiler_exit'] != 0 or not exe.stat().st_size:
			raise ValueError('build failed or timed out; see compiler.log')
		inputs['work/probe.exe'] = exe
		hashes['work/probe.exe'] = resize.digest(exe)
		verify()
		if args.build_only:
			summary.update(stage='built', exit=0)
			print(args.configuration, 'built only, no GPU worker launched')
			return 0
		summary['stage'] = 'worker'
		with desktop_batch.c_batch(exe, out, len(matrix), limit=75, folder=work, injected=True) as batch:
			for case in matrix:
				if resize.digest(exe) != hashes['work/probe.exe']:
					raise ValueError('changed worker')
				log = out / f'{case}.log'
				code = batch.run(case)
				inputs[log.name] = log
				hashes[log.name] = resize.digest(log)
				text = desktop_batch.without_adapters(resize.read(log).decode('utf-8', errors='replace'))
				status = classify(case, code, text, before=args.before)
				results.append(dict(case=case, status=status, exit=code, log=log.name,
					markers=[line for line in text.splitlines() if line.startswith(('INJECT', 'UPLOAD', 'UNSAFE'))]))
				print(args.configuration, case, status, flush=True)
				if status not in ('passed', 'red'):
					summary['exit'] = 3 if status == 'skipped' else 2
					break
			else:
				verify()
				summary.update(stage='complete', exit=int(any(row['status'] == 'red' for row in results)))
		return summary['exit']
	finally:
		for status in statuses:
			summary[status] = sum(row['status'] == status for row in results)
		summary['not_run'] = len(matrix) - len(results)
		report = out / 'summary.json'
		with report.open('x', encoding='utf-8') as file:
			json.dump(summary, file, indent=2)
			file.write('\n')
		with (out / 'summary.sha256').open('x', encoding='ascii') as file:
			file.write(f'{resize.digest(report)}  summary.json\n')


def main(argv=None):
	parser = argparse.ArgumentParser(description=__doc__, allow_abbrev=False)
	parser.add_argument('source', type=Path)
	parser.add_argument('--configuration', choices=resize.archives, required=True)
	parser.add_argument('--before', action='store_true', help='run the pinned night2 negative controls instead of the candidate')
	parser.add_argument('--reviewed-archives', nargs=2, metavar=('DEBUG_SHA256', 'RELEASE_SHA256'),
		help='independently reviewed libraries for a separate candidate copy only')
	parser.add_argument('--reviewed-inputs', metavar='SHA256', help='digest of inputs.tsv of another frozen candidate since slice 1a')
	parser.add_argument('--out', type=Path, required=True)
	parser.add_argument('--case', help='run one case from the selected matrix')
	parser.add_argument('--build-only', action='store_true', help='compile and link without running any worker')
	args = parser.parse_args(argv)
	if os.environ.get('VSCMD_ARG_TGT_ARCH') != 'x64':
		parser.error('run from an x64 Native Tools command prompt')
	return run(args)


if __name__ == '__main__':
	try:
		raise SystemExit(main())
	except (OSError, ValueError) as error:
		print(f'FAIL: {error}')
		raise SystemExit(2)
