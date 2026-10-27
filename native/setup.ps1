# Builds the native RTX renderer: our forks of NVIDIA's vk_gltf_renderer and nvpro_core2
# (Apache 2.0), checked out as git submodules on fv-native and figure-viewer (see README.md).
# Safe to re-run: it only checks out submodules that are missing and rebuilds incrementally.
#
#   pnpm renderer:build     (or: powershell -File native/setup.ps1)
#   pnpm renderer:test      (or: powershell -File native/setup.ps1 -Test): the renderer's unit tests
#                           (the gtest suites, no GPU needed), built into the same tree and run side by side
#
# Needs: Git, CMake 3.22+, Visual Studio 2022 C++ build tools, Vulkan SDK 1.4, an RTX GPU for DLSS.
# The first configure downloads Slang, the DLSS SDK, OptiX headers, libjpeg-turbo and NASM (~10 minutes).

param([switch]$Test)

$ErrorActionPreference = 'Stop'
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$root = Split-Path -Parent $here

# a submodule that is already checked out is left alone, so a re-run never moves one you are working in.
foreach ($name in 'nvpro_core2', 'vk_gltf_renderer') {
  if (-not (Test-Path (Join-Path $here "$name\.git"))) {
    Write-Host "Checking out $name"
    git -C $root submodule update --init "native/$name"
    if ($LASTEXITCODE -ne 0) { throw "Checking out native/$name failed" }
  }
}

$renderer = Join-Path $here 'vk_gltf_renderer'
$build = Join-Path $renderer 'build'
if (-not (Test-Path (Join-Path $build 'CMakeCache.txt'))) {
  Write-Host 'Configuring (first run downloads Slang, DLSS SDK, OptiX headers)'
  cmake -B $build -S $renderer -G 'Visual Studio 17 2022' -A x64 -DUSE_AGENTIC=OFF -DFV_DFORCE_GPU=ON
  if ($LASTEXITCODE -ne 0) { throw 'CMake configure failed' }
}
if ($Test) {
  # BUILD_TESTING stays on in the cache once set, and the build re-runs CMake itself when a
  # CMakeLists changes, so configuring again is needed only the first time (5 s otherwise);
  # renderer:build still builds only the renderer
  if (-not (Select-String -Path (Join-Path $build 'CMakeCache.txt') -Pattern '^BUILD_TESTING:BOOL=ON' -Quiet)) {
    cmake -B $build -S $renderer -DBUILD_TESTING=ON
    if ($LASTEXITCODE -ne 0) { throw 'CMake configure failed' }
  }
  Write-Host 'Building the unit tests'
  cmake --build $build --config Release --parallel --target vk_gltf_renderer_tests vk_gltf_renderer_bsdf_tests
  if ($LASTEXITCODE -ne 0) { throw 'Test build failed' }
  # The test executables run directly, side by side, split by suite (CTest's process per test took
  # 35 s). A suite's fixtures share one temp folder, so each suite stays within one process; the
  # cloth, collider and retained-scene fuzz suites are most of the time, so they get their own.
  $bin  = Join-Path $renderer '_bin\Release'
  $runs = @(
    @('vk_gltf_renderer_tests', 'Dforce.*'),
    @('vk_gltf_renderer_tests', 'Collider.*'),
    @('vk_gltf_renderer_tests', 'RetainedFuzz.*'),
    @('vk_gltf_renderer_tests', '-Dforce.*:Collider.*:RetainedFuzz.*'),
    @('vk_gltf_renderer_bsdf_tests', '*')
  )
  $started = foreach ($r in $runs) {
    $log = [IO.Path]::GetTempFileName()
    $p   = Start-Process -FilePath (Join-Path $bin "$($r[0]).exe") -ArgumentList '--gtest_brief=1', "--gtest_filter=$($r[1])" `
      -WorkingDirectory $renderer -NoNewWindow -PassThru -RedirectStandardOutput $log -RedirectStandardError "$log.err"
    $null = $p.Handle  # without it ExitCode stays empty after the exit
    [pscustomobject]@{ Proc = $p; Log = $log; Name = "$($r[0]) $($r[1])" }
  }
  $failed = $false
  foreach ($s in $started) {
    $s.Proc.WaitForExit()
    $out = Get-Content $s.Log
    if ($s.Proc.ExitCode -ne 0) {
      $failed = $true
      Write-Host "FAILED: $($s.Name)"
      $out | Write-Host
      Get-Content "$($s.Log).err" | Write-Host
    } else {
      Write-Host ("{0}: {1}" -f $s.Name, (($out | Select-String '^\[  (PASSED|SKIPPED) +\]') -join ' '))
    }
    Remove-Item $s.Log, "$($s.Log).err"
  }
  if ($failed) { throw 'Unit tests failed' }
  exit 0
}

Write-Host 'Building Release'
cmake --build $build --config Release --parallel --target vk_gltf_renderer
if ($LASTEXITCODE -ne 0) { throw 'Build failed' }

$exe = Join-Path $renderer '_bin\Release\vk_gltf_renderer.exe'
Write-Host "Done: $exe"
