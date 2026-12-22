"""Private Release x64 build; no project, solution or source staging changes."""

import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import sys


root = Path(__file__).resolve().parents[2]
scratch = root / '_scratch' / 'reboot-record'
library = Path('x64/Release/flashgui.lib')
vcpkg = root / 'vcpkg_installed/x64-windows-static'
sources = ['benchmarks/recording/recording.cpp', 'benchmarks/workloads.cpp', 'benchmarks/alloc_counter.cpp']


def directory(label):
	if not re.fullmatch('[a-z0-9][a-z0-9_-]{0,39}', label):
		raise ValueError('invalid scratch label')
	path = scratch / label
	if path.resolve() != path:
		raise ValueError('redirected output directory')
	return path


def digest(path):
	return hashlib.sha256(path.read_bytes()).hexdigest()


def clean_source(label):
	if not isinstance(label, str) or not re.fullmatch('[a-zA-Z0-9][a-zA-Z0-9_-]*', label):
		raise ValueError('expected a verify_clean label, not a path')
	return root / '_scratch' / label / 'source'


def dependency(path):
	if path.resolve() != path or not path.is_file() or not path.stat().st_size:
		raise ValueError(f'missing, empty or redirected dependency: {path.relative_to(root)}')
	return path.stat().st_mtime_ns


def verify_archive(source, manifest, newest, stamp):
	# verify_clean hashes sources, not binaries. Check this archive against the same tree's objects.
	headers = source / 'flashgui'
	archive = (source / library).read_bytes()
	for path in headers.rglob('*'):
		if path.suffix.lower() not in ('.h', '.hpp', '.inl', '.cpp', '.c'):
			continue
		if path.relative_to(source).as_posix() not in manifest:
			raise ValueError(f'unlisted snapshot input: {path.name}')
		if path.suffix.lower() in ('.cpp', '.c'):
			obj = headers / 'x64/Release' / (path.stem + '.obj')
			if not newest <= dependency(obj) <= stamp or obj.read_bytes() not in archive:
				raise ValueError(f'stale or mismatched library object: {obj.name}')


def snapshot_inputs(label):
	source = clean_source(label)
	index = source.parent / 'inputs.tsv'
	log = source.parent / 'release.log'
	stamp = dependency(source / library)
	if not dependency(index) <= stamp <= dependency(log):
		raise ValueError('Release library outside verify_clean build interval')
	text = log.read_text(encoding='utf-8')
	output = f'flashgui.vcxproj -> <root>\\{(source / library).relative_to(root)}'
	if output.lower() not in text.lower() or 'Build succeeded.' not in text:
		raise ValueError('missing matching successful Release build')

	files = [source / library, index, log, Path(__file__).resolve()]
	manifest = {}
	newest = 0
	for row in index.read_text(encoding='utf-8').splitlines():
		name, expected = row.split('\t')
		if not re.fullmatch(r'(?:[\w-]+/)*[\w-]+(?:\.[\w-]+)+', name) or name in manifest:
			raise ValueError('invalid verify_clean inventory')
		path = source / name
		newest = max(newest, dependency(path))
		if newest > stamp or digest(path) != expected:
			raise ValueError(f'stale library or changed snapshot input: {name}')
		manifest[name] = expected
		if name.startswith('flashgui/'):
			files.append(path)

	for name in ('flashgui/backend.h', 'flashgui/include/flashgui_dx11.h', 'flashgui/renderer.cpp'):
		if name not in manifest:
			raise ValueError(f'missing snapshot dependency: {name}')
	verify_archive(source, manifest, newest, stamp)

	for name in [*sources, 'benchmarks/bench.h', 'exe_demo/images/logo.h']:
		path = root / name
		dependency(path)
		if name != sources[0] and digest(path) != manifest.get(name):
			raise ValueError(f'workload differs from snapshot: {name}')
		files.append(path)
	for name in ('include/directx/d3dx12.h', 'lib/DirectX-Guids.lib', 'lib/DirectX-Headers.lib'):
		if dependency(vcpkg / name) > stamp:
			raise ValueError(f'installed dependency newer than library: {name}')
		files.append(vcpkg / name)
	return {file.relative_to(root).as_posix(): digest(file) for file in files}


def build(label, clean):
	out = directory(label)
	source = clean_source(clean)
	headers = source / 'flashgui'
	pinned = snapshot_inputs(clean)
	out.mkdir(parents=True)
	tools = Path(os.environ['ProgramFiles']) / 'Microsoft Visual Studio/18/Community/VC/Auxiliary/Build/vcvars64.bat'
	flags = ('/nologo /std:c++17 /W4 /WX /MT /O2 /Oi /GL /Gy /EHsc /permissive- /utf-8 /fp:precise '
		'/DNOMINMAX /DNDEBUG /D_CONSOLE /DUNICODE /D_UNICODE').split()
	libs = 'd3d11 d3d12 dxgi dxguid dcomp d3dcompiler dwrite DirectX-Guids DirectX-Headers user32 gdi32 ole32 dwmapi'
	relative = lambda path: os.path.relpath(path, out)
	command = ['cl.exe', *flags, '/I' + relative(headers / 'include'), '/I' + relative(headers),
		'/I' + relative(vcpkg / 'include'), *(relative(root / name) for name in sources), '/Fe:recording.exe',
		'/link', '/WX', '/LTCG', '/INCREMENTAL:NO', '/OPT:REF', '/MACHINE:X64', '/SUBSYSTEM:CONSOLE',
		relative(source / library), '/LIBPATH:' + relative(vcpkg / 'lib'), *(name + '.lib' for name in libs.split())]
	env = dict(os.environ, TEMP=str(out), TMP=str(out), CL='', _CL_='', LINK='', _LINK_='')
	subprocess.run(f'cmd.exe /d /s /c "call "{tools}" && {subprocess.list2cmdline(command)}"',
		cwd=out, env=env, check=True)
	if snapshot_inputs(clean) != pinned:
		raise ValueError('inputs changed during build')
	manifest = dict(clean=clean, inputs=pinned, executable=digest(out / 'recording.exe'),
		toolset='VS18 Community x64', command=command)
	(out / 'build.json').write_text(json.dumps(manifest, indent=2) + '\n', encoding='ascii')


if __name__ == '__main__':
	parser = argparse.ArgumentParser(description=__doc__, allow_abbrev=False)
	parser.add_argument('build', help='fresh recording build label')
	parser.add_argument('--clean', required=True, help='successful tools/verify_clean build label below _scratch')
	args = parser.parse_args()
	try:
		build(args.build, args.clean)
	except (OSError, ValueError, subprocess.SubprocessError, KeyError) as error:
		sys.exit(f'recording build failed: {error}')
