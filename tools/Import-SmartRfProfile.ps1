param(
    [Parameter(Mandatory=$true)][string]$ExportPath,
    [string]$OutputPath = '',
    [uint32]$OscillatorHz = 40000000,
    [uint32]$MinFrequencyHz = 850000000,
    [uint32]$MaxFrequencyHz = 950000000,
    [int]$RssiOffsetDb = -102
)
$ErrorActionPreference = 'Stop'
if (!$OutputPath) { $OutputPath = Join-Path $PSScriptRoot '../Radio/Profiles/UserProfile.hpp' }
# Accept SmartRF Studio C register-array or HTML register-table exports. Never execute input.
$map = @{}
$definitions = Get-Content "$PSScriptRoot/../Radio/Registers.hpp" -Raw
foreach ($m in [regex]::Matches($definitions, 'uint16_t\s+(\w+)\s*=\s*(0x[0-9a-fA-F]+)')) {
    $map[$m.Groups[1].Value] = [Convert]::ToInt32($m.Groups[2].Value,16)
}
$source = Get-Content -LiteralPath $ExportPath -Raw
$source = [regex]::Replace($source, '(?s)/\*.*?\*/|//[^\r\n]*', '')
$html = $source -match '(?i)<html'
if ($html) {
    $entries = [regex]::Matches($source, '(?i)<tr>\s*<td>\w+(?:</td>)?\s*<td>(0x[0-9a-f]+)</td>\s*<td>(0x[0-9a-f]+)</td>')
} else {
    $entries = [regex]::Matches($source, '\{\s*(CC1125_\w+|CC112X_\w+|0x[0-9a-fA-F]+)\s*,\s*(0x[0-9a-fA-F]+)\s*\}')
}
if (!$entries.Count) { throw 'No register pairs found. Export C or HTML register settings from SmartRF Studio.' }
$lines = @('#pragma once', '#include "Cc1125.hpp"', 'namespace radio::profiles {',
    '// Imported SmartRF Studio settings; apply configurePacket() after this profile.',
    'constexpr RegisterValue userRegisters[] = {')
$imported = 0
foreach ($m in $entries) {
    $token = $m.Groups[1].Value
    if ($token.StartsWith('0x')) { $address = [Convert]::ToInt32($token,16) }
    else {
        $name = $token -replace '^CC112(5|X)_',''
        if (!$map.ContainsKey($name)) { throw "Unknown register: $token" }
        $address = $map[$name]
    }
    $value = [Convert]::ToInt32($m.Groups[2].Value,16)
    if ($value -gt 255) { throw "Register value exceeds one byte: $token" }
    if (!($address -le 0x2E -or ($address -ge 0x2F00 -and $address -le 0x2F39))) {
        if ($html) { Write-Output "Skipped status/test register $token"; continue }
        throw "Non-configuration register in profile: $token"
    }
    $lines += '    {0x' + $address.ToString('X4') + ', 0x' + $value.ToString('X2') + '},'
    ++$imported
}
$lines += @('};', 'constexpr Profile user {userRegisters, sizeof(userRegisters)/sizeof(userRegisters[0]),',
    "    $OscillatorHz, $MinFrequencyHz, $MaxFrequencyHz, $RssiOffsetDb };", '}')
Set-Content -LiteralPath $OutputPath -Value $lines -Encoding ASCII
Write-Output "Imported $imported configuration registers into $OutputPath"
