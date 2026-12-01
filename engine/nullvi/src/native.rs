// SPDX-License-Identifier: GPL-3.0-or-later
use std::path::{Path, PathBuf};
use std::process::Command;

use anyhow::{Context, Result, bail};
use tracing::info;

fn native_root() -> PathBuf {
    crate::runtime::repository_root().join("engine").join("native")
}

fn build_root() -> PathBuf {
    native_root().join("build")
}

pub fn binary_path() -> PathBuf {
    let release = build_root().join("Release").join("nullvi-host.exe");
    if release.is_file() { release } else { build_root().join("nullvi-host.exe") }
}

fn pe_inspector_path() -> PathBuf {
    let release = build_root().join("Release").join("nullvi-pe-inspect.exe");
    if release.is_file() { release } else { build_root().join("nullvi-pe-inspect.exe") }
}

fn run_checked(mut command: Command, description: &str) -> Result<()> {
    let status = command.status()
        .with_context(|| format!("starting {description}; install CMake and Visual Studio 2022 C++ Build Tools"))?;
    if !status.success() { bail!("{description} failed with {status}"); }
    Ok(())
}

pub fn build() -> Result<PathBuf> {
    let source = native_root();
    anyhow::ensure!(source.join("CMakeLists.txt").is_file(),
        "NULL-VI native engine sources are missing at {}", source.display());
    std::fs::create_dir_all(build_root())
        .with_context(|| format!("creating {}", build_root().display()))?;

    info!("Configuring NULL-VI native Direct3D 12 host with CMake.");
    let mut configure = Command::new("cmake");
    configure.arg("-S").arg(&source).arg("-B").arg(build_root()).arg("-A").arg("x64");
    run_checked(configure, "CMake configure")?;

    info!("Building NULL-VI native D3D12 host and PE inspector (MSVC Release).");
    let mut build = Command::new("cmake");
    build.arg("--build").arg(build_root()).arg("--config").arg("Release").arg("--parallel");
    run_checked(build, "NULL-VI native C++ build")?;

    let exe = binary_path();
    anyhow::ensure!(exe.is_file(), "CMake succeeded but native host was not found at {}", exe.display());
    anyhow::ensure!(pe_inspector_path().is_file(),
        "CMake succeeded but PE inspector was not found at {}", pe_inspector_path().display());
    info!("Built native host: {}", exe.display());
    Ok(exe)
}

fn ensure_binary() -> Result<PathBuf> {
    if binary_path().is_file() { Ok(binary_path()) } else { build() }
}

/// Compiles NULL-VI-owned or user-supplied HLSL to DXIL via Microsoft DXC.
/// This does not translate proprietary Xbox shader containers.
pub fn compile_hlsl(source: &Path, profile: &str, entry: &str) -> Result<()> {
    anyhow::ensure!(source.is_file(), "HLSL source file does not exist: {}", source.display());
    let exe = ensure_binary()?;
    info!("Compiling HLSL source {} as {profile} (entry {entry}).", source.display());
    let mut command = Command::new(&exe);
    command.arg("--compile").arg(source).arg(profile).arg(entry);
    run_checked(command, "NULL-VI DXC shader compile")
}

/// Reads the supplied executable's PE headers and import metadata without loading it.
pub fn inspect_pe(game: &Path, json: bool) -> Result<()> {
    anyhow::ensure!(game.is_file(), "game executable does not exist: {}", game.display());
    if !pe_inspector_path().is_file() { build()?; }
    let exe = pe_inspector_path();
    let mut command = Command::new(&exe);
    if json { command.arg("--json"); }
    command.arg(game);
    info!("Inspecting PE headers and import metadata for {}.", game.display());
    run_checked(command, "NULL-VI read-only PE image inspection")
}

/// Compiles diagnostic shaders and asks the driver to create a D3D12 graphics PSO.
pub fn pipeline_smoke(source: &Path) -> Result<()> {
    anyhow::ensure!(source.is_file(), "HLSL source file does not exist: {}", source.display());
    let exe = ensure_binary()?;
    info!("Creating a diagnostic D3D12 graphics PSO from {}.", source.display());
    let mut command = Command::new(&exe);
    command.arg("--pipeline-smoke").arg(source);
    run_checked(command, "NULL-VI D3D12 pipeline smoke test")
}

/// Submits a D3D12 draw, waits on a fence and validates CPU readback.
pub fn render_smoke(source: &Path) -> Result<()> {
    anyhow::ensure!(source.is_file(), "HLSL source file does not exist: {}", source.display());
    let exe = ensure_binary()?;
    info!("Running diagnostic off-screen D3D12 render and readback.");
    let mut command = Command::new(&exe);
    command.arg("--render-smoke").arg(source);
    run_checked(command, "NULL-VI D3D12 render/readback test")
}

pub fn preflight() -> Result<()> {
    let exe = ensure_binary()?;
    info!("Running native DXGI/D3D12 adapter and VRAM preflight.");
    let status = Command::new(&exe).status()
        .with_context(|| format!("starting native host {}", exe.display()))?;
    if !status.success() {
        bail!("NULL-VI native D3D12 preflight failed with {status}; game launch stopped before starting the Xbox runtime.");
    }
    Ok(())
}
