# SPDX-License-Identifier: MIT
param(
    [Parameter(Mandatory)]
    [ValidateSet('msvc', 'mingw')]
    [string]$Toolchain
)

$ErrorActionPreference = 'Stop'
& "$PSScriptRoot/wait-for-windows-docker.ps1"

$owner = $env:GITHUB_REPOSITORY_OWNER.ToLowerInvariant()
$image = "ghcr.io/$owner/archive_r/ci-windows-${Toolchain}:latest"
docker pull $image
if ($LASTEXITCODE -ne 0) { throw "Failed to pull $image (exit code $LASTEXITCODE)." }
"CI_IMAGE=$image" | Out-File -FilePath $env:GITHUB_ENV -Encoding utf8 -Append
