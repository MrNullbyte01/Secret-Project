[CmdletBinding()]
param(
    [string]$GameExe,
    [string]$ViceTayExe,
    [switch]$DryRun
)

$ErrorActionPreference = "Stop"

function Resolve-RequiredFile {
    param([string]$Value, [string]$Prompt)
    if ([string]::IsNullOrWhiteSpace($Value)) {
        $Value = Read-Host $Prompt
    }
    if ([string]::IsNullOrWhiteSpace($Value) -or -not (Test-Path -LiteralPath $Value -PathType Leaf)) {
        throw "File not found: $Value"
    }
    return (Resolve-Path -LiteralPath $Value).Path
}

try {
    Write-Host ""
    Write-Host "NULL VI - RTX 3050 Ti experimental Vice-Tay profile" -ForegroundColor Cyan
    Write-Host "This is an experiment, not a 60 FPS guarantee." -ForegroundColor Yellow

    $GameExe = Resolve-RequiredFile -Value $GameExe -Prompt "Full path to game_scarlett_master.exe"
    $gameDir = Split-Path -Parent $GameExe
    $ViceTayExe = Resolve-RequiredFile -Value $ViceTayExe -Prompt "Full path to the compiled vice-tay.exe"

    $computer = Get-CimInstance -ClassName Win32_ComputerSystem
    $ramGiB = [math]::Round(($computer.TotalPhysicalMemory / 1GB), 1)
    Write-Host ("Installed RAM: {0} GiB" -f $ramGiB)
    if ($ramGiB -lt 32) {
        Write-Warning "Vice-Tay documents 32 GiB or more as its tested system baseline. Memory pressure is possible."
    }

    $nvidiaSmi = Get-Command -Name "nvidia-smi.exe" -ErrorAction SilentlyContinue
    if (-not $nvidiaSmi) {
        $nvidiaSmi = Get-Command -Name "nvidia-smi" -ErrorAction SilentlyContinue
    }

    if ($nvidiaSmi) {
        $gpuLine = & $nvidiaSmi.Source --query-gpu=name,memory.total --format=csv,noheader,nounits 2>$null | Select-Object -First 1
        if ($gpuLine) {
            $parts = $gpuLine -split ","
            $gpuName = $parts[0].Trim()
            $vramMiB = 0
            if ($parts.Count -gt 1) {
                [void][int]::TryParse($parts[1].Trim(), [ref]$vramMiB)
            }
            Write-Host ("GPU: {0} ({1} MiB dedicated VRAM)" -f $gpuName, $vramMiB)
            if ($vramMiB -gt 0 -and $vramMiB -lt 4096) {
                Write-Warning "Dedicated VRAM is below 4 GiB."
            }
        } else {
            Write-Warning "nvidia-smi did not return GPU information."
        }
    } else {
        Write-Warning "nvidia-smi was not found; GPU telemetry was skipped."
    }

    Write-Host ""
    Write-Host "Experimental settings:" -ForegroundColor Cyan
    Write-Host "  Series S profile"
    Write-Host "  1440p output"
    Write-Host "  DLSS Super Resolution: Performance"
    Write-Host "  Frame generation: 2x, automatic backend"
    Write-Host "  BVH builder: disabled"
    Write-Host ""
    Write-Warning "Frame generation does not increase true rendered FPS or input sampling."

    $arguments = @(
        "play",
        ('"' + $GameExe + '"'),
        "--series-s",
        "--res", "1440",
        "--dlss", "performance",
        "--framegen", "2",
        "--fg-type", "auto",
        "--set", "VICE_TAY_BVH_BUILDER=0"
    )

    if ($DryRun) {
        Write-Host "DRY RUN - Vice-Tay was NOT started." -ForegroundColor Green
        Write-Host ('"{0}" {1}' -f $ViceTayExe, ($arguments -join " "))
        return
    }

    $answer = Read-Host "Start this experimental profile? Type YES"
    if ($answer -cne "YES") {
        Write-Host "Cancelled. No process was started." -ForegroundColor Yellow
        return
    }

    $process = Start-Process -FilePath $ViceTayExe -ArgumentList $arguments -WorkingDirectory $gameDir -Wait -PassThru
    Write-Host ""
    Write-Host ("Vice-Tay exited with code {0}." -f $process.ExitCode)
    Write-Host "Measure rendered FPS and displayed FPS separately."
}
catch {
    Write-Host ("ERROR: {0}" -f $_) -ForegroundColor Red
}
