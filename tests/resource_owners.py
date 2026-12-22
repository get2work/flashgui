"""From x64 Native Tools: python -B tests/resource_owners.py. CPU only; no renderer or GPU."""

import os
from pathlib import Path
import subprocess
import tempfile


root = Path(__file__).resolve().parents[1]


def main():
	if os.environ.get('VSCMD_ARG_TGT_ARCH') != 'x64':
		raise SystemExit('run from an x64 Native Tools command prompt')
	scratch = root / '_scratch/p03-owner-fix'
	scratch.mkdir(parents=True, exist_ok=True)
	with tempfile.TemporaryDirectory(dir=scratch) as temp:
		work = Path(temp)
		env = dict(os.environ, TMP=temp, TEMP=temp, CL='', _CL_='', LINK='', _LINK_='')
		cl = ['cl', '/nologo', '/std:c++17', '/permissive-', '/utf-8', '/EHsc', '/W3', '/WX', '/MT',
			'/DNOMINMAX', '/I', root / 'flashgui']
		(work / 'owner.cpp').write_text(interface + owner, encoding='utf-8')
		(work / 'plugin.cpp').write_text(interface + plugin, encoding='utf-8')
		(work / 'host.cpp').write_text(interface + host, encoding='utf-8')
		# The same static archive is linked separately into the host and its unloadable module.
		for command in [
			[*cl, '/c', 'owner.cpp'],
			['lib', '/nologo', '/out:owners.lib', 'owner.obj'],
			[*cl, '/LD', 'plugin.cpp', 'owners.lib', '/link', '/WX'],
			[*cl, 'host.cpp', 'owners.lib', '/link', '/WX'],
		]:
			subprocess.run(command, cwd=work, env=env, check=True, timeout=60)
		result = subprocess.run([work / 'host.exe', work / 'plugin.dll'], cwd=work, env=env, timeout=10)
		if result.returncode:
			raise SystemExit(f'FAIL resource owners: host exit {result.returncode}')
		print('PASS resource owners: separate static copies and DLL reload')


interface = r'''
#include <Windows.h>
#include <cstdio>
#include "include/flashgui/handles.h"

using namespace fgui;
static_assert(sizeof(void*) == 8);
extern "C" bool check_owner(const char* label, const image_handle& foreign, image_handle& result) noexcept;
'''

owner = r'''
#include "resources.h"

extern "C" bool check_owner(const char* label, const image_handle& foreign, image_handle& result) noexcept {
	try {
		c_resources table(s_context_config{ 1 });
		result = table.candidate<image_handle>();
		table.commit(result, 2);
		if (!result || table.resolve(result) != 2)
			return false;
		const bool equal = result == foreign;
		const bool valid = table.resolve(foreign) != 0;
		const bool removed = table.remove(foreign) != 0;
		const bool live = table.resolve(result) == 2;
		std::printf("%s: equal=%d foreign_valid=%d removed=%d live=%d\n", label, equal, valid, removed, live);
		return !equal && !valid && !removed && live && table.remove(result) == 2;
	} catch (...) {
		return false;
	}
}
'''

plugin = r'''
extern "C" __declspec(dllexport) bool plugin_check(const char* label, const image_handle& foreign, image_handle& result) noexcept {
	return check_owner(label, foreign, result);
}
'''

host = r'''
bool run_plugin(const wchar_t* path, const char* label, const image_handle& foreign, image_handle& result) {
	const auto plugin = LoadLibraryW(path);
	if (!plugin)
		return false;
	const auto check = reinterpret_cast<decltype(&check_owner)>(GetProcAddress(plugin, "plugin_check"));
	const bool passed = check && check(label, foreign, result);
	return FreeLibrary(plugin) && passed;
}

int wmain(int argc, wchar_t** argv) {
	image_handle stale, local, reloaded;
	if (argc != 2 || !run_plugin(argv[1], "initial", {}, stale))
		return 2;
	const bool separate = check_owner("host", stale, local);
	const bool reload = run_plugin(argv[1], "reload", stale, reloaded);
	return separate && reload && local != reloaded ? 0 : 1;
}
'''


if __name__ == '__main__':
	main()
