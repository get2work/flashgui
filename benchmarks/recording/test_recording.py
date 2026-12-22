"""Short, serialized integration checks; these runs are not performance results."""

from pathlib import Path
import subprocess
import sys

from build import directory
from run import columns, validate


def test(build, prefix):
	jobs = [
		(('quads_large', 20000, 42, 'ab', '0110', 3), 595105101905827895),
		(('alt_clips', 512, 42, 'aa_on', '1001', 3), 4304387827527625076),
		(('empty', 0, 42, 'aa_off', '0110', 3), 14695981039346656037),
	]
	for job, checksum in jobs:
		label = prefix + '_' + job[0]
		cmd = [sys.executable, '-B', Path(__file__).with_name('run.py'), build, label, *map(str, job)]
		subprocess.run(cmd, check=True)
		subprocess.run([*cmd, '--check'], check=True)
		data = (directory(build) / label / 'frames.csv').read_bytes()
		index = columns.index('stream_hash')
		expected = str(checksum).encode('ascii')
		if any(row.split(b',')[index] != expected for row in data.splitlines()[1:]):
			raise AssertionError(f'{label}: stream differs from P01 reference')
		duplicate = subprocess.run(cmd, capture_output=True)
		if duplicate.returncode != 1 or b'recording failed:' not in duplicate.stderr:
			raise AssertionError('expected existing output rejection')

	job, _ = jobs[1]
	data = (directory(build) / (prefix + '_alt_clips') / 'frames.csv').read_bytes()
	if validate(data, *job) != 196:
		raise AssertionError('unexpected valid row count')

	def reject(name, invalid, expected=job):
		try:
			validate(invalid, *expected)
		except ValueError as error:
			print(f'rejected {name}: {error}')
			return
		raise AssertionError(f'accepted {name}')

	reject('wrong expected count', data, (job[0], 513, *job[2:]))
	reject('mismatched workload', data, ('quads_large', *job[1:]))
	reject('missing final row', b''.join(data.splitlines(keepends=True)[:-1]))
	reject('partial final row', data.rstrip()[:-1])
	reject('extra row', data + data.splitlines(keepends=True)[-1])
	reject('seed relabel', data.replace(b'alt_clips,42,', b'alt_clips,43,'), (job[0], 512, 43, *job[3:]))
	for field in ('begin_index', 'commands', 'stats_id', 'stats_on', 'stream_hash', 'label', 't_end', 'elapsed_ticks', 'allocs'):
		lines = data.splitlines()
		row = lines[137].split(b',')
		index = columns.index(field)
		row[index] = str(int(row[index]) + 1).encode('ascii')
		lines[137] = b','.join(row)
		reject(field, b'\n'.join(lines) + b'\n')


if __name__ == '__main__':
	if len(sys.argv) != 3:
		sys.exit('usage: test_recording.py build_label fresh_prefix')
	test(*sys.argv[1:])
