"""Copy P01 build inputs into a new _scratch run; optionally verify both x64 builds."""

import argparse
import hashlib
import os
from pathlib import Path, PureWindowsPath
import re
import subprocess
import sys
from xml.etree import ElementTree as xml


root = Path(__file__).resolve().parents[2]
props = Path(__file__).with_name('deps.props').resolve()
installed = Path('vcpkg_installed')
triplet = installed / 'x64-windows-static'
header = triplet / 'include/directx/d3dx12.h'
configs = ('Debug', 'Release')
projects = [Path(name + '.vcxproj') for name in (
	'flashgui/flashgui', 'tests/flashgui_tests', 'tests/ansi_jp', 'exe_demo/exe_demo',
	'hosted_demo/hosted_demo', 'ui_demo/ui_demo', 'benchmarks/flashgui_benchmarks', 'tests/owned_pixels/owned_pixels')]
targets = [project.stem for project in projects[1:]]
source_types = {'.cpp': 'ClCompile', '.c': 'ClCompile', '.h': 'ClInclude', '.hpp': 'ClInclude',
	'.inl': 'ClInclude', '.hlsl': 'FxCompile', '.manifest': 'Manifest'}


def require(condition, message):
	if not condition:
		raise ValueError(message)


def guids(config):
	return triplet / ('debug/lib' if config == 'Debug' else 'lib') / 'DirectX-Guids.lib'


def read_input(path):
	require(path.resolve() == root / path and path.is_file(), f'missing or redirected input: {path}')
	data = path.read_bytes()
	require(data and b'\0' not in data, f'empty or binary input: {path}')
	require(not re.search(rb'[a-z]:[\\/]users[\\/]', data, re.I), f'personal path in {path}')
	if path.suffix not in ('.md', '.ps1'):
		require(not re.search(rb'_scratch|harness[/\\]', data, re.I), f'scratch reference in {path}')
	return data


def items(tree):
	return sorted((node.tag.split('}')[-1], node.get('Include'))
		for node in tree.findall('./{*}ItemGroup/*[@Include]')
		if not node.tag.endswith(('}ProjectConfiguration', '}Filter', '}ProjectReference')))


def inventory():
	# enumerate source directories, never recurse into build outputs or local tooling
	directories = {p.parent for p in projects} | set(map(Path, (
		'flashgui/include', 'flashgui/include/flashgui', 'flashgui/images', 'flashgui/shaders', 'exe_demo/images')))
	files = set(map(Path, ('flashgui.sln', 'README.md', 'vcpkg.json', 'vcpkg-configuration.json',
		'flashgui/cpp.hint', 'flashgui/shaders/dx11_compile.ps1', 'flashgui/shaders/hlsl_to_c_files.bat',
		'benchmarks/README.md', 'tests/owned_pixels/README.md')))
	for directory in directories:
		require(directory.resolve() == root / directory, f'redirected directory: {directory}')
		for path in directory.iterdir():
			if path.suffix.lower() in (*source_types, '.vcxproj', '.filters'):
				require(re.fullmatch(r'[a-zA-Z0-9_]+(?:\.[a-z0-9]+)+', path.name), f'unexpected filename: {path}')
				files.add(path)
	filters = {p.with_suffix('.vcxproj.filters') for p in projects}
	require({p for p in files if p.suffix in ('.vcxproj', '.filters')} == set(projects) | filters,
		'expected exactly eight project/filter pairs')
	if Path('.git').exists():
		result = subprocess.run(['git', '--no-optional-locks', 'check-ignore', '--no-index', '--stdin', '-z'],
			input=''.join(p.as_posix() + '\0' for p in sorted(files)), text=True, capture_output=True)
		require(result.returncode == 1 and not result.stdout and not result.stderr,
			f'ignored inputs or git check-ignore failed: {result.stdout.strip()}')
	else:
		print('No .git: validating files on disk without ignore checks.')

	data = {path: read_input(path) for path in set(projects) | filters | {Path('flashgui.sln')}}
	solution = data[Path('flashgui.sln')].decode('utf-8-sig').lower()
	registered = {Path('flashgui/images/stb_image.h')}
	compiled = {}
	for project in projects:
		tree = xml.fromstring(data[project])
		guid = tree.findtext('.//{*}ProjectGuid', '').lower()
		entry = f'"{project.stem}", "{PureWindowsPath(project)}", "{guid}"'
		require(guid and solution.count(entry) == 1, f'solution mismatch: {project}')
		for config in configs:
			key = config.lower() + '|x64'
			for setting in ('activecfg', 'build.0'):
				require(f'{guid}.{key}.{setting} = {key}' in solution, f'missing {key} mapping: {project}')
		for ref in tree.findall('.//{*}ProjectReference'):
			path = project.parent / ref.get('Include', '').replace('\\', '/')
			require(Path(os.path.normpath(path)) == projects[0], f'unexpected reference: {path}')
		rows = items(tree)
		require(rows == items(xml.fromstring(data[project.with_suffix('.vcxproj.filters')])),
			f'filter mismatch: {project}')
		compiled[project] = []
		seen = set()
		for kind, name in rows:
			path = Path(os.path.normpath(project.parent / name.replace('\\', '/')))
			require(path in files and path not in seen and kind == source_types.get(path.suffix, 'None'),
				f'unexpected or duplicate {kind} in {project}: {name}')
			seen.add(path)
			registered.add(path)
			if kind == 'ClCompile':
				compiled[project].append(path)
	missing = {p for p in files if p.suffix.lower() in source_types} - registered
	require(not missing, f'unregistered source files: {sorted(missing)}')
	for name in ('dx11_shaders.h', 'quad_ps.c', 'quad_ps.h', 'quad_vs.c', 'quad_vs.h', 'vertex.hlsl', 'pixel.hlsl'):
		require(Path('flashgui/shaders') / name in files, f'missing shader input: {name}')
	for name in ('tests/ansi_jp.manifest', 'tests/legacy_consumer.cpp', 'tests/dx11_wait_tests.cpp',
		'flashgui/ansi_input.h', 'flashgui/images/stb_image.h'):
		require(Path(name) in files, f'missing P01 input: {name}')
	return {p: data[p] if p in data else read_input(p) for p in sorted(files)}, compiled


def check_inputs(source, data):
	for path, expected in data.items():
		require((source / path).read_bytes() == expected == path.read_bytes(), f'input changed: {path}')


def prepare(work, data):
	work.mkdir(parents=True)
	source = work / 'source'
	with (work / 'inputs.tsv').open('x', encoding='utf-8', newline='\n') as manifest:
		for path, content in data.items():
			dest = source / path
			dest.parent.mkdir(parents=True, exist_ok=True)
			with dest.open('xb') as file:
				file.write(content)
			print(path.as_posix(), hashlib.sha256(content).hexdigest(), sep='\t', file=manifest)
	require({p.relative_to(source) for p in source.rglob('*') if p.is_file()} == data.keys(),
		'unexpected file in isolated tree')
	check_inputs(source, data)
	print(f'{source}: {len(data)} byte-matched inputs, eight project/filter pairs.', flush=True)
	return source


def verify(source, config, data, compiled):
	check_inputs(source, data)
	newest = max((source / path).stat().st_mtime_ns for path in data)
	out = source / 'x64' / config
	library = out / 'flashgui.lib'
	objects = set()
	for project, units in compiled.items():
		intermediate = source / project.parent / 'x64' / config
		if project.stem == 'ansi_jp':
			intermediate /= 'ansi_jp'
		output = library if project == projects[0] else out / (project.stem + '.exe')
		stamp = output.stat().st_mtime_ns
		require(output.stat().st_size and stamp >= library.stat().st_mtime_ns >= newest,
			f'empty or stale output: {output}')
		for unit in units:
			obj = intermediate / (unit.stem + '.obj')
			require(obj not in objects and obj.stat().st_size and stamp >= obj.stat().st_mtime_ns >= newest,
				f'conflicting, empty or stale object: {obj}')
			objects.add(obj)
	require(set(source.glob(f'**/x64/{config}/**/*.obj')) == objects, 'unexpected intermediate objects')

	# MSVC tracker records both primary inputs (^a|b) and dependencies, in UTF-16.
	reads = set()
	links = 0
	for log in source.glob(f'**/x64/{config}/**/*.read.*.tlog'):
		local = set()
		for row in log.read_text(encoding='utf-16').splitlines():
			for name in row.lstrip('^').split('|'):
				path = Path(os.path.normpath(name.removeprefix('\\\\?\\')))
				if root in path.parents:
					path = path.relative_to(root)
					require(source in path.parents or triplet in path.parents, f'non-isolated read: {path}')
					local.add(path)
		if log.name.lower().startswith('link.'):
			require({library, guids(config)} <= local, f'missing isolated library or DirectX GUIDs in {log}')
			links += 1
		reads.update(local)
	require(links == len(targets), f'unexpected number of link trackers: {links}')
	required = {source / path for path in data if path.suffix in source_types and path.suffix != '.hlsl'}
	missing = (required | objects | {header}) - reads
	require(not missing, f'missing tracked inputs: {sorted(missing)}')

	legacy = root / source / 'tests/legacy_consumer.cpp'
	commands = []
	for log in source.glob(f'**/x64/{config}/**/CL.command.*.tlog'):
		lines = log.read_text(encoding='utf-16').splitlines()
		for row, command in zip(lines, lines[1:]):
			if row.startswith('^') and Path(row[1:]) == legacy:
				commands.append(command.lower().split())
	runtime = '/mtd' if config == 'Debug' else '/mt'
	require(len(commands) == 1 and {'/std:c++17', runtime} <= set(commands[0])
		and not any(flag.startswith(('/yu', '/yc')) for flag in commands[0]),
		'expected one C++17 legacy consumer compile without PCH and matching static CRT')
	print(f'{config} x64: {len(objects)} fresh objects, library, {links} executables; '
		f'{len(reads)} local tracked reads; C++17 legacy consumer without PCH.', flush=True)


def redact(text):
	for path, token in ((root, '<root>'), (Path.home(), '<home>')):
		for form in (str(path), path.as_posix()):
			text = re.sub(re.escape(form), token, text, flags=re.I)
	return text


def build(msbuild, source, config):
	require(not list(source.glob(f'**/x64/{config}')), f'pre-existing {config} outputs')
	command = [msbuild, source / 'flashgui.sln', '/t:' + ','.join(targets),
		f'/p:Configuration={config}', '/p:Platform=x64', '/p:VcpkgManifestInstall=false',
		f'/p:VcpkgInstalledDir={root / installed}', f'/p:ForceImportAfterCppProps={props}',
		'/p:ImportDirectoryBuildProps=false', '/p:ImportDirectoryBuildTargets=false',
		'/noAutoResponse', '/nr:false', '/nologo', '/v:normal', '/warnaserror']
	print(f'Building {config} x64...', flush=True)
	result = subprocess.run(command, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
		env=dict(os.environ, VSLANG='1033'))
	try:
		text = result.stdout.decode('utf-8')
	except UnicodeDecodeError:
		text = result.stdout.decode('oem', errors='replace')
	text = redact(text)
	require(not re.search(r'[a-z]:[\\/]users[\\/]', text, re.I), 'cannot redact build log; not saved')
	log = source.parent / (config.lower() + '.log')
	with log.open('x', encoding='utf-8', newline='') as file:
		file.write(text)
	require(result.returncode == 0 and 'Build succeeded.' in text
		and re.search(r'^\s*0 Warning\(s\)', text, re.M) and re.search(r'^\s*0 Error\(s\)', text, re.M),
		f'build failed or zero-warning summary missing (exit {result.returncode}); see {log}')


def main():
	parser = argparse.ArgumentParser(description=__doc__, allow_abbrev=False)
	parser.add_argument('run', help='new directory name below _scratch')
	mode = parser.add_mutually_exclusive_group(required=True)
	mode.add_argument('--prepare-only', action='store_true', help='validate and copy without building')
	mode.add_argument('--msbuild', type=Path, help='absolute path to MSBuild.exe; agents must lock msbuild')
	args = parser.parse_args()
	require(Path.cwd() == root, 'run from the FlashGUI root')
	require(re.fullmatch(r'[a-zA-Z0-9][a-zA-Z0-9_-]*', args.run), 'expected a simple run name')
	work = Path('_scratch') / args.run
	require(work.resolve() == root / work and not work.exists(), f'run exists or redirected: {work}')
	if args.msbuild:
		require(os.name == 'nt' and args.msbuild.is_absolute() and args.msbuild.is_file()
			and args.msbuild.name.lower() == 'msbuild.exe', 'expected an installed Windows MSBuild.exe')
		for dependency in (props, header, *(guids(config) for config in configs)):
			require(dependency.is_file(), f'missing dependency: {dependency}')
	data, compiled = inventory()
	source = prepare(work, data)
	if args.msbuild:
		for config in configs:
			build(args.msbuild, source, config)
			verify(source, config, data, compiled)


if __name__ == '__main__':
	try:
		main()
	except (OSError, ValueError, xml.ParseError) as error:
		sys.exit('verify_clean: ' + redact(str(error)))
