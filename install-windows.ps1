# One-line Windows x64 installer for Nagram Desktop:
#   irm https://raw.githubusercontent.com/ChAndrey06/Nagram-Qt/local/install-windows.ps1 | iex
$ErrorActionPreference = 'Stop'
$repo = 'ChAndrey06/Nagram-Qt'
$headers = @{ 'User-Agent' = 'nagram-desktop-installer' }
$releases = Invoke-RestMethod -Uri "https://api.github.com/repos/$repo/releases?per_page=50" -Headers $headers
$release = $releases | Where-Object { -not $_.draft -and -not $_.prerelease } | Select-Object -First 1
if (-not $release) { throw 'No stable Nagram Desktop release found.' }
$asset = $release.assets | Where-Object { $_.name -match '^Nagram-.*-windows-x64-setup\.exe$' } | Select-Object -First 1
if (-not $asset) { throw "No Windows x64 installer in $($release.tag_name)." }
$target = Join-Path $env:TEMP $asset.name
Write-Host "Downloading Nagram Desktop $($release.tag_name)..."
Invoke-WebRequest -Uri $asset.browser_download_url -OutFile $target -UseBasicParsing
Write-Host 'Installing...'
$process = Start-Process -FilePath $target -ArgumentList '/VERYSILENT','/SUPPRESSMSGBOXES','/NORESTART' -Wait -PassThru
if ($process.ExitCode -ne 0) { throw "Installer exited with code $($process.ExitCode)." }
Write-Host "Installed Nagram Desktop $($release.tag_name)."
