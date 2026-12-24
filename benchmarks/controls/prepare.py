"""Stage the P01-006.b source variant in a new directory; optional private MSVC build."""

import argparse
import hashlib
from pathlib import Path
import re
import shutil
import subprocess


here = Path(__file__).resolve().parent
root = here.parents[1]


def sha256(data):
	return hashlib.sha256(data).hexdigest()


def stage(src):
	patterns = ('flashgui/*.cpp', 'flashgui/*.h', 'flashgui/include/*.h', 'flashgui/include/flashgui/*.h',
		'flashgui/images/stb_image.h', 'flashgui/shaders/*.h', 'flashgui/shaders/quad_*.c',
		'benchmarks/*.h', 'benchmarks/*.cpp', 'exe_demo/images/logo.h')
	for pattern in patterns:
		for path in root.glob(pattern):
			dest = src / path.relative_to(root)
			dest.parent.mkdir(parents=True, exist_ok=True)
			shutil.copyfile(path, dest)

	# Only replacement lines, indexed into the original LF-normalized files.
	delta = (here / 'variant.delta').read_text(encoding='utf-8')
	inputs = {'flashgui/ab_probe.h', 'flashgui/dx11_backend.cpp', 'flashgui/dx12_backend.cpp', 'benchmarks/main.cpp'}
	for section in re.split(r'^@@ (?=[a-z])', delta, flags=re.M)[1:]:
		header, edits = section.split('\n', 1)
		name, before, after = header.split()
		inputs.remove(name)
		path = src / name
		text = path.read_text(encoding='utf-8') if path.exists() else ''
		# The DX11 edits end before the independent idle-query implementation.
		tail = ''
		if name == 'flashgui/dx11_backend.cpp':
			text, marker, suffix = text.partition('bool c_dx11_backend::flush_queue()')
			if not marker:
				raise ValueError('missing DX11 boundary')
			tail = marker + suffix
		if sha256(text.encode()) != before:
			raise ValueError(f'{name} changed; review the variant before using it')
		lines = text.splitlines(keepends=True)
		for edit in reversed(re.split(r'^@@ ', edits, flags=re.M)[1:]):
			span, replacement = edit.split('\n', 1)
			start, stop = map(int, span.split(':'))
			lines[start:stop] = [replacement]
		data = ''.join(lines).encode()
		if sha256(data) != after:
			raise ValueError(f'{name} overlay mismatch')
		if name == 'benchmarks/main.cpp':
			path = path.with_name('ab_main.cpp')
		path.write_bytes(data + tail.encode())
	if inputs:
		raise ValueError('missing overlay inputs')
	with (src.parent / 'sources.sha256').open('x', encoding='utf-8') as file:
		for path in sorted(src.rglob('*')):
			if path.is_file():
				print(sha256(path.read_bytes()), path.relative_to(src).as_posix(), file=file)


def build(work, name):
	obj = work / 'obj' / name
	lib, bench = obj / 'lib', obj / 'bench'
	for directory in (lib, bench):
		directory.mkdir(parents=True)
	vcpkg = root / 'vcpkg_installed' / 'x64-windows-static'
	common = ('/c /Zi /nologo /diagnostics:column /sdl /O2 /Oi /GL /DNDEBUG /DNOMINMAX /D_UNICODE /DUNICODE '
		'/Gm- /EHsc /MT /GS /Gy /fp:precise /Zc:wchar_t /Zc:forScope /Zc:inline /permissive- /Gd /utf-8').split()
	if name == 'ab_ticks':
		common.append('/DP01_AB_RAW_GPU')
	common.append(f'/I{vcpkg / "include"}')
	fg = work / 'src' / 'flashgui'
	flags = ['cl.exe', *common, '/W3', '/external:W3', '/D_LIB', f'/Fo{lib}\\', f'/Fd{lib / "flashgui.pdb"}']
	cpp = [*flags, '/std:c++latest', '/TP', f'/Fp{lib / "flashgui.pch"}']
	sources = 'draw_batch.cpp dx11_backend.cpp dx11_hosted_backend.cpp dx11_pipeline.cpp dx12_backend.cpp dx12_custody.cpp dx12_hosted_backend.cpp dx12_pipeline.cpp flashgui.cpp fonts.cpp frame_pacer.cpp hosted.cpp image_decoder.cpp input.cpp renderer.cpp win32_input.cpp window.cpp window_control.cpp window_frame.cpp'
	subprocess.run([*cpp, '/Ycpch.h', 'pch.cpp'], cwd=fg, check=True)
	subprocess.run([*cpp, '/Yupch.h', *sources.split()], cwd=fg, check=True)
	subprocess.run([*flags, '/std:clatest', '/TC', 'shaders/quad_ps.c', 'shaders/quad_vs.c'], cwd=fg, check=True)
	library = obj / 'flashgui.lib'
	search = f'/LIBPATH:{vcpkg / "lib"}'
	subprocess.run(['lib.exe', '/NOLOGO', '/MACHINE:X64', '/LTCG', f'/OUT:{library}', search, 'dcomp.lib',
		*sorted(lib.glob('*.obj'))], cwd=obj, check=True)
	subprocess.run(['cl.exe', *common, '/W4', '/external:W4', '/D_CONSOLE', '/std:c++17', '/TP',
		f'/I{fg / "include"}', f'/Fo{bench}\\', f'/Fd{bench / "vc.pdb"}', 'ab_main.cpp', 'workloads.cpp',
		'report.cpp', 'environment.cpp', 'alloc_counter.cpp'], cwd=work / 'src' / 'benchmarks', check=True)
	libs = ('d3d11 d3d12 dxgi dxguid dcomp d3dcompiler dwrite DirectX-Guids powrprof dwmapi kernel32 user32 gdi32 '
		'winspool comdlg32 advapi32 shell32 ole32 oleaut32 uuid odbc32 odbccp32 DirectX-Headers').split()
	output = work / 'bin' / (name + '.exe')
	subprocess.run(['link.exe', '/NOLOGO', f'/OUT:{output}', search, *(item + '.lib' for item in libs), '/MANIFEST',
		"/MANIFESTUAC:level='asInvoker' uiAccess='false'", '/manifest:embed', '/DEBUG', f'/PDB:{output.with_suffix(".pdb")}',
		'/SUBSYSTEM:CONSOLE', '/OPT:REF', '/OPT:ICF', '/LTCG', '/DYNAMICBASE', '/NXCOMPAT', '/MACHINE:X64',
		*sorted(bench.glob('*.obj')), library], cwd=obj, check=True)
	print(output.name, sha256(output.read_bytes()), flush=True)


if __name__ == '__main__':
	parser = argparse.ArgumentParser(description=__doc__, allow_abbrev=False)
	parser.add_argument('work', type=Path)
	parser.add_argument('--build', action='store_true')
	args = parser.parse_args()
	work = args.work.resolve()
	if (root / '_scratch') not in work.parents:
		parser.error('use a new directory under _scratch')
	work.mkdir(parents=True)
	stage(work / 'src')
	if args.build:
		(work / 'bin').mkdir()
		for name in ('ab_control', 'ab_ticks'):
			build(work, name)
