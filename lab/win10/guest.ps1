# Runs at the first logon inside the VM. Everything it has to say goes out on the serial port, which the runner prints; then the VM powers off.
$port = New-Object System.IO.Ports.SerialPort COM1, 115200
$port.Encoding = [System.Text.Encoding]::UTF8
$port.Open()
function Send-Line([string]$text) { $port.WriteLine($text) }
function Send-File([string]$path, [string]$prefix) {
    if (Test-Path $path) { foreach ($l in (Get-Content $path | Select-Object -Last 60)) { Send-Line "$prefix$l" } }
}
# Runs a program with a limit, sends what it printed, and says how it ended.
function Invoke-Limited([string]$exe, [string[]]$arguments, [int]$seconds, [string]$prefix) {
    $out = "C:\lab\out.txt"; $err = "C:\lab\err.txt"
    $p = Start-Process $exe -ArgumentList $arguments -PassThru -RedirectStandardOutput $out -RedirectStandardError $err
    $null = $p.Handle
    $ended = $p.WaitForExit($seconds * 1000)
    if ($ended) { Send-Line ("{0}exit code {1} (0x{1:X8})" -f $prefix, $p.ExitCode) }
    else { Send-Line "${prefix}still running after $seconds s"; & taskkill /F /T /PID $p.Id | Out-Null }
    Send-File $out $prefix
    Send-File $err "${prefix}stderr: "
}
try {
    $v = Get-ItemProperty 'HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion'
    Send-Line "guest: $($v.ProductName) edition $($v.EditionID) build $($v.CurrentBuild).$($v.UBR)"
    Send-Line "guest: user $env:USERNAME, session $((Get-Process -Id $PID).SessionId), interactive $([Environment]::UserInteractive)"
    Add-Type -AssemblyName System.Windows.Forms
    $screen = [System.Windows.Forms.Screen]::PrimaryScreen.Bounds
    Send-Line "guest: real screen $($screen.Width)x$($screen.Height), real processors $env:NUMBER_OF_PROCESSORS"
    New-Item -Path 'HKCU:\Software\Microsoft\Windows\Windows Error Reporting' -Force | Out-Null
    Set-ItemProperty 'HKCU:\Software\Microsoft\Windows\Windows Error Reporting' DontShowUI 1
    $cd = (Get-CimInstance Win32_LogicalDisk -Filter "VolumeName='PACKAGES'").DeviceID
    New-Item -ItemType Directory -Force C:\lab\python | Out-Null
    & tar.exe -xf "$cd\python.zip" -C C:\lab\python
    Copy-Item "$cd\probe.py" C:\lab\
    foreach ($zip in Get-ChildItem "$cd\engine*.zip") {
        $n = $zip.BaseName.Substring(6)
        New-Item -ItemType Directory -Force "C:\lab\engine$n", "C:\lab\site$n" | Out-Null
        & tar.exe -xf $zip.FullName -C "C:\lab\engine$n"
        & tar.exe -xf "$cd\site$n.zip" -C "C:\lab\site$n"
        $exe = (Get-ChildItem "C:\lab\engine$n" -Recurse -Filter firefox.exe | Select-Object -First 1).FullName
        Send-Line "engine ${n}: $exe"
        # The C++ runtime of the engine also serves the compiled module of greenlet: a fresh Windows 10 has none installed.
        Copy-Item (Join-Path (Split-Path $exe) 'msvcp140*.dll'), (Join-Path (Split-Path $exe) 'vcruntime140*.dll') C:\lab\python\ -ErrorAction SilentlyContinue
        Set-Content C:\lab\python\python312._pth -Value @('python312.zip', '.', "C:\lab\site$n") -Encoding ascii
        Remove-Item Env:INVISIBLE_SEAL_FILE -ErrorAction SilentlyContinue
        if (Test-Path "$cd\seal$n.tag") {
            Invoke-Limited C:\lab\python\python.exe @('-m', 'invisible_core', 'seal', '--binary', "`"$exe`"", '--tag', (Get-Content "$cd\seal$n.tag").Trim(), '-o', "C:\lab\seal$n.json") 120 "[$n seal] "
            $env:INVISIBLE_SEAL_FILE = "C:\lab\seal$n.json"
        }
        $since = Get-Date
        Invoke-Limited C:\lab\python\python.exe @('C:\lab\probe.py', "`"$exe`"", "$($screen.Width)") 420 "[$n] "
        $said = Select-String -Path C:\lab\out.txt -Pattern '^LAB-OUTCOME: (\S+)' | Select-Object -Last 1
        $outcome = if ($said) { $said.Matches[0].Groups[1].Value } else { $null }
        if (-not $outcome) { $outcome = 'no-outcome' }
        # The engine alone, without the wrapper: the exit code the system gives it.
        New-Item -ItemType Directory -Force "C:\lab\profile$n" | Out-Null
        Invoke-Limited $exe @('-wait-for-browser', '-no-remote', '-headless', '-profile', "C:\lab\profile$n", 'about:blank') 60 "[$n direct] "
        Get-Process firefox -ErrorAction SilentlyContinue | Stop-Process -Force
        Start-Sleep -Seconds 5
        foreach ($e in Get-WinEvent -FilterHashtable @{LogName = 'Application'; StartTime = $since; Id = 33, 59, 1000, 1001, 1026 } -ErrorAction SilentlyContinue | Select-Object -First 8) {
            Send-Line "[$n event $($e.Id) $($e.ProviderName)] $(($e.Message -replace '\s+', ' ') -replace '^(.{700}).*', '$1')"
        }
        Send-Line "LAB-ENGINE ${n}: $outcome"
    }
    Send-Line "LAB-RESULT: done build $($v.CurrentBuild).$($v.UBR)"
} catch {
    Send-Line "guest: error $_ at $($_.InvocationInfo.ScriptLineNumber)"
    Send-Line "LAB-RESULT: failed"
}
$port.Close()
Stop-Computer -Force
