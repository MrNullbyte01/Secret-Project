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
    Write-Host "NULL VI — RTX 3050 Ti experimental Vice-Tay profile" -ForegroundColor Cyan
    Write-Host "This is a low-settings experiment, not a 60 FPS guarantee." -ForegroundColor Yellow

    $GameExe = Resolve-RequiredFile -Value $GameExe -Prompt "Full path to your own game_scarlett_master.exe"
    $gameDir = Split-Path -Parent $GameExe

    if ([string]::IsNullOrWhiteSpace($ViceTayExe)) {
        $nearby = Join-Path $gameDir "vice-tay.exe"
        if (Test-Path -LiteralPath $nearby -PathType Leaf) {
            $ViceTayExe = $nearby
        } else {
            $ViceTayExe = Read-Host "Full path to the compiled Vice-Tay vice-tay.exe"
        }
    }
    $ViceTayExe = Resolve-RequiredFile -Value $ViceTayExe -Prompt "Full path to the compiled Vice-Tay vice-tay.exe"

    $ramBytes = (Get-CimInstance Win32_ComputerSystem).TotalPhysicalMemory
    $ramGiB = [math]::Round($ramBytes / 1GB, 1)
    Write-Host ("Installed RAM: {0} GiB" -f $ramGiB)
    if ($ramGiB -lt 32) {
        Write-Warning "The upstream project recommends 32 GiB RAM. This machine reports less; paging and out-of-memory failures are possible."
    }

    $nvidiaSmi = Get-Command "nvidia-smi.exe" -ErrorAction SilentlyContinue
    if (-not $nvidiaSmi) {
        $nvidiaSmi = Get-Command "nvidia-smi" -ErrorAction SilentlyContinue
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
            Write-Host ('GPU: ' + $gpuName + ' (' + $vramMiB + ' MiB VRAM)')
            if ($vramMiB -gt 0 -and $vramMiB -lt 8192) {
                Write-Warning 'This GPU is below the smallest 8 GiB low-memory preset documented by AnyXboxX. No official 4 GiB preset is published.'
            }
        } else {
            Write-Warning "nvidia-smi could not read GPU telemetry."
        }
    } else {
        Write-Warning "nvidia-smi was not found. Check the NVIDIA driver before testing."
    }

    Write-Host ""
    Write-Host "Selected experimental settings:" -ForegroundColor Cyan
    Write-Host "  Series S profile (720p internal render)"
    Write-Host "  1440p output"
    Write-Host "  DLSS Super Resolution: Performance"
    Write-Host "  Frame generation: 2x, automatic backend (FSR 3 is expected on RTX 30)"
    Write-Host "  Ray tracing / BVH builder: disabled"
    Write-Host ""
    Write-Host "Important: generated frames do not improve input sampling or true rendered FPS." -ForegroundColor Yellow

    $arguments = @(
        "play",
        $GameExe,
        "--series-s",
        "--res", "1440",
        "--dlss", "performance",
        "--framegen", "2",
        "--fg-type", "auto",
        "--set", "VICE_TAY_BVH_BUILDER=0"
    )

    if ($DryRun) {
        Write-Host "DRY RUN — command was not started:" -ForegroundColor Green
        Write-Host ('"{0}" {1}' -f $ViceTayExe, (($arguments | ForEach-Object {
            if ($_ -match '\s') { '"' + $_ + '"' } else { $_ }
        }) -join " "))
        return
    }

    $answer = Read-Host "Start this experimental profile now? Type YES"
    if ($answer -cne "YES") {
        Write-Host "Cancelled. Nothing was changed." -ForegroundColor Yellow
        return
    }

    Push-Location $gameDir
    try {
        & $ViceTayExe @arguments
        $code = $LASTEXITCODE
    } finally {
        Pop-Location
    }

    Write-Host ""
    Write-Host ("Vice-Tay exited with code {0}." -f $code)
    Write-Host "For a meaningful comparison, record rendered FPS and presented FPS separately."
}
catch {
    Write-Host ("ERROR: {0}" -f $_) -ForegroundColor Red
}
