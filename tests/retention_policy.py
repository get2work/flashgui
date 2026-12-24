"""Build and check only the CPU retention model from an x64 Native Tools prompt."""

import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess


here = Path(__file__).resolve().parent
root = here.parent
inputs = ('runner.cpp', 'desktop_batch.h', 'graphics_card.h', 'case_needs.cpp', 'test.h', 'retention_policy_tests.cpp', 'retention_policy.h')
flags = {'Debug': ['/MTd', '/Od', '/D_DEBUG'], 'Release': ['/MT', '/O2', '/DNDEBUG']}


def environment(out):
	return dict(os.environ, TMP=str(out), TEMP=str(out), CL='', _CL_='', LINK='', _LINK_='')


def diagnostic(data):
	data = re.sub(re.escape(os.fsencode(root)), b'.', data, flags=re.IGNORECASE)
	return re.sub(rb'(?i)[a-z]:[\\/]users[\\/][^\\/\r\n]+', b'<profile>', data)


def build(out, configuration, *, overrides=None):
	"""Create a fresh private build; overrides maps input basenames to replacement bytes."""
	if os.environ.get('VSCMD_ARG_TGT_ARCH') != 'x64':
		raise ValueError('run from an x64 Native Tools command prompt')
	out = root / out
	scratch = root / '_scratch'
	if not out.is_relative_to(scratch) or out == scratch or out.resolve() != out or any(
		not re.fullmatch(r'[a-zA-Z0-9_-][a-zA-Z0-9_.-]*', part) or part.endswith('.')
		for part in out.relative_to(scratch).parts):
		raise ValueError('use a fresh directory under _scratch')
	overrides = overrides or {}
	if configuration not in flags or set(overrides).difference(inputs):
		raise ValueError('invalid retention build inputs')
	out.mkdir(parents=True)
	# stage both translation units so quoted includes always select the private headers
	for name in inputs:
		(out / name).write_bytes(overrides[name] if name in overrides else (here / name).read_bytes())
	exe = out / 'retention_policy.exe'
	command = ['cl', '/nologo', '/std:c++17', '/WX', '/W4', '/permissive-', '/EHsc', '/utf-8',
		*flags[configuration], '/Fe:' + exe.name, 'runner.cpp', 'case_needs.cpp', 'retention_policy_tests.cpp', '/link', '/WX']
	try:
		result = subprocess.run(command, cwd=out, env=environment(out), timeout=120,
			stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
	except subprocess.TimeoutExpired as error:
		(out / 'build.log').write_bytes(diagnostic(error.stdout or b''))
		raise
	(out / 'build.log').write_bytes(diagnostic(result.stdout))
	if result.returncode or not exe.is_file():
		raise RuntimeError('compile/link failed; see build.log')
	return exe


def run(exe, *args):
	"""Return a bounded CompletedProcess with raw stdout/stderr, including failing cases."""
	return subprocess.run([exe, *args], cwd=exe.parent, env=environment(exe.parent),
		capture_output=True, timeout=15)


def hashes(paths):
	return {path.relative_to(root).as_posix(): hashlib.sha256(path.read_bytes()).hexdigest() for path in paths}


def check(exe, summary):
	def capture(name, *args):
		log = exe.parent / (name + '.log')
		try:
			result = run(exe, *args)
		except subprocess.TimeoutExpired as error:
			log.write_bytes(diagnostic(error.stdout or b''))
			raise
		output = diagnostic(result.stdout)
		log.write_bytes(output)
		if output != result.stdout:
			raise RuntimeError(f'private path in {name} output; log redacted')
		summary[name + '_exit'] = result.returncode
		if result.stderr:
			(exe.parent / (name + '.stderr.log')).write_bytes(diagnostic(result.stderr))
		if result.returncode or result.stderr:
			raise RuntimeError(f'{name} failed; see {name}.log')
		return result.stdout.decode('utf-8').splitlines()

	cases = capture('list', '--list')
	if not cases or cases != sorted(set(cases)) or any(
		not re.fullmatch(r'retention_[a-z0-9_]+', case) for case in cases):
		raise RuntimeError('invalid retention case list')
	summary['cases'] = cases
	lines = capture('trace')
	markers = [line for line in lines if line.lstrip().startswith(('PASS', 'FAIL', 'SKIP', 'Total'))]
	total = f'Total: {len(cases)}, passed: {len(cases)}, failed: 0, skipped: 0'
	if markers != [f'PASS {case}' for case in cases] + [total] or lines[-1] != total:
		raise RuntimeError('unexpected case results; see trace.log')
	return total


def main():
	parser = argparse.ArgumentParser(description=__doc__, allow_abbrev=False)
	parser.add_argument('--configuration', choices=flags, required=True)
	parser.add_argument('--out', type=Path, required=True)
	args = parser.parse_args()
	paths = [Path(__file__).resolve(), *(here / name for name in inputs)]
	summary = {'configuration': args.configuration, 'passed': False, 'sha256': hashes(paths)}
	exe = build(args.out, args.configuration)
	try:
		total = check(exe, summary)
		if hashes(paths) != summary['sha256'] or any(
			(here / name).read_bytes() != (exe.parent / name).read_bytes() for name in inputs):
			raise RuntimeError('retention inputs changed during build or execution')
		summary['passed'] = True
	finally:
		summary['sha256'].update(hashes(path for path in exe.parent.iterdir() if path.is_file()))
		(exe.parent / 'summary.json').write_text(json.dumps(summary, indent=2, sort_keys=True) + '\n', encoding='utf-8')
	print(total)


if __name__ == '__main__':
	try:
		main()
	except FileExistsError:
		raise SystemExit('output already exists; choose a fresh directory')
	except OSError as error:
		raise SystemExit(f'{error.strerror}: {Path(error.filename).name if error.filename else "build or run"}')
	except subprocess.TimeoutExpired:
		raise SystemExit('retention build or execution timed out')
	except (RuntimeError, ValueError) as error:
		raise SystemExit(str(error))
