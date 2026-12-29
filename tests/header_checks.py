"""From x64 Native Tools: python -B tests/header_checks.py x64/Release/flashgui.lib

Use --debug for an x64 Debug library. Requires the project's directx-headers install.
Checks the VS project declarations and real CL include closures, not imported MSBuild logic.
"""

import argparse
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
import textwrap
import xml.etree.ElementTree as et


root = Path(__file__).resolve().parents[1]
core = root / 'flashgui'
triplet = root / 'vcpkg_installed/x64-windows-static/include'
interop = {'flashgui_dx11.h', 'flashgui_dx12.h'}
public = interop | {'flashgui.h', 'flashgui/draw_batch.h', 'flashgui/draw_list.h', 'flashgui/drawing.h', 'flashgui/effects.h', 'flashgui/frame_pacing.h', 'flashgui/frame_stats.h', 'flashgui/handles.h',
	'flashgui/hosted.h', 'flashgui/input.h', 'flashgui/path.h', 'flashgui/preview.h', 'flashgui/renderer.h', 'flashgui/text_layout.h', 'flashgui/ui.h', 'flashgui/ui_style.h', 'flashgui/vec2.h', 'flashgui/win32_input.h', 'flashgui/window.h', 'flashgui/window_desc.h'}
private = {'curves.h', 'ansi_input.h', 'backend.h', 'dx11_backend.h', 'dx11_hosted_backend.h', 'dx11_pipeline.h', 'dx12_backend.h', 'dx12_custody.h', 'dx12_frame_resource.h',
	'dx12_hosted_backend.h', 'dx12_hosted_inventory.h', 'dx12_pipeline.h', 'dx12_pso_builder.h', 'dx12_root_sig_builder.h', 'dx12_shader_loader.h', 'fonts.h', 'frame_pacer.h', 'frame_stats.h',
	'framework.h', 'hosted_backend.h', 'hosted_frames.h', 'hosted_uploads.h', 'image_decoder.h', 'mouse_capture.h', 'pch.h', 'resources.h', 'text_units.h', 'ui_capture_state.h', 'ui_choice.h', 'ui_edit.h', 'ui_layout_state.h', 'ui_notice_state.h', 'ui_paint.h', 'ui_popup_state.h', 'ui_state.h', 'ui_values.h', 'window_details.h', 'window_frame.h',
	'shaders/dx11_shaders.h', 'shaders/quad_ps.h', 'shaders/quad_vs.h'}
sources = {'curves.cpp', 'draw_batch.cpp', 'dx11_backend.cpp', 'dx11_hosted_backend.cpp', 'dx11_pipeline.cpp', 'dx12_backend.cpp', 'dx12_custody.cpp', 'dx12_hosted_backend.cpp', 'dx12_pipeline.cpp', 'effects.cpp', 'flashgui.cpp', 'fonts.cpp', 'frame_pacer.cpp',
	'hosted.cpp', 'image_decoder.cpp', 'input.cpp', 'pch.cpp', 'preview.cpp', 'renderer.cpp', 'text_layout.cpp', 'ui.cpp', 'ui_basic.cpp', 'ui_edit.cpp', 'ui_choice.cpp', 'ui_nav.cpp', 'ui_popup.cpp', 'ui_color.cpp', 'ui_keybind.cpp', 'ui_layout.cpp', 'ui_notice.cpp', 'ui_paint.cpp', 'ui_plot.cpp', 'ui_route.cpp', 'ui_slider.cpp', 'ui_style.cpp', 'ui_text.cpp', 'ui_text_field.cpp', 'ui_values.cpp', 'ui_window.cpp',
	'win32_input.cpp', 'window.cpp', 'window_control.cpp', 'window_frame.cpp', 'shaders/quad_ps.c', 'shaders/quad_vs.c'}
headers = private | {'include/' + name for name in public}
platform = 'user32 advapi32 d3d11 d3d12 dxgi dxguid dcomp d3dcompiler dwrite'.split()


def check_project(project):
	for tag, expected in [('ClCompile', sources), ('ClInclude', headers)]:
		items = [node.get('Include').replace('\\', '/') for node in project.findall(f'.//{{*}}{tag}[@Include]')]
		if sorted(items) != sorted(expected):
			raise ValueError(f'{tag} inventory mismatch or duplicate: {sorted(expected ^ set(items))}')

	# Checked across all configurations, including per-file overrides.
	settings = {
		'AdditionalDependencies': 'dcomp.lib;%(AdditionalDependencies)',
		'AdditionalOptions': '/utf-8 %(AdditionalOptions)',
		'PublicIncludeDirectories': '$(ProjectDir)\\include\\;',
		'PrecompiledHeaderFile': 'pch.h',
	}
	for node in project.iter():
		tag = node.tag.split('}')[-1]
		if tag in settings and (node.text or '').strip() != settings[tag]:
			raise ValueError(f'unapproved {tag}: {node.text}')
		if tag == 'PreprocessorDefinitions':
			unexpected = set((node.text or '').split(';')) - {
				'WIN32', '_DEBUG', 'NDEBUG', 'NOMINMAX', '_LIB', '%(PreprocessorDefinitions)'}
			if unexpected:
				raise ValueError(f'unapproved project definitions: {sorted(unexpected)}')
		if tag in {'ProjectReference', 'Reference', 'Library', 'PackageReference', 'AdditionalIncludeDirectories',
				'AdditionalLibraryDirectories', 'ForcedIncludeFiles', 'IncludePath', 'LibraryPath', 'ExternalIncludePath',
				'AdditionalInputs', 'ExternalIncludeDirectories', 'AdditionalModuleDependencies'}:
			raise ValueError(f'unapproved {tag}: {node.get("Include", node.text)}')
		if tag == 'Import' and node.get('Project') not in {
				r'$(VCTargetsPath)\Microsoft.Cpp.Default.props', r'$(VCTargetsPath)\Microsoft.Cpp.props',
				r'$(VCTargetsPath)\Microsoft.Cpp.targets', r'$(UserRootDir)\Microsoft.Cpp.$(Platform).user.props'}:
			raise ValueError(f'unapproved import: {node.get("Project")}')


def toolchain(work, debug):
	if os.environ.get('VSCMD_ARG_TGT_ARCH') != 'x64':
		raise SystemExit('run from an x64 Native Tools command prompt')
	vc = Path(os.environ['VCToolsInstallDir'])
	sdk = Path(os.environ['WindowsSdkDir'])
	version = os.environ['WindowsSDKVersion']
	includes = [vc / 'include'] + [sdk / 'Include' / version / name for name in ('ucrt', 'um', 'shared', 'winrt', 'cppwinrt')]
	libs = [vc / 'lib/x64'] + [sdk / 'Lib' / version / name for name in ('ucrt/x64', 'um/x64')]
	env = dict(os.environ, TMP=str(work), TEMP=str(work), CL='', _CL_='', LINK='', _LINK_='', LIBPATH='',
		INCLUDE=os.pathsep.join(map(str, includes)), LIB=os.pathsep.join(map(str, libs)))
	flags = ['/nologo', '/Y-', '/permissive-', '/utf-8', '/EHsc', '/W3', '/WX', '/MTd' if debug else '/MT']
	return env, flags, {path.resolve() for path in includes}


def compile_group(work, tools, files, options, allowed, public_root=None):
	work.mkdir()
	env, flags, system = tools
	subprocess.run(['cl', *flags, '/c', '/MP4', '/sourceDependencies', '.', *options, *files],
		cwd=work, env=env, check=True, timeout=180)
	for source, first in files.items():
		data = json.loads((work / (source.name + '.json')).read_text(encoding='utf-8-sig'))['Data']
		if Path(data['Source']).resolve() != source.resolve() or data.get('ImportedModules') or data.get('ImportedHeaderUnits'):
			raise ValueError(f'{source.name}: unexpected dependency report or module')
		closure = [Path(name).resolve() for name in data['Includes']]
		if first and first not in closure:
			raise ValueError(f'{source.name}: missing {first.name}')
		for path in closure:
			if path not in allowed and system.isdisjoint(path.parents):
				raise ValueError(f'{source.name}: forbidden include {path.name}')
			# DirectWrite brings dxgiformat.h through dcommon.h, not a device interface.
			name = path.name.lower()
			native = name in interop or name.startswith(('d3d', 'dxgi', 'dcomp', 'dxcore'))
			if public_root and first.name not in interop and native and name != 'dxgiformat.h':
				raise ValueError(f'{source.name}: native interop {name}')
		if public_root and first.name in interop and public_root / 'flashgui.h' not in closure:
			raise ValueError(f'{first.name}: missing umbrella')

	# Check auto-link directives even in objects a particular consumer never pulls in.
	objects = [source.stem + '.obj' for source in files]
	output = subprocess.check_output(['dumpbin', '/nologo', '/directives', *objects], cwd=work, env=env, timeout=60)
	for match in re.findall(rb'[/\-]defaultlib:("[^"]+"|\S+)', output.lower()):
		library = match.decode().strip('"').removesuffix('.lib')
		if library not in platform + ['libcpmt', 'libcpmtd', 'libcmt', 'libcmtd', 'oldnames', 'uuid', 'ole32']:
			raise ValueError(f'unapproved auto-link: {library}')


def check_public(work, tools):
	include = work / 'include'
	actual = {p.relative_to(core / 'include').as_posix() for p in (core / 'include').rglob('*') if p.is_file()}
	if actual != public:
		raise ValueError(f'public inventory mismatch: {sorted(public ^ actual)}')
	shutil.copytree(core / 'include', include, copy_function=shutil.copyfile)
	files = {}
	for name in sorted(public):
		header = include / name
		if name not in interop:
			text = re.sub(r'//[^\n]*|/\*.*?\*/', '', header.read_text(encoding='utf-8'), flags=re.S)
			if re.search(r'\b(?:ID3D|IDXGI|IDComposition|D3D\w*_|DXGI_)\w+', text):
				raise ValueError(f'{name}: native interop declaration')
		source = work / (header.stem + '.cpp')
		source.write_text(f'#include <{name}>\n', encoding='utf-8')
		files[source] = header
	for mode, macro in [('default', []), ('nominmax', ['/DNOMINMAX'])]:
		compile_group(work / mode, tools, files, ['/std:c++17', '/I', include, *macro], set(files.values()), include)
	print(f'PASS {len(files)} standalone public headers x 2 C++17 modes')


def guide_blocks(guide, code):
	parts = {name: textwrap.dedent(body) for name, body in re.findall(r'^[ \t]*//@(\w+)\n(.*?)^[ \t]*//@end\n', code, re.M | re.S)}
	blocks = re.findall(r'<!--code:(\w+)-->\n```cpp\n(.*?)```\n<!--/code-->', guide, re.S)
	if guide.count('```cpp') != len(blocks) or sorted(name for name, _ in blocks) != sorted(parts):
		raise ValueError('ui guide: its code blocks are not the marked parts of docs/guide_examples.cpp')
	for name, body in blocks:
		if body != parts[name]:
			raise ValueError(f'ui guide: block {name} differs from docs/guide_examples.cpp')
	return len(blocks)


# docs/ui.md shows nothing that is not compiled here
def check_guide(work, tools):
	guide = (root / 'docs/ui.md').read_text(encoding='utf-8')
	source = root / 'docs/guide_examples.cpp'
	code = source.read_text(encoding='utf-8')
	count = guide_blocks(guide, code)
	expect_rejection('differs from', guide_blocks, guide.replace('```cpp\n', '```cpp\n\n', 1), code)
	env, flags, _ = tools
	subprocess.run(['cl', *(flag for flag in flags if flag != '/W3'), '/W4', '/std:c++17', '/c', '/DUNICODE', '/D_UNICODE',
		'/I', core / 'include', source, f'/Fo{work / "guide.obj"}'], cwd=work, env=env, check=True, timeout=180)
	print(f'PASS {count} code blocks of docs/ui.md match docs/guide_examples.cpp and compile')


# the program of the README has to compile as it is printed there
def check_readme(work, tools):
	blocks = re.findall(r'<!--code:readme-->\n```cpp\n(.*?)```\n<!--/code-->', (root / 'README.md').read_text(encoding='utf-8'), re.S)
	if len(blocks) != 1:
		raise ValueError('README.md: expected one program between <!--code:readme--> and <!--/code-->')
	source = work / 'readme.cpp'
	source.write_text(blocks[0], encoding='utf-8')
	env, flags, _ = tools
	subprocess.run(['cl', *(flag for flag in flags if flag != '/W3'), '/W4', '/std:c++17', '/c', '/DUNICODE', '/D_UNICODE',
		'/I', core / 'include', source, f'/Fo{work / "readme.obj"}'], cwd=work, env=env, check=True, timeout=180)
	print('PASS the program of README.md compiles')


def check_core(work, tools, debug):
	if json.loads((root / 'vcpkg.json').read_text(encoding='utf-8'))['dependencies'] != ['directx-headers']:
		raise ValueError('unexpected package dependencies')
	check_project(et.parse(core / 'flashgui.vcxproj'))
	allowed = {core / name for name in headers | {'images/stb_image.h'}}
	allowed.update((triplet / 'directx').glob('*.h'))
	defines = ['/D_LIB', '/DNOMINMAX', '/DUNICODE', '/D_UNICODE', '/D_DEBUG' if debug else '/DNDEBUG']
	for suffix, standard in [('.cpp', 'c++latest'), ('.c', 'clatest')]:
		files = {core / name: core / 'pch.h' if suffix == '.cpp' else None for name in sources if name.endswith(suffix)}
		compile_group(work / standard, tools, files, ['/std:' + standard, '/I', triplet, *defines], allowed)
	print(f'PASS project dependencies and {len(sources)} core sources including PCH and shaders')


def consumer(work, tools, library):
	env, flags, _ = tools
	if '/MTd' in flags:
		# match the archive's edit-and-continue mode to avoid MSVC 14.52 LNK1000
		flags = [*flags, '/ZI']
	(work / 'consumer.cpp').write_text('''#include <flashgui.h>

int main() {
	fgui::input.set_key(65, true);
	fgui::input.begin_frame();
	bool pressed = fgui::input.state().key_pressed[65];
	fgui::input.end_frame();
	return !pressed || fgui::is_window_alive() || fgui::is_device_lost();
}
''', encoding='utf-8')
	subprocess.run(['cl', *flags, '/std:c++17', '/Iinclude', 'consumer.cpp', library,
		*(name + '.lib' for name in platform), '/link', '/WX', '/MAP:consumer.map', '/DEBUG' if '/MTd' in flags else '/LTCG'],
		cwd=work, env=env, check=True, timeout=120)
	subprocess.run([work / 'consumer.exe'], cwd=work, env=env, check=True, timeout=10)
	print('PASS standalone core-only consumer (input and pre-init status)')
	check_map(work / 'consumer.map')

	# the same with the ui, or a map without its names would prove nothing
	(work / 'ui_consumer.cpp').write_text('''#include <flashgui/ui.h>

int main() {
	fgui::c_ui_context ui;
	return ui.output().m_wants_mouse;
}
''', encoding='utf-8')
	subprocess.run(['cl', *flags, '/std:c++17', '/Iinclude', 'ui_consumer.cpp', library,
		*(name + '.lib' for name in platform), '/link', '/WX', '/MAP:ui_consumer.map', '/DEBUG' if '/MTd' in flags else '/LTCG'],
		cwd=work, env=env, check=True, timeout=120)
	subprocess.run([work / 'ui_consumer.exe'], cwd=work, env=env, check=True, timeout=10)
	expect_rejection('the ui is linked', check_map, work / 'ui_consumer.map')


def check_map(path):
	text = path.read_text(encoding='utf-8', errors='replace')
	if 'c_input@fgui' not in text:
		raise ValueError(f'{path.name}: no names of the library')
	found = sorted(set(re.findall(r'\S*(?:c_ui_|s_ui_|\bui_\w+\.obj)\S*', text)))
	if found:
		raise ValueError(f'the ui is linked, {len(found)} names in {path.name}, first {found[0][:80]}')
	print(f'PASS no ui in {path.name}')


def expect_rejection(reason, check, *args):
	try:
		check(*args)
	except ValueError as error:
		if reason not in str(error):
			raise
		print(f'PASS rejected {error}')
		return
	raise ValueError(f'missed negative control: {reason}')


def negative_controls(work, tools):
	# Only change disposable copies. Each forbidden include must compile and reach the closure check.
	include = work / 'include'
	allowed = {include / name for name in public}
	files = {work / 'flashgui.cpp': include / 'flashgui.h'}
	handles = include / 'flashgui/handles.h'
	original = handles.read_bytes()
	(work / 'private.h').write_bytes(b'#pragma once\n')
	for name, addition, reason in [
		('private', '#include "../../private.h"', 'forbidden include private.h'),
		('native', '#include <dxgi.h>', 'native interop'),
		('link', '#pragma comment(lib, "effects.lib")', 'unapproved auto-link: effects'),
	]:
		handles.write_bytes(original + f'\n{addition}\n'.encode())
		expect_rejection(reason, compile_group, work / name, tools, files, ['/std:c++17', '/I', include], allowed, include)

	handles.write_bytes(original)
	for name in ('widgets', 'exe_demo'):
		path = work / name
		path.mkdir()
		for item in ('pch.cpp', 'pch.h', 'framework.h'):
			shutil.copyfile(core / item, path / item)
		(work / (name + '.h')).write_bytes(b'#pragma once\n')
		with (path / 'framework.h').open('a', encoding='utf-8') as file:
			file.write(f'\n#include "../{name}.h"\n')
		expect_rejection(f'forbidden include {name}.h', compile_group, path / 'obj', tools,
			{path / 'pch.cpp': path / 'pch.h'}, ['/std:c++latest', '/DNOMINMAX', '/I', triplet],
			{path / 'pch.h', path / 'framework.h', *(triplet / 'directx').glob('*.h')})

	project = et.parse(core / 'flashgui.vcxproj')
	et.SubElement(project.find('.//{*}ItemGroup'), 'ProjectReference', Include=r'..\exe_demo\exe_demo.vcxproj')
	expect_rejection('unapproved ProjectReference', check_project, project)
	project = et.parse(core / 'flashgui.vcxproj')
	project.find('.//{*}AdditionalDependencies').text = 'viewport.lib;%(AdditionalDependencies)'
	expect_rejection('unapproved AdditionalDependencies', check_project, project)


def main():
	parser = argparse.ArgumentParser(description=__doc__)
	parser.add_argument('library', type=Path, help='path to the matching x64 flashgui.lib')
	parser.add_argument('--debug', action='store_true', help='use Debug /MTd instead of Release /MT')
	args = parser.parse_args()
	if not args.library.is_file() or args.library.suffix.lower() != '.lib':
		parser.error('expected an existing .lib file')
	scratch = root / '_scratch/p02-header-checks'
	scratch.mkdir(parents=True, exist_ok=True)
	with tempfile.TemporaryDirectory(dir=scratch) as temp:
		work = Path(temp)
		tools = toolchain(work, args.debug)
		check_public(work, tools)
		check_guide(work, tools)
		check_readme(work, tools)
		check_core(work, tools, args.debug)
		consumer(work, tools, args.library.resolve())
		negative_controls(work, tools)


if __name__ == '__main__':
	try:
		main()
	except (ValueError, OSError, et.ParseError, subprocess.SubprocessError) as error:
		raise SystemExit(f'FAIL: {error}')
