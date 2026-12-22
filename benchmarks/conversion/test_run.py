"""Synthetic host, child CSVs and launch records. No benchmark executable or system counters."""

import csv
import json
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest
from unittest.mock import patch

import run


def sample(pinned=0, sibling=0, other=0, compiler='', own=False):
	lp = [[10000000, 10000000, 0] for _ in range(32)]
	lp[6][0] -= pinned
	lp[7][0] -= sibling
	for n in range(4):
		lp[n][0] -= other
	children = []
	if own:
		# 90% of one LP on the primary threads plus helper CPU on a different LP.
		children = [[1100000, 1000000] for _ in range(9)]
		lp[6][0] -= 9000000
		lp[8][0] -= 900000
	return dict(start=0, end=1000000000, children=children, power=[run.power, run.power], lp=lp,
		jobs={compiler: 3000000} if compiler else {})


class host_tests(unittest.TestCase):
	def test_quiet(self):
		self.assertTrue(run.gate_passes([sample()] * 12, True))
		self.assertFalse(run.gate_passes([sample()] * 11 + [sample(sibling=600000)], True))
		self.assertFalse(run.gate_passes([sample(other=6000000)] * 3 + [sample()] * 9, True))

	def test_busy(self):
		for args in (dict(pinned=600000), dict(sibling=600000), dict(compiler='clangd'), dict(compiler='cl'),
				dict(other=5600000)):
			self.assertTrue(run.reasons(sample(**args)))
			self.assertTrue(run.reasons(sample(**args, own=True), 9))

	def test_power(self):
		for boundary in (0, 1):
			for changed in ([0, run.power[1]], [1, 'different scheme']):
				with self.subTest(boundary=boundary, changed=changed):
					r = sample(own=True)
					r['power'][boundary] = changed
					self.assertEqual(run.reasons(r, 9), ['AC/power scheme changed'])

	def test_own_cpu(self):
		r = sample(own=True, other=5500000, pinned=100000)
		self.assertEqual(run.loads(r, 9), (22100000 / 320000000, .01, 0, 0))
		self.assertEqual(run.reasons(r, 9), [])
		with self.assertRaises(ValueError):
			run.loads(r, 8)

	def test_unusable_counters(self):
		r = sample(own=True)
		r['lp'][6][0] += 1000000
		with self.assertRaises(ValueError):
			run.reasons(r, 9)


class analysis_tests(unittest.TestCase):
	def setUp(self):
		self.reference = {'hz': 10000000}
		self.groups = []
		jobs = run.schedule()[0]
		for rank in range(36, 0, -1):
			# Shift the last twelve baselines so subtracting unpaired medians gives a different answer.
			a = 300 if rank <= 12 else 100
			b = a + rank - 16
			medians = {arm + cell: 100 for arm, order in jobs for cell in order}
			# One-sided nulls: only p05 sets the 100Q floor, only p95 sets the 125q floor.
			base = b - int(rank <= 2)
			medians.update(P100q=a - rank - 21, B100q=b, A100Q=b + 34, B100Q=base,
				A1001=base + 36, B1001=base + 36)
			for scale, shift, noise in [('125', 22, 1 + int(rank >= 35)), ('150', -58, -3), ('200', -59, 0)]:
				medians['A' + scale + 'q'] = a + rank + shift
				medians['B' + scale + 'q'] = a + rank + shift + noise
			group = {key: [value] * 63 for key, value in medians.items()}
			group['A100q'] = [a] * 32 + [500] * 31
			self.groups.append(group)

	def test_effects(self):
		result = run.summary(self.groups, self.reference)
		# 768 frames at 100, 384 at 300, 1116 at 500; process medians are 24 at 100 and 12 at 300.
		self.assertEqual(result['distributions']['A100q'], dict(median=100, p05=100, p95=300,
			frame_p50=300, frame_p95=500, frame_p99=500, frame_max=500, frames=2268, elapsed_ns=3072000000))
		null = result['null']
		# B-A runs from -15 to 20; nearest ranks 2 and 35 span 33. Interval ranks are 12 and 25.
		self.assertEqual(null['100q'], dict(median=2.5, lo=-4, hi=9, p05=-14, p95=19, floor=33))
		self.assertEqual(null['100Q']['floor'], 35)
		self.assertEqual(null['125q']['floor'], 2)
		self.assertEqual(null['200q']['floor'], 100 / 4096)
		self.assertEqual(null['100T']['floor'], 100 / 256)
		pairs = result['contrasts']
		self.assertEqual(pairs['A100q-P100q'], dict(median=39.5, lo=33, hi=46, p05=23, p95=56,
			floor=33, resolved=False))
		for key, median, lo, hi, floor, resolved in (
				('A125q-A100q', 40.5, 34, 47, 33, True),
				('A150q-A100q', -39.5, -46, -33, 33, False),
				('A200q-A100q', -40.5, -47, -34, 33, True),
				('A100Q-B100q', 34, 34, 34, 35, False),
				('A1001-B100Q', 36, 36, 36, 35, True)):
			with self.subTest(key=key):
				pair = pairs[key]
				self.assertEqual((pair['median'], pair['lo'], pair['hi'], pair['floor'], pair['resolved']),
					(median, lo, hi, floor, resolved))

	def test_group_count(self):
		for groups in (self.groups[:-1], self.groups + self.groups[:1]):
			with self.subTest(count=len(groups)), TemporaryDirectory(dir=run.scratch) as tmp:
				with self.assertRaisesRegex(ValueError, 'incomplete session'):
					run.finish(Path(tmp), (groups, self.reference, 0, 0), False)
				self.assertFalse((Path(tmp) / 'validated.json').exists())


def fake_launch(out, group, mode):
	out.mkdir()
	validate = mode == 'validate'
	for arm, order in group:
		with (out / (arm + '.csv')).open('x') as f:
			f.write('scale,cell,frame,hz,start,end,hash,capacity,allocs,bytes,compiler\n')
			n = 0
			for cell in order:
				shape = run.shapes[cell]
				fingerprint = 17 if shape == 't' else run.expected(shape)
				for frame in range(2 if validate else 87):
					start, end = (0, 0) if validate else (n, n + 1)
					alloc = int(n == 0)
					f.write(f'{arm[1:]},{cell},{frame},10000000,{start},{end},{fingerprint},410048,{alloc},{alloc},123\n')
					n += 1
	return sample(own=True)


class controller_tests(unittest.TestCase):
	def setUp(self):
		tmp = TemporaryDirectory(dir=run.scratch)
		self.addCleanup(tmp.cleanup)
		self.out = Path(tmp.name) / 'session'
		self.plan = dict(groups=run.schedule(), script='fixed')
		self.bad = set()
		self.executed = []

		def child(out, group, mode):
			r = fake_launch(out, group, mode)
			if mode != 'validate':
				self.executed.append(group)
				if len(self.executed) in self.bad:
					return sample(own=True, sibling=700000)
			return r

		for name, value in (('scratch', Path(tmp.name)), ('pins', lambda: self.plan), ('machine', lambda: {}),
				('verify_frozen', lambda: {}), ('launch', child), ('gate', lambda initial: [sample()] * (12 if initial else 1))):
			self.enterContext(patch.object(run, name, value))
		self.enterContext(patch.object(run.host, 'sibling', return_value=7))
		self.enterContext(patch('builtins.print'))

	def test_refusal_no_launch(self):
		with patch.object(run, 'gate', return_value=[sample(compiler='clangd')] * 12), patch.object(run, 'launch') as launch:
			self.assertEqual(run.collect(self.out, 'collect'), run.unsuitable)
			launch.assert_not_called()
			self.assertFalse(self.out.exists())

	def test_group_refusal(self):
		def validate_only(out, group, mode):
			self.assertEqual(mode, 'validate')
			return fake_launch(out, group, mode)

		with patch.object(run, 'gate', side_effect=[[sample()] * 12, [sample(pinned=600000)] * 8]), \
				patch.object(run, 'launch', validate_only):
			self.assertEqual(run.collect(self.out, 'collect'), run.unsuitable)
		self.assertEqual(list((self.out / 'tickets').iterdir()), [])

	def first_attempt(self):
		quiet, busy = sample(), sample(sibling=600000)
		with patch.object(run, 'gate', side_effect=[[busy] * 2 + [quiet] * 10, [busy] * 7 + [quiet], [busy] * 8]):
			self.assertEqual(run.collect(self.out, 'collect'), run.unsuitable)
		self.assertEqual(self.executed, self.plan['groups'][:1])
		return self.out / 'attempts/00'

	def check_invalid(self, path, reason):
		# Reseal only the synthetic fixture so replay reaches the semantic check, not a stale digest.
		seal = dict(raw=run.fingerprint(path / 'raw'), load=run.digest(path / 'load.json'))
		(path / 'sealed.json').write_text(json.dumps(seal))
		with self.assertRaisesRegex(ValueError, reason):
			run.collect(self.out, 'check')

	def test_gate_replay(self):
		path = self.first_attempt()
		load = path / 'load.json'
		record = run.read(load)
		quiet, busy = sample(), sample(sibling=600000)
		for field, windows in (('preflight', [quiet] * 11), ('preflight', [quiet] * 10 + [busy, quiet]),
				('preflight', [busy] * 3 + [quiet] * 9), ('gate', [busy] * 8),
				('gate', [quiet, busy, quiet]), ('gate', [busy] * 8 + [quiet])):
			with self.subTest(field=field, count=len(windows)):
				load.write_text(json.dumps({**record, field: windows}))
				self.check_invalid(path, 'invalid entry gate')

	def test_attempt_identity(self):
		path = self.first_attempt()
		load = path / 'load.json'
		record = run.read(load)
		for field, value in (('session', 'other'), ('index', 1), ('attempt', 1), ('group', self.plan['groups'][1])):
			with self.subTest(field=field):
				load.write_text(json.dumps({**record, field: value}))
				self.check_invalid(path, 'attempt schedule or session drift')

	def test_frame_replay(self):
		path = self.first_attempt()
		raw = path / 'raw/A100.csv'
		with raw.open(newline='') as f:
			rows = list(csv.DictReader(f))
		for cell, field, reason in (('q', 'hash', 'stream mismatch'), ('T', 'hash', 'stream mismatch'),
				('q', 'allocs', 'steady allocation'), ('q', 'bytes', 'steady allocation')):
			with self.subTest(cell=cell, field=field):
				row = next(r for r in rows if r['cell'] == cell and r['frame'] == '24')
				original = row[field]
				row[field] = str(int(original) + 1)
				with raw.open('w', newline='') as f:
					writer = csv.DictWriter(f, rows[0].keys())
					writer.writeheader()
					writer.writerows(rows)
				row[field] = original
				self.check_invalid(path, reason)

	def test_resume(self):
		groups = run.schedule()
		self.bad = {2, 4}
		self.assertEqual(run.collect(self.out, 'collect'), run.unsuitable)
		kept = self.out / 'attempts/00/sealed.json'
		stamp = kept.stat().st_mtime_ns
		valid, _, attempt, rejects = run.history(self.out, run.read(self.out / 'schedule.json'))
		self.assertEqual((len(valid), attempt, rejects), (1, 1, 1))
		self.assertEqual(run.collect(self.out, 'collect'), run.unsuitable)
		self.assertEqual(self.executed, [groups[0], groups[1], groups[1], groups[2]])
		self.assertEqual(kept.stat().st_mtime_ns, stamp)
		self.assertEqual(run.read(self.out / 'schedule.json')['pins']['groups'], groups)
		self.plan['groups'].reverse()
		with self.assertRaisesRegex(ValueError, 'drift'):
			run.collect(self.out, 'collect')

	def test_cap(self):
		self.bad = {1, 2, 3}
		for expected in [4, 4, 5, 5]:
			self.assertEqual(run.collect(self.out, 'collect'), expected)
		self.assertEqual(len(self.executed), 3)
		self.assertTrue(run.exhausted_at(1, 6))

	def test_total_cap(self):
		self.bad = {1, 3, 5, 7, 9, 11}
		for expected in [4, 4, 4, 4, 4, 5, 5]:
			self.assertEqual(run.collect(self.out, 'collect'), expected)
		self.assertEqual(len(self.executed), 11)

	def test_integrity(self):
		self.bad = {2}
		self.assertEqual(run.collect(self.out, 'collect'), run.unsuitable)
		(self.out / 'attempts/00/raw/P100.csv').write_text('altered')
		with self.assertRaisesRegex(ValueError, 'hash mismatch'):
			run.collect(self.out, 'collect')

	def test_complete_and_check(self):
		self.assertEqual(run.collect(self.out, 'collect'), 0)
		self.assertEqual(run.collect(self.out, 'check'), 0)
		self.assertEqual(len(self.executed), 36)
		result = run.read(self.out / 'validated.json')
		self.assertEqual(len(result['null']), 60)
		self.assertEqual(len(result['contrasts']), 107)
		self.assertEqual(result['distributions']['A125Q']['frames'], 2268)
		result['excluded'] = 1
		(self.out / 'validated.json').write_text(json.dumps(result))
		with self.assertRaisesRegex(ValueError, 'results changed'):
			run.collect(self.out, 'check')


if __name__ == '__main__':
	unittest.main()
