"""Run one recording diagnostic or verify a previously published CSV against the requested job."""

import argparse
import json
from pathlib import Path
import struct
import subprocess
import sys

from build import digest, directory, snapshot_inputs


columns = (
	'workload seed mode order begin_index block phase scene_frame label stats_on stats_id instances commands '
	'stream_hash capacity_bytes allocs alloc_bytes qpc_hz loop_start loop_ticks t_begin t_recording t_recorded t_end '
	'begin_ticks record_ticks end_sink_ticks elapsed_ticks'
).split()
mask = 2**64 - 1


def expected_hash(workload, count, seed):
	# Independent SplitMix64 and packed stream model for the two 800x600 scenes.
	def next_word():
		nonlocal seed
		seed = (seed + 0x9e3779b97f4a7c15) & mask
		z = ((seed ^ (seed >> 30)) * 0xbf58476d1ce4e5b9) & mask
		z = ((z ^ (z >> 27)) * 0x94d049bb133111eb) & mask
		return z ^ (z >> 31)

	def unit():
		return (next_word() >> 40) / 16777216

	def f32(value):
		return struct.unpack('<f', struct.pack('<f', value))[0]

	value = 14695981039346656037

	def add(data):
		nonlocal value
		for byte in data:
			value = ((value ^ byte) * 1099511628211) & mask

	for i in range(count):
		if workload == 'quads_large':
			x = ((next_word() >> 32) * 794) >> 32
			y = ((next_word() >> 32) * 594) >> 32
			edge, rgb = 6, [unit() for _ in range(3)]
		else:
			x, y = 1 + i % 57 * 14, i // 57 % 42 * 14
			edge, rgb = 12, [f32(0.3) + f32(f32(0.7) * unit()) for _ in range(3)]
		add(struct.pack('<10fI8f', x, y, edge, edge, 0, 0, *rgb, 1, 0, 0, 0, 1, 1, 0, 0, 0, 0))
	if workload == 'quads_large':
		add(struct.pack('<H4i2I', 0, 0, 0, 800, 600, 0, count))
	elif workload == 'alt_clips':
		for i in range(count):
			add(struct.pack('<H4i2I', 0, i % 2, 0, 799 + i % 2, 600, i, 1))
	return value


def validate(data, workload, count, seed, mode, order, frames):
	if not (workload == 'empty' and count == 0 or workload in ('quads_large', 'alt_clips') and 2 <= count <= 100000):
		raise ValueError('invalid workload or count')
	if mode not in ('aa_off', 'aa_on', 'ab') or order not in ('0110', '1001') or not (0 <= seed <= mask and 1 <= frames <= 10000):
		raise ValueError('invalid job')
	lines = data.decode('ascii').replace('\r\n', '\n').split('\n')
	if lines[0].split(',') != columns or lines[-1] or len(lines) != 122 + 4 * (16 + frames):
		raise ValueError('invalid header or incomplete row set')
	commands = 1 if workload == 'quads_large' else count
	stream_hash = expected_hash(workload, count, seed)
	for i, line in enumerate(lines[1:-1]):
		row = line.split(',')
		if i < 120:
			block, phase, scene, label, on = 0, 'warmup', i, -1, int(i < 60)
		else:
			b, scene = divmod(i - 120, 16 + frames)
			block, phase, label = b + 1, 'settle' if scene < 16 else 'measure', int(order[b])
			on = label if mode == 'ab' else int(mode == 'aa_on')
		expected = [workload, seed, mode, order, i + 1, block, phase, scene, label, on, on * (i + 1), count, commands, stream_hash]
		if len(row) != len(columns) or row[:14] != list(map(str, expected)):
			raise ValueError(f'scene, schedule or stream mismatch at begin {i+1}')
		if not all(field.isdecimal() and str(int(field)) == field and int(field) <= mask for field in row[14:]):
			raise ValueError(f'invalid number at begin {i+1}')
		capacity, allocs, size, hz, start, loop, t0, t1, t2, t3, *phases = map(int, row[14:])
		if not i:
			fixed = (capacity, hz, start, loop)
			previous = start
			if capacity < count * 76 + commands * 28 or (count and (not allocs or not size)):
				raise ValueError('impossible capacity or inactive allocation counter')
		elif allocs or size or fixed != (capacity, hz, start, loop):
			raise ValueError(f'allocation or metadata change at begin {i+1}')
		if not (hz and start and loop and previous <= t0 <= t1 <= t2 <= t3 <= start + loop < 2**63):
			raise ValueError(f'invalid clock at begin {i+1}')
		if t3 == t0 or phases != [t1 - t0, t2 - t1, t3 - t2, t3 - t0]:
			raise ValueError(f'invalid phase ticks at begin {i+1}')
		previous = t3
	return len(lines) - 2


def run(build, label, job, check_only=False):
	folder = directory(build)
	exe = folder / 'recording.exe'
	manifest = folder / 'build.json'
	pinned = json.loads(manifest.read_text(encoding='ascii'))
	if not isinstance(pinned, dict) or 'clean' not in pinned:
		raise ValueError('missing verify_clean label; rebuild in a fresh directory')
	if snapshot_inputs(pinned['clean']) != pinned['inputs'] or digest(exe) != pinned['executable']:
		raise ValueError('build or inputs changed; rebuild in a fresh directory')
	out = folder / directory(label).name
	if out.resolve() != out:
		raise ValueError('redirected run directory')
	csv = out / 'frames.csv'
	marker = out / 'validated.json'
	if not check_only:
		out.mkdir()
		with csv.open('xb') as stream:
			subprocess.run([exe, *map(str, job)], cwd=out, stdout=stream, timeout=120, check=True)
	rows = validate(csv.read_bytes(), *job)
	result = dict(job=list(job), rows=rows, build=digest(manifest), validator=digest(Path(__file__)), frames=digest(csv))
	if check_only:
		if json.loads(marker.read_text(encoding='ascii')) != result:
			raise ValueError('run identity mismatch')
	else:
		with marker.open('x', encoding='ascii') as file:
			json.dump(result, file, indent=2)
	print(f'{build}/{label}: validated {rows} rows ({4 * job[-1]} measured), CPU recording only')


if __name__ == '__main__':
	parser = argparse.ArgumentParser(description=__doc__)
	parser.add_argument('build')
	parser.add_argument('run')
	parser.add_argument('workload', choices=['empty', 'quads_large', 'alt_clips'])
	parser.add_argument('count', type=int)
	parser.add_argument('seed', type=int)
	parser.add_argument('mode', choices=['ab', 'aa_off', 'aa_on'])
	parser.add_argument('order', choices=['0110', '1001'])
	parser.add_argument('frames', type=int)
	parser.add_argument('--check', action='store_true')
	args = parser.parse_args()
	try:
		run(args.build, args.run, (args.workload, args.count, args.seed, args.mode, args.order, args.frames), args.check)
	except (OSError, ValueError, subprocess.SubprocessError, KeyError) as error:
		sys.exit(f'recording failed: {error}')
