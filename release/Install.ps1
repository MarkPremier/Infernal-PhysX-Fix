# Installs or removes the Infernal PhysX fix.
#   Install.cmd      copies the fix in and sets the 4 GB flag on game.exe
#   Uninstall.cmd    puts the original files back
# Everything it replaces is kept: PhysXLoader_original.dll and game.exe.physxfix-backup.
param([string]$GameDir = '', [switch]$Uninstall)
$ErrorActionPreference = 'Stop'
function Fail($t) { Write-Host "Error: $t" -ForegroundColor Red; exit 1 }
function Md5($p) { [BitConverter]::ToString([Security.Cryptography.MD5]::Create().ComputeHash([IO.File]::ReadAllBytes($p))).Replace('-','') }

if (-not $GameDir) {
    foreach ($d in $PSScriptRoot, (Join-Path $PSScriptRoot 'game'), (Split-Path $PSScriptRoot), (Join-Path (Split-Path $PSScriptRoot) 'game')) {
        if ($d -and (Test-Path -LiteralPath (Join-Path $d 'game.exe')) -and (Test-Path -LiteralPath (Join-Path $d 'NxCooking.dll'))) { $GameDir = $d; break }
    }
    if (-not $GameDir) { Fail 'Infernal was not found. Run: Install.cmd "X:\path\to\Infernal\game"' }
}
$GameDir = (Resolve-Path -LiteralPath $GameDir).Path
$exe = Join-Path $GameDir 'game.exe'; $exeBackup = "$exe.physxfix-backup"
$dll = Join-Path $GameDir 'PhysXLoader.dll'; $dllBackup = Join-Path $GameDir 'PhysXLoader_original.dll'
$ini = Join-Path $GameDir 'InfernalPhysX.ini'
if (-not (Test-Path -LiteralPath $exe)) { Fail "game.exe is not in $GameDir" }
if (Get-Process game -ErrorAction SilentlyContinue | Where-Object { $_.Path -eq $exe }) { Fail 'Infernal is running. Close it first.' }

function IsFix($p) { [Text.Encoding]::ASCII.GetString([IO.File]::ReadAllBytes($p)).Contains('Infernal PhysX fix; original loader') }

# The position of the PE "characteristics" field, after checking that this is a 32-bit program.
function FlagOffset([byte[]]$b) {
    if ($b.Length -lt 1024 -or $b[0] -ne 0x4d -or $b[1] -ne 0x5a) { Fail 'game.exe is not a Windows program' }
    $pe = [BitConverter]::ToInt32($b, 0x3c)
    if ($pe -lt 64 -or $pe + 24 -gt $b.Length -or [BitConverter]::ToUInt32($b, $pe) -ne 0x4550) { Fail 'game.exe has no valid PE header' }
    if ([BitConverter]::ToUInt16($b, $pe + 4) -ne 0x14c) { Fail 'game.exe is not a 32-bit program' }
    $pe + 22
}

if ($Uninstall) {
    if ((Test-Path -LiteralPath $dll) -and -not (IsFix $dll)) { Write-Host 'The fix is not installed here (PhysXLoader.dll is not the fix).'; if (-not (Test-Path -LiteralPath $exeBackup)) { exit 0 } }
    elseif (Test-Path -LiteralPath $dllBackup) { Move-Item -LiteralPath $dllBackup $dll -Force; Write-Host 'Original PhysXLoader.dll restored.' }
    else { Fail 'PhysXLoader_original.dll is missing; nothing was changed.' }
    if (Test-Path -LiteralPath $exeBackup) {
        # Only put the backup back if game.exe is still the same file apart from the flag.
        $now = [IO.File]::ReadAllBytes($exe); $at = FlagOffset $now; $now[$at] = $now[$at] -band 0xdf
        $old = [IO.File]::ReadAllBytes($exeBackup); $oat = FlagOffset $old; $cmp = [byte[]]$old.Clone(); $cmp[$oat] = $cmp[$oat] -band 0xdf
        if ([Linq.Enumerable]::SequenceEqual($now, $cmp)) { Move-Item -LiteralPath $exeBackup $exe -Force; Write-Host 'Original game.exe restored.' }
        else { [IO.File]::WriteAllBytes($exe, $now); Write-Host "game.exe has changed since the install, so only the 4 GB flag was cleared. The old copy is $exeBackup" }
    }
    foreach ($f in $ini, (Join-Path $GameDir 'InfernalPhysX.log')) { if (Test-Path -LiteralPath $f) { Remove-Item -LiteralPath $f } }
    Write-Host 'The PhysX fix is removed.'; exit 0
}

$new = Join-Path $PSScriptRoot 'PhysXLoader.dll'
if (-not (Test-Path -LiteralPath $new) -or -not (IsFix $new)) { Fail "the fix's PhysXLoader.dll is not next to this script" }
if (-not (Test-Path -LiteralPath $dll)) { Fail "PhysXLoader.dll is not in $GameDir" }
if (IsFix $dll) { if (-not (Test-Path -LiteralPath $dllBackup)) { Fail 'the fix is installed, but PhysXLoader_original.dll is missing' } }
else {
    if ((Md5 $dll) -ne '3D3750E2EE01768EB518F8AFED0E43B7') { Write-Host 'Note: this PhysXLoader.dll differs from the one the fix was tested with.' -ForegroundColor Yellow }
    Copy-Item -LiteralPath $dll $dllBackup -Force
    if ((Md5 $dll) -ne (Md5 $dllBackup)) { Fail 'the backup of PhysXLoader.dll could not be verified' }
}
if ($new -ne $dll) { Copy-Item -LiteralPath $new $dll -Force }
if (-not (Test-Path -LiteralPath $ini)) { Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'InfernalPhysX.ini') $ini }
Write-Host 'PhysX fix installed.'

$b = [IO.File]::ReadAllBytes($exe); $at = FlagOffset $b
if ($b[$at] -band 0x20) { Write-Host 'game.exe can already use 4 GB.' }
else {
    Copy-Item -LiteralPath $exe $exeBackup -Force
    if ((Md5 $exe) -ne (Md5 $exeBackup)) { Fail 'the backup of game.exe could not be verified; game.exe was not changed' }
    $b[$at] = $b[$at] -bor 0x20; [IO.File]::WriteAllBytes($exe, $b)
    Write-Host 'game.exe can now use 4 GB (one flag set; the original is game.exe.physxfix-backup).'
}
