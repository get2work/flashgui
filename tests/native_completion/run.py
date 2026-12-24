"""DX12 completion controls for the merged source of 2026-12-22 or, as history, night2. Run from the root with x64 vcvars64."""

import argparse
import importlib.util
import json
import os
from pathlib import Path
import re
import sys


here = Path(__file__).resolve().parent
sys.path.insert(0, str(here.parent))
import desktop_batch

root = here.parents[1]


def load(name, path):
	spec = importlib.util.spec_from_file_location(name, path)
	module = importlib.util.module_from_spec(spec)
	spec.loader.exec_module(module)
	return module


# share the resize launcher's pins, scratch guards, build flags and timeout handling
helper = here.parent / 'native_resize/run.py'
resize = load('native_resize_launcher', helper)
resize.here = here  # private module; compile this probe, not the resize probe

destinations = ('@vb', '@ib', '@white', '@transparent', '@image')
owned_targets = ('release', 'resize', 'shutdown', 'destroy')
external_targets = ('frame', 'slot', 'upload', 'explicit', 'recreate')
faults = ('healthy', 'signal', 'register', 'wait', 'early', 'removed')


def outcome(case, boundary):
	target, _, fault = case.partition('_')
	if target not in owned_targets + external_targets or fault not in faults:
		raise ValueError('unknown completion case')
	if (target == 'frame' and fault not in ('healthy', 'signal')) or (target == 'slot' and fault == 'signal'):
		raise ValueError('invalid completion fault')
	if not isinstance(boundary, str) or not re.fullmatch('[a-z][a-z0-9_]*', boundary):
		raise ValueError('invalid completion boundary')

	observed = 'unknown'
	diagnostic = None
	if fault == 'healthy':
		observed, result = 'complete', 'verified'
	elif fault in ('signal', 'register'):
		result = 'verified' if case == 'slot_register' else 'ignored'
		if fault == 'register':
			action = 'wait for the frame fence' if target == 'slot' else 'wait for the upload fence'
		else:
			fence = target if target in ('frame', 'upload') else 'flush'
			action = f'signal the {fence} fence'
		diagnostic = f'[flashgui] Failed to {action}, HRESULT: -2147467259'
	else:
		result = 'false_success'
		if fault == 'removed':
			observed = 'sentinel'
	if (result == 'verified') != (boundary == 'none'):
		raise ValueError('completion boundary contradicts result')

	return observed, result, diagnostic


def expectation(case, boundary):
	observed, result, diagnostic = outcome(case, boundary)
	injected = int(observed != 'complete')
	lines = [f'INJECT case={case}'] if injected else []
	if diagnostic:
		lines.append(diagnostic)
	lines.append(f'COMPLETION case={case} injected={injected} physical=1 observed={observed} result={result} boundary={boundary}')
	if result == 'verified':
		lines.extend([f'PASS {case}', 'Total: 1, passed: 1, failed: 0, skipped: 0'])
		return 0, lines
	return 42, lines


def classify(case, boundary, code, text):
	if code is None:
		return 'timeout'
	if 'UNSAFE' in text:
		return 'unsafe'
	if not text.endswith('\n'):
		return 'error'
	lines = text.replace('\r\n', '\n')[:-1].split('\n')
	# only known informational lines may precede the exact worker transcript
	owned = case.partition('_')[0] in owned_targets
	if not owned and lines and re.fullmatch(r'DX12 WARP Microsoft Basic Render Driver dpi=[1-9][0-9]* D3D layer=1 DXGI layer=1', lines[0]):
		lines.pop(0)
	if lines and lines[0] == '[Shader Loader] Bytecode loaded: VS=6536B PS=6592B':
		lines.pop(0)
	if (code == 3 and len(lines) == 2 and re.fullmatch(fr'SKIP {re.escape(case)}: [^:]+:[1-9][0-9]*: \S.*', lines[0])
		and lines[1] == 'Total: 1, passed: 0, failed: 0, skipped: 1'):
		return 'skipped'
	try:
		expected_code, expected = expectation(case, boundary)
	except ValueError:
		return 'error'
	if code != expected_code or lines != expected:
		return 'error'
	return 'passed' if code == 0 else 'failed'


class c_trace:
	def __init__(self, case):
		self.m_lines = []
		self.m_physical = 0
		self.m_target, self.m_fault = case.split('_')
		self.m_owned = self.m_target in owned_targets
		self.m_active = self.m_fault != 'healthy'
		self.m_failed = self.m_fault in ('signal', 'register')
		self.m_wake = self.m_fault in ('wait', 'early')
		self.m_register = self.m_wake or self.m_fault == 'register'
		self.m_counts = f'reads={int(self.m_fault != "signal")} registrations={int(self.m_register)} wakes={int(self.m_wake)}'

	def cover(self, site):
		self.m_physical += 1
		kind = 'after' if self.m_owned else 'site'
		self.m_lines.append(f'physical {kind}={site} queue=@queue fence=@proof Signal=S_OK '
			f'need={self.m_physical} done={self.m_physical} device=S_OK')

	def shown(self, value):
		return (1 << 64) - 1 if self.m_fault == 'removed' else value - 1


def owned_records(trace, case, boundary):
	add, cover = trace.m_lines.append, trace.cover
	target, fault = trace.m_target, trace.m_fault
	active, failed = trace.m_active, trace.m_failed

	def execute(name, command):
		cover(name + '_execute')
		add(f'list=@{command} Close=S_OK ExecuteCommandLists=returned')

	def draw(frame):
		add('bind slot=2 resource=@image heap=@srv gpu=@gpu')
		execute('frame', 'list')
		cover('frame_signal')
		add(f'frame slot=0 fence=@frame real_signal=0x00000000 value={frame}')
		if frame == 1:
			add('DX12 128x80 dpi=@dpi buffers=2 format=28 alpha=0 DXGI queue=1')
			add('adapter=Microsoft Basic Render Driver software=1 D3D layer=1')
		execute('host', 'temp')
		cover('host_signal')
		add('host fence=@temp real_signal=0x00000000 value=1')
		cover('present')
		add(f'frame={frame} slot=0 pixels={10240 if frame == 1 else 15360} exact=magenta Present=@present')

	def flush(ordinal, caller, action):
		buffers = 0 if ordinal == 2 and target == 'release' else 2
		credit = int(ordinal == 2 and target == 'destroy')
		image = '0000000000000000' if credit else '@image'
		retained = (f'retained queue=@queue chain=@chain device=@device buffers={buffers} frame=0 allocator=@allocator list=@list '
			f'heap=@heap map=@map cursor=76 retired=0 fence=@frame:{frames} event=@event samples=empty rtv=@rtv srv=@srv '
			f'image={image} credit={credit} pso=@pso root=@root vb=@vb ib=@ib upload_allocator=@upload_allocator '
			'upload_list=@upload_list upload_fence=@upload:{} upload_event=@upload_event physical={}')
		value = 4 + ordinal
		add(f'flush ordinal={ordinal} caller={caller} need={value + 1}')
		add(retained.format(value, trace.m_physical))
		if fault != 'signal':
			value += 1
			cover('flush_signal')
			add(f'flush real_signal=0x00000000 value={value}')
		if active:
			add(f'injection case={case} physical={trace.m_physical}')
		if fault == 'signal':
			add('flush real_signal=not_issued simulated_signal=0x80004005 counter=5')
		elif active:
			add(f'read real=6 simulated={trace.shown(value)} target=6 device=S_OK')
			if trace.m_register:
				hr = '0x80004005' if failed else '0x00000000'
				add(f'real_register=not_armed simulated_register={hr} event=@upload_event')
			if trace.m_wake:
				code = '0xffffffff' if fault == 'wait' else '0x00000000'
				add(f'real_wait=not_called simulated_wait={code} simulated_done=5 need=6')
		else:
			add(f'read real={value} exposed={value}')
		add(f'flush returned={str(not failed).lower()} counter={value} backend_{trace.m_counts} diagnostic={int(failed)}')
		add(retained.format(value, trace.m_physical))
		add(f'guard before={action} ordinal={ordinal} allowed={int(not active)}')

	add(f'case={case} WARP DIRECT creating_queue=@queue device=@device')
	add('generation=1 chain=@chain buffers=@buffer0,@buffer1 size=128x80')
	for i, dest in enumerate(destinations):
		slot = i - 2 if i >= 2 else 4294967295
		add(f'upload={i} staging=@temp destination={dest} slot={slot}')
		execute('upload', 'upload_list')
		cover('upload_signal')
		add(f'upload real_signal=0x00000000 value={i + 1}')
		add(f'read real={i + 1} exposed={i + 1}')
		if i >= 2:
			add(f'srv=@srv slot={slot} cpu=@cpu{slot} resource={dest}')
	frames = 1
	draw(frames)
	if target == 'resize':
		add('host poll requested=160x96 original=128x80')
	if target == 'destroy':
		add('deferred unload logical=dead pending=1 sampled_slot=2')
	caller, action = {'destroy': ('destroy_texture', 'texture_reset'), 'shutdown': ('shutdown', 'textures_clear')}.get(
		target, ('release_resources', 'back_buffers_clear'))
	if active and boundary != action:
		raise ValueError('wrong owned guard')
	flush(1, caller, action)
	if not active:
		if target == 'resize':
			cover('resize_buffers')
			add('generation=2 chain=@chain buffers=@buffer0,@buffer1 size=160x96')
			frames += 1
			draw(frames)
		flushes = 1 if target == 'shutdown' else 2
		if flushes == 2:
			flush(2, 'shutdown', 'textures_clear')
		for leaving in (0, 1):
			add(f'destructor leaving={leaving} member_release_proven=1 events_closed=3')
		add(f'healthy renderer_reset=1 caller_alive=1 draws={frames} flushes={flushes} debug_queues=clean')
	_, expected = expectation(case, boundary)
	add(next(line for line in expected if line.startswith('COMPLETION')))


def external_records(trace, case, boundary):
	add, cover = trace.m_lines.append, trace.cover
	target, fault = trace.m_target, trace.m_fault
	active, failed = trace.m_active, trace.m_failed

	def signal(kind, name, value, inject=False):
		fence = '@frame' if name == 'frame' else '@upload'
		if inject and fault == 'signal':
			add(f'synthetic Signal=E_FAIL kind={kind} fence={fence} real={value - 1} requested={value}')
			return value - 1
		cover(name + '-Signal')
		add(f'real Signal=S_OK fence={fence} done={value}')
		return value

	def wait(value, inject=False, frame=False):
		fence, event = ('@frame', '@event') if frame else ('@upload', '@upload_event')
		if not inject or fault != 'signal':
			shown = trace.shown(value) if inject else value
			add(f'read fence={fence} event={event} target={value} real={value} synthetic={int(inject)} shown={shown}')
			if inject and trace.m_register:
				hr = 'E_FAIL' if failed else 'S_OK'
				add(f'synthetic SetEventOnCompletion={hr} armed=0 event={event} shown={shown}')
			if inject and trace.m_wake:
				code = 4294967295 if fault == 'wait' else 0
				add(f'synthetic wake={code} event={event} real={value} still_incomplete={shown}')
		add(f'backend success={int(not failed)} {trace.m_counts}' if inject else 'backend success=1 reads=1 registrations=0 wakes=0')

	def upload(i):
		slot = i - 2 if i >= 2 else 4294967295
		add(f'upload ordinal={i + 1} slot={slot} staging=@temp destination={destinations[i]}')
		add('Close=S_OK kind=2 list=@upload_list')
		cover('upload-Execute')
		inject = i == 4 and active
		value = signal(2, 'upload', i + 1, inject)
		wait(value, inject)
		return value

	def host(site):
		add('Close=S_OK kind=0 list=@temp')
		cover('host-Execute')
		cover(site)
		if site == 'readback':
			add('exact readback=96x64')

	def retained():
		add(f'slot=0 allocator=@allocator list=@list fence=@frame:{point} event=@event heap=@heap map=@map cursor=76 retired=0 '
			'rtv=@rtv srv=@srv white=@white transparent=@transparent pso=@pso root=@root vb=@vb ib=@ib '
			f'upload=@upload:{value} event=@upload_event allocator=@upload_allocator list=@upload_list sample=@sample '
			f'readback=@readback tag={frames}:{next_upload} id={frames if point == frames else 0}')

	def record():
		nonlocal frames, point, next_upload
		if frames:
			retained()
		slot_fault = frames > 0 and target == 'slot' and active
		wait(point, slot_fault, frame=True)
		if slot_fault:
			if fault == 'register':
				add('attempt=2 slot=4294967295 issued=0 signal_error=0 present=0 skipped=1 resets=1 frames=1')
			return
		image = frames > 0 and target == 'upload'
		texture = '2 resource=@image' if image else '0 resource=@white'
		add(f'DrawIndexedInstanced slot=0 list=@list target=@target texture={texture}')
		add('Close=S_OK kind=1 list=@list')
		cover('frame-Execute')
		frames += 1
		next_upload = value + 1
		lost = frames == 2 and case == 'frame_signal'
		point = signal(1, 'frame', frames, lost)
		add(f'attempt={frames} slot=0 issued=1 signal_error={-2147467259 if lost else 0} present={int(not lost)} '
			f'skipped=0 resets={frames} frames={frames}')

	def flush(caller, inject=False):
		nonlocal value, flushes
		flushes += 1
		value = signal(3, 'flush', value + 1, inject)
		wait(value, inject)
		retained()
		add(f'flush caller={caller} ordinal={flushes}')

	cover('startup')
	for i in range(4):
		upload(i)
	value, frames, point, flushes, next_upload = 4, 0, 0, 0, 0
	host('clear')
	record()
	retained()
	retained()
	host('readback')
	if target in ('frame', 'slot'):
		record()
		if target == 'frame':
			retained()
			if active:
				retained()  # reacquire checks retention again before stopping
			else:
				record()
	elif target == 'upload':
		value = upload(4)
		if not active:
			host('clear')
			record()
			host('readback')
	elif target == 'explicit':
		flush(0, active)
	else:
		flush(1)
		cover('resize')
		cover('ResizeBuffers')
		flush(1, active)
	retained()
	if boundary != 'none':
		guard = {'frame': 'reacquire', 'slot': 'reset', 'upload': 'upload_unwind' if failed else 'publish_srv',
			'explicit': 'wait_return', 'recreate': 'create_targets'}
		if boundary != guard[target]:
			raise ValueError('wrong external guard')
		cover(boundary)
	else:
		cover('before-teardown')
		flush(0)
		flush(2)
		for event in ('event', 'other_event', 'upload_event'):
			add(f'closed event=@{event}')
		add(f'destruct events=3 flushes={flushes} frames={frames} uploads={5 if target == "upload" else 4}')
		cover('shutdown')


def trace_records(case, boundary):
	observed, result, _ = outcome(case, boundary)
	trace = c_trace(case)
	if trace.m_owned:
		owned_records(trace, case, boundary)
	else:
		external_records(trace, case, boundary)
		trace.m_lines.append(f'case={case} observed={observed} result={result} boundary={boundary} markers={trace.m_physical}')
	return trace.m_lines


# @names bind non-null worker identities across records; staging and host objects are temporary.
def valid_trace(case, boundary, data):
	if not data.endswith(b'\n') or not data.isascii():
		return False
	try:
		expected = trace_records(case, boundary)
	except ValueError:
		return False
	lines = data.decode('ascii').replace('\r\n', '\n')[:-1].split('\n')
	if len(lines) != len(expected):
		return False
	addresses, numbers, temporary = {}, {}, set()
	for line, record in zip(lines, expected):
		if '@' not in record:
			if line != record:
				return False
			continue
		if record.startswith('generation=2 '):
			for name in ('buffer0', 'buffer1'):
				del addresses[name]
		names = re.findall(r'@(\w+)', record)
		pattern = re.sub(r'@\w+', '([0-9A-Fa-fx]{1,20})', re.escape(record))
		match = re.fullmatch(pattern, line)
		if not match or len(set(match.groups())) != len(names):
			return False
		for name, value in zip(names, match.groups()):
			if name == 'present':
				if value not in ('0x00000000', '0x087a0001'):
					return False
			elif name in ('cpu0', 'cpu1', 'cpu2', 'gpu', 'dpi'):
				if not re.fullmatch('[1-9][0-9]*', value):
					return False
				number = int(value)
				if number >= 1 << (32 if name == 'dpi' else 64) or numbers.setdefault(name, number) != number:
					return False
			else:
				if not re.fullmatch('[0-9A-F]{16}', value) or not int(value, 16):
					return False
				if name not in addresses and value in addresses.values():
					return False
				if name == 'temp':
					temporary.add(value)
				elif addresses.setdefault(name, value) != value:
					return False
	# some persistent identities first appear after the temporary allocations
	if any(addresses[name] in temporary for name in ('queue', 'proof', 'frame', 'upload', 'list', 'upload_list')):
		return False
	return not numbers or 0 < numbers['cpu1'] - numbers['cpu0'] == numbers['cpu2'] - numbers['cpu1']


def verify(source, hashes, reviewed=None):
	archives = {}
	pins = resize.profile(source, reviewed)
	for configuration in resize.archives:
		archives[configuration] = resize.verify(source, configuration, reviewed)
		hashes[f'x64/{configuration}/flashgui.lib'] = pins['archives'][configuration]
	hashes['inputs.tsv'] = pins['manifest']
	return archives


def run(args, cases, module):
	source = root / args.source
	out = root / args.out
	work = resize.prepare(out)
	worker = 'owned_probe' if args.owned else 'probe'
	matrix = [args.case] if args.case else list(cases)
	results, hashes = [], {}
	summary = dict(source=source.parent.name, configuration=args.configuration, owned=args.owned, selected=matrix, sha256=hashes,
		results=results, stage='setup', exit=2)

	def invoke(command, log, timeout):
		try:
			return resize.invoke(command, work, log, timeout)
		finally:
			if log.is_file():
				hashes[log.name] = resize.digest(log)

	try:
		controls = {'../native_resize/run.py': helper, **{f'../{path.name}': path for path in resize.support}}
		for path in (here / 'run.py', Path(module.__file__), here / f'{worker}.cpp', here / f'{worker}.h'):
			controls[path.name] = path
		for name, path in controls.items():
			hashes[name] = resize.digest(path)
		archive = verify(source, hashes, args.reviewed_inputs)[args.configuration]
		summary['stage'] = 'instrument'
		try:
			units = list(module.instrument(source, work))
		finally:
			for path in sorted(work.rglob('*')):
				if path.is_file():
					name = path.relative_to(out).as_posix()
					controls[name] = path
					hashes[name] = resize.digest(path)
		if not units or any(path.parent != work or path.suffix != '.cpp' or not path.is_file() for path in units):
			raise ValueError('expected private implementation files')
		exe = work / f'{worker}.exe'
		if exe.exists():
			raise ValueError('unexpected prebuilt probe')
		summary['stage'] = 'compile'
		command = resize.compiler(source, work, archive, args.configuration == 'Debug', worker, units)
		try:
			summary['compiler_exit'] = invoke(command, out / 'compiler.log', 120)
		finally:
			if exe.is_file():
				hashes[f'work/{exe.name}'] = resize.digest(exe)
		if summary['compiler_exit'] != 0:
			raise ValueError('build failed or timed out; see compiler.log')
		if not exe.stat().st_size:
			raise ValueError('empty worker executable')
		verify(source, hashes, args.reviewed_inputs)
		for name, path in controls.items():
			if resize.digest(path) != hashes[name]:
				raise ValueError(f'changed build input: {name}')
		summary['stage'] = 'worker'
		with desktop_batch.c_batch(exe, out, len(matrix), limit=75, folder=work, injected=True) as batch:
			for case in matrix:
				if resize.digest(exe) != hashes[f'work/{exe.name}']:
					raise ValueError('worker executable changed')
				log = out / f'{case}.log'
				trace = work / f'{case}.trace'
				key = f'work/{trace.name}'
				try:
					if os.path.lexists(trace):
						raise ValueError(f'unexpected preexisting trace: {case}')
					code = batch.run(case)
				finally:
					if log.is_file():
						hashes[log.name] = resize.digest(log)
					if trace.is_file():
						hashes[key] = resize.digest(trace)
				text = desktop_batch.without_adapters(resize.read(log).decode('utf-8', errors='replace'))
				status = classify(case, cases[case], code, text)
				if status in ('passed', 'failed') and (key not in hashes or trace.stat().st_mtime_ns < exe.stat().st_mtime_ns
					or not valid_trace(case, cases[case], resize.read(trace))):
					status = 'error'
				results.append(dict(case=case, status=status, exit=code, log=log.name, trace=key if key in hashes else None,
					markers=[line for line in text.splitlines() if line.startswith(('INJECT', 'COMPLETION', 'UNSAFE'))]))
				print(args.configuration, case, status, flush=True)
				if status not in ('passed', 'failed'):
					summary['exit'] = 3 if status == 'skipped' else 2
					break
			else:
				summary['stage'] = 'complete'
				summary['exit'] = int(any(row['status'] == 'failed' for row in results))
		return summary['exit']
	finally:
		for status in ('passed', 'failed', 'unsafe', 'timeout', 'error', 'skipped'):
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
	parser.add_argument('--out', type=Path, required=True)
	parser.add_argument('--owned', action='store_true', help='run the separate owned-buffer controls')
	parser.add_argument('--reviewed-inputs', metavar='SHA256', help='digest of inputs.tsv of another frozen candidate')
	parser.add_argument('--case')
	args = parser.parse_args(argv)
	if os.environ.get('VSCMD_ARG_TGT_ARCH') != 'x64':
		parser.error('run from an x64 Native Tools command prompt')
	name = 'owned_instrument' if args.owned else 'instrument'
	module = load(name, here / f'{name}.py')
	cases = module.CASES
	targets = owned_targets if args.owned else external_targets
	names = {f'{target}_{fault}' for target in targets for fault in faults}
	if not args.owned:
		names -= {'slot_signal', 'frame_register', 'frame_wait', 'frame_early', 'frame_removed'}
	if not isinstance(cases, dict) or set(cases) != names:
		parser.error('incomplete or invalid case matrix')
	for case, boundary in cases.items():
		expectation(case, boundary)
	if args.case is not None and args.case not in cases:
		parser.error('choose --case from: ' + ', '.join(cases))
	return run(args, cases, module)


if __name__ == '__main__':
	try:
		raise SystemExit(main())
	except (OSError, ValueError) as error:
		print(f'FAIL: {error}')
		raise SystemExit(2)
