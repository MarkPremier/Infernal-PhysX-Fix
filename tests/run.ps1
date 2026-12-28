# Runs build\harness.exe in several modes at once. Each mode gets its own folder, so logs stay apart.
param([string[]]$Modes = @('gpu','cpu','off'), [string]$Test = 'all', [int]$Steps = 240, [string]$Floor = 'mesh', [string]$Edge = '',
      [Parameter(Mandatory)][string]$Game, [int]$Seconds = 90, [int]$Lines = 120)
$Modes = $Modes -split ','   # "a,b" arrives as one string through pwsh -File
$b = Join-Path (Split-Path $PSScriptRoot) 'build'
$orig = Join-Path $Game 'PhysXLoader_original.dll'; if (-not (Test-Path $orig)) { $orig = Join-Path $Game 'PhysXLoader.dll' }
if ($Edge) { $env:INFERNAL_PHYSX_EDGE = $Edge } else { Remove-Item Env:INFERNAL_PHYSX_EDGE -ErrorAction SilentlyContinue }
$jobs = foreach ($m in $Modes) {
    $d = "$b\run_$m-$Test-$Floor-$Edge"; New-Item -ItemType Directory -Force $d | Out-Null
    Copy-Item "$b\PhysXLoader.dll","$b\harness.exe" $d; Copy-Item $orig "$d\PhysXLoader_original.dll"; Copy-Item "$Game\NxCooking.dll" $d
    $p = Start-Process "$d\harness.exe" -ArgumentList $m,$Test,$Steps,$Floor -WorkingDirectory $d -RedirectStandardOutput "$d\out.txt" -RedirectStandardError "$d\err.txt" -PassThru -WindowStyle Hidden
    $null = $p.Handle; [pscustomobject]@{ Mode = $m; Dir = $d; P = $p }
}
$end = (Get-Date).AddSeconds($Seconds)
foreach ($j in $jobs) {
    $left = [int][Math]::Max(1, ($end - (Get-Date)).TotalMilliseconds)
    if (-not $j.P.WaitForExit($left)) { "TIMEOUT $($j.Mode)"; $j.P.Kill() }
    "=================== $($j.Mode) $Test $Floor edge=$Edge exit $($j.P.ExitCode)"
    Get-Content "$($j.Dir)\out.txt" | Select-Object -First $Lines
    '--- log'; Get-Content "$($j.Dir)\InfernalPhysX.log" -ErrorAction SilentlyContinue | Select-Object -First 50
}
