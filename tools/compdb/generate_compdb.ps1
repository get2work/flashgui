<#
Generates compile_commands.json for clangd from the CL command lines MSBuild recorded in each
project's CL.command.1.tlog, cross-checked against the evaluated project. Fails without writing when a
registered source has no recorded command or a recorded command no longer matches the project.

	powershell -NoProfile -ExecutionPolicy Bypass -File tools\compdb\generate_compdb.ps1 [-Build]
		[-Configuration Debug] [-Targets flashgui_tests,ansi_jp,exe_demo,hosted_demo]
		[-Properties "VcpkgManifestInstall=false;ForceImportAfterCppProps=<path>"] [-MSBuild <path>]
		[-compile_dir _scratch\<agent>\<new-run>] [-OutFile <path>]

Every run invokes MSBuild (evaluation, and the build with -Build): hold the "msbuild" tool lock.
#>
param(
	[string]$Configuration = 'Debug',
	[string]$Platform = 'x64',
	[string]$Targets = 'flashgui_tests,ansi_jp,exe_demo,hosted_demo',
	[string]$Properties = '',
	[string]$MSBuild = '',
	[string]$OutFile = '',
	[switch]$Build,
	[string]$compile_dir = ''
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version 2.0

$root = (Resolve-Path (Join-Path $PSScriptRoot '../..')).Path.TrimEnd('\')
$solution = Join-Path $root 'flashgui.sln'
# injection and support projects stay out of the tooling database
$excluded_projects = @('dll_demo', 'injector_demo')

$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
$errors = [Collections.Generic.List[string]]::new()
$notes = [Collections.Generic.List[string]]::new()

function quote_arg([string]$arg) {
	if ($arg.Length -gt 0 -and $arg -notmatch '[\s"]') { return $arg }
	$text = [Text.StringBuilder]::new('"')
	$slashes = 0
	foreach ($c in $arg.ToCharArray()) {
		if ($c -eq [char]92) { $slashes++; continue }
		if ($c -eq '"') { [void]$text.Append([char]92, $slashes * 2 + 1) } else { [void]$text.Append([char]92, $slashes) }
		$slashes = 0
		[void]$text.Append($c)
	}
	[void]$text.Append([char]92, $slashes * 2).Append('"')
	return $text.ToString()
}

# CommandLineToArgvW rules, as cl.exe parses the tlog's recorded command line
function split_command_line([string]$line) {
	$tokens = [Collections.Generic.List[string]]::new()
	$current = [Text.StringBuilder]::new()
	$quoted = $false
	$pending = $false
	$i = 0
	while ($i -lt $line.Length) {
		$c = $line[$i]
		if ($c -eq [char]92) {
			$count = 0
			while ($i -lt $line.Length -and $line[$i] -eq [char]92) { $count++; $i++ }
			if ($i -lt $line.Length -and $line[$i] -eq '"') {
				[void]$current.Append([char]92, [int][Math]::Floor($count / 2))
				if ($count % 2 -eq 1) { [void]$current.Append('"'); $i++ }
			} else {
				[void]$current.Append([char]92, $count)
			}
			$pending = $true
			continue
		}
		if ($c -eq '"') {
			if ($quoted -and $i + 1 -lt $line.Length -and $line[$i + 1] -eq '"') { [void]$current.Append('"'); $i += 2; continue }
			$quoted = -not $quoted
			$pending = $true
			$i++
			continue
		}
		if (-not $quoted -and ($c -eq ' ' -or $c -eq "`t")) {
			if ($pending) { $tokens.Add($current.ToString()); [void]$current.Clear(); $pending = $false }
			$i++
			continue
		}
		[void]$current.Append($c)
		$pending = $true
		$i++
	}
	if ($pending) { $tokens.Add($current.ToString()) }
	return ,$tokens
}

function invoke_msbuild([string[]]$arguments, [bool]$capture) {
	$info = [Diagnostics.ProcessStartInfo]::new($script:MSBuild)
	$info.Arguments = ($arguments | ForEach-Object { quote_arg $_ }) -join ' '
	$info.UseShellExecute = $false
	$info.RedirectStandardOutput = $capture
	$info.WorkingDirectory = $root
	$process = [Diagnostics.Process]::Start($info)
	$output = ''
	if ($capture) { $output = $process.StandardOutput.ReadToEnd() }
	$process.WaitForExit()
	return [pscustomobject]@{ exit_code = $process.ExitCode; output = $output }
}

# tlogs record upper-cased paths; restore on-disk case so clangd sees one spelling per file
$script:case_cache = @{}
function real_case([string]$path) {
	$full = [IO.Path]::GetFullPath($path)
	$path_root = [IO.Path]::GetPathRoot($full)
	if ($full.TrimEnd('\') -eq $path_root.TrimEnd('\')) { return $path_root.ToUpperInvariant() }
	$full = $full.TrimEnd('\')
	$key = $full.ToUpperInvariant()
	if ($script:case_cache.ContainsKey($key)) { return $script:case_cache[$key] }
	$parent = real_case ([IO.Path]::GetDirectoryName($full))
	$leaf = [IO.Path]::GetFileName($full)
	if ([IO.Directory]::Exists($parent)) {
		$entries = [IO.Directory]::GetFileSystemEntries($parent, $leaf)
		if ($entries.Count -eq 1) { $leaf = [IO.Path]::GetFileName($entries[0]) }
	}
	$result = [IO.Path]::Combine($parent, $leaf)
	$script:case_cache[$key] = $result
	return $result
}

function resolve_path([string]$base, [string]$path) {
	$trailing = $path.EndsWith('\')
	$result = real_case ([IO.Path]::Combine($base, $path))
	if ($trailing -and -not $result.EndsWith('\')) { $result += '\' }
	return $result
}

function path_key([string]$base, [string]$path) {
	return [IO.Path]::GetFullPath([IO.Path]::Combine($base, $path)).TrimEnd('\').ToUpperInvariant()
}

function split_list([string]$value) {
	return @($value.Split(';') | ForEach-Object { $_.Trim() } | Where-Object { $_ })
}

function metadata($item, [string]$name) {
	$property = $item.PSObject.Properties[$name]
	if ($property) { return [string]$property.Value }
	return ''
}

function json_string([string]$value) {
	$text = [Text.StringBuilder]::new('"')
	foreach ($c in $value.ToCharArray()) {
		switch ($c) {
			'"' { [void]$text.Append('\"') }
			'\' { [void]$text.Append('\\') }
			default {
				if ([int]$c -lt 0x20) { [void]$text.AppendFormat('\u{0:x4}', [int]$c) } else { [void]$text.Append($c) }
			}
		}
	}
	return $text.Append('"').ToString()
}

# ^source[|source...] followed by its command line (command tlog) or the files it read (read tlog)
function read_tlog([string]$path) {
	$records = @{}
	$lines = $null
	foreach ($line in [IO.File]::ReadAllLines($path)) {
		if ($line.StartsWith('^')) {
			$sources = $line.Substring(1).Split('|')
			$lines = [Collections.Generic.List[string]]::new()
			$record = [pscustomobject]@{ sources = $sources; lines = $lines }
			foreach ($source in $sources) { $records[$source.ToUpperInvariant()] = $record }
			continue
		}
		if ($null -ne $lines -and $line.Length) { $lines.Add($line) }
	}
	return $records
}

# tracking records some reads in long-path form (\\?\C:\..., \\?\UNC\...); other device paths and anything
# GetFullPath rejects return $null so the include-root check treats them as outside
function normalize_read_path([string]$path) {
	$path = $path.Replace('/', '\')
	if ($path -match '^\\\\\?\\UNC\\(.+)$') { $path = '\\' + $Matches[1] }
	elseif ($path -match '^\\\\[?.]\\([A-Za-z]:\\.*)$') { $path = $Matches[1] }
	elseif ($path -match '^\\\\[?.]\\') { return $null }
	try { return [IO.Path]::GetFullPath($path).ToUpperInvariant() } catch { return $null }
}

function is_covered([string]$path, [string[]]$roots) {
	$full = normalize_read_path $path
	if (-not $full) { return $false }
	foreach ($prefix in $roots) { if ($full.StartsWith($prefix, [StringComparison]::Ordinal)) { return $true } }
	return $false
}

function find_msbuild_for([string]$compiler_dir) {
	if (-not (Test-Path $vswhere)) { return '' }
	foreach ($install in (& $vswhere -all -products * -format value -property installationPath)) {
		$candidate = Join-Path $install 'MSBuild\Current\Bin\MSBuild.exe'
		if ($compiler_dir.StartsWith($install.TrimEnd('\') + '\', [StringComparison]::OrdinalIgnoreCase) -and (Test-Path $candidate)) { return $candidate }
	}
	return ''
}

$expected_std = @{ 'stdcpp14' = '/std:c++14'; 'stdcpp17' = '/std:c++17'; 'stdcpp20' = '/std:c++20'; 'stdcpplatest' = '/std:c++latest'
	'stdc11' = '/std:c11'; 'stdc17' = '/std:c17'; 'stdclatest' = '/std:clatest'; 'Default' = '' }
$expected_crt = @{ 'MultiThreaded' = '/MT'; 'MultiThreadedDebug' = '/MTd'; 'MultiThreadedDLL' = '/MD'; 'MultiThreadedDebugDLL' = '/MDd' }
$expected_warning = @{ 'TurnOffAllWarnings' = '/W0'; 'Level1' = '/W1'; 'Level2' = '/W2'; 'Level3' = '/W3'; 'Level4' = '/W4'; 'EnableAllWarnings' = '/Wall' }
$expected_pch = @{ 'Use' = 'use'; 'Create' = 'create'; 'NotUsing' = ''; '' = '' }

function convert_command($project, $item, $command) {
	$name = $project.name
	$directory = $project.directory
	$file = real_case $item.FullPath
	$label = "$name/$([IO.Path]::GetFileName($file))"
	$tokens = split_command_line $command.lines[0]

	$source_keys = @($command.sources | ForEach-Object { $_.ToUpperInvariant() })
	while ($tokens.Count -gt 0 -and ($source_keys -contains (path_key $directory $tokens[$tokens.Count - 1]))) { $tokens.RemoveAt($tokens.Count - 1) }

	$arguments = [Collections.Generic.List[string]]::new()
	$arguments.Add($project.compiler)
	$defines = [Collections.Generic.List[string]]::new()
	$includes = @{}
	$recorded = @{}
	$pch_mode = ''
	$pch_header = ''
	$std = ''
	$crt = ''
	$warning = ''
	$language = ''
	$object_dir = ''
	for ($i = 0; $i -lt $tokens.Count; $i++) {
		$token = $tokens[$i]
		$recorded[$token] = $true
		if (($token -ceq '/D' -or $token -ceq '/I') -and $i + 1 -lt $tokens.Count) { $i++; $token = $token + $tokens[$i] }
		if ($token -cmatch '^/D(.+)$') {
			$defines.Add($Matches[1])
			$arguments.Add($token)
		} elseif ($token -cmatch '^(/I|/external:I|/FI)(.+)$') {
			$path = resolve_path $directory $Matches[2]
			if ($Matches[1] -ceq '/I') { $includes[(path_key $directory $path)] = $true }
			$arguments.Add($Matches[1] + $path)
		} elseif ($token -cmatch '^/Y([cu])(.*)$') {
			$pch_mode = @{ 'c' = 'create'; 'u' = 'use' }[$Matches[1]]
			$pch_header = $Matches[2]
		} elseif ($token -cmatch '^/Fp') {
			# MSVC .pch is unreadable to clang; the header is force-included below
		} elseif ($token -cmatch '^/F([od])(.+)$') {
			$path = resolve_path $directory $Matches[2]
			if ($Matches[1] -ceq 'o') { $object_dir = $path }
			$arguments.Add("/F$($Matches[1])$path")
		} else {
			if ($token -cmatch '^/std:') { $std = $token }
			elseif ($token -cmatch '^/M[TD]d?$') { $crt = $token }
			elseif ($token -cmatch '^/W([0-4]|all)$') { $warning = $token }
			elseif ($token -cmatch '^/T[CP]$') { $language = $token }
			$arguments.Add($token)
		}
	}

	# a recorded command that disagrees with the evaluated project is stale: rebuild before generating
	foreach ($define in (split_list (metadata $item 'PreprocessorDefinitions'))) {
		if ($defines -ccontains $define) { continue }
		if ($defines -contains $define) { $errors.Add("${label}: /D$define recorded with different case") }
		else { $errors.Add("${label}: evaluated define '$define' missing from recorded command") }
	}
	foreach ($dir in (split_list (metadata $item 'AdditionalIncludeDirectories'))) {
		if (-not $includes.ContainsKey((path_key $directory $dir))) { $errors.Add("${label}: evaluated include '$dir' missing from recorded command") }
	}
	foreach ($option in (split_command_line (metadata $item 'AdditionalOptions'))) {
		if (-not $recorded.ContainsKey($option)) { $errors.Add("${label}: evaluated option '$option' missing from recorded command") }
	}
	if (-not $language) { $language = if ($file -match '\.c$') { '/TC' } else { '/TP' } }
	$standard = if ($language -ceq '/TC') { metadata $item 'LanguageStandard_C' } else { metadata $item 'LanguageStandard' }
	$checks = @(
		@('LanguageStandard', $standard, $expected_std, $std),
		@('RuntimeLibrary', (metadata $item 'RuntimeLibrary'), $expected_crt, $crt),
		@('WarningLevel', (metadata $item 'WarningLevel'), $expected_warning, $warning),
		@('PrecompiledHeader', (metadata $item 'PrecompiledHeader'), $expected_pch, $pch_mode))
	foreach ($check in $checks) {
		if (-not $check[2].ContainsKey($check[1])) { $errors.Add("${label}: unsupported $($check[0]) '$($check[1])'"); continue }
		if ($check[2][$check[1]] -cne $check[3]) { $errors.Add("${label}: $($check[0]) '$($check[1])' but recorded '$($check[3])'") }
	}

	if ($pch_mode) {
		$candidates = @([IO.Path]::GetDirectoryName($file), $directory) + @($arguments | Where-Object { $_ -cmatch '^/I' } | ForEach-Object { $_.Substring(2) })
		$header = $candidates | ForEach-Object { [IO.Path]::Combine($_, $pch_header) } | Where-Object { [IO.File]::Exists($_) } | Select-Object -First 1
		if ($header) { $arguments.Add('/FI' + (real_case $header)) } else { $errors.Add("${label}: precompiled header '$pch_header' not found") }
	}
	# evaluated IncludePath is what MSBuild sets as INCLUDE; /X keeps clang from adding a different toolset or SDK
	$arguments.Add('/X')
	foreach ($dir in $project.system_includes) { $arguments.Add("/imsvc$dir") }
	$arguments.Add("-fms-compatibility-version=$($project.compiler_version)")
	$arguments.Add('--target=x86_64-pc-windows-msvc')
	$arguments.Add($file)

	$output = ''
	if ($object_dir.EndsWith('\')) { $output = $object_dir + [IO.Path]::GetFileNameWithoutExtension($file) + '.obj' }
	return [pscustomobject]@{ project = $name; directory = $directory; file = $file; arguments = $arguments; output = $output }
}

try {
	if ($Platform -ne 'x64') { throw "only x64 is supported (got '$Platform')" }
	if (-not $MSBuild) {
		if (-not (Test-Path $vswhere)) { throw 'vswhere.exe not found; pass -MSBuild' }
		$MSBuild = & $vswhere -latest -products * -requires Microsoft.Component.MSBuild -find 'MSBuild\**\Bin\MSBuild.exe' | Select-Object -First 1
	}
	if (-not $MSBuild -or -not (Test-Path $MSBuild)) { throw "MSBuild.exe not found ('$MSBuild')" }
	$script:MSBuild = $MSBuild

	$solution_text = [IO.File]::ReadAllText($solution)
	$solution_projects = @{}
	foreach ($match in [regex]::Matches($solution_text, 'Project\("\{[^}]+\}"\) = "([^"]+)", "([^"]+\.vcxproj)", "(\{[^}]+\})"')) {
		$guid = $match.Groups[3].Value
		$mapping = [regex]::Match($solution_text, [regex]::Escape("$guid.$Configuration|$Platform.ActiveCfg") + ' = ([^|\r\n]+)\|([^\r\n]+)')
		$solution_projects[$match.Groups[1].Value] = [pscustomobject]@{ path = (Join-Path $root $match.Groups[2].Value); mapping = $mapping }
	}

	$target_names = @(split_list $Targets.Replace(',', ';'))
	foreach ($target in $target_names) {
		if ($excluded_projects -contains $target) { throw "target '$target' is excluded from the tooling database" }
		if (-not $solution_projects.ContainsKey($target)) { throw "target '$target' is not a C++ project in flashgui.sln" }
	}

	if ($PSBoundParameters.ContainsKey('compile_dir')) {
		if ($compile_dir -notmatch '^_scratch[\\/][a-z0-9_-]+[\\/][a-z0-9_-]+\z') { throw 'expected -compile_dir _scratch\<agent>\<run>' }
		if ($Properties -match '(^|[;,])\s*(Configuration|Platform|SolutionDir|IntDir|OutDir|TLogLocation|BuildProjectReferences|ForceImportBeforeCppTargets|flashgui_compile_dir)\s*=') {
			throw 'do not override configuration, output or reference properties with -compile_dir'
		}
		$compile_dir = Join-Path $root $compile_dir
		for ($path = $compile_dir; $path -ne $root; $path = Split-Path $path) {
			if ((Test-Path -LiteralPath $path) -and ((Get-Item -LiteralPath $path -Force).Attributes -band [IO.FileAttributes]::ReparsePoint)) { throw "redirected scratch directory: $path" }
		}
		if ($Build) {
			if (Test-Path -LiteralPath $compile_dir) { throw 'use a new -compile_dir for each isolated build' }
			[void](New-Item -ItemType Directory -Path $compile_dir)
		}
		if (-not $OutFile) { $OutFile = Join-Path $compile_dir 'compile_commands.json' }
	}
	if (-not $OutFile) { $OutFile = Join-Path $root 'compile_commands.json' }

	$global = @("-p:SolutionDir=$root\")
	if ($Properties) { $global += "-p:$Properties" }

	if ($compile_dir) {
		$global += @("-p:flashgui_compile_dir=$compile_dir", "-p:ForceImportBeforeCppTargets=$PSScriptRoot\isolated.props", '-p:BuildProjectReferences=false')
	}

	if ($Build -and -not $compile_dir) {
		$build_args = @($solution, "/t:$($target_names -join ',')", "/p:Configuration=$Configuration", "/p:Platform=$Platform", '/nologo', '/v:m')
		if ($Properties) { $build_args += "/p:$Properties" }
		Write-Host "compdb: building $($target_names -join ',') $Configuration|$Platform"
		$result = invoke_msbuild $build_args $false
		if ($result.exit_code -ne 0) { throw "MSBuild failed with exit code $($result.exit_code)" }
	}

	# targets first (their order decides which duplicate TU clangd uses), then their project references
	$queue = [Collections.Generic.List[string]]::new()
	foreach ($target in $target_names) { $queue.Add([IO.Path]::GetFullPath($solution_projects[$target].path)) }
	$projects = [Collections.Generic.List[object]]::new()
	$seen = @{}
	for ($index = 0; $index -lt $queue.Count; $index++) {
		$project_path = $queue[$index]
		if ($seen.ContainsKey($project_path.ToUpperInvariant())) { continue }
		$seen[$project_path.ToUpperInvariant()] = $true
		$name = [IO.Path]::GetFileNameWithoutExtension($project_path)
		if ($excluded_projects -contains $name) { throw "'$name' is referenced by a requested target and is excluded" }
		$entry = $solution_projects[$name]
		if (-not $entry -or -not $entry.mapping.Success) { throw "$name has no $Configuration|$Platform solution mapping" }

		$project_args = @($project_path, '-nologo', "-p:Configuration=$($entry.mapping.Groups[1].Value.Trim())",
			"-p:Platform=$($entry.mapping.Groups[2].Value.Trim())") + $global
		$evaluate = $project_args + @('-getProperty:ProjectName,ProjectDir,IntDir,OutDir,TLogLocation,IncludePath,ExecutablePath', '-getItem:ClCompile,ProjectReference')
		$result = invoke_msbuild $evaluate $true
		if ($result.exit_code -ne 0) { throw "evaluating $name failed:`n$($result.output)" }
		$evaluated = $result.output | ConvertFrom-Json
		$values = $evaluated.Properties
		$items = $evaluated.Items
		$directory = (real_case $values.ProjectDir).TrimEnd('\')

		foreach ($reference in @($items.PSObject.Properties['ProjectReference'] | Where-Object { $_ } | ForEach-Object { $_.Value })) {
			$queue.Add([IO.Path]::GetFullPath($reference.FullPath))
		}

		$tlog_dir = [IO.Path]::Combine($directory, $values.TLogLocation)
		if ($compile_dir) {
			$work = Join-Path $compile_dir $name
			if ($values.IntDir -ne "$work\obj\" -or $values.OutDir -ne "$work\bin\" -or
				-not [IO.Path]::GetFullPath($tlog_dir).StartsWith($values.IntDir, [StringComparison]::OrdinalIgnoreCase)) {
				throw "unexpected isolated output directories for $name"
			}
			if ($Build) {
				Write-Host "compdb: compiling $name $Configuration|$Platform"
				$result = invoke_msbuild ($project_args + @('-t:ClCompile', '-v:m', '-warnaserror')) $false
				if ($result.exit_code -ne 0) { throw "compiling $name failed with exit code $($result.exit_code)" }
			}
		}
		$command_tlog = Join-Path $tlog_dir 'CL.command.1.tlog'
		$read_tlog = Join-Path $tlog_dir 'CL.read.1.tlog'
		if (-not [IO.File]::Exists($command_tlog) -or -not [IO.File]::Exists($read_tlog)) {
			$errors.Add("${name}: no recorded CL tlogs in $tlog_dir; build $Configuration|$Platform first (or pass -Build)")
			continue
		}
		$commands = read_tlog $command_tlog
		$reads = read_tlog $read_tlog
		$sources = @($items.PSObject.Properties['ClCompile'] | Where-Object { $_ } | ForEach-Object { $_.Value } |
			Where-Object { (metadata $_ 'ExcludedFromBuild') -ne 'true' })

		# the build's compiler, not whichever toolset this evaluation resolves; tracking drops cl's own
		# binaries but records its localized <compiler dir>\<lcid>\clui.dll
		$compiler_dirs = @{}
		foreach ($item in $sources) {
			$key = $item.FullPath.ToUpperInvariant()
			if (-not $reads.ContainsKey($key)) { continue }
			foreach ($path in $reads[$key].lines) {
				$full = normalize_read_path $path
				if ($full -and $full -match '\\\d+\\CLUI\.DLL$') { $compiler_dirs[[IO.Path]::GetDirectoryName([IO.Path]::GetDirectoryName($full))] = $true }
			}
		}
		if ($compiler_dirs.Count -ne 1) {
			$errors.Add("${name}: read tlog shows $($compiler_dirs.Count) compiler directories [$($compiler_dirs.Keys -join '; ')]; use -Build -compile_dir _scratch\<agent>\<new-run>")
			continue
		}
		$compiler_dir = real_case @($compiler_dirs.Keys)[0]
		$compiler = Join-Path $compiler_dir 'cl.exe'
		if (-not [IO.File]::Exists($compiler)) { $errors.Add("${name}: recorded compiler $compiler no longer exists; rebuild"); continue }
		$executable_dirs = @(split_list $values.ExecutablePath | ForEach-Object { $_.TrimEnd('\').ToUpperInvariant() })
		if ($executable_dirs -notcontains $compiler_dir.ToUpperInvariant()) {
			$suggest = find_msbuild_for $compiler_dir
			$errors.Add("${name}: built with $compiler but $MSBuild evaluates another toolset" + $(if ($suggest) { "; pass -MSBuild `"$suggest`"" } else { '' }))
			continue
		}
		$version = (Get-Item $compiler).VersionInfo

		$system_includes = [Collections.Generic.List[string]]::new()
		foreach ($dir in (split_list $values.IncludePath)) {
			$full = [IO.Path]::GetFullPath([IO.Path]::Combine($directory, $dir)).TrimEnd('\')
			if (-not [IO.Directory]::Exists($full)) { $notes.Add("${name}: IncludePath entry '$full' does not exist; skipped as MSVC does"); continue }
			$full = real_case $full
			if (-not $system_includes.Contains($full)) { $system_includes.Add($full) }
		}

		$project = [pscustomobject]@{ name = $name; directory = $directory; compiler = $compiler
			compiler_version = "$($version.FileMajorPart).$($version.FileMinorPart).$($version.FileBuildPart)"; system_includes = $system_includes; entries = @() }
		$projects.Add($project)

		$registered = @{}
		$entries = [Collections.Generic.List[object]]::new()
		foreach ($item in $sources) {
			$key = $item.FullPath.ToUpperInvariant()
			$registered[$key] = $true
			if (-not $commands.ContainsKey($key)) { $errors.Add("${name}: $($item.Identity) is registered but has no recorded command; rebuild"); continue }
			$entries.Add((convert_command $project $item $commands[$key]))
		}
		foreach ($key in $commands.Keys) {
			if (-not $registered.ContainsKey($key)) { $notes.Add("${name}: ignored stale tlog entry for unregistered $key") }
		}
		if ((Get-Item $command_tlog).LastWriteTimeUtc -lt (Get-Item $project_path).LastWriteTimeUtc) {
			$notes.Add("${name}: tlog older than $([IO.Path]::GetFileName($project_path)); evaluated cross-checks passed")
		}

		# every file the build read must be reachable through the database's own search paths
		$allowed = @($root, $compiler_dir, $env:SystemRoot) + $system_includes +
			@($entries | ForEach-Object { $_.arguments } | Where-Object { $_ -cmatch '^/I' } | ForEach-Object { $_.Substring(2) })
		$allowed = @($allowed | ForEach-Object { (normalize_read_path $_).TrimEnd('\') + '\' } | Sort-Object -Unique)
		$outside = @{}
		foreach ($key in $registered.Keys) {
			if (-not $commands.ContainsKey($key)) { continue }
			if (-not $reads.ContainsKey($key)) { $errors.Add("${name}: no read tlog record for $key; rebuild"); continue }
			foreach ($path in $reads[$key].lines) {
				if (-not (is_covered $path $allowed)) { $outside[$path.ToUpperInvariant()] = $true }
			}
		}
		if ($outside.Count) {
			$errors.Add("${name}: build read $($outside.Count) file(s) outside the evaluated include roots, e.g. $(@($outside.Keys)[0])")
		}
		$project.entries = $entries
	}

	$all = [Collections.Generic.List[object]]::new()
	foreach ($project in $projects) { foreach ($entry in $project.entries) { $all.Add($entry) } }

	# clangd uses the first entry for a file; keep the variants after it for other tools and report how they differ
	$ordered = [Collections.Generic.List[object]]::new()
	$groups = [ordered]@{}
	foreach ($entry in $all) {
		$key = $entry.file.ToUpperInvariant()
		if (-not $groups.Contains($key)) { $groups[$key] = [Collections.Generic.List[object]]::new() }
		$groups[$key].Add($entry)
	}
	foreach ($group in $groups.Values) {
		foreach ($entry in $group) { $ordered.Add($entry) }
		if ($group.Count -lt 2) { continue }
		$primary = $group[0]
		$primary_args = @($primary.arguments | Where-Object { $_ -cnotmatch '^/F[od]' })
		foreach ($variant in ($group | Select-Object -Skip 1)) {
			$variant_args = @($variant.arguments | Where-Object { $_ -cnotmatch '^/F[od]' })
			$added = @($variant_args | Where-Object { $primary_args -cnotcontains $_ })
			$removed = @($primary_args | Where-Object { $variant_args -cnotcontains $_ })
			$kind = if ($added.Count -or $removed.Count) { 'conflicting' } else { 'identical' }
			$notes.Add("duplicate TU ($kind) $($primary.file): primary $($primary.project), variant $($variant.project) adds [$($added -join ' ')] drops [$($removed -join ' ')]")
		}
	}

	foreach ($note in $notes) { Write-Host "compdb: note: $note" }
	if ($errors.Count) {
		foreach ($message in $errors) { Write-Host "compdb: error: $message" }
		Write-Host "compdb: $($errors.Count) error(s); $OutFile not written"
		exit 1
	}
	if ($ordered.Count -eq 0) { Write-Host 'compdb: error: no translation units found'; exit 1 }

	$json = [Text.StringBuilder]::new("[`n")
	for ($i = 0; $i -lt $ordered.Count; $i++) {
		$entry = $ordered[$i]
		[void]$json.Append("`t{`n`t`t`"directory`": $(json_string $entry.directory),`n`t`t`"file`": $(json_string $entry.file),`n")
		[void]$json.Append("`t`t`"arguments`": [$((@($entry.arguments) | ForEach-Object { json_string $_ }) -join ', ')]")
		if ($entry.output) { [void]$json.Append(",`n`t`t`"output`": $(json_string $entry.output)") }
		[void]$json.Append("`n`t}")
		if ($i + 1 -lt $ordered.Count) { [void]$json.Append(',') }
		[void]$json.Append("`n")
	}
	[void]$json.Append("]`n")
	$temporary = "$OutFile.tmp"
	[IO.File]::WriteAllText($temporary, $json.ToString(), [Text.UTF8Encoding]::new($false))
	Move-Item -Force $temporary $OutFile

	foreach ($project in $projects) { Write-Host "compdb: $($project.name): $($project.entries.Count) TU(s), $($project.compiler) $($project.compiler_version)" }
	Write-Host "compdb: wrote $($ordered.Count) entries for $($groups.Count) files to $OutFile"
	exit 0
} catch {
	Write-Host "compdb: error: $($_.Exception.Message)"
	exit 2
}
