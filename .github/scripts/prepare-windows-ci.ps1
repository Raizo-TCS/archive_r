# SPDX-License-Identifier: MIT
param(
    [Parameter(Mandatory)]
    [ValidateSet('msvc', 'mingw')]
    [string]$Toolchain
)

$ErrorActionPreference = 'Stop'
# Docker can be installed before the Windows runner exposes its engine pipe.
$PSNativeCommandUseErrorActionPreference = $false
$started = $false
for ($attempt = 0; ; $attempt++) {
    docker version --format '{{.Server.Version}}'
    if ($LASTEXITCODE -eq 0) { break }

    $service = Get-Service -Name docker
    Write-Host "Docker Engine unavailable (service: $($service.Status), probe: $($attempt + 1))"
    if ($attempt -ge 12) { throw 'Docker Engine did not become available after 13 probes.' }
    if ($service.Status -eq 'Stopped' -and !$started) {
        Start-Service -Name docker
        $started = $true
    }
    Start-Sleep -Seconds 5
}

$owner = $env:GITHUB_REPOSITORY_OWNER.ToLowerInvariant()
$image = "ghcr.io/$owner/archive_r/ci-windows-${Toolchain}:latest"
docker pull $image
if ($LASTEXITCODE -ne 0) { throw "Failed to pull $image (exit code $LASTEXITCODE)." }
"CI_IMAGE=$image" | Out-File -FilePath $env:GITHUB_ENV -Encoding utf8 -Append
