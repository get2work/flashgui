"""check_case_needs.py RUNNER OUT: every case with windows, desktops and devices refused. what each asks for first has to fit tests/case_needs.cpp. creates nothing"""
import collections
import pathlib
import re
import subprocess
import sys

runner, out = pathlib.Path(sys.argv[1]).resolve(), pathlib.Path(sys.argv[2]).resolve()
needs = {line.split()[1]: line.split()[0] for line in subprocess.run([runner, '--needs'], capture_output=True, text=True, check=True).stdout.splitlines()}
text = subprocess.run([runner, '--batch', 'all', '--dry', '--out', out], capture_output=True, text=True).stdout
fits = {'nothing': ('PASS', 'SKIP'), 'messages': ('CreateWindowExW', 'CreateWindowExA'),
	'device': ('CreateDXGIFactory2', 'D3D11CreateDevice', 'SKIP'), 'window': ('CreateWindowExW', 'CreateWindowExA', 'CreateDXGIFactory2', 'D3D11CreateDevice')}
counts, wrong = collections.Counter(), []
for line in text.splitlines():
	if found := re.match(r'(PASS|FAIL|SKIP|CRASH|HANG|REFUSED) (\w+)(?:: (?:REFUSED (\w+),)?)?', line):
		need, first = needs[found[2]], found[3] or found[1]
		counts[need, first] += 1
		if first not in fits[need]:
			wrong.append(f'{found[2]}: {need}, but {line[:200]}')
for (need, first), count in sorted(counts.items()):
	print(f'{need:9} {first:20} {count}')
print(text.splitlines()[-1])
print(*wrong, sep='\n')
expected = sum(need != 'shown' for need in needs.values()) # those run by name only
print(f'cases={sum(counts.values())} of {expected} wrong={len(wrong)}')
raise SystemExit(bool(wrong) or sum(counts.values()) != expected)
