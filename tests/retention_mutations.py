"""Require specific behavioral failures from private CPU retention policy variants."""

import argparse
import json
from pathlib import Path
import subprocess

import retention_policy as policy


header = 'retention_policy.h'
tests = 'retention_policy_tests.cpp'


def variant(name, case, before, after, clean, changed, assertion='actual == expected', *, through=None):
	return dict(name=name, case='retention_' + case, before=before, after=after, clean=clean,
		changed=changed, assertion=assertion, through=through, killed=False)


def variants():
	yield variant('p_wrong_queue', 'recovery',
		'p.m_queue != e.m_queue || p.m_fence != recovery', 'device(p.m_queue) != device(e.m_queue) || p.m_fence != recovery',
		'op=poll queue=5 input=6:1:recovery:1:2:2:2:healthy decision=deny state=recovering prefix=2 covered=0',
		'decision=complete state=cleared covered=2')
	sentinel = ('op=poll input=5:1:recovery:1:1:1:18446744073709551615:healthy decision=failed state=recovering '
		'covered=0 terminal=0 pins=1:1 bytes=8 handles=2')
	yield variant('l_false_loss', 'loss',
		'if (p.m_reason != healthy || p.m_observed == UINT64_MAX)',
		'if (p.m_observed == UINT64_MAX) return lose(e); if (p.m_reason != healthy)',
		sentinel, 'decision=terminal state=lost terminal=1')
	yield variant('l_false_completion', 'loss',
		'p.m_reason != healthy || p.m_observed == UINT64_MAX', 'p.m_reason != healthy',
		sentinel, 'decision=complete state=cleared covered=1')
	# The case stops on its first failed check. Isolate each settlement error independently.
	for event in ('registered', 'ambiguous'):
		for phase in ('cleared', 'lost'):
			proof = 'covered=1 terminal=0' if phase == 'cleared' else 'covered=0 terminal=1'
			yield variant(f'e_{event}_{phase}', 'events', 'e.m_event == consumed;',
				f'e.m_event == consumed || (e.m_event == {event} && e.m_phase == {phase});',
				f'op=dispose decision=deny event={event} state={phase} {proof} transfer=1 host=1 detach=1 '
				'deliveries=0 pins=1:1 disposal=0 bytes=8 handles=2',
				'decision=accept state=disposed pins=0:0 disposal=1')
	yield variant('u_unmarked_unwind', 'setup',
		'(e.m_phase == constructing && !e.m_issued)', '(!e.m_published && !e.m_committed)',
		'op=context_destructor decision=accept state=frozen issue=1 fence=1:0 covered=0 pins=1:1 transfer=1',
		'state=cleared', 'retained.m_phase == frozen && retained.m_staging && retained.m_destination', through='reserve')
	yield variant('u_double_transfer', 'setup', 'if (e.m_transfers)', 'if (e.m_transfers > 1)',
		'op=shutdown ticket=2 decision=deny state=frozen pins=1:1 transfer=1', 'decision=accept transfer=2')
	yield variant('r_second_signal', 'recovery', 'e.m_phase != frozen || !p.m_direct',
		'(e.m_phase != frozen && e.m_phase != recovering) || !p.m_direct',
		'op=recover decision=deny state=recovering marker=2:2 tries=2 covered=0', 'decision=accept marker=3:3 tries=3')
	yield variant('r_exhausted', 'limits', 'e.m_tries >= 3', 'e.m_tries > 3',
		'op=recover decision=deny state=frozen marker=3:0 tries=3 transfer=1',
		'decision=accept state=recovering marker=4:4 tries=4')
	yield variant('a_begin', 'recovery', 'if (!idle || e.m_requested',
		'if ((!idle && e.m_phase != cleared) || e.m_requested',
		'op=begin decision=deny state=cleared epoch=1 covered=2 recording=0', 'decision=accept recording=1')
	yield variant('a_upload', 'recovery', '(!open && e.m_phase != constructing)',
		'(!open && e.m_phase != constructing && e.m_phase != cleared)',
		'op=upload decision=deny state=cleared epoch=1 covered=2 issue=2 fence=2:1',
		'decision=accept issue=3 fence=3:3 pins=1:1')
	yield variant('b_evict_retained', 'quota', '!e.m_ticket.m_generation || e.m_acks',
		'!e.m_ticket.m_generation || e.m_acks || e.m_transfers',
		'op=reserve target=12 ticket=0 decision=deny state=absent entries=2 returns=0',
		'ticket=3 owner=7 generation=3 queue=5 decision=accept state=constructing bytes=8 handles=2',
		'ticket.m_generation == generation && ticket.m_target == (generation ? target : 0)')
	yield variant('d_double_disposal', 'quota', 'e.m_disposals && op != acknowledge',
		'e.m_disposals && op != acknowledge && op != dispose',
		'op=dispose decision=deny state=disposed disposal=1 ack=0 entries=2 returns=0', 'decision=accept disposal=2')
	yield variant('q_double_return', 'quota', 'owner != e.m_owner || e.m_acks ||', 'owner != e.m_owner ||',
		'op=acknowledge decision=deny state=acknowledged ack=1 entries=1 returns=1', 'decision=accept ack=2 returns=2')
	yield variant('q_stale_return', 'quota', 'ticket.m_generation != e.m_ticket.m_generation',
		'(ticket.m_generation != e.m_ticket.m_generation && op != acknowledge)',
		'op=acknowledge ticket=1 generation=3 decision=deny state=disposed disposal=1 ack=0 entries=2 returns=1',
		'decision=accept state=acknowledged ack=1 bytes=0 handles=0 entries=1 returns=2')


def capture(exe, case, record):
	log = exe.parent / (case + '.log')
	try:
		result = policy.run(exe, '--case', case)
	except subprocess.TimeoutExpired as error:
		log.write_bytes(policy.diagnostic(error.stdout or b''))
		raise
	record['exit'] = result.returncode
	output = policy.diagnostic(result.stdout)
	log.write_bytes(output)
	if result.stderr:
		(exe.parent / (case + '.stderr.log')).write_bytes(policy.diagnostic(result.stderr))
	if result.stderr or output != result.stdout:
		raise RuntimeError(f'unexpected diagnostics in {case}')
	return output.decode('utf-8').splitlines()


def fields(line):
	tokens = line.split()
	row = dict(token.split('=', 1) for token in tokens)
	if not row or len(row) != len(tokens):
		raise ValueError('missing or repeated trace fields')
	return row


def baseline(exe, case, record):
	lines = capture(exe, case, record)
	if record['exit'] != 0 or lines[-2:] != [f'PASS {case}', 'Total: 1, passed: 1, failed: 0, skipped: 0']:
		raise RuntimeError(f'clean {case} did not pass')
	if len(lines) <= 2 or not all(line.startswith('RETENTION ') for line in lines[:-2]):
		raise RuntimeError(f'unexpected clean {case} trace')
	return [fields(line.removeprefix('RETENTION ')) for line in lines[:-2]]


def expected_trace(clean, item, source):
	# Match the entire clean prefix and change only the declared fields up to the exact check.
	match = fields(item['clean'])
	change = fields(item['changed'])
	start = next((i for i, row in enumerate(clean) if match.items() <= row.items()), None)
	if start is None or not change.keys() <= clean[start].keys():
		raise ValueError(f'{item["name"]}: missing clean stimulus or fields')
	if 'event' in match:
		failure = next((i for i in reversed(range(start)) if clean[i]['decision'] == 'failed'), None)
		cause = 'timeout' if match['event'] == 'registered' else 'wait_failed'
		if failure is None or clean[failure]['op'] != cause:
			raise ValueError('unexpected delivery failure')
		# Loss revokes the first shutdown proof; only the fresh attempt may satisfy the host obligation.
		grants = [(row['purpose'], row['grant'].rpartition(':')[0], row['decision'])
			for row in clean[failure:start] if row['op'] == 'host_complete']
		expected = [('shutdown', '1:1', 'accept')]
		if match['state'] == 'lost':
			expected += [('shutdown', '1:1', 'deny'), ('shutdown', '1:2', 'accept')]
		if grants != expected:
			raise ValueError('unexpected shutdown proofs before disposal')
	end = start
	if item['through']:
		end = next((i for i in range(start + 1, len(clean)) if clean[i]['op'] == item['through']), None)
		if end is None:
			raise ValueError(f'{item["name"]}: missing end of clean trace segment')
	rows = clean[:start] + [row | change for row in clean[start:end + 1]]
	if rows[start] == clean[start]:
		raise ValueError('expected mutation has no observable effect')
	assertion = item['assertion']
	line, = [i for i, text in enumerate(source.splitlines(), 1) if text.strip() == f'FGUI_CHECK({assertion});']
	item['first_change'] = start + 1
	item['failure'] = f'FAIL {item["case"]}: {tests}:{line}: {assertion}'
	return ['RETENTION ' + ' '.join(f'{k}={v}' for k, v in row.items()) for row in rows] + [
		item['failure'], 'Total: 1, passed: 0, failed: 1, skipped: 0']


def main():
	parser = argparse.ArgumentParser(description=__doc__, allow_abbrev=False)
	parser.add_argument('--configuration', choices=policy.flags, required=True)
	parser.add_argument('--out', type=Path, required=True)
	args = parser.parse_args()
	paths = [Path(__file__).resolve(), Path(policy.__file__), *(policy.here / name for name in policy.inputs)]
	original = policy.hashes(paths)
	items = list(variants())
	report = dict(configuration=args.configuration, passed=False, baseline={}, variants=items, sha256=original.copy())
	exe = policy.build(args.out, args.configuration)
	out = exe.parent
	try:
		staged = {name: (out / name).read_bytes() for name in policy.inputs}
		clean = {}
		for case in sorted({item['case'] for item in items}):
			report['baseline'][case] = {}
			clean[case] = baseline(exe, case, report['baseline'][case])
		for item in items:
			name, case = item['name'], item['case']
			before, after = item['before'].encode(), item['after'].encode()
			if before == after or staged[header].count(before) != 1:
				raise ValueError(f'{name}: expected one unique policy edit')
			changed = staged[header].replace(before, after)
			expected = expected_trace(clean[case], item, staged[tests].decode('utf-8'))
			mutant = policy.build(out / name, args.configuration, overrides={header: changed})
			if any((mutant.parent / key).read_bytes() != data for key, data in (staged | {header: changed}).items()):
				raise RuntimeError(f'{name}: unexpected staged input')
			lines = capture(mutant, case, item)
			if item['exit'] != 1 or lines != expected:
				raise RuntimeError(f'{name}: expected exact rejection at {item["failure"]}; see {name}/{case}.log')
			item['killed'] = True
			print(f'KILLED {name}: {item["failure"]}')
		if policy.hashes(paths) != original or any((policy.here / key).read_bytes() != data for key, data in staged.items()):
			raise RuntimeError('retention inputs changed during build or execution')
		report['passed'] = True
	finally:
		report['sha256'].update(policy.hashes(path for path in out.rglob('*') if path.is_file()))
		(out / 'manifest.json').write_text(json.dumps(report, indent=2, sort_keys=True) + '\n', encoding='utf-8')
	print(f'{len(clean)} clean cases passed; {len(items)} variants rejected as expected')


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
