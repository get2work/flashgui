"""Starts test programs that need a window or a device, for the run.py of the harnesses. desktop_batch.h does the work: one run at a time on the
whole PC, one private desktop for all cases, a pause between two of them, a progress file, and a stop as soon as dwm.exe changes.

    with desktop_batch.c_batch(worker, out, len(cases), limit=75) as batch:
        code = batch.run(case)     # the exit code, None after the limit. the log is out/<case>.log
"""
import os
from pathlib import Path
import re
import subprocess


class c_stopped(ValueError):
	"""Nothing else may be started. It is no result of the case that comes next."""


def environment(folder):
	return dict(os.environ, TMP=str(folder), TEMP=str(folder), CL='', _CL_='', LINK='', _LINK_='')


def build_launcher(folder):
	"""For workers whose own runner is older than desktop_batch.h. Needs x64 vcvars64."""
	folder.mkdir(parents=True)
	runner = Path(__file__).resolve().parent / 'runner.cpp'
	done = subprocess.run(['cl', '/nologo', '/std:c++17', '/permissive-', '/utf-8', '/EHsc', '/W4', '/WX', '/O2', '/MT', '/DNDEBUG', '/DUNICODE', '/D_UNICODE',
		runner, '/Fe:launcher.exe'], cwd=folder, env=environment(folder), capture_output=True, text=True, errors='replace', timeout=120)
	if done.returncode:
		raise ValueError(f'the launcher does not build: {done.stdout[-2000:]}')
	return folder / 'launcher.exe'


def without_adapters(text):
	"""A log for a judge that knows every line of the case. graphics_card.h adds one at the start and one for the first device of each api."""
	return re.sub(r'(?m)^(?:ADAPTER D3D1[12] [^\n]*, (?:software|HARDWARE)|CARD (?:closed|open), \d+ calls redirected, \d+ drivers watched)\r?\n', '', text)


class c_batch:
	def __init__(self, worker, out, count, limit, folder=None, old=False, injected=False, total=1800):
		"""folder: where the worker runs, otherwise out. old: its runner cannot start a batch. injected: it fakes lost devices and says so in its log."""
		self.m_command = [worker, '--batch', '-', '--worker', worker, '--out', out, '--count', str(count), '--limit', str(limit), '--total', str(total),
			*['--injected'] * injected]
		self.m_folder = folder or out
		if old:
			self.m_command[0] = build_launcher(Path(out) / 'launcher')
		self.m_process = None

	def __enter__(self):
		self.m_process = subprocess.Popen(self.m_command, cwd=self.m_folder, env=environment(self.m_folder), stdin=subprocess.PIPE, stdout=subprocess.PIPE,
			stderr=subprocess.STDOUT, text=True, errors='replace', bufsize=1)
		return self

	def run(self, case, needs='window'):
		try:
			self.m_process.stdin.write(f'{case} {needs}\n')
		except OSError:
			pass # it has stopped, and says why
		for line in self.m_process.stdout:
			words = line.split()
			if words[:2] == ['RESULT', case]:
				return None if words[2] == 'timeout' else int(words[2])
			self.other(line)
		raise c_stopped('the parent of the desktop tests ended without a word')

	@staticmethod
	def other(line):
		if line.startswith('STOPPED '):
			raise c_stopped('desktop tests stopped, ' + line.removeprefix('STOPPED ').strip())
		print(line, end='', flush=True)

	def __exit__(self, kind, error, trace):
		try:
			# without its input it ends a running child and then itself
			self.m_process.stdin.close()
		except OSError:
			pass
		try:
			for line in self.m_process.stdout:
				if kind is None:
					self.other(line)
		finally:
			self.m_process.stdout.close()
			self.m_process.wait(30)
		return False


def stand_in(invoke):
	"""Takes the place of c_batch in the unit tests of the harnesses, invoke(command, folder, log, limit) that of the worker."""
	class c_stand_in:
		def __init__(self, worker, out, count, limit, folder=None, **_):
			self.m_worker, self.m_out, self.m_limit, self.m_folder = worker, Path(out), limit, folder or out

		def __enter__(self):
			return self

		def __exit__(self, *_):
			return False

		def run(self, case, needs='window'):
			return invoke([self.m_worker, '--case', case], self.m_folder, self.m_out / f'{case}.log', self.m_limit)

	return c_stand_in
