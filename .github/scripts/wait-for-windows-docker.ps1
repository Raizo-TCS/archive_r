# SPDX-License-Identifier: MIT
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
