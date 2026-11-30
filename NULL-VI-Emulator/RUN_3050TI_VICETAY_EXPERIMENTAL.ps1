[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [string]$GameExe,
    [string]$ViceTayRoot,
    [string]$ViceTayExe,
    [switch]$Build,
    [switch]$FetchFsr,
    [switch]$DryRun
)

$ErrorActionPreference = "Stop"

function Resolve-FilePath {
    param([string]$Path, [string]$Description)
    if ([string]::IsNullOrWhiteSpace($Path) -or -not (Test-Path -LiteralPath $Path -PathType Leaf)) {
        throw "$Description not found: $Path"
    }
    return (Resolve-Path -LiteralPath $Path).Path
}

try {
    Write-Host ""
    Write-Host "NULL VI - Vice-Tay RTX 3050 Ti test launcher" -ForegroundColor Cyan
    Write-Warning "Experimental profile. It does not guarantee 30 rendered FPS or 60 presented FPS."

    $GameExe = Resolve-FilePath -Path $GameExe -Description "Game executable"
    $gameDir = Split-Path -Parent $GameExe

    if ($Build) {
        if ([string]::IsNullOrWhiteSpace($ViceTayRoot)) {
            $ViceTayRoot = Read-Host "Path to the cloned Vice-Tay source folder"
        }
        if (-not (Test-Path -LiteralPath (Join-Path $ViceTayRoot "Cargo.toml") -PathType Leaf)) {
            throw "Cargo.toml was not found in ViceTayRoot: $ViceTayRoot"
        }
        if (-not (Get-Command cargo -ErrorAction SilentlyContinue)) {
            throw "cargo was not found. Install Rust using the official Vice-Tay instructions, reopen PowerShell, then retry."
        }

        Write-Host "Building the current local Vice-Tay checkout..." -ForegroundColor Cyan
        Push-Location $ViceTayRoot
        try {
            & cargo build --locked --release -p vice-tay
            if ($LASTEXITCODE -ne 0) {
                throw "Vice-Tay build failed with exit code $LASTEXITCODE."
            }
        }
        finally {
            Pop-Location
        }
        $ViceTayExe = Join-Path $ViceTayRoot "target\release\vice-tay.exe"
    }
    elseif ([string]::IsNullOrWhiteSpace($ViceTayExe) -and -not [string]::IsNullOrWhiteSpace($ViceTayRoot)) {
        $ViceTayExe = Join-Path $ViceTayRoot "target\release\vice-tay.exe"
    }
    elseif ([string]::IsNullOrWhiteSpace($ViceTayExe)) {
        $ViceTayExe = Read-Host "Full path to the compiled target\release\vice-tay.exe"
    }

    $ViceTayExe = Resolve-FilePath -Path $ViceTayExe -Description "Vice-Tay executable"

    $computer = Get-CimInstance -ClassName Win32_ComputerSystem
    $ramGiB = [math]::Round(($computer.TotalPhysicalMemory / 1GB), 1)
    Write-Host ("Installed RAM: {0} GiB" -f $ramGiB)
    if ($ramGiB -lt 32) {
        Write-Warning "Upstream documents 32 GiB or more as its tested memory baseline. Paging and out-of-memory failures are possible."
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
            if ($vramMiB -lt 8192) {
                Write-Warning "This GPU has less than 8 GiB dedicated VRAM. Upstream has no validated 4 GiB preset."
            }
        }
    }

    Write-Host ""
    Write-Host "Launch profile (current upstream CLI):" -ForegroundColor Cyan
    Write-Host "  Series S: 1280x720 internal render"
    Write-Host "  Output: 2560x1440"
    Write-Host "  DLSS Super Resolution: Performance"
    Write-Host "  Frame generation: 2x, automatic backend"
    Write-Host "  Runtime ray-tracing builder: disabled"
    Write-Host "  Additional runtime FPS cap: none"
    Write-Warning "Frame generation increases presented frames, not true rendered FPS or input sampling."

    if ($FetchFsr) {
        if ($DryRun) {
            Write-Host "DRY RUN: would run the upstream get-fsr command before launch."
        }
        else {
            Write-Host "Fetching the upstream AMD FSR 3 files..." -ForegroundColor Cyan
            & $ViceTayExe get-fsr
            if ($LASTEXITCODE -ne 0) {
                throw "The get-fsr command failed with exit code $LASTEXITCODE."
            }
        }
    }

    $arguments = @(
        "play", $GameExe,
        "--series-s",
        "--res", "1440",
        "--dlss", "performance",
        "--framegen", "2",
        "--fg-type", "auto",
        "--fps", "1000",
        "--set", "VICE_TAY_BVH_BUILDER=0"
    )

    if ($DryRun) {
        Write-Host ""
        Write-Host "DRY RUN - game was NOT started." -ForegroundColor Green
        Write-Host ('"{0}" {1}' -f $ViceTayExe, (($arguments | ForEach-Object {
            if ($_ -match '\s') { '"' + $_ + '"' } else { $_ }
        }) -join " "))
        return
    }

    $answer = Read-Host "Start Vice-Tay with this profile? Type YES"
    if ($answer -cne "YES") {
        Write-Host "Cancelled. No process was started." -ForegroundColor Yellow
        return
    }

    Push-Location $gameDir
    try {
        & $ViceTayExe @arguments
        $exitCode = $LASTEXITCODE
    }
    finally {
        Pop-Location
    }

    Write-Host ""
    Write-Host ("Vice-Tay exited with code {0}." -f $exitCode)
    Write-Host "Use F3 for the stats panel. Compare RENDER FPS with generated/presented FPS."
    Write-Host "Logs: $env:LOCALAPPDATA\vice-tay\logs"
}
catch {
    Write-Host ("ERROR: {0}" -f $_) -ForegroundColor Red
}
