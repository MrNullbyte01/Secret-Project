[CmdletBinding()]
param(
    [switch]$Build,
    [switch]$DebugLayer,
    [switch]$GpuValidation,
    [string]$Executable
)

$ErrorActionPreference = "Stop"
$repoRoot = Split-Path -Parent $PSScriptRoot
$nativeSource = Join-Path $repoRoot "engine/native"
$buildDir = Join-Path $nativeSource "build"

if ([string]::IsNullOrWhiteSpace($Executable)) {
    $Executable = Join-Path $buildDir "Release/nullvi-host.exe"
}

function Invoke-CheckedCommand {
    param(
        [Parameter(Mandatory = $true)][string]$Name,
        [Parameter(Mandatory = $true)][string]$FilePath,
        [Parameter(Mandatory = $true)][string[]]$Arguments
    )

    Write-Host ""
    Write-Host "==> $Name" -ForegroundColor Cyan
    & $FilePath @Arguments
    $exitCode = $LASTEXITCODE
    if ($exitCode -ne 0) {
        throw "$Name failed with exit code $exitCode."
    }
}

if ($Build) {
    $cmake = Get-Command cmake -ErrorAction Stop
    $ctest = Get-Command ctest -ErrorAction Stop

    Invoke-CheckedCommand "Configure native D3D12 host" $cmake.Source @(
        "-S", $nativeSource,
        "-B", $buildDir,
        "-A", "x64"
    )
    Invoke-CheckedCommand "Build native D3D12 host" $cmake.Source @(
        "--build", $buildDir,
        "--config", "Release",
        "--parallel"
    )
    Invoke-CheckedCommand "Run native CTest suite" $ctest.Source @(
        "--test-dir", $buildDir,
        "-C", "Release",
        "--output-on-failure"
    )
}

if (-not (Test-Path -LiteralPath $Executable -PathType Leaf)) {
    throw "Native host executable not found: $Executable. Build first or pass -Executable."
}

$oldDebugLayer = [Environment]::GetEnvironmentVariable(
    "NULLVI_D3D12_DEBUG", "Process")
$oldGpuValidation = [Environment]::GetEnvironmentVariable(
    "NULLVI_GPU_VALIDATION", "Process")

try {
    if ($GpuValidation) {
        [Environment]::SetEnvironmentVariable(
            "NULLVI_GPU_VALIDATION", "1", "Process")
    }
    elseif ($DebugLayer) {
        [Environment]::SetEnvironmentVariable(
            "NULLVI_D3D12_DEBUG", "1", "Process")
    }

    $smokes = @(
        @{ Name = "Committed resource budgets, telemetry and RAII"; Argument = "--resource-smoke" },
        @{ Name = "Placed buffer/texture heap ranges and coalescing"; Argument = "--heap-smoke" },
        @{ Name = "Queue type, fence timeline and context drain"; Argument = "--queue-smoke" },
        @{ Name = "Multi-queue residency fence tracking"; Argument = "--residency-smoke" },
        @{ Name = "Queue-fenced placed allocation retirement"; Argument = "--deferred-release-smoke" },
        @{ Name = "Queue-fenced guest GPU-VA unmap and retirement"; Argument = "--va-deferred-release-smoke" },
        @{ Name = "Upload ring copy and fence retirement"; Argument = "--upload-ring-smoke" },
        @{ Name = "NVC1 upload ring batch copy and in-flight retention"; Argument = "--nvc1-upload-ring-smoke" }
    )

    $passed = 0
    foreach ($smoke in $smokes) {
        Invoke-CheckedCommand $smoke.Name $Executable @($smoke.Argument)
        $passed++
    }

    Write-Host ""
    Write-Host "All $passed native D3D12 smoke tests passed." -ForegroundColor Green
}
finally {
    [Environment]::SetEnvironmentVariable(
        "NULLVI_D3D12_DEBUG", $oldDebugLayer, "Process")
    [Environment]::SetEnvironmentVariable(
        "NULLVI_GPU_VALIDATION", $oldGpuValidation, "Process")
}
