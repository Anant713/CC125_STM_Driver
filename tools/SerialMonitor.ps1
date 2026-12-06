param([string]$Port, [int]$Baud = 115200, [string]$LogPath = '')
$ErrorActionPreference = 'Stop'
if (!$Port) {
    Write-Output 'Available ports:'
    [System.IO.Ports.SerialPort]::GetPortNames() | Sort-Object
    Write-Output 'Run: powershell -ExecutionPolicy Bypass -File tools/SerialMonitor.ps1 -Port COM5'
    exit 0
}
$serial = New-Object System.IO.Ports.SerialPort $Port,$Baud,'None',8,'One'
$serial.Handshake = 'None'
$serial.DtrEnable = $false
$serial.RtsEnable = $false
$serial.WriteTimeout = 1000
$writer = $null
try {
    $serial.Open()
    if ($LogPath) { $writer = New-Object System.IO.StreamWriter $LogPath,$true }
    Write-Host "Opened $Port at $Baud 8N1. Enter commands; Ctrl+C closes the monitor."
    $inputLine = ''
    while ($true) {
        $text = $serial.ReadExisting()
        if ($text.Length) {
            [Console]::Write($text)
            if ($writer) { $writer.Write($text); $writer.Flush() }
        }
        if ([Console]::KeyAvailable) {
            $key = [Console]::ReadKey($true)
            if ($key.Key -eq 'Enter') {
                [Console]::WriteLine()
                $serial.Write($inputLine + "`r`n")
                if ($writer) { $writer.WriteLine('> ' + $inputLine); $writer.Flush() }
                $inputLine = ''
            } elseif ($key.Key -eq 'Backspace') {
                if ($inputLine.Length) { $inputLine = $inputLine.Substring(0,$inputLine.Length-1); [Console]::Write("`b `b") }
            } elseif (![char]::IsControl($key.KeyChar)) {
                $inputLine += $key.KeyChar
                [Console]::Write($key.KeyChar)
            }
        }
        Start-Sleep -Milliseconds 10
    }
} finally {
    if ($writer) { $writer.Dispose() }
    if ($serial.IsOpen) { $serial.Close() }
    $serial.Dispose()
}
