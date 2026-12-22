"""run.py SOURCE CONFIG OUT: a dll with a hosted D3D12 context, docs/hosted_rendering_design.md 10.2.

exit, exit_settled: the process ends with live contexts. no native call may come out of the dll's static destructors.
unload_live, unload_retained: FreeLibrary, the dll has to stay. unload_after_shutdown: it has to go.
crash, abort and assert, each in the exe, in the dll and while the dll is loaded: the process ends by itself, no dialog waits for anybody.
census: the hosted sources import no function that hosted_dx12_watch.cpp does not know, 13.3.
SOURCE is a tree with flashgui/ and tests/. OUT must be new. x64 vcvars64, WARP and the debug layer. everything runs on a private
desktop. exit 0: all as expected, 1: not."""
import ctypes, msvcrt, os, pathlib, re, subprocess, sys, time
from ctypes import wintypes

root = pathlib.Path(__file__).resolve().parents[2]
source, config, out = pathlib.Path(sys.argv[1]).resolve(), sys.argv[2], pathlib.Path(sys.argv[3]).resolve()
vcpkg = next(folder / 'vcpkg_installed/x64-windows-static' for folder in (source, root, *root.parents) if (folder / 'vcpkg_installed').is_dir())
debug = config == 'Debug'
mode = ['/MTd', '/Od', '/D_DEBUG'] if debug else ['/MT', '/O2', '/DNDEBUG']
(out / 'library').mkdir(parents=True)
(out / 'tests').mkdir()
base = ['cl', '/nologo', '/c', '/MP2', '/permissive-', '/EHsc', '/utf-8', '/WX', *mode, '/DNOMINMAX', '/DUNICODE', '/D_UNICODE', f'/I{vcpkg / "include"}', f'/I{source / "flashgui/include"}']
link = ['link', '/nologo', '/INCREMENTAL:NO', '/IGNORE:4099', f'/LIBPATH:{vcpkg / ("debug/lib" if debug else "lib")}']

# imports that neither wait nor make or show anything
harmless = set("""AcquireSRWLockExclusive ReleaseSRWLockExclusive AllocateLocallyUniqueId CloseHandle FreeLibrary GetLastError SetLastError GetModuleHandleA GetModuleHandleW
GetModuleHandleExW GetProcAddress OutputDebugStringA OutputDebugStringW""".split())


def build(*command):
	done = subprocess.run([str(part) for part in command], cwd=out, capture_output=True, text=True, errors='replace')
	if done.returncode:
		sys.exit(done.stdout[-3000:])
	return done.stdout


def census():
	watched = re.search(r'imports\[\] = \{(.*?)\};', (here.parent / 'hosted_dx12_watch.cpp').read_text(encoding='utf-8'), re.S).group(1)
	known = harmless | set(re.findall(r'"(\w+)"', watched))
	libraries = [ctypes.WinDLL(name) for name in ('kernel32', 'user32', 'gdi32', 'advapi32', 'ole32', 'dxgi', 'd3d11', 'd3d12', 'dcomp', 'winmm', 'd3dcompiler_47')]
	used = set()
	for name in ('hosted', 'dx12_hosted_backend', 'dx12_custody', 'dx12_pipeline'):
		symbols = build('dumpbin', '/nologo', '/symbols', out / f'library/{name}.obj')
		used |= {each.removeprefix('__imp_') for each in re.findall(r' UNDEF .*External +\| (\w+)', symbols)}
	# the rest is the crt's, which is linked in
	return sorted(each for each in used - known if not each.startswith('_') and any(hasattr(library, each) for library in libraries)), len(used & known)


class s_startup(ctypes.Structure):
	_fields_ = [('cb', wintypes.DWORD), ('reserved', wintypes.LPWSTR), ('desktop', wintypes.LPWSTR), ('title', wintypes.LPWSTR), *((name, wintypes.DWORD) for name in 'x y width height columns rows fill flags'.split()),
		('show', wintypes.WORD), ('size', wintypes.WORD), ('data', ctypes.c_void_p), ('input', wintypes.HANDLE), ('output', wintypes.HANDLE), ('error', wintypes.HANDLE)]


class s_process(ctypes.Structure):
	_fields_ = [('process', wintypes.HANDLE), ('thread', wintypes.HANDLE), ('process_id', wintypes.DWORD), ('thread_id', wintypes.DWORD)]


kernel, user = ctypes.WinDLL('kernel32', use_last_error=True), ctypes.WinDLL('user32', use_last_error=True)
user.CreateDesktopW.restype = wintypes.HANDLE
visit = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)
desktop_name = f'flashgui_module_{os.getpid()}'
desktop = user.CreateDesktopW(desktop_name, None, None, 0, 0x1 | 0x2 | 0x80, None) # read, create windows, write
if not desktop:
	sys.exit(f'no private desktop, error {ctypes.get_last_error()}')


def run(case):
	"""the exit code or what was seen, and the log. a visible window ends the process at once"""
	log = out / f'{case}.log'
	with log.open('wb') as file:
		handle = msvcrt.get_osfhandle(file.fileno())
		os.set_handle_inheritable(handle, True)
		startup, process = s_startup(), s_process()
		startup.cb, startup.desktop, startup.flags = ctypes.sizeof(startup), desktop_name, 0x100
		startup.output = startup.error = handle
		if not kernel.CreateProcessW(str(out / 'hosted_module.exe'), ctypes.create_unicode_buffer(f'hosted_module.exe {case}'), None, None, True, 0x08000000, None, str(out), ctypes.byref(startup), ctypes.byref(process)):
			sys.exit(f'cannot start, error {ctypes.get_last_error()}')
	seen = []

	@visit
	def look(window, _):
		title = ctypes.create_unicode_buffer(80)
		user.GetWindowTextW(window, title, 80)
		if user.IsWindowVisible(window):
			seen.append(title.value or 'no title')
		return True

	code, start = wintypes.DWORD(259), time.monotonic()
	while kernel.WaitForSingleObject(wintypes.HANDLE(process.process), 50):
		user.EnumDesktopWindows(wintypes.HANDLE(desktop), look, 0)
		if seen or time.monotonic() - start > 60:
			kernel.TerminateProcess(wintypes.HANDLE(process.process), 1)
			kernel.WaitForSingleObject(wintypes.HANDLE(process.process), 5000)
			break
	kernel.GetExitCodeProcess(wintypes.HANDLE(process.process), ctypes.byref(code))
	timeout = time.monotonic() - start > 60
	for each in (process.process, process.thread):
		kernel.CloseHandle(wintypes.HANDLE(each))
	return f'window {seen[0]}' if seen else 'timeout' if timeout else code.value, log.read_text(encoding='utf-8', errors='replace')


here, tests = pathlib.Path(__file__).resolve().parent, pathlib.Path(__file__).resolve().parents[1]
build(*base, '/W3', '/D_LIB', '/Folibrary/', *sorted((source / 'flashgui/shaders').glob('quad_?s.c')))
build(*base, '/W3', '/D_LIB', '/std:c++latest', f'/I{source / "flashgui"}', '/Folibrary/', *sorted((source / 'flashgui').glob('*.cpp')))
build(*base, '/W4', '/std:c++17', '/Fotests/', here / 'module.cpp', tests / 'hosted_dx12_watch.cpp', tests / 'hosted_dx12_fixture.cpp')
build(*base, '/W4', '/std:c++17', here / 'host.cpp')
build(*link, '/DLL', '/OUT:hosted_module.dll', 'library/*.obj', 'tests/*.obj', *(f'{name}.lib' for name in 'DirectX-Guids d3d11 d3d12 dxgi dxguid dcomp d3dcompiler dwrite user32 gdi32 advapi32'.split()))
build(*link, '/OUT:hosted_module.exe', 'host.obj')

unknown, known = census()
failed = bool(unknown) or not known
print('FAILED' if failed else 'passed', 'census', known, 'imports known', *unknown, flush=True)
endings = {'crash': 0xC0000005, 'abort': 4} | ({'assert': 4} if debug else {})
expected = dict.fromkeys(('exit', 'exit_settled', 'unload_live', 'unload_retained', 'unload_after_shutdown'), 0) | {f'{how}_{where}': code for how, code in endings.items() for where in ('host', 'module', 'load') if (how, where) != ('crash', 'load')} # the loader takes that one for a failed load
for case, wanted in expected.items():
	code, log = run(case)
	good = code == wanted and (wanted or 'EXIT clean' in log)
	failed += not good
	print('passed' if good else 'FAILED', case, 'exit', code, '' if good else ' | '.join(log.splitlines()[-6:]), flush=True)
user.CloseDesktop(wintypes.HANDLE(desktop))
print(config, 'cases', len(expected) + 1, 'failed', int(failed))
raise SystemExit(bool(failed))
