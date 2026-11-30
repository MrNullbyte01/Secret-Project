[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [string]$GameExe,
    [string]$AnyXboxXRoot,
    [switch]$WarmPipelines
)

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

function Invoke-GitChecked {
    param([string[]]$GitArgs, [string]$Failure)
    & git @GitArgs
    if ($LASTEXITCODE -ne 0) {
        throw "$Failure (git exit code $LASTEXITCODE)."
    }
}

try {
    $GameExe = (Resolve-Path -LiteralPath $GameExe).Path
    if ([IO.Path]::GetFileName($GameExe) -ne "game_scarlett_master.exe") {
        throw "GameExe must point to game_scarlett_master.exe."
    }
    $gameDir = Split-Path -Parent $GameExe

    if ([string]::IsNullOrWhiteSpace($AnyXboxXRoot)) {
        $AnyXboxXRoot = Join-Path (Split-Path -Parent $PSScriptRoot) "AnyXboxX-3050Ti"
    }
    $AnyXboxXRoot = [IO.Path]::GetFullPath($AnyXboxXRoot)
    $tilesPath = Join-Path $AnyXboxXRoot "third_party\victory\crates\victory-gpu\src\tiles.rs"
    $patchScript = Join-Path $PSScriptRoot "scripts\apply_4gb_engine_patch.py"

    if (-not (Get-Command git -ErrorAction SilentlyContinue)) {
        throw "Git was not found. Install Git for Windows and reopen PowerShell."
    }
    if (-not (Get-Command cargo -ErrorAction SilentlyContinue)) {
        throw "Rust/Cargo was not found. Install Rust and reopen PowerShell."
    }
    if (-not (Get-Command python -ErrorAction SilentlyContinue)) {
        throw "Python 3 was not found. Install Python and ensure 'python' is on PATH."
    }
    if (-not (Test-Path -LiteralPath $patchScript -PathType Leaf)) {
        throw "Engine patcher script not found: $patchScript"
    }

    if (-not (Test-Path -LiteralPath (Join-Path $AnyXboxXRoot ".git"))) {
        if (Test-Path -LiteralPath $AnyXboxXRoot) {
            throw "The AnyXboxX path exists but is not a Git clone: $AnyXboxXRoot"
        }
        New-Item -ItemType Directory -Path (Split-Path -Parent $AnyXboxXRoot) -Force | Out-Null
        Write-Host "Cloning AnyXboxX..." -ForegroundColor Cyan
        Invoke-GitChecked -GitArgs @("clone", "--depth", "1", "--recurse-submodules", "--shallow-submodules", "https://github.com/LooperSalty/AnyXboxX.git", $AnyXboxXRoot) -Failure "AnyXboxX clone failed"
    }
    else {
        $origin = & git -C $AnyXboxXRoot remote get-url origin
        if ($LASTEXITCODE -ne 0 -or $origin -notmatch "LooperSalty/AnyXboxX") {
            throw "The selected folder is not the expected LooperSalty/AnyXboxX clone."
        }

        $alreadyPatched = Test-Path -LiteralPath $tilesPath -PathType Leaf
        if ($alreadyPatched) {
            $alreadyPatched = Select-String -LiteralPath $tilesPath -SimpleMatch "NULL VI 4GB AUTO CAP" -Quiet
        }
        if (-not $alreadyPatched) {
            $dirty = @(& git -C $AnyXboxXRoot status --porcelain)
            if ($LASTEXITCODE -ne 0) {
                throw "Could not inspect the AnyXboxX working tree."
            }
            if ($dirty.Count -gt 0) {
                throw "AnyXboxX has local changes. They were left untouched; commit or stash them before updating."
            }
            Write-Host "Updating clean AnyXboxX checkout..." -ForegroundColor Cyan
            Invoke-GitChecked -GitArgs @("-C", $AnyXboxXRoot, "pull", "--ff-only", "origin", "main") -Failure "AnyXboxX update failed"
            Invoke-GitChecked -GitArgs @("-C", $AnyXboxXRoot, "submodule", "sync", "--recursive") -Failure "AnyXboxX submodule sync failed"
            Invoke-GitChecked -GitArgs @("-C", $AnyXboxXRoot, "submodule", "update", "--init", "--recursive", "--depth", "1") -Failure "AnyXboxX submodule checkout failed"
        }
    }

    # Repair an older shallow clone that was created before recursive submodule checkout.
    $xmaManifest = Join-Path $AnyXboxXRoot "third_party\tombox\crates\compat\xma\Cargo.toml"
    if (-not (Test-Path -LiteralPath $xmaManifest -PathType Leaf)) {
        Write-Host "Restoring AnyXboxX TomBox submodule..." -ForegroundColor Cyan
        Invoke-GitChecked -GitArgs @("-C", $AnyXboxXRoot, "submodule", "sync", "--recursive") -Failure "AnyXboxX submodule sync failed"
        Invoke-GitChecked -GitArgs @("-C", $AnyXboxXRoot, "submodule", "update", "--init", "--recursive", "--depth", "1") -Failure "AnyXboxX submodule checkout failed"
    }

    if (-not (Test-Path -LiteralPath $tilesPath -PathType Leaf)) {
        throw "VIctory GPU source was not found: $tilesPath"
    }
    $alreadyPatched = Select-String -LiteralPath $tilesPath -SimpleMatch "NULL VI 4GB AUTO CAP" -Quiet
    if (-not $alreadyPatched) {
        Write-Host "Applying the 4 GB texture-memory engine patch..." -ForegroundColor Cyan
        & python $patchScript --repo-root $AnyXboxXRoot
        if ($LASTEXITCODE -ne 0) {
            throw "The source-anchored VIctory patcher failed with exit code $LASTEXITCODE."
        }
    }
    else {
        Write-Host "The 4 GB engine patch is already present." -ForegroundColor DarkGray
    }

    Write-Host "Building AnyXboxX CLI..." -ForegroundColor Cyan
    Push-Location $AnyXboxXRoot
    try {
        & cargo build --locked --release -p anyxboxx
        if ($LASTEXITCODE -ne 0) {
            throw "AnyXboxX CLI build failed (cargo exit code $LASTEXITCODE)."
        }
    }
    finally {
        Pop-Location
    }

    $anyXboxXExe = Join-Path $AnyXboxXRoot "target\release\anyxboxx.exe"
    if (-not (Test-Path -LiteralPath $anyXboxXExe -PathType Leaf)) {
        throw "Built AnyXboxX executable not found: $anyXboxXExe"
    }

    $arguments = @(
        "run",
        "--game-dir", $gameDir,
        "--repo", $AnyXboxXRoot,
        "--profile", "windows-nvidia",
        "--console", "series-x",
        "--auto-a",
        "--frametime-dump",
        "--override", "VICTORY_ASYNC_SUBMIT=1",
        "--override", "VICTORY_OUTPUT=1920x1080",
        "--override", "VICTORY_CARD_WINDOWS_MB=256",
        "--override", "VICTORY_CARD_BUFFERS_MB=256",
        "--override", "VICTORY_CARD_BUFFERS_MIN_KB=",
        "--override", "VICTORY_TEXTURE_MAX_SIZE=",
        "--override", "VICTORY_TEXTURE_ROOM_PERCENT=80",
        "--override", "VICTORY_RELAY_WIDE_MERGE=1"
    )
    if ($WarmPipelines) {
        $arguments += "--warm"
    }

    Write-Host ""
    Write-Host "NULL VI / AnyXboxX — RTX 3050 Ti 4 GB engine experiment" -ForegroundColor Cyan
    Write-Host "  Resolution target: 1920x1080 output / 1280x720 internal render"
    Write-Host "  Texture cap: automatic adapter detection (512 texels at 4 GiB VRAM)"
    Write-Host "  Card windows/buffers: 256 MiB each"
    Write-Host "  Card buffer 64 KiB floor: removed"
    Write-Host "  Texture room: 80 percent"
    Write-Host "  Frame generation: not enabled; F10/FPS telemetry is real rendered output"
    Write-Host "Starting the game. The first world load may compile shaders and build the VIctory runtime." -ForegroundColor Yellow

    & $anyXboxXExe @arguments
    $exitCode = $LASTEXITCODE

    Write-Host ""
    Write-Host "AnyXboxX exited with code $exitCode."
    Write-Host "Use F10 for the overlay. Compare rendered FPS, not interpolated/presented FPS."
    Write-Host "The frame-time CSV is written in the AnyXboxX cache folder."
    exit $exitCode
}
catch {
    Write-Host ("ERROR: {0}" -f $_) -ForegroundColor Red
    exit 1
}
