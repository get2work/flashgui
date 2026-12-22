"""Stage two verified source sets; rebuild the libraries and the same private caller."""

import argparse
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from recording.build import dependency, digest, library, root, vcpkg, verify_archive

scratch = root / '_scratch/p04-conversion'
tool = root / 'benchmarks/conversion'
shim = root / '_scratch/vcpkg_include.props'
indexes = {
	'before': ('p03final', '229df3f04d4840f9c297ebf02127f8edc65917a0876fb1946a14e7527c6a64a9'),
	'current': ('upload-candidate', '1a84887840b4fac71b29e345d9c598b8ddc690961f5a67d532e5c1cb7e957f19'),
}


def directory(label):
	path = scratch / label
	if not re.fullmatch('[a-z0-9][a-z0-9_-]{0,23}', label) or path.resolve() != path:
		raise ValueError('invalid or redirected output path')
	return path


def inventory(arm):
	label, expected = indexes[arm]
	index = root / '_scratch' / label / 'inputs.tsv'
	if digest(index) != expected:
		raise ValueError('unexpected inventory: ' + label)
	source = root if arm == 'current' else index.parent / 'source'
	files = dict(row.split('\t') for row in index.read_text().splitlines())
	for name, sha in files.items():
		dependency(source / name)
		if digest(source / name) != sha:
			raise ValueError('input changed: ' + name)
	return source, files


def inputs():
	paths = [tool / 'build.py', tool / 'conversion.cpp', root / 'benchmarks/recording/build.py', shim,
		vcpkg / 'lib/DirectX-Guids.lib', vcpkg / 'lib/DirectX-Headers.lib']
	paths.extend(p for p in (vcpkg / 'include/directx').rglob('*') if p.is_file())
	return {p.relative_to(root).as_posix(): digest(p) for p in paths}


def verify(path):
	pin = json.loads((path / 'build.json').read_text())
	if inputs() != pin['inputs']:
		raise ValueError('build dependency changed')
	for arm in indexes:
		source, files = inventory(arm)
		if pin[arm] != files:
			raise ValueError('manifest changed')
		stage = path / arm
		for name, sha in files.items():
			if name.startswith('flashgui/') and digest(stage / name) != sha:
				raise ValueError('staged input changed: ' + name)
		verify_archive(stage, files, max(dependency(stage / k) for k in files if k.startswith('flashgui/')),
			dependency(stage / library))
	for name, sha in pin['products'].items():
		if digest(path / name) != sha:
			raise ValueError('product changed: ' + name)


def build(path):
	if os.environ.get('VSCMD_ARG_TGT_ARCH') != 'x64':
		raise ValueError('use VS x64 Native Tools')
	path.mkdir(parents=True)
	pin = dict(inputs=inputs(), products={}, commands=[], compiler=os.environ['VCToolsVersion'],
		sdk=os.environ['WindowsSDKVersion'])
	tmp = path / 'tmp'
	tmp.mkdir()
	env = dict(os.environ, TEMP=str(tmp), TMP=str(tmp), CL='', _CL_='', LINK='', _LINK_='')
	for arm in indexes:
		source, files = inventory(arm)
		pin[arm] = files
		stage = path / arm
		for name in files:
			if name.startswith('flashgui/'):
				(stage / name).parent.mkdir(parents=True, exist_ok=True)
				shutil.copyfile(source / name, stage / name)
		for config in ('Debug', 'Release'):
			out = stage / 'x64' / config
			out.mkdir(parents=True)
			flags = '/nologo /std:c++17 /W4 /WX /EHsc /permissive- /utf-8 /fp:precise /DNOMINMAX /D_CONSOLE /DUNICODE /D_UNICODE'.split()
			flags += ('/MT /O2 /Oi /GL /Gy /DNDEBUG' if config == 'Release' else '/MTd /Od /ZI /D_DEBUG').split()
			if arm == 'before':
				flags.append('/Dpre_p04')
			libs = 'd3d11 d3d12 dxgi dxguid dcomp d3dcompiler dwrite DirectX-Guids DirectX-Headers user32 gdi32 ole32 dwmapi'
			rel = lambda p: os.path.relpath(p, out)
			msbuild = ['MSBuild.exe', rel(stage / 'flashgui/flashgui.vcxproj'), '/p:Configuration=' + config,
				'/p:Platform=x64', '/p:VcpkgManifestInstall=false', '/p:ForceImportAfterCppProps=' + str(shim),
				'/p:SolutionDir=' + str(stage) + '\\', '/nr:false', '/warnAsError']
			caller = ['cl.exe', *flags, '/I../../flashgui/include', '/I../../flashgui', '/I' + rel(vcpkg / 'include'),
				rel(tool / 'conversion.cpp'), rel(root / 'benchmarks/alloc_counter.cpp'), '/Fe:conversion.exe', '/link',
				'/WX', '/MACHINE:X64', '/SUBSYSTEM:CONSOLE',
				*(['/LTCG', '/OPT:REF', '/INCREMENTAL:NO', '/MAP'] if config == 'Release' else ['/DEBUG', '/INCREMENTAL']), 'flashgui.lib',
				'/LIBPATH:' + rel(vcpkg / 'lib'), *(name + '.lib' for name in libs.split())]
			for command in (msbuild, caller):
				pin['commands'].append([arg.replace(str(root), '<root>') for arg in command])
				print(arm, config, command[0], flush=True)
				result = subprocess.run(command, cwd=out, env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
				log = result.stdout.decode(errors='replace').replace(str(root), '<root>').replace('\r', '')
				(out / (command[0] + '.log')).write_text(log, encoding='utf-8')
				if result.returncode:
					print(log[-2400:])
					result.check_returncode()
			for name in ('flashgui.lib', 'conversion.exe'):
				pin['products'][(out / name).relative_to(path).as_posix()] = digest(out / name)
	(path / 'build.json').write_text(json.dumps(pin, indent=2) + '\n')
	verify(path)
	print('verified', digest(path / 'build.json'))


if __name__ == '__main__':
	parser = argparse.ArgumentParser(description=__doc__)
	parser.add_argument('label')
	build(directory(parser.parse_args().label))
