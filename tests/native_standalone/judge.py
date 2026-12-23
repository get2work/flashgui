"""Turns one worker log into a verdict. Pure functions, no processes and no GPU."""

import re

import expected


statuses = ('passed', 'red', 'guarded', 'unreached', 'unsafe', 'timeout', 'crash', 'error', 'skipped')
marked = re.compile(r'(INJECT|UNREACHED|FINDING|STATE|DRAINED|VERDICT|UNSAFE|PASS|FAIL|SKIP|Total:|D3D #|DXGI #)')
drained = re.compile(r'DRAINED queue#([1-9][0-9]*) (?:marker=[0-9]+ device=S_OK|(device=removed))')
codes = {'verified': 0, 'red': 42, 'unreached': 44}


class c_malformed(ValueError):
	pass


def fields(line, names):
	"""`key=value` tokens in exactly this order after the first word."""
	parts = line.split(' ')[1:]
	pairs = [part.partition('=') for part in parts]
	if [key for key, _, _ in pairs] != names.split() or not all(value for _, _, value in pairs):
		raise c_malformed(line)
	return {key: value for key, _, value in pairs}


def matches(value, accepted):
	return accepted is None or (value in {str(item) for item in accepted} if isinstance(accepted, tuple) else value == str(accepted))


def site_problem(line, site, case):
	got = fields(line, 'case call target role queue scope value shown native gate work')
	want = dict(case=case, call=site.call, role=site.role, queue=site.queue, scope=site.scope, shown=site.shown, native=site.native,
		gate=site.gate, work=site.work)
	wrong = [f'{key}={got[key]} instead of {value}' for key, value in want.items() if got[key] != str(value)]
	if got['target'].partition('#')[0] != site.target:
		wrong.append(f'target={got["target"]} instead of {site.target}')
	if not got['value'].isdigit():
		raise c_malformed(line)
	return wrong


def count(listing):
	return {} if listing == 'none' else {kind: int(value) for kind, value in (item.split(':') for item in listing.split(','))}


def state_problem(line, want, case):
	got = fields(line, 'case at kept extra events windows visible created classes modules pins quits presents pixels faults blocked after')
	if got['case'] != case:
		raise c_malformed(line)
	facts = dict(at=want.at, kept=want.kept, events=want.events, windows=want.windows, visible=want.visible)
	facts.update(want.more)
	if 'classes' not in facts:
		# a window keeps its class. how many classes a copy registers, and whether a kept entry holds one, is its own business
		if not want.live and not want.retained:
			facts['classes'] = 0
		elif got['windows'] != '0' and got['classes'] == '0':
			facts['classes'] = 'at least 1'
	wrong = [f'{key}={got[key]} instead of {value}' for key, value in facts.items() if not matches(got[key], value)]
	used = want.live + want.retained
	# the module reference shows only in a DLL, so an executable may do without. none may be left over
	if 'modules' not in facts and got['modules'] not in ('0', str(used)):
		wrong.append(f'modules={got["modules"]} with {used} contexts in use')
	# factory and adapter are not in use by the GPU, so a retained context may keep or drop them
	extra = count(got['extra'])
	if not want.live and (extra.pop('dwrite', 0) or any(value > want.retained for value in extra.values())):
		wrong.append(f'extra={got["extra"]} with {want.retained} contexts retained')
	return wrong


def judge(case, step, code, lines):
	"""Disposition and reasons for a complete log. Raises c_malformed when the evidence itself is not sound."""
	entry = expected.cases[case]
	if not lines or lines[0] != expected.banner or lines.count(expected.banner) != 1:
		raise c_malformed('no banner')
	notes = [line for line in lines if marked.match(line)]
	if any(re.match('(D3D|DXGI) #|UNSAFE|FAIL|SKIP', line) for line in notes):
		raise c_malformed('diagnostic or failure line')
	if not notes or lines[-1] != notes[-1]:
		raise c_malformed('output after the verdict')
	verdict = fields(notes.pop(), 'case result debug')
	if verdict['case'] != case or codes.get(verdict['result']) != code or lines.count(lines[-1]) != 1:
		raise c_malformed('verdict')
	if verdict['debug'] != 'clean':
		raise c_malformed('debug queues')
	queues = []
	while notes and notes[-1].startswith('DRAINED'):
		match = drained.fullmatch(notes.pop())
		if not match or (match[2] and case not in expected.removing):
			raise c_malformed('proof')
		queues.insert(0, int(match[1]))
	if queues != list(range(1, len(queues) + 1)) or (not queues and case not in ('window_creation', 'window_binding')):
		raise c_malformed('proof')

	injected = [line for line in notes if line.startswith('INJECT')]
	states = [line for line in notes if line.startswith('STATE')]
	findings = [line for line in notes if line.startswith('FINDING')]
	missing = [line for line in notes if line.startswith('UNREACHED')]
	passes = [line for line in notes if re.match('PASS|Total:', line)]
	if len(injected) + len(states) + len(findings) + len(missing) + len(passes) != len(notes):
		raise c_malformed('misplaced line')

	sites = entry.expected_sites(step)
	reasons = []
	reachable = sites + entry.may
	for i, line in enumerate(injected):
		if i >= len(reachable):
			raise c_malformed(f'unexpected fault: {line}')
		wrong = site_problem(line, reachable[i], case)
		if wrong:
			raise c_malformed(f'fault at the wrong site: {", ".join(wrong)}')

	if verdict['result'] == 'unreached':
		if len(missing) != 1 or notes[-1] != missing[0] or findings or passes:
			raise c_malformed('unreached')
		return 'unreached', ['the call that was to fail was never made']
	if missing:
		raise c_malformed('unreached')

	if verdict['result'] == 'red':
		if len(findings) != 1 or notes[-1] != findings[0]:
			raise c_malformed('finding')
		got = fields(findings[0], 'case action object queue scope native gate work')
		if got['case'] != case or got['native'] != 'not_called' or got['gate'] not in ('open', 'closed') or got['work'] not in ('pending', 'none'):
			raise c_malformed('finding')
		# a public result can break a rule before the fault fires, a native action cannot be blamed on a fault that did not
		if len(injected) < min(1, len(sites)) and got['action'] != 'public_result':
			raise c_malformed('finding before the fault')
		if entry.today == 'guarded':
			if (got['action'], got['object'].partition('#')[0].partition(':')[0]) != entry.first or got['scope'] != 'guard':
				raise c_malformed('wrong guard')
			return 'guarded', []
		return 'red', [f'{got["action"]} {got["object"]} during {got["scope"]}, work={got["work"]}']

	if entry.today == 'guarded' or findings:
		raise c_malformed('finding')
	exit_state = states and notes[-1] == states[-1] and ' at=exit ' in states[-1]
	if not exit_state or passes != [f'PASS {case}', 'Total: 1, passed: 1, failed: 0, skipped: 0'] or notes[-3:-1] != passes:
		raise c_malformed('case did not reach process exit')
	if len(injected) < len(sites):
		raise c_malformed(f'{len(injected)} of {len(sites)} faults')
	wanted = entry.expected_states(step)
	if len(states) != len(wanted):
		raise c_malformed(f'{len(states)} of {len(wanted)} states')
	for line, want in zip(states, wanted):
		reasons += [f'{want.at}: {problem}' for problem in state_problem(line, want, case)]
	return ('red', reasons) if reasons else ('passed', [])


def crashed(code, text):
	"""An abort or CRT assertion. Whatever else the log says, the process did not get to its own end."""
	return code == 4 or 'Test runner aborted' in text or re.search(r'Assertion failed[:!]', text) is not None


def classify(case, step, code, text):
	if case not in expected.cases:
		raise ValueError('invalid case')
	if crashed(code, text):
		return 'unsafe', ['abort or CRT assertion']
	if code is None or re.search(r'^UNSAFE .*site=(watchdog|child timeout|.*proof timeout|bounded library wait)', text, re.M):
		return 'timeout', []
	if code < 0 or code >= 0x80000000:
		return 'crash', []
	if 'UNSAFE' in text or code == 43:
		return 'unsafe', re.findall('^UNSAFE .*', text, re.M)
	text = text.replace('\r\n', '\n')
	if not text.endswith('\n'):
		return 'error', ['truncated output']
	lines = text.split('\n')[:-1]
	if code == 3 and len(lines) == 2 and re.fullmatch(fr'SKIP {case}: trace\.cpp:[1-9][0-9]*: '
		r'(D3D12 debug layer|DXGI debug layer|WARP adapter) unavailable', lines[0]) and lines[1] == 'Total: 1, passed: 0, failed: 0, skipped: 1':
		return 'skipped', []
	try:
		return judge(case, step, code, lines)
	except c_malformed as problem:
		return 'error', [str(problem)]


def baseline_problem(case, status, code, text, recorded):
	"""The pinned library must behave exactly as recorded, and as the hand-written table says."""
	entry = expected.cases[case]
	lines = text.replace('\r\n', '\n').split('\n')[:-1]
	if status != entry.today:
		return f'{status} instead of {entry.today}'
	if dict(exit=code, lines=lines) != recorded.get(case):
		return 'log differs from baseline.json'
	if status == 'red':
		found = [fields(line, 'case action object queue scope native gate work') for line in lines if line.startswith('FINDING')]
		first = (found[0]['action'], found[0]['object'].partition('#')[0].partition(':')[0]) if found else ()
		if first != entry.first:
			return f'first finding {first} instead of {entry.first}'
	return None


# what the design lets slice 1a add to, move in or drop from today's healthy call order. the gpu objects now go in shutdown and
# the fonts still with the renderer, so where DirectWrite is released is free. that it is released, every STATE line checks
free = re.compile(r'(GetDeviceRemovedReason|DestroyWindow|ShowWindow|RegisterClassEx|UnregisterClass|GetModuleHandleEx|FreeLibrary|'
	r'PostQuitMessage|GetCompletedValue fence#\d+ = 0$|Release dwrite#\d+$|STATE |DRAINED |VERDICT |test: )')


def unbounded_wait(data):
	"""From step 3 on no wait of a standalone context may last forever (5.4)."""
	return 'a wait without a limit' if re.search(rb'^test: wait limit=4294967295\r?$', data, re.M) else None


def without_limits(data):
	"""The recorded traces are older than these lines."""
	return re.sub(rb'^test: wait limit=\d+\r?\n', b'', data, flags=re.M)


def native_order(data):
	lines, proved = [], False
	for line in data.decode('ascii').replace('\r\n', '\n').split('\n'):
		if not line or free.match(line):
			continue
		# a proof reads the fence once more after the wait
		if not proved and lines and re.fullmatch(r'WaitForSingleObject event#\d+ = 0x0', lines[-1]) and re.match('GetCompletedValue ', line):
			proved = True
			continue
		proved = False
		lines.append(line)
	return lines


def order_problem(got, want):
	"""The first call that differs, or None."""
	for i in range(max(len(got), len(want))):
		found, wanted = (lines[i] if i < len(lines) else 'nothing' for lines in (got, want))
		if found != wanted:
			return f'call {i + 1}: {found} instead of {wanted}'
	return None


def unasked_proof(data):
	"""A fence that has passed proves nothing until its device was asked too, before anything else happens (5.1)."""
	signaled, passed = {}, None
	for line in data.decode('ascii').splitlines():
		if match := re.fullmatch(r'Signal queue#\d+ (fence#\d+) value=(\d+)', line):
			signaled[match[1]] = int(match[2])
		if line.startswith('GetDeviceRemovedReason '):
			passed = None
		elif match := re.fullmatch(r'GetCompletedValue (fence#\d+) = (\d+)', line):
			if match[1] in signaled and int(match[2]) >= signaled[match[1]]:
				passed = passed or line
		elif passed and not line.startswith('test: '):
			return f'{line} after {passed} without asking the device'
	return None
