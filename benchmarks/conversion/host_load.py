"""Windows x64 counters for the fixed study03 recording host. CPU ticks are 100 ns."""

import ctypes as c
import os
import struct
import time
import uuid

kernel = c.windll.kernel32
handle = c.c_void_p
pinned = 6
processors = 32


def checked(ok):
	if not ok:
		raise c.WinError()


def sibling():
	if struct.calcsize('P') != 8 or kernel.GetActiveProcessorGroupCount() != 1 or os.cpu_count() != processors:
		raise ValueError('expected x64, one 32-processor group')
	info = c.create_string_buffer(8192)
	size = c.c_ulong(len(info))
	checked(kernel.GetLogicalProcessorInformationEx(0, info, c.byref(size)))
	offset = 0
	while offset < size.value:
		kind, length, count, mask, group = struct.unpack_from('<II22xHQH', info, offset)
		if kind or count != 1 or group or length < 48 or offset + length > size.value:
			raise ValueError('unexpected processor topology')
		if mask & (1 << pinned) and mask.bit_count() == 2:
			return (mask ^ (1 << pinned)).bit_length() - 1
		offset += length
	raise ValueError('no SMT sibling')


def power():
	state = (c.c_ubyte * 12)()
	checked(kernel.GetSystemPowerStatus(state))
	ptr = handle()
	code = c.windll.powrprof.PowerGetActiveScheme(None, c.byref(ptr))
	if code:
		raise c.WinError(code)
	try:
		return [state[0], str(uuid.UUID(bytes_le=c.string_at(ptr, 16)))]
	finally:
		kernel.LocalFree(ptr)


def times(function, obj):
	t = (c.c_ulonglong * 4)()
	checked(function(handle(obj), *(c.byref(t, 8 * i) for i in range(4))))
	return t[0], t[2] + t[3]


def processes():
	# PROCESSENTRY32W, x64. No command lines, module paths or process memory.
	entry = c.create_string_buffer(568)
	struct.pack_into('<I', entry, 0, len(entry))
	kernel.CreateToolhelp32Snapshot.restype = handle
	kernel.OpenProcess.restype = handle
	snap = kernel.CreateToolhelp32Snapshot(2, 0)
	checked(snap != handle(-1).value)
	result = {}
	try:
		checked(kernel.Process32FirstW(handle(snap), entry))
		while True:
			pid = struct.unpack_from('<I', entry, 8)[0]
			proc = kernel.OpenProcess(0x1000, False, pid) if pid else None
			if proc:
				try:
					created, ticks = times(kernel.GetProcessTimes, proc)
					name = c.wstring_at(c.addressof(entry) + 44).lower().removesuffix('.exe')
					result[f'{pid}:{created}'] = (name, ticks)
				finally:
					kernel.CloseHandle(handle(proc))
			if not kernel.Process32NextW(handle(snap), entry):
				if kernel.GetLastError() != 18:
					raise c.WinError()
				break
	finally:
		kernel.CloseHandle(handle(snap))
	return result


def snapshot():
	jobs = processes()
	state = power()
	# SystemProcessorPerformanceInformation: idle, kernel (including idle), user.
	raw = c.create_string_buffer(48 * processors)
	size = c.c_ulong()
	status = c.windll.ntdll.NtQuerySystemInformation(8, raw, len(raw), c.byref(size))
	if status or size.value != len(raw):
		raise ValueError(f'per-LP counters unavailable: {status}, {size.value}')
	return dict(jobs=jobs, power=state, ns=time.perf_counter_ns(), lp=list(struct.iter_unpack('<QQQ24x', raw)))


def interval(first, last):
	jobs = {}
	for pid, (name, ticks) in last['jobs'].items():
		delta = ticks - first['jobs'].get(pid, (name, 0))[1]
		if delta:
			jobs[name] = jobs.get(name, 0) + delta
	return dict(start=first['ns'], end=last['ns'], power=[first['power'], last['power']], jobs=jobs,
		lp=[[y - x for x, y in zip(a, b)] for a, b in zip(first['lp'], last['lp'])], children=[])


def launch_child(exe, scale, order, mode, path):
	# Popen closes the initial thread handle immediately. Keep both handles until exit.
	import _winapi as win
	import msvcrt
	import subprocess

	with path.open('xb') as stream, open(os.devnull, 'rb') as null:
		output, empty = (msvcrt.get_osfhandle(f.fileno()) for f in (stream, null))
		startup = subprocess.STARTUPINFO(dwFlags=subprocess.STARTF_USESTDHANDLES,
			hStdInput=empty, hStdOutput=output, hStdError=output, lpAttributeList={'handle_list': [empty, output]})
		command = subprocess.list2cmdline([exe, scale, order, mode])
		for obj in (output, empty):
			os.set_handle_inheritable(obj, True)
		process, thread, _, _ = win.CreateProcess(str(exe), command, None, None, True, 4, None, None, startup)
		try:
			checked(kernel.SetThreadAffinityMask(handle(thread), 1 << pinned))
			checked(kernel.ResumeThread(handle(thread)) == 1)
			if win.WaitForSingleObject(process, 30000) != win.WAIT_OBJECT_0:
				raise TimeoutError('process did not finish within 30 s')
			if win.GetExitCodeProcess(process):
				raise ValueError('child failed: ' + path.name)
			return [times(kernel.GetProcessTimes, process)[1], times(kernel.GetThreadTimes, thread)[1]]
		finally:
			try:
				if win.WaitForSingleObject(process, 0) != win.WAIT_OBJECT_0:
					win.TerminateProcess(process, 1)
					win.WaitForSingleObject(process, 5000)
			finally:
				win.CloseHandle(thread)
				win.CloseHandle(process)
