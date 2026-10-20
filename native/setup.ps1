# Builds the native RTX renderer: NVIDIA's vk_gltf_renderer (Apache 2.0) plus Figure Viewer's
# patches (the headless frame server, see README.md). Safe to re-run: it only clones what is
# missing, applies each patch once, and rebuilds incrementally.
#
#   pnpm rtx:build          (or: powershell -File native/setup.ps1)
#
# Needs: Git, CMake 3.22+, Visual Studio 2022 C++ build tools, Vulkan SDK 1.4, an RTX GPU for DLSS.
# The first configure downloads Slang, the DLSS SDK, OptiX headers, libjpeg-turbo and NASM (~10 minutes).

$ErrorActionPreference = 'Stop'
$here = Split-Path -Parent $MyInvocation.MyCommand.Path

# Pinned upstream commits the patches were made against, and the patch for each.
$repos = @(
  @{ name = 'nvpro_core2';      url = 'https://github.com/nvpro-samples/nvpro_core2.git';      commit = '85bd9e6db9abd9a57e440c9c8c7f678c7fe6301f'; patch = 'nvpro_core2.patch' },
  @{ name = 'vk_gltf_renderer'; url = 'https://github.com/nvpro-samples/vk_gltf_renderer.git'; commit = '4e02cfe5a759adb5d274e1ed88486aab5829e8df'; patch = 'vk_gltf_renderer.patch' }
)

foreach ($r in $repos) {
  $dir = Join-Path $here $r.name
  if (-not (Test-Path $dir)) {
    Write-Host "Cloning $($r.name)"
    git clone --quiet $r.url $dir
    git -C $dir checkout --quiet $r.commit
  }

  # apply the patch unless it already is (re-runs, or a working copy someone edited by hand).
  # git reports a failed --check on stderr, which Windows PowerShell turns into a terminating error
  # under 'Stop', so these probes run with 'Continue' and are judged by exit code alone.
  $patch = Join-Path $here $r.patch
  $ErrorActionPreference = 'Continue'
  git -C $dir apply --check $patch 2>&1 | Out-Null
  $applies = $LASTEXITCODE -eq 0
  git -C $dir apply --reverse --check $patch 2>&1 | Out-Null
  $applied = $LASTEXITCODE -eq 0
  $ErrorActionPreference = 'Stop'
  if ($applies) {
    Write-Host "Applying $($r.patch)"
    git -C $dir apply --whitespace=nowarn $patch
  } elseif ($applied) {
    Write-Host "$($r.patch) already applied"
  } else {
    throw "$($r.patch) does not apply cleanly; see native/README.md"
  }
}

$renderer = Join-Path $here 'vk_gltf_renderer'
$build = Join-Path $renderer 'build'
if (-not (Test-Path (Join-Path $build 'CMakeCache.txt'))) {
  Write-Host 'Configuring (first run downloads Slang, DLSS SDK, OptiX headers)'
  cmake -B $build -S $renderer -G 'Visual Studio 17 2022' -A x64 -DUSE_AGENTIC=OFF
  if ($LASTEXITCODE -ne 0) { throw 'CMake configure failed' }
}
Write-Host 'Building Release'
cmake --build $build --config Release --parallel --target vk_gltf_renderer
if ($LASTEXITCODE -ne 0) { throw 'Build failed' }

$exe = Join-Path $renderer '_bin\Release\vk_gltf_renderer.exe'
Write-Host "Done: $exe"
