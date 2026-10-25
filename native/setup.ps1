# Builds the native RTX renderer: our forks of NVIDIA's vk_gltf_renderer and nvpro_core2
# (Apache 2.0), checked out as git submodules on their figure-viewer branches (see README.md).
# Safe to re-run: it only checks out submodules that are missing and rebuilds incrementally.
#
#   pnpm renderer:build     (or: powershell -File native/setup.ps1)
#
# Needs: Git, CMake 3.22+, Visual Studio 2022 C++ build tools, Vulkan SDK 1.4, an RTX GPU for DLSS.
# The first configure downloads Slang, the DLSS SDK, OptiX headers, libjpeg-turbo and NASM (~10 minutes).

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
Write-Host 'Building Release'
cmake --build $build --config Release --parallel --target vk_gltf_renderer
if ($LASTEXITCODE -ne 0) { throw 'Build failed' }

$exe = Join-Path $renderer '_bin\Release\vk_gltf_renderer.exe'
Write-Host "Done: $exe"
