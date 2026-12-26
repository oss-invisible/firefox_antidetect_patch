# Lists the AppX packages provisioned in an official Windows 11 image (read-only mount).
param([Parameter(Mandatory = $true)][string]$OutDir)
$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
$IsoUrl = 'https://software-static.download.prss.microsoft.com/dbazure/26300.9457.260913-1737.26h2_ge_release_svc_refresh_CLIENTENTERPRISEEVAL_OEMRET_x64FRE_en-us.iso'
$IsoSize = 8225329152
$IsoSha = 'bc3f24086ebadc94489066b5ad78089e2cf5c3491e90e790bb81a2b199c10e38'

New-Item -ItemType Directory -Force $OutDir | Out-Null
$out = (Resolve-Path $OutDir).Path
$drive = Get-PSDrive -PSProvider FileSystem | Where-Object { $_.Free -gt 0 } | Sort-Object Free -Descending | Select-Object -First 1
if ($drive.Free -lt ($IsoSize + 4GB)) { throw "not enough space on $($drive.Name):" }
$work = "$($drive.Name):\image-work"
New-Item -ItemType Directory -Force "$work\mount" | Out-Null
$iso = "$work\windows.iso"
curl.exe -L --fail --silent --show-error --retry 3 --retry-all-errors --connect-timeout 30 --speed-limit 200000 --speed-time 120 -o $iso $IsoUrl
if ($LASTEXITCODE -ne 0) { throw "download failed: curl $LASTEXITCODE" }
$sha = (Get-FileHash -Algorithm SHA256 $iso).Hash.ToLowerInvariant()
if ($sha -ne $IsoSha) { throw "iso sha256 $sha, expected $IsoSha" }
Mount-DiskImage -ImagePath $iso | Out-Null
$letter = (Get-DiskImage -ImagePath $iso | Get-Volume).DriveLetter
$wim = "$($letter):\sources\install.wim"
$mount = "$work\mount"
dism.exe /English /Mount-Image /ImageFile:$wim /Index:1 /MountDir:$mount /ReadOnly
if ($LASTEXITCODE -ne 0) { throw "mount failed: $LASTEXITCODE" }
try {
    $header = @("source=sources/install.wim index 1", "iso_url=$IsoUrl", "iso_sha256=$sha")
    $packages = Get-AppxProvisionedPackage -Path $mount | Sort-Object DisplayName
    $lines = @($header | ForEach-Object { "# $_" }) + @($packages | ForEach-Object { "$($_.DisplayName)`t$($_.Version)`t$($_.PackageName)" })
    [IO.File]::WriteAllLines("$out\provisioned-appx.tsv", [string[]]$lines, (New-Object Text.UTF8Encoding($false)))
    Write-Host "$($packages.Count) provisioned packages"
    $packages | Where-Object { $_.DisplayName -match 'HEVC|HEIF|VP9|AV1|WebMedia|MPEG2|Raw|Webp|AVC' } | ForEach-Object { Write-Host $_.PackageName }
    $inbox = Get-ChildItem "$mount\Program Files\WindowsApps" -Directory -ErrorAction SilentlyContinue | Where-Object { $_.Name -match 'HEVC|VideoExtension|WebMedia|HEIF' } | ForEach-Object { $_.Name }
    [IO.File]::WriteAllLines("$out\windowsapps-codec-folders.txt", [string[]]@($inbox), (New-Object Text.UTF8Encoding($false)))
    Write-Host "codec folders: $($inbox -join ', ')"
    $mfts = Get-ChildItem "$mount\Windows\System32" -Filter '*hevc*' -ErrorAction SilentlyContinue | ForEach-Object { "$($_.Name) $($_.VersionInfo.FileVersion)" }
    [IO.File]::WriteAllLines("$out\system32-hevc-files.txt", [string[]]@($mfts), (New-Object Text.UTF8Encoding($false)))
    Write-Host "system32 hevc files: $($mfts -join ', ')"
} finally {
    dism.exe /English /Unmount-Image /MountDir:$mount /Discard
    Dismount-DiskImage -ImagePath $iso | Out-Null
    Remove-Item $iso -Force
}
