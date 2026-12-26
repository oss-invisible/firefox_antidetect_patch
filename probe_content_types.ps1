# Writes "<extension><TAB><Content Type>" for every ".<extension>" class that declares one.
# -Image reads the SOFTWARE hive of an official Windows 11 image; without it, this machine's HKEY_CLASSES_ROOT.
param(
    [switch]$Image,
    [Parameter(Mandatory = $true)][string]$Out
)
$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'

$IsoUrl = 'https://software-static.download.prss.microsoft.com/dbazure/26300.9457.260913-1737.26h2_ge_release_svc_refresh_CLIENTENTERPRISEEVAL_OEMRET_x64FRE_en-us.iso'
$IsoSize = 8225329152

function Read-Types($root) {
    $rows = New-Object 'System.Collections.Generic.SortedDictionary[string,string]' ([System.StringComparer]::Ordinal)
    foreach ($name in $root.GetSubKeyNames()) {
        if (-not $name.StartsWith('.')) { continue }
        $key = $root.OpenSubKey($name)
        if ($null -eq $key) { continue }
        $type = $key.GetValue('Content Type')
        $key.Close()
        if ($type -is [string] -and $type.Length -gt 0) { $rows[$name.Substring(1).ToLowerInvariant()] = $type }
    }
    return , $rows
}

function Write-Types($header, $rows, $path) {
    $full = [IO.Path]::GetFullPath((Join-Path (Get-Location) $path))
    New-Item -ItemType Directory -Force (Split-Path $full) | Out-Null
    $lines = New-Object 'System.Collections.Generic.List[string]'
    foreach ($h in $header) { $lines.Add("# $h") }
    foreach ($pair in $rows.GetEnumerator()) { $lines.Add($pair.Key + "`t" + $pair.Value) }
    [IO.File]::WriteAllLines($full, $lines, (New-Object Text.UTF8Encoding($false)))
    Write-Host "$path : $($rows.Count) extensions with a content type"
}

if (-not $Image) {
    $v = Get-ItemProperty 'HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion'
    $rows = Read-Types ([Microsoft.Win32.Registry]::ClassesRoot)
    Write-Types @("source=live HKEY_CLASSES_ROOT", "product=$($v.ProductName) edition=$($v.EditionID)",
        "build=$($v.CurrentBuild).$($v.UBR)", "arch=$($env:PROCESSOR_ARCHITECTURE)") $rows $Out
    exit 0
}

Get-PSDrive -PSProvider FileSystem | ForEach-Object { Write-Host ("drive {0}: free {1:N0} bytes" -f $_.Name, $_.Free) }
$drive = Get-PSDrive -PSProvider FileSystem | Where-Object { $_.Free -gt 0 } | Sort-Object Free -Descending | Select-Object -First 1
if ($drive.Free -lt ($IsoSize + 4GB)) { throw "not enough space: $($drive.Free) bytes free on $($drive.Name):, need $($IsoSize + 4GB)" }
$work = "$($drive.Name):\image-work"
New-Item -ItemType Directory -Force $work | Out-Null
$iso = "$work\windows.iso"
$hive = "$work\SOFTWARE"

curl.exe -L --fail --silent --show-error --retry 3 --retry-all-errors --connect-timeout 30 --speed-limit 200000 --speed-time 120 -o $iso $IsoUrl
if ($LASTEXITCODE -ne 0) { throw "download failed: curl $LASTEXITCODE" }
$size = (Get-Item $iso).Length
if ($size -ne $IsoSize) { throw "size is $size, expected $IsoSize" }
$isoSha = (Get-FileHash -Algorithm SHA256 $iso).Hash.ToLowerInvariant()
Write-Host "iso sha256 $isoSha"

Mount-DiskImage -ImagePath $iso | Out-Null
$letter = (Get-DiskImage -ImagePath $iso | Get-Volume).DriveLetter
$wim = "$($letter):\sources\install.wim"
if (-not (Test-Path $wim)) { throw "no $wim" }
dism.exe /English /Get-WimInfo /WimFile:$wim
$info = dism.exe /English /Get-WimInfo /WimFile:$wim /Index:1
$info | Write-Host
$name = (($info | Select-String '^Name : ') -replace '^Name : ', '').Trim()
$version = (($info | Select-String '^Version : ') -replace '^Version : ', '').Trim()
$revision = (($info | Select-String '^ServicePack Build : ') -replace '^ServicePack Build : ', '').Trim()

$mount = "$work\mount"
New-Item -ItemType Directory -Force $mount | Out-Null
dism.exe /English /Mount-Image /ImageFile:$wim /Index:1 /MountDir:$mount /ReadOnly
if ($LASTEXITCODE -eq 0) {
    Copy-Item "$mount\Windows\System32\config\SOFTWARE" $hive
    dism.exe /English /Unmount-Image /MountDir:$mount /Discard
    $how = 'dism'
} else {
    Write-Host "dism could not mount ($LASTEXITCODE); taking the one file with 7z"
    7z e $wim '1\Windows\System32\config\SOFTWARE' "-o$work" -y
    if ($LASTEXITCODE -ne 0) { throw "7z failed: $LASTEXITCODE" }
    $how = '7z'
}
Dismount-DiskImage -ImagePath $iso | Out-Null
Set-ItemProperty $hive -Name IsReadOnly -Value $false
$hiveSha = (Get-FileHash -Algorithm SHA256 $hive).Hash.ToLowerInvariant()

reg.exe load HKLM\IMAGE_SOFTWARE $hive
if ($LASTEXITCODE -ne 0) { throw "reg load failed: $LASTEXITCODE" }
$classes = [Microsoft.Win32.Registry]::LocalMachine.OpenSubKey('IMAGE_SOFTWARE\Classes')
$rows = Read-Types $classes
$classes.Close()
[GC]::Collect()
[GC]::WaitForPendingFinalizers()
reg.exe unload HKLM\IMAGE_SOFTWARE

Write-Types @("source=offline SOFTWARE hive, Classes, of sources/install.wim index 1", "name=$name",
    "build=$version.$revision", "iso_url=$IsoUrl", "iso_size=$IsoSize", "iso_sha256=$isoSha",
    "hive_sha256=$hiveSha", "extraction=$how") $rows $Out
Remove-Item $iso -Force
