"""P01-006.b: print a frozen plan, or explicitly start, inspect or continue one session."""

import argparse
import csv
import hashlib
import io
import json
import os
from pathlib import Path
import random
import re
import subprocess
import sys
import tempfile
import time

from validate import present_stall, validate


control = 'ab_control.exe'
ticks = 'ab_ticks.exe'
plan_hashes = {
	1: '1414cea46b08863e3fb6db306629680b6b1ba0172c26643778620e285c7d6ae3',
	2: 'b27367c84915616d767ccb3be700d0cbaeaf21d0b1adad59da9c471832df877e',
}
protocol = dict(version='p01-ab-session-2', present_stall_ms=100, seed=42, loop_s=120, watchdog_s=180, process_s=300, session_s=1200)


def encode(value):
	return json.dumps(value, sort_keys=True, separators=(',', ':')).encode('ascii')


def digest(data):
	return hashlib.sha256(data).hexdigest()


def plan(session):
	jobs = []
	for backend in ('dx11', 'dx12'):
		for arm, stats, count in (('aa_off', '0000', 16), ('aa_on', '1111', 16),
				('ab_0110', '0110', 24), ('ab_1001', '1001', 24)):
			jobs.extend([(control, 'test_card', backend, arm, stats, '0000', 0)] * count)
		for delay in (5, 20, 200):
			for pattern in ('0110', '1001'):
				jobs.extend([(control, 'test_card', backend, f'pc{delay}_{pattern}', '0000', pattern, delay)] * 6)
	random.Random(session).shuffle(jobs)
	for workload in ('test_card', 'quads_large'):
		for backend in ('dx11', 'dx12'):
			jobs.append((ticks, workload, backend, 'ticks_' + workload, '1111', '0000', 0))

	counts = {}
	rows = []
	for order, (exe, workload, backend, arm, stats, delay, delay_ticks) in enumerate(jobs):
		key = backend, arm
		counts[key] = counts.get(key, 0) + 1
		run = f's{session}_{backend}_{arm}_{counts[key]:02d}'
		rows.append(dict(order=order, run=run, exe=exe, workload=workload, backend=backend,
			arm=arm, stats=stats, delay=delay, delay_ticks=delay_ticks))
	if digest(encode(rows)) != plan_hashes[session]:
		raise ValueError('shuffle differs from frozen schedule')
	return dict(protocol=protocol, session=session, jobs=rows)


def publish(path, data, deadline=None):
	# Unlike ordinary staging debris, an interrupted schedule link must block replay.
	schedule = path.name == 'schedule.csv'
	prefix = '.schedule-' if schedule else '.pending-'
	with tempfile.NamedTemporaryFile(dir=path.parent, prefix=prefix, delete=False) as file:
		file.write(data)
		file.flush()
		os.fsync(file.fileno())
	try:
		if deadline is not None and time.monotonic() >= deadline:
			raise ValueError(f'session_limit before {path.name} link')
		os.link(file.name, path)
	except (OSError, ValueError):
		os.unlink(file.name)
		raise
	if schedule and deadline is not None and time.monotonic() >= deadline:
		path.unlink()
		os.unlink(file.name)
		raise ValueError('session_limit during final schedule link')
	os.unlink(file.name)


def lock(file):
	# The OS releases this even if the supervisor dies. Never remove a stale lock file.
	if os.name == 'nt':
		import msvcrt
		msvcrt.locking(file.fileno(), msvcrt.LK_NBLCK, 1)
	else:
		import fcntl
		fcntl.flock(file, fcntl.LOCK_EX | fcntl.LOCK_NB)


def check_identity(identity):
	if not re.fullmatch(r'[A-Za-z0-9._-]{1,100}', identity['revision']):
		raise ValueError('invalid revision label')
	if identity[control] == identity[ticks] or not all(re.fullmatch('[0-9a-f]{64}', identity[k]) for k in (control, ticks)):
		raise ValueError('expected distinct lowercase SHA-256 digests')


def check_binary(directory, name, identity):
	path = directory / name
	if path.is_symlink() or not path.is_file() or digest(path.read_bytes()) != identity[name]:
		raise ValueError(f'{name}: missing or SHA-256 mismatch')
	return str(path.absolute())


def raw_hashes(out, job):
	result = {}
	for suffix in ('_meta.csv', '_ticks.csv'):
		path = out / (job['run'] + suffix)
		if path.exists():
			result[path.name] = digest(path.read_bytes())
	return result


def launch(binary, out, job, revision, timeout):
	command = [binary, '--backend', job['backend'], '--workload', job['workload'], '--out', os.path.relpath(out),
		'--run', job['run'], '--stats', job['stats'], '--seed', str(protocol['seed']), '--revision', revision]
	if job['delay_ticks']:
		command.extend(['--delay', job['delay'], '--delay-ticks', str(job['delay_ticks'])])
	command.append('--hardware') # last, the program insists on it
	start = time.monotonic_ns()
	try:
		done = subprocess.run(command, capture_output=True, timeout=timeout, shell=False)
		lines = (done.stdout + done.stderr).decode('utf-8', 'replace').splitlines()
		code, last = done.returncode, lines[-1] if lines else ''
		status = 'nonzero' if code else 'exited_zero'
	except subprocess.TimeoutExpired:
		status = 'session_limit' if timeout < protocol['process_s'] else 'timeout'
		code, last = None, status
	except OSError as error:
		status, code, last = 'launch_error', None, f'OS error {error.errno}'
	return dict(status=status, exit_code=code, last_line=last, wall_ns=time.monotonic_ns() - start)


def check_outputs(out, job, revision, counters):
	stall = None
	local = counters.copy()
	try:
		stall = present_stall(out, job)
		validate(out, job, revision, local)
	except OSError as error:
		return stall, f'cannot read {Path(error.filename).name}' if error.filename else 'read failure'
	except (ValueError, csv.Error) as error:
		return stall, str(error)
	counters.update(local)
	return stall, None


def check_result(result):
	status, code, wall = result['status'], result['exit_code'], result['wall_ns']
	if (status not in ('exited_zero', 'nonzero', 'session_limit', 'process_limit', 'timeout', 'launch_error', 'interrupted')
			or (code is not None and type(code) is not int)
			or (status == 'exited_zero' and (code != 0 or wall >= protocol['process_s'] * 10**9))
			or (status == 'nonzero' and not code)
			or (status in ('timeout', 'launch_error', 'interrupted') and code is not None)
			or (status == 'interrupted' and wall is not None)
			or (status != 'interrupted' and (type(wall) is not int or wall < 0))
			or not isinstance(result['last_line'], str)):
		raise ValueError('invalid process outcome')


def failed(result):
	return (result['status'] != 'exited_zero' or result['exit_code'] != 0
		or result['stall'] is not None or result['invalid'] is not None)


def finish(out, job, start, result, revision, counters):
	stall, invalid = check_outputs(out, job, revision, counters)
	result.update(start_sha256=digest(encode(start)), outputs=raw_hashes(out, job), stall=stall, invalid=invalid)
	publish(out / (job['run'] + '.result.json'), encode(result))
	return result


def replay(out, manifest, resume):
	# Refuse gaps and orphan files instead of guessing what ran from the CSVs.
	files = set()
	for path in out.iterdir():
		if path.is_symlink() or not path.is_file():
			raise ValueError(f'unexpected entry: {path.name}')
		if not path.name.startswith('.pending-'):
			files.add(path.name)
	files -= {'manifest.json', 'writer.lock'}
	previous = digest(encode(manifest))
	history = []
	counters = {}
	revision = manifest['identity']['revision']
	for job in manifest['jobs']:
		name = job['run']
		if name + '.start.json' not in files:
			break
		if history and history[-1][1] is None:
			raise ValueError('missing earlier result')
		start_path = out / (name + '.start.json')
		files.remove(start_path.name)
		data = start_path.read_bytes()
		start = json.loads(data)
		if (encode(start) != data or start['run'] != name or start['previous'] != previous
				or type(start['started_ns']) is not int or start['started_ns'] <= 0
				or type(start['resumed']) is not bool or not 0 <= start['first'] <= job['order']
				or (not start['resumed'] and start['first'] != 0)
				or start['diagnostic'] is not (start['resumed'] or start['max_jobs'] is not None)):
			raise ValueError(f'{name}: inconsistent start')
		hashes = raw_hashes(out, job)
		files -= hashes.keys()
		result_path = out / (name + '.result.json')
		result = None
		if result_path.name in files:
			files.remove(result_path.name)
			data = result_path.read_bytes()
			result = json.loads(data)
			check_result(result)
			if encode(result) != data or result['start_sha256'] != digest(encode(start)) or result['outputs'] != hashes:
				raise ValueError(f'{name}: record or output changed')
			if (result['stall'], result['invalid']) != check_outputs(out, job, revision, counters):
				raise ValueError(f'{name}: inconsistent validation record')
			previous = digest(data)
		history.append((start, result))
	if len(history) == len(manifest['jobs']) and history[-1][1] is not None:
		files -= {'schedule.csv', 'completion.json'}
	if files:
		raise ValueError(f'unclaimed or out-of-order evidence: {min(files)}')
	if history and history[-1][1] is None:
		start = history[-1][0]
		job = manifest['jobs'][len(history) - 1]
		if not resume:
			stall, _ = check_outputs(out, job, revision, counters)
			raise ValueError(f"{start['run']}: interrupted, no committed result; stall={stall}")
		result = finish(out, job, start, dict(status='interrupted', exit_code=None, last_line='', wall_ns=None),
			revision, counters)
		history[-1] = start, result
	return history, counters


def collect(args, out, manifest, history, counters, deadline):
	identity = manifest['identity']
	first = len(history)
	limit = args.max_jobs or len(manifest['jobs'])
	for job in manifest['jobs'][first:first + limit]:
		binary = check_binary(args.bin_dir, job['exe'], identity)
		previous = digest(encode(history[-1][1] if history else manifest))
		if time.monotonic() >= deadline:
			break
		start = dict(run=job['run'], previous=previous, started_ns=time.time_ns(),
			diagnostic=bool(args.resume or args.max_jobs), resumed=args.resume, first=first, max_jobs=args.max_jobs)
		publish(out / (job['run'] + '.start.json'), encode(start))
		remaining = deadline - time.monotonic()
		if remaining <= 0:
			result = dict(status='session_limit', exit_code=None, last_line='', wall_ns=0)
		else:
			result = launch(binary, out, job, identity['revision'], min(protocol['process_s'], remaining))
			if time.monotonic() >= deadline:
				result['status'] = 'session_limit'
			elif result['wall_ns'] >= protocol['process_s'] * 10**9:
				result['status'] = 'process_limit'
		finish(out, job, start, result, identity['revision'], counters)
		history.append((start, result))
		print(job['order'], job['run'], result['status'], result['exit_code'], flush=True)
		if failed(result):
			break


def audit(out, manifest, history, fresh, deadline):
	jobs = manifest['jobs']
	failures = 0
	diagnostic = False
	schedule = io.StringIO(newline='')
	writer = csv.writer(schedule)
	writer.writerow([*jobs[0], 'exit_code', 'start_s', 'wall_s', 'last_line'])
	for job, (start, result) in zip(jobs, history):
		diagnostic |= start['diagnostic']
		if failed(result):
			print(job['run'], 'INVALID:', result['status'], f"exit={result['exit_code']}", result['invalid'] or '',
				f"Present stall >=100ms: {result['stall']}" if result['stall'] else '', file=sys.stderr)
			failures += 1
			continue
		elapsed = start['started_ns'] - history[0][0]['started_ns']
		writer.writerow([*job.values(), 0, f'{elapsed / 1e9:.3f}', f"{result['wall_ns'] / 1e9:.3f}", result['last_line']])
	complete = not failures and len(history) == len(jobs) and not diagnostic
	path = out / 'schedule.csv'
	completion = out / 'completion.json'
	if complete:
		data = schedule.getvalue().encode('utf-8')
		proof = encode(dict(schedule_sha256=digest(data), result_sha256=digest(encode(history[-1][1])),
			deadline_met=True))
		if fresh:
			if time.monotonic() >= deadline:
				raise ValueError('session_limit before final schedule')
			publish(path, data, deadline)
			if time.monotonic() >= deadline:
				path.unlink()
				raise ValueError('session_limit during final schedule publication')
			# The last deadline observation precedes the proof link; that link alone commits.
			publish(completion, proof, deadline)
		elif not path.is_file() or path.read_bytes() != data:
			raise ValueError('missing or inconsistent final schedule')
		elif not completion.is_file() or completion.read_bytes() != proof:
			raise ValueError('missing or inconsistent completion record')
	elif path.exists() or completion.exists():
		raise ValueError('unexpected final schedule or completion record')
	print('COLLECTED (analysis required)' if complete else 'INVALID for comparison',
		f'attempts={len(history)}/{len(jobs)} invalid={failures} diagnostic={diagnostic} pending={len(jobs)-len(history)}')
	return 0 if complete else 1


def main():
	deadline = time.monotonic() + protocol['session_s']
	parser = argparse.ArgumentParser(description=__doc__, allow_abbrev=False)
	parser.add_argument('--session', type=int, choices=(1, 2), default=1)
	mode = parser.add_mutually_exclusive_group()
	for option in ('fresh', 'resume', 'inspect', 'preflight'):
		mode.add_argument('--' + option, action='store_true')
	parser.add_argument('--root', type=Path, help='study directory containing s1 and s2')
	parser.add_argument('--bin-dir', type=Path)
	parser.add_argument('--control-sha256')
	parser.add_argument('--ticks-sha256')
	parser.add_argument('--revision')
	parser.add_argument('--max-jobs', type=int, help='diagnostics only; attempt at most 1..236 new jobs')
	args = parser.parse_args()
	manifest = plan(args.session)
	if not (args.fresh or args.resume or args.inspect or args.preflight):
		print(json.dumps(manifest, indent=2))
		return 0
	if (not args.root and not args.preflight) or (args.max_jobs is not None and not 1 <= args.max_jobs <= 236):
		parser.error('need --root; --max-jobs must be 1..236')
	out = (args.root or Path()) / f's{args.session}'
	if not args.inspect:
		if not all((args.bin_dir, args.control_sha256, args.ticks_sha256, args.revision)):
			parser.error('need --bin-dir, --control-sha256, --ticks-sha256 and --revision')
		os.path.relpath(out).encode('ascii')  # native runner uses narrow argv
		identity = {control: args.control_sha256, ticks: args.ticks_sha256, 'revision': args.revision}
		check_identity(identity)
		for name in (control, ticks):
			check_binary(args.bin_dir, name, identity)
		manifest['identity'] = identity
		if args.preflight:
			print('Verified binary hashes; no launches.', protocol['version'], plan_hashes[args.session])
			return 0
	path = out / 'manifest.json'
	if args.fresh:
		out.mkdir(parents=True)
	elif args.inspect:
		manifest['identity'] = json.loads(path.read_bytes())['identity']
		check_identity(manifest['identity'])
	with (out / 'writer.lock').open('xb' if args.fresh else 'rb') as file:
		lock(file)
		if args.fresh:
			publish(path, encode(manifest))
		elif path.read_bytes() != encode(manifest):
			raise ValueError('manifest mismatch')
		history, counters = replay(out, manifest, args.resume)
		if not args.inspect and len(history) < len(manifest['jobs']):
			collect(args, out, manifest, history, counters, deadline)
			history, _ = replay(out, manifest, False)
		return audit(out, manifest, history, args.fresh, deadline)


if __name__ == '__main__':
	try:
		sys.exit(main())
	except (OSError, KeyError, TypeError, ValueError) as error:
		sys.exit(f'INVALID: {error}')
	except KeyboardInterrupt:
		sys.exit('INVALID: interrupted')
