<#
.SYNOPSIS
  Configure, and optionally build, a native Windows Release build of Welder PFX, refusing to
  continue while a required SDK is missing. Nothing is ever copied into a package.

.DESCRIPTION
  Uses the configuration of PFX Build 003: Visual Studio 2022, x64, MSVC flags plus
  _USE_MATH_DEFINES and /utf-8 (as Build Welder.bat passes), a 16 MB main-thread stack. SDK locations come, in this order, from:

    1. the settings file given with -Config;
    2. the file named by the WELDER_BUILD_CONFIG environment variable (e.g. a studio-wide file
       on a share);
    3. welder-build.local.json at the root of this checkout (ignored by Git);
    4. automatic detection: a vcpkg x64-windows install (WELDER_VCPKG, or a vcpkg folder next to
       this checkout) and glslangValidator from the Vulkan SDK (VULKAN_SDK).

  See tools/windows/build-local.example.json for the file's format. Absolute paths belong in that
  local file or the environment, never in tracked source.

  Before CMake runs, every configured path is checked and every required SDK must have a
  location. After configuring, tools/windows/check_build_deps.py verifies that the build
  compiles each required feature in (not merely that files exist on disk); the script stops there
  if it doesn't, before any compiling. A build folder configured for another source tree is
  refused. build-info.json in the build folder records the commit, toolchain, each SDK setting
  and where it came from.

.PARAMETER BuildDir
  Build folder. Default: build\pfx-release in this checkout (Git ignores build\).

.PARAMETER Config
  Settings file to use instead of WELDER_BUILD_CONFIG or welder-build.local.json.

.PARAMETER Build
  After a passing check, build welder_ui, welder and the manual in Release and check again.

.PARAMETER Python
  Python 3 used to run the dependency check. Default: python, then py -3, on PATH.

.EXAMPLE
  powershell -ExecutionPolicy Bypass -File tools\windows\configure_build.ps1
.EXAMPLE
  powershell -ExecutionPolicy Bypass -File tools\windows\configure_build.ps1 -BuildDir D:\builds\welder-candidate -Build
#>
[CmdletBinding()]
param(
    [string]$BuildDir,
    [string]$Config,
    [switch]$Build,
    [string]$Python
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version 2

$Source = (Resolve-Path -LiteralPath (Join-Path $PSScriptRoot '..\..')).Path.TrimEnd('\')
if (-not $BuildDir) { $BuildDir = Join-Path $Source 'build\pfx-release' }
$BuildDir = [IO.Path]::GetFullPath($BuildDir).TrimEnd('\')

# CMake cache variables a settings file may set. Anything else is a typo.
$KnownSettings = @(
    'OpenColorIO_DIR', 'STRATA_OCIO_DIR', 'STRATA_FFMPEG_DIR', 'STRATA_OIIO_DIR', 'STRATA_NCNN_DIR',
    'GLSLANG_VALIDATOR', 'STRATA_ABCCONVERT', 'STRATA_OPENUSD', 'STRATA_ASSIMP', 'STRATA_ALEMBIC',
    'STRATA_GPU', 'CMAKE_PREFIX_PATH', 'pxr_DIR', 'assimp_DIR')
$PathSettings = @('OpenColorIO_DIR', 'STRATA_OCIO_DIR', 'STRATA_FFMPEG_DIR', 'STRATA_OIIO_DIR',
    'STRATA_NCNN_DIR', 'GLSLANG_VALIDATOR', 'STRATA_ABCCONVERT', 'pxr_DIR', 'assimp_DIR')
# Required for PFX Build 003, with the hint shown when one is missing.
$Required = [ordered]@{
    'OCIO'              = 'OpenColorIO_DIR (an OpenColorIO 2.5 CMake package) or STRATA_OCIO_DIR (static build)'
    'STRATA_FFMPEG_DIR' = 'an FFmpeg 8.1 shared SDK with include\, lib\ and bin\ (swresample included)'
    'STRATA_OIIO_DIR'   = 'an OpenImageIO 3.2 SDK with include\, lib\ and bin\OpenImageIO.dll'
    'STRATA_NCNN_DIR'   = 'an ncnn SDK with lib\cmake\ncnn\ncnnConfig.cmake (Vulkan build)'
    'GLSLANG_VALIDATOR' = 'glslangValidator.exe, e.g. from the Vulkan SDK'
}

function Stop-Build([string]$Message) {
    Write-Host ''
    Write-Host "ERROR: $Message" -ForegroundColor Red
    Write-Host 'Nothing was built or packaged.' -ForegroundColor Red
    exit 1
}

function Get-FullPath([string]$Path) {
    return [IO.Path]::GetFullPath($Path).TrimEnd('\', '/')
}

function Test-Inside([string]$Child, [string]$Parent) {
    $c = (Get-FullPath $Child) + '\'
    $p = (Get-FullPath $Parent) + '\'
    return $c.StartsWith($p, [StringComparison]::OrdinalIgnoreCase)
}

function Invoke-Logged([string]$Exe, [string[]]$Arguments, [string]$Log) {
    # Native stderr must not become a terminating PowerShell error.
    $old = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    try {
        & $Exe @Arguments 2>&1 | ForEach-Object { "$_" } | Tee-Object -FilePath $Log -Append | Out-Host
        return $LASTEXITCODE
    } finally {
        $ErrorActionPreference = $old
    }
}

# ------------------------------------------------------------------ settings
$settings = [ordered]@{}   # name -> @{ Value; From }
$rifeModels = $null
$vcpkgRoot = $null

$configPath = $null
$configFrom = $null
if ($Config) { $configPath = $Config; $configFrom = '-Config' }
elseif ($env:WELDER_BUILD_CONFIG) { $configPath = $env:WELDER_BUILD_CONFIG; $configFrom = 'WELDER_BUILD_CONFIG' }
elseif (Test-Path -LiteralPath (Join-Path $Source 'welder-build.local.json')) {
    $configPath = Join-Path $Source 'welder-build.local.json'; $configFrom = 'checkout'
}

if ($configPath) {
    if (-not (Test-Path -LiteralPath $configPath -PathType Leaf)) {
        Stop-Build "settings file not found: $configPath (from $configFrom)"
    }
    $configPath = (Resolve-Path -LiteralPath $configPath).Path
    try { $json = Get-Content -LiteralPath $configPath -Raw | ConvertFrom-Json }
    catch { Stop-Build "settings file $configPath is not valid JSON: $($_.Exception.Message)" }
    foreach ($top in $json.PSObject.Properties) {
        if ($top.Name -notin @('cmake', 'rife_models', 'vcpkg') -and -not $top.Name.StartsWith('_')) {
            Stop-Build "settings file ${configPath}: unknown key '$($top.Name)' (expected cmake, rife_models, vcpkg)"
        }
    }
    if ($json.PSObject.Properties['cmake']) {
        foreach ($prop in $json.cmake.PSObject.Properties) {
            if ($prop.Name.StartsWith('_')) { continue }
            if ($prop.Name -notin $KnownSettings) {
                Stop-Build "settings file ${configPath}: unknown CMake setting '$($prop.Name)'. Known: $($KnownSettings -join ', ')"
            }
            $settings[$prop.Name] = @{ Value = [string]$prop.Value; From = $configPath }
        }
    }
    if ($json.PSObject.Properties['rife_models'] -and $json.rife_models) { $rifeModels = [string]$json.rife_models }
    if ($json.PSObject.Properties['vcpkg'] -and $json.vcpkg) { $vcpkgRoot = [string]$json.vcpkg }
}

# ------------------------------------------------------------------ automatic detection
if (-not $vcpkgRoot -and $env:WELDER_VCPKG) { $vcpkgRoot = $env:WELDER_VCPKG }
if (-not $vcpkgRoot) {
    $sibling = Join-Path (Split-Path $Source -Parent) 'vcpkg'
    if (Test-Path -LiteralPath $sibling) { $vcpkgRoot = $sibling }
}
if ($vcpkgRoot) {
    $sdk = Join-Path $vcpkgRoot 'installed\x64-windows'
    if (Test-Path -LiteralPath (Join-Path $sdk 'bin')) {
        $found = [ordered]@{
            'OpenColorIO_DIR'   = @((Join-Path $sdk 'share\opencolorio'), (Join-Path $sdk 'share\opencolorio\OpenColorIOConfig.cmake'))
            'STRATA_FFMPEG_DIR' = @($sdk, (Join-Path $sdk 'lib\avcodec.lib'))
            'STRATA_OIIO_DIR'   = @($sdk, (Join-Path $sdk 'bin\OpenImageIO.dll'))
            'STRATA_NCNN_DIR'   = @($sdk, (Join-Path $sdk 'share\ncnn\ncnnConfig.cmake'))
            'GLSLANG_VALIDATOR' = @((Join-Path $sdk 'tools\glslang\glslangValidator.exe'), (Join-Path $sdk 'tools\glslang\glslangValidator.exe'))
            'STRATA_ABCCONVERT' = @((Join-Path $sdk 'tools\alembic\abcconvert.exe'), (Join-Path $sdk 'tools\alembic\abcconvert.exe'))
        }
        $usedVcpkg = $false
        foreach ($name in $found.Keys) {
            if ($settings.Contains($name)) { continue }
            if ($name -eq 'OpenColorIO_DIR' -and $settings.Contains('STRATA_OCIO_DIR')) { continue }
            if (Test-Path -LiteralPath $found[$name][1]) {
                $settings[$name] = @{ Value = $found[$name][0]; From = "vcpkg ($vcpkgRoot)" }
                $usedVcpkg = $true
            }
        }
        if ($usedVcpkg -and -not $settings.Contains('CMAKE_PREFIX_PATH')) {
            $settings['CMAKE_PREFIX_PATH'] = @{ Value = $sdk; From = "vcpkg ($vcpkgRoot)" }
        }
    } else {
        Write-Host "Note: no vcpkg x64-windows install under $vcpkgRoot" -ForegroundColor Yellow
    }
}
if (-not $settings.Contains('GLSLANG_VALIDATOR') -and $env:VULKAN_SDK) {
    $gl = Join-Path $env:VULKAN_SDK 'Bin\glslangValidator.exe'
    if (Test-Path -LiteralPath $gl) { $settings['GLSLANG_VALIDATOR'] = @{ Value = $gl; From = 'VULKAN_SDK' } }
}
# Build 003 leaves native USD and Assimp off (Blender handles them); make that explicit.
foreach ($opt in 'STRATA_OPENUSD', 'STRATA_ASSIMP') {
    if (-not $settings.Contains($opt)) { $settings[$opt] = @{ Value = 'OFF'; From = 'Build 003 default' } }
}

# ------------------------------------------------------------------ pre-flight, before CMake
Write-Host "Source:    $Source"
Write-Host "Build dir: $BuildDir"
if ($configPath) { Write-Host "Settings:  $configPath (from $configFrom)" } else { Write-Host 'Settings:  none (automatic detection only)' }
Write-Host ''

$problems = New-Object System.Collections.Generic.List[string]
foreach ($name in $settings.Keys) {
    $s = $settings[$name]
    Write-Host ('  {0,-18} = {1}' -f $name, $s.Value)
    Write-Host ('  {0,-18}   from {1}' -f '', $s.From) -ForegroundColor DarkGray
    if ($name -in $PathSettings -and $s.Value -and -not (Test-Path -LiteralPath $s.Value)) {
        $problems.Add("$name points to a location that does not exist: $($s.Value) (set in $($s.From))")
    }
}
foreach ($req in $Required.Keys) {
    if ($req -eq 'OCIO') { $have = $settings.Contains('OpenColorIO_DIR') -or $settings.Contains('STRATA_OCIO_DIR') }
    else { $have = $settings.Contains($req) }
    if (-not $have) { $problems.Add("$req is not set: needs $($Required[$req])") }
}
if (Test-Inside $BuildDir (Join-Path $Source 'dist')) {
    $problems.Add("the build folder is inside dist\, where the artist package lives; choose another -BuildDir")
}
$cachePath = Join-Path $BuildDir 'CMakeCache.txt'
if (Test-Path -LiteralPath $cachePath) {
    $home_ = (Select-String -LiteralPath $cachePath -Pattern '^CMAKE_HOME_DIRECTORY:INTERNAL=(.*)$' | Select-Object -First 1)
    if ($home_ -and (Get-FullPath $home_.Matches[0].Groups[1].Value) -ne (Get-FullPath $Source)) {
        $problems.Add("$BuildDir was configured for $($home_.Matches[0].Groups[1].Value); never reuse a cache from another source tree. Choose a fresh -BuildDir.")
    }
    $gen = (Select-String -LiteralPath $cachePath -Pattern '^CMAKE_GENERATOR:INTERNAL=(.*)$' | Select-Object -First 1)
    if ($gen -and $gen.Matches[0].Groups[1].Value -ne 'Visual Studio 17 2022') {
        $problems.Add("$BuildDir uses the '$($gen.Matches[0].Groups[1].Value)' generator; choose a fresh -BuildDir")
    }
}
if ($problems.Count) {
    Write-Host ''
    Write-Host 'Pre-flight problems:' -ForegroundColor Red
    foreach ($p in $problems) { Write-Host "  - $p" -ForegroundColor Red }
    if ($problems | Where-Object { $_ -match 'is not set|does not exist' }) {
        Write-Host ''
        Write-Host 'Set SDK locations in welder-build.local.json at the checkout root, or in the file named by'
        Write-Host 'WELDER_BUILD_CONFIG. tools\windows\build-local.example.json shows the format.'
    }
    Stop-Build "$($problems.Count) pre-flight problem(s)"
}

# ------------------------------------------------------------------ tools
$cmake = (Get-Command cmake -ErrorAction SilentlyContinue)
if ($cmake) { $cmake = $cmake.Source }
else {
    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
    if (Test-Path -LiteralPath $vswhere) {
        $vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
        if ($vs) {
            $c = Join-Path $vs 'Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe'
            if (Test-Path -LiteralPath $c) { $cmake = $c }
        }
    }
}
if (-not $cmake) { Stop-Build 'CMake was not found (install it, or Visual Studio 2022 with the C++ CMake tools)' }

$pythonCmd = @()
if ($Python) { $pythonCmd = @($Python) }
elseif (Get-Command python -ErrorAction SilentlyContinue) { $pythonCmd = @('python') }
elseif (Get-Command py -ErrorAction SilentlyContinue) { $pythonCmd = @('py', '-3') }
else { Stop-Build 'Python 3 was not found for the dependency check (pass -Python <python.exe>)' }

# ------------------------------------------------------------------ configure
New-Item -ItemType Directory -Force -Path $BuildDir | Out-Null
$configureLog = Join-Path $BuildDir 'configure.log'
Remove-Item -LiteralPath $configureLog -ErrorAction SilentlyContinue
# The sources use M_PI and UTF-8 literals: MSVC needs _USE_MATH_DEFINES and /utf-8, as Build Welder.bat
# passes. Build 003's cache lacks them (they reached its compiler from outside the cache), so set them here.
$cmakeArgs = @('-S', $Source, '-B', $BuildDir, '-G', 'Visual Studio 17 2022', '-A', 'x64',
    '-DCMAKE_CXX_FLAGS=/DWIN32 /D_WINDOWS /GR /EHsc /D_USE_MATH_DEFINES /utf-8',
    '-DCMAKE_EXE_LINKER_FLAGS=/machine:x64 /STACK:16777216')
foreach ($name in $settings.Keys) { $cmakeArgs += "-D$name=$($settings[$name].Value)" }
Write-Host ''
Write-Host 'Configuring...'
$rc = Invoke-Logged $cmake $cmakeArgs $configureLog
if ($rc -ne 0) { Stop-Build "CMake configuration failed (exit $rc); see $configureLog" }

# ------------------------------------------------------------------ dependency check
function Invoke-DepCheck([string]$Stage) {
    $report = Join-Path $BuildDir "dependency-report-$Stage.json"
    $checkArgs = @()
    if ($pythonCmd.Count -gt 1) { $checkArgs += $pythonCmd[1..($pythonCmd.Count - 1)] }
    $checkArgs += @('-I', (Join-Path $Source 'tools\windows\check_build_deps.py'), $BuildDir,
        '--source', $Source, '--json', $report)
    if ($rifeModels) { $checkArgs += @('--rife-models', $rifeModels) }
    Write-Host ''
    Write-Host "Dependency check ($Stage)..."
    $log = Join-Path $BuildDir "dependency-check-$Stage.log"
    Remove-Item -LiteralPath $log -ErrorAction SilentlyContinue
    $code = Invoke-Logged $pythonCmd[0] $checkArgs $log
    return @{ Code = $code; Report = $report }
}

function Write-BuildInfo([hashtable]$Check, [string]$Stage) {
    $old = $ErrorActionPreference; $ErrorActionPreference = 'Continue'
    $commit = (& git -C $Source rev-parse HEAD 2>$null)
    $branch = (& git -C $Source rev-parse --abbrev-ref HEAD 2>$null)
    $dirty = @(& git -C $Source status --porcelain --untracked-files=no 2>$null).Count -gt 0
    $cmakeVersion = ((& $cmake --version 2>$null) | Select-Object -First 1)
    $ErrorActionPreference = $old
    $cache = @{}
    foreach ($line in Get-Content -LiteralPath $cachePath) {
        if ($line -match '^(CMAKE_GENERATOR_INSTANCE|CMAKE_LINKER|CMAKE_CXX_COMPILER|CMAKE_CXX_FLAGS|CMAKE_CXX_FLAGS_RELEASE|CMAKE_EXE_LINKER_FLAGS|WELDER_PFX_BUILD|WELDER_GITHUB_REPO)(:[A-Z]+)?=(.*)$') {
            $cache[$Matches[1]] = $Matches[3]
        }
    }
    $sdk = [ordered]@{}
    foreach ($name in $settings.Keys) { $sdk[$name] = [ordered]@{ value = $settings[$name].Value; from = $settings[$name].From } }
    $info = [ordered]@{
        stage              = $Stage
        written            = (Get-Date).ToUniversalTime().ToString('o')
        source             = $Source
        commit             = "$commit"
        branch             = "$branch"
        uncommitted_changes = $dirty
        generator          = 'Visual Studio 17 2022 (x64)'
        cmake              = "$cmakeVersion"
        cache              = $cache
        settings_file      = $configPath
        sdk                = $sdk
        rife_models        = $rifeModels
        dependency_report  = $Check.Report
        dependency_check_passed = ($Check.Code -eq 0)
    }
    $info | ConvertTo-Json -Depth 6 | Set-Content -LiteralPath (Join-Path $BuildDir 'build-info.json') -Encoding utf8
}

$check = Invoke-DepCheck 'configure'
Write-BuildInfo $check 'configured'
if ($check.Code -ne 0) {
    Stop-Build "the configured build is missing required features (see $($check.Report)); fix the settings and run again"
}
if ($dirty = @(& git -C $Source status --porcelain --untracked-files=no).Count) {
    Write-Host "Warning: $dirty tracked file(s) have uncommitted changes; build-info.json records this." -ForegroundColor Yellow
}

if (-not $Build) {
    Write-Host ''
    Write-Host "Configured and checked. Build with -Build, or: cmake --build `"$BuildDir`" --config Release --target welder_ui welder welder_manual" -ForegroundColor Green
    Write-Host "Record: $(Join-Path $BuildDir 'build-info.json')"
    exit 0
}

# ------------------------------------------------------------------ build
$buildLog = Join-Path $BuildDir 'build.log'
Remove-Item -LiteralPath $buildLog -ErrorAction SilentlyContinue
Write-Host ''
Write-Host 'Building Release (welder_ui, welder, welder_manual)...'
$started = Get-Date
$rc = Invoke-Logged $cmake @('--build', $BuildDir, '--config', 'Release', '--parallel',
    '--target', 'welder_ui', 'welder', 'welder_manual') $buildLog
if ($rc -ne 0) { Stop-Build "the build failed (exit $rc); see $buildLog" }
$check = Invoke-DepCheck 'build'
Write-BuildInfo $check 'built'
if ($check.Code -ne 0) { Stop-Build "the built tree fails the dependency check (see $($check.Report))" }
$elapsed = [int]((Get-Date) - $started).TotalMinutes
Write-Host ''
Write-Host "Built in about $elapsed min: $(Join-Path $BuildDir 'Release')" -ForegroundColor Green
Write-Host "Record: $(Join-Path $BuildDir 'build-info.json')"
Write-Host 'No package was changed. Stage a candidate package separately before replacing dist\Welder.'
exit 0
