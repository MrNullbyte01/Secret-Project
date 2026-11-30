[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [string]$GameExe,
    [string]$ViceTayRoot,
    [string]$ViceTayExe,
    [switch]$Build,
    [switch]$EnableFrameGeneration,
    [switch]$PreloadShaders,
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

function Set-LowMemoryMenuProfile {
    $vtHome = if (-not [string]::IsNullOrWhiteSpace($env:VICE_TAY_HOME)) {
        $env:VICE_TAY_HOME
    } else {
        Join-Path $env:LOCALAPPDATA "vice-tay"
    }

    $settingsPath = Join-Path $vtHome "vice-tay-settings.txt"
    New-Item -ItemType Directory -Path $vtHome -Force | Out-Null

    $managedKeys = @(
        "VICE_TAY_MENU_CONSOLE",
        "VICE_TAY_MENU_RES",
        "VICE_TAY_MENU_DLSS",
        "VICE_TAY_MENU_FRAMEGEN",
        "VICE_TAY_MENU_FG_TYPE",
        "VICE_TAY_MENU_FPS"
    )

    $existing = @()
    if (Test-Path -LiteralPath $settingsPath -PathType Leaf) {
        $stamp = Get-Date -Format "yyyyMMdd-HHmmss"
        $backupPath = "$settingsPath.backup-$stamp"
        Copy-Item -LiteralPath $settingsPath -Destination $backupPath
        $existing = @(Get-Content -LiteralPath $settingsPath)
        Write-Host "Saved settings backup: $backupPath" -ForegroundColor DarkGray
    }

    $kept = @(
        $existing | Where-Object {
            $key = ($_.ToString() -split "=", 2)[0].Trim()
            $managedKeys -notcontains $key
        }
    )

    $fgValue = if ($EnableFrameGeneration) { "2" } else { "0" }
    $profileLines = @(
        "VICE_TAY_MENU_CONSOLE=series-x",
        "VICE_TAY_MENU_RES=1080to1440",
        "VICE_TAY_MENU_DLSS=performance",
        "VICE_TAY_MENU_FRAMEGEN=$fgValue",
        "VICE_TAY_MENU_FG_TYPE=auto",
        "VICE_TAY_MENU_FPS=1000"
    )

    $utf8NoBom = New-Object System.Text.UTF8Encoding -ArgumentList $false
    [System.IO.File]::WriteAllLines($settingsPath, [string[]]($kept + $profileLines), $utf8NoBom)
    Write-Host "Applied conservative Series X / 1080p / DLSS Performance profile." -ForegroundColor Green
}

try {
    Write-Host ""
    Write-Host "NULL VI - RTX 3050 Ti low-memory Vice-Tay profile" -ForegroundColor Cyan
    Write-Warning "This is a performance experiment, not a 30 FPS guarantee."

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
            throw "cargo was not found. Install Rust and Visual Studio C++ Build Tools, reopen PowerShell, then retry."
        }

        Write-Host "Building current local Vice-Tay source..." -ForegroundColor Cyan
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
        $ViceTayExe = Read-Host "Full path to target\release\vice-tay.exe"
    }

    $ViceTayExe = Resolve-FilePath -Path $ViceTayExe -Description "Vice-Tay executable"

    $computer = Get-CimInstance -ClassName Win32_ComputerSystem
    $ramGiB = [math]::Round(($computer.TotalPhysicalMemory / 1GB), 1)
    $ramTier = [math]::Floor($computer.TotalPhysicalMemory / 1GB)
    Write-Host ("Installed RAM: {0} GiB; conservative memory tier: {1} GiB" -f $ramGiB, $ramTier)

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
                Write-Warning "This GPU is below AnyXboxX's smallest documented 8 GiB preset."
            }
        }
    }

    Write-Host ""
    Write-Host "Selected test profile:" -ForegroundColor Cyan
    Write-Host "  Series X compatibility path (Series S mode is currently refused upstream)"
    Write-Host "  1080to1440 scene (the lowest supported non-Series-S CLI mode)"
    Write-Host "  DLSS Performance"
    Write-Host "  Force the actual 8-core / 4-GiB / 23-GiB machine profile"
    Write-Host "  Upstream low-memory buffer and in-place RAM settings"
    Write-Host ("  Conservative RAM tier override: {0} GiB" -f $ramTier)
    Write-Host "  Ray-tracing BVH builder: off"
    if ($EnableFrameGeneration) {
        Write-Host "  Frame generation: AMD FSR 3 auto, 2x (extra memory use)"
    } else {
        Write-Host "  Frame generation: off for the baseline rendered-FPS test"
    }

    $fgValue = if ($EnableFrameGeneration) { "2" } else { "0" }
    $arguments = @(
        "play", $GameExe,
        "--res", "1080to1440",
        "--dlss", "performance",
        "--framegen", $fgValue,
        "--fg-type", "auto",
        "--fps", "1000",
        "--set", "VICE_TAY_BVH_BUILDER=0",
        "--set", "VICE_TAY_MACHINE_RAM_GB=$ramTier",
        "--set", "VICE_TAY_MACHINE_CARD_GB=4",
        "--set", "VICE_TAY_MACHINE_CORES=8"
    )
    if ($PreloadShaders) {
        $arguments += "--preload"
    }

    if ($DryRun) {
        Write-Host ""
        Write-Host "DRY RUN - game was NOT started and settings were NOT changed." -ForegroundColor Green
        Write-Host ('"{0}" {1}' -f $ViceTayExe, (($arguments | ForEach-Object {
            if ($_ -match '\s') { '"' + $_ + '"' } else { $_ }
        }) -join " "))
        if ($EnableFrameGeneration) {
            Write-Host "A real launch with -EnableFrameGeneration fetches official Streamline/DLSS and AMD FSR files."
        }
        return
    }

    $answer = Read-Host "Back up saved F1 choices, apply this profile and start the game? Type YES"
    if ($answer -cne "YES") {
        Write-Host "Cancelled. No settings were changed and no process was started." -ForegroundColor Yellow
        return
    }

    if ($EnableFrameGeneration) {
        Write-Host "Fetching official NVIDIA Streamline/DLSS files..." -ForegroundColor Cyan
        & $ViceTayExe get-dlss
        if ($LASTEXITCODE -ne 0) {
            throw "get-dlss failed with exit code $LASTEXITCODE."
        }
        Write-Host "Fetching official AMD FSR 3 files..." -ForegroundColor Cyan
        & $ViceTayExe get-fsr
        if ($LASTEXITCODE -ne 0) {
            throw "get-fsr failed with exit code $LASTEXITCODE."
        }
    }

    Set-LowMemoryMenuProfile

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
    Write-Host "Use F3 for the stats panel. Record RENDER FPS, presented FPS, RAM and VRAM separately."
    $logHome = if (-not [string]::IsNullOrWhiteSpace($env:VICE_TAY_HOME)) { $env:VICE_TAY_HOME } else { Join-Path $env:LOCALAPPDATA "vice-tay" }
    Write-Host ("Logs: {0}" -f (Join-Path $logHome "logs"))
}
catch {
    Write-Host ("ERROR: {0}" -f $_) -ForegroundColor Red
    $global:LASTEXITCODE = 1
}
