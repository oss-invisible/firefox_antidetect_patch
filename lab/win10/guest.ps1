# Runs at the first logon inside the VM. Everything it has to say goes out on the serial port, which the runner prints; then the VM powers off.
$port = New-Object System.IO.Ports.SerialPort COM1, 115200
$port.Encoding = [System.Text.Encoding]::UTF8
$port.Open()
function Send-Line([string]$text) { $port.WriteLine($text) }
try {
    $v = Get-ItemProperty 'HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion'
    Send-Line "guest: $($v.ProductName) edition $($v.EditionID) build $($v.CurrentBuild).$($v.UBR)"
    Send-Line "guest: user $env:USERNAME, session $((Get-Process -Id $PID).SessionId), interactive $([Environment]::UserInteractive)"
    Send-Line "guest: explorer in the session $(@(Get-Process explorer -ErrorAction SilentlyContinue).Count)"
    Send-Line "LAB-RESULT: session-ok"
} catch {
    Send-Line "guest: error $_"
    Send-Line "LAB-RESULT: failed"
}
$port.Close()
Stop-Computer -Force
