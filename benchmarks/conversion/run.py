"""Collect or revalidate a fixed P04 recording study. Use lock cpu, 32 units for collection."""

import argparse
import csv
from functools import lru_cache
import json
import math
import os
from pathlib import Path
import platform
import random
import statistics
import struct
import subprocess
import sys
import time

import host_load as host
from build import dependency, digest, directory, indexes, inputs, library, root, scratch, tool, verify_archive

scales = ['100', '125', '150', '200']
legacy = 'qlcotf'
cells = legacy + 'QLCO1234T'
shapes = dict(zip(cells, 'qlcottqlcoqlcot'))


def require(ok, message):
	if not ok:
		raise ValueError(message)


def save(path, value):
	with path.open('x') as f:
		json.dump(value, f, indent=2)


def output(*args):
	return subprocess.check_output(args, text=True).strip()


def machine():
	return dict(os=platform.platform(), cpu=platform.processor(), processors=os.cpu_count(),
		font=digest(Path(os.environ['SystemRoot']) / 'Fonts/verdana.ttf'),
		revision=output('git', 'rev-parse', 'HEAD'), dirty=bool(output('git', 'status', '--short')),
		python=platform.python_version())


def schedule():
	rng = random.Random(403)
	arms = ['P100'] + [a + s for a in 'AB' for s in scales]
	groups = []
	for _ in range(4):
		rng.shuffle(arms)
		for i in rng.sample(range(9), 9):
			group = []
			for arm in arms[i:] + arms[:i]:
				order = list(legacy if arm[0] == 'P' else cells)
				rng.shuffle(order)
				group.append([arm, ''.join(order)])
			groups.append(group)
	return groups


@lru_cache(None)
def expected(shape):
	value = 14695981039346656037
	kind = 'qoc_l'.index(shape)
	for i in range(4096):
		x, y = 15 + i % 8 * 60, 15 + (i // 8) % 8 * 45
		params = [x, y, x + 30, y + 15] if shape == 'l' else [0] * 4
		bounds = [x - 2, y - 2, 34, 19] if shape == 'l' else [x, y, 30, 15]
		for byte in struct.pack('<10fI8f', *bounds, 0, 1.875 if shape in 'ol' else 0,
				1, 1, 1, 1, kind, 0, 0, 1, 1, *params):
			value = ((value ^ byte) * 1099511628211) % (1 << 64)
	return value


def parse(path, group, reference, validate=False):
	data = {}
	for arm, order in group:
		with (path / (arm + '.csv')).open(newline='') as f:
			rows = csv.DictReader(f)
			previous = 0
			for cell in order:
				key = arm + cell
				data[key] = []
				for i in range(2 if validate else 87):
					row = next(rows)
					require(row.pop('cell') == cell and row.pop('scale') == arm[1:], 'wrong job')
					v = {k: int(x) for k, x in row.items()}
					require(i == v['frame'] and v['hz'] > 0 and v['capacity'] >= 4096 * 76, 'bad frame')
					for field in ('hz', 'capacity', 'compiler'):
						require(reference.setdefault(field, v[field]) == v[field], field + ' changed')
					shape = shapes[cell]
					hash_value = reference.setdefault('text_hash', v['hash']) if shape == 't' else expected(shape)
					require(v['hash'] == hash_value, 'stream mismatch: ' + key)
					if previous or i or cell != order[0]:
						require(not v['allocs'] and not v['bytes'], 'steady allocation')
					elif not validate:
						require(v['allocs'] > 0 and v['bytes'] > 0, 'inactive counter')
					if validate:
						require(not v['start'] and not v['end'], 'timed preflight')
					else:
						require(previous <= v['start'] < v['end'], 'invalid ticks')
						previous = v['end']
						if i >= 24:
							data[key].append((v['end'] - v['start']) * 1e9 / v['hz'] / calls(key))
			require(next(rows, None) is None, 'extra rows')
	return data


def calls(key):
	return 256 if shapes[key[-1]] == 't' else 4096


def percentile(values, p):
	return sorted(values)[math.ceil(len(values) * p / 100) - 1]


def contrasts():
	for cell in legacy:
		yield 'A100' + cell, 'P100' + cell
	for scale in scales:
		for cell in cells:
			if scale != '100':
				yield 'A' + scale + cell, 'A100' + cell
		for desc, base in zip('QLCO1234TT1234', 'qlcoqlcotfQLCO'):
			yield 'A' + scale + desc, 'B' + scale + base


def summary(data, reference):
	def delta(left, right):
		values = sorted(statistics.median(g[left]) - statistics.median(g[right]) for g in data)
		return dict(median=statistics.median(values), lo=values[11], hi=values[24],
			p05=percentile(values, 5), p95=percentile(values, 95))

	result = dict(reference=reference, distributions={}, null={}, contrasts={})
	for key in sorted(data[0]):
		medians = [statistics.median(g[key]) for g in data]
		raw = [x for g in data for x in g[key]]
		result['distributions'][key] = dict(median=statistics.median(medians), p05=percentile(medians, 5),
			p95=percentile(medians, 95), frame_p50=statistics.median(raw), frame_p95=percentile(raw, 95),
			frame_p99=percentile(raw, 99), frame_max=max(raw), frames=len(raw), elapsed_ns=sum(raw) * calls(key))
		if key[0] == 'A':
			null = delta('B' + key[1:], key)
			null['floor'] = max(null['p95'] - null['p05'], abs(null['p05']), abs(null['p95']),
				1e9 / reference['hz'] / calls(key))
			result['null'][key[1:]] = null
	for left, right in contrasts():
		pair = delta(left, right)
		floor = max(result['null'][key[1:]]['floor'] for key in (left, right))
		pair.update(floor=floor, resolved=pair['lo'] > floor or pair['hi'] < -floor)
		result['contrasts'][left + '-' + right] = pair
	return result


study = directory('study03')
build_sha = 'fe26d1240338789ba065a631b48e486d1dabc9f08656013ebe2129f417006556'


def read(path):
	return json.loads(path.read_text())


def verify_frozen():
	# The build was made from live files; both archived copies must reproduce its exact inventories.
	manifest = study / 'build.json'
	require(digest(manifest) == build_sha, 'unexpected study03 build')
	pin = read(manifest)
	require(inputs() == pin['inputs'], 'build dependency changed')
	for arm, (label, sha) in indexes.items():
		index = root / '_scratch' / label / 'inputs.tsv'
		require(digest(index) == sha, 'inventory drift: ' + label)
		files = dict(row.split('\t') for row in index.read_text().splitlines())
		require(pin[arm] == files, 'build inventory mismatch')
		stage = study / arm
		newest = 0
		for name, expected_sha in files.items():
			require(digest(index.parent / 'source' / name) == expected_sha, 'snapshot drift: ' + name)
			if name.startswith('flashgui/'):
				require(digest(stage / name) == expected_sha, 'staged drift: ' + name)
				newest = max(newest, dependency(stage / name))
		verify_archive(stage, files, newest, dependency(stage / library))
	for name, sha in pin['products'].items():
		require(digest(study / name) == sha, 'product changed: ' + name)
	return pin['current']


def drift(files):
	changed = {}
	for name, sha in files.items():
		try:
			live = digest(root / name)
		except OSError:
			live = None
		if live != sha:
			changed[name] = live
	return changed


def launch(out, group, mode):
	out.mkdir()
	first = host.snapshot()
	children = []
	for arm, order in group:
		exe = study / ('before' if arm.startswith('P') else 'current') / 'x64/Release/conversion.exe'
		children.append(host.launch_child(exe, arm[1:], order, mode, out / (arm + '.csv')))
	record = host.interval(first, host.snapshot())
	record['children'] = children
	return record


def fingerprint(path):
	return {p.name: digest(p) for p in path.iterdir()}


def validate(path):
	group = schedule()[0]
	reference = {}
	record = launch(path, group, 'validate')
	parse(path, group, reference, True)
	save(path / 'load.json', record)
	return reference


compilers = {'msbuild', 'cl', 'link', 'clang', 'clang++', 'clang-cl', 'clangd', 'lld-link', 'c1xx'}


def loads(record, jobs):
	seconds = (record['end'] - record['start']) / 1e9
	require(seconds > 0 and len(record['lp']) == host.processors, 'invalid measurement window')
	require(len(record['children']) == jobs, 'missing child CPU')
	process = thread = 0
	for p, t in record['children']:
		require(p >= t >= 0, 'invalid process CPU')
		process += p
		thread += t
	require(not jobs or thread > 0, 'no primary CPU')
	busy = []
	total = []
	for idle, kernel, user in record['lp']:
		span = kernel + user
		require(min(idle, kernel, user) >= 0 and kernel >= idle, 'invalid processor counters')
		require(abs(span / 1e7 / seconds - 1) < 0.05, 'processor window mismatch')
		total.append(span)
		busy.append(span - idle)
	for ticks in record['jobs'].values():
		require(ticks >= 0, 'invalid process counters')
	external = (sum(busy) - process) / sum(total)
	local = (busy[host.pinned] - thread) / total[host.pinned]
	require(min(external, local) >= -0.05, 'excessive CPU subtraction')
	compiler = sum(v for k, v in record['jobs'].items() if k in compilers) / 1e7 / seconds
	return max(0, external), max(0, local), busy[smt] / total[smt], compiler


smt = 7
power = [1, 'f4627884-cdb5-4b06-a9d9-5a5e4e925e3c']
baseline_sha = '72125525b702125e1e567580a88fc39861a88e8232a165b6f32e8198d9a5fe71'
local_limit = 3 * 156250 / 10000000  # three observed accounting ticks per second
max_attempts = 3
max_rejects = 6
unsuitable = 4
exhausted = 5


def reasons(record, jobs=0):
	busy, local, sibling, compiler = loads(record, jobs)
	issues = []
	if record['power'] != [power, power]:
		issues.append('AC/power scheme changed')
	if busy >= .07:
		issues.append(f'external system {busy:.2%}')
	if local > local_limit:
		issues.append(f'LP6 {local:.2%}')
	if sibling > local_limit:
		issues.append(f'SMT sibling LP7 {sibling:.2%}')
	if compiler > .25:
		issues.append(f'compiler/clangd {compiler:.2f} LP')
	return issues


def refuse(records, jobs=0):
	issues = set()
	jobs_cpu = {}
	for r in records:
		issues.update(reasons(r, jobs))
		for name, ticks in r['jobs'].items():
			jobs_cpu[name] = jobs_cpu.get(name, 0) + ticks
	active = sorted(jobs_cpu, key=jobs_cpu.get, reverse=True)
	names = [name for i, name in enumerate(active) if i < 5 or name in compilers]
	print('UNSUITABLE:', '; '.join(sorted(issues)[:6]), '- active processes (not LP attribution):',
		', '.join(names) or 'not visible', flush=True)
	return unsuitable


def gate_passes(records, initial):
	quiet = []
	for r in records:
		require(950000000 <= r['end'] - r['start'] <= 1500000000, 'bad idle interval')
		quiet.append(not reasons(r))
	if initial:
		return len(quiet) == 12 and sum(quiet) >= 10 and all(quiet[-2:])
	return 1 <= len(quiet) <= 8 and quiet[-1] and not any(quiet[:-1])


def gate(initial):
	first = host.snapshot()
	records = []
	for _ in range(12 if initial else 8):
		time.sleep(1)
		last = host.snapshot()
		records.append(host.interval(first, last))
		first = last
		if not initial and gate_passes(records, False):
			break
	return records


def pins():
	require(digest(scratch / 'baseline.jsonl') == baseline_sha, 'load calibration changed')
	return dict(build=build_sha, baseline=baseline_sha, protocol=digest(scratch / 'protocol.md'),
		v2=digest(scratch / 'protocol-v2.md'), runner=digest(tool / 'run.py'), monitor=digest(tool / 'host_load.py'),
		groups=schedule())


def exhausted_at(attempt, rejects):
	return attempt >= max_attempts or rejects >= max_rejects


def read_attempt(path, index, attempt, group, reference, session):
	record = read(path / 'load.json')
	require((record['index'], record['attempt'], record['group'], record['session']) ==
		(index, attempt, group, session), 'attempt schedule or session drift')
	require(gate_passes(record['preflight'], True) and gate_passes(record['gate'], False), 'invalid entry gate')
	values = parse(path / 'raw', group, reference)
	rejected = bool(reasons(record['sample'], len(group)))
	return values, rejected


def history(out, meta):
	# Replay the contiguous journal. A torn, added or changed attempt is never silently retried.
	require(meta['pins'] == pins(), 'study drift')
	require(meta['validation'] == fingerprint(out / 'validation'), 'validation drift')
	groups = meta['pins']['groups']
	reference = {}
	parse(out / 'validation', groups[0], reference, True)
	session = digest(out / 'schedule.json')
	values = []
	attempt = rejects = 0
	attempts = sorted((out / 'attempts').iterdir())
	require(len(attempts) == len(list((out / 'tickets').iterdir())), 'attempt count changed')
	for ordinal, path in enumerate(attempts):
		index = len(values)
		require(index < len(groups) and not exhausted_at(attempt, rejects), 'attempt past cap')
		require(path.name == f'{ordinal:02}', 'missing or reordered attempt')
		require(read(out / 'tickets' / path.name) == [session, index, attempt], 'ticket mismatch')
		require(read(path / 'sealed.json') == dict(raw=fingerprint(path / 'raw'), load=digest(path / 'load.json')),
			'attempt hash mismatch')
		data, rejected = read_attempt(path, index, attempt, groups[index], reference, session)
		if rejected:
			attempt += 1
			rejects += 1
		else:
			values.append(data)
			attempt = 0
	return values, reference, attempt, rejects


def run_groups(out, meta, previous, preflight):
	values, reference, attempt, rejects = previous
	groups = meta['pins']['groups']
	session = digest(out / 'schedule.json')
	for index in range(len(values), len(groups)):
		if exhausted_at(attempt, rejects):
			return exhausted
		entry = gate(False)
		if not gate_passes(entry, False):
			save(out / f'wait-{time.time_ns()}.json', dict(preflight=preflight, gate=entry))
			return refuse(entry)
		group = groups[index]
		path = out / 'attempts' / f'{index + rejects:02}'
		save(out / 'tickets' / path.name, [session, index, attempt])
		path.mkdir()
		sample = launch(path / 'raw', group, 'time')
		save(path / 'load.json', dict(session=session, index=index, attempt=attempt, group=group,
			preflight=preflight, gate=entry, sample=sample))
		_, rejected = read_attempt(path, index, attempt, group, reference, session)
		save(path / 'sealed.json', dict(raw=fingerprint(path / 'raw'), load=digest(path / 'load.json')))
		print(f'group {index + 1}/36 attempt {attempt + 1}:', 'excluded' if rejected else 'kept', flush=True)
		if rejected:
			refuse([sample], len(group))
			return exhausted if exhausted_at(attempt + 1, rejects + 1) else unsuitable
		attempt = 0
	return 0


def finish(out, history_data, check):
	values, reference, _, rejects = history_data
	require(len(values) == 36, 'incomplete session')
	result = summary(values, reference)
	result['excluded'] = rejects
	result['artifacts'] = {p.relative_to(out).as_posix(): digest(p) for p in out.rglob('*')
		if p.is_file() and p.name != 'validated.json'}
	path = out / 'validated.json'
	if check or path.exists():
		require(result == read(path), 'results changed')
	else:
		save(path, result)
	print('validated', digest(path))


def collect(out, mode):
	files = verify_frozen()
	if mode == 'check':
		meta = read(out / 'schedule.json')
		finish(out, history(out, meta), True)
		return 0
	require(host.sibling() == smt, 'unexpected SMT topology')
	if mode == 'validate':
		path = scratch / f'validate-{time.time_ns()}'
		reference = validate(path)
		verify_frozen()
		print('untimed validation', path.name, reference, 'live drift:', drift(files))
		return 0
	if mode == 'collect' and out.exists():
		meta = read(out / 'schedule.json')
		previous = history(out, meta)
		if exhausted_at(*previous[2:]):
			return exhausted
		if len(previous[0]) == 36:
			finish(out, previous, False)
			return 0
	plan = pins()
	identity = machine()
	if mode == 'collect' and out.exists():
		require(meta['machine'] == identity, 'machine changed')
	preflight = gate(True)
	save(scratch / f'preflight-{time.time_ns()}.json', dict(pins=plan, machine=identity,
		live_drift=drift(files), samples=preflight))
	if not gate_passes(preflight, True):
		return refuse(preflight)
	print('suitable: entry preflight passed', flush=True)
	if mode == 'preflight':
		return 0
	require(mode == 'collect', 'unknown mode')
	if not out.exists():
		out.mkdir()
		(out / 'attempts').mkdir()
		(out / 'tickets').mkdir()
		validate(out / 'validation')
		meta = dict(pins=plan, machine=identity, live_drift=drift(files), validation=fingerprint(out / 'validation'))
		save(out / 'schedule.json', meta)
		previous = history(out, meta)
	status = run_groups(out, meta, previous, preflight)
	verify_frozen()
	require(machine() == identity and meta == read(out / 'schedule.json') and plan == pins(), 'session changed')
	save(out / f'stop-{time.time_ns()}.json', dict(status=status, live_drift=drift(files)))
	if not status:
		finish(out, history(out, meta), False)
	return status


def main():
	parser = argparse.ArgumentParser(description=__doc__, allow_abbrev=False)
	modes = parser.add_mutually_exclusive_group(required=True)
	for name in ('preflight', 'validate', 'collect', 'check'):
		modes.add_argument('--' + name, action='store_const', dest='mode', const=name)
	mode = parser.parse_args().mode
	status = collect(directory('session-v2'), mode)
	if status == exhausted:
		print('STOP: cumulative attempt cap reached. No more collection.')
	return status


if __name__ == '__main__':
	sys.exit(main())
