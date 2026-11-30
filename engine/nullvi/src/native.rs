// SPDX-License-Identifier: GPL-3.0-or-later
use std::path::PathBuf;
use std::process::Command;

use anyhow::{Context, Result, bail};
use tracing::info;

fn native_root() -> PathBuf {
    crate::runtime::repository_root()
        .join("engine")
        .join("native")
}

fn build_root() -> PathBuf {
    native_root().join("build")
}

pub fn binary_path() -> PathBuf {
    let release = build_root().join("Release").join("nullvi-host.exe");
    if release.is_file() {
        release
    } else {
        build_root().join("nullvi-host.exe")
    }
}

fn run_checked(mut command: Command, description: &str) -> Result<()> {
    let status = command
        .status()
        .with_context(|| format!("starting {description}; install CMake and Visual Studio 2022 C++ Build Tools"))?;
    if !status.success() {
        bail!("{description} failed with {status}");
    }
    Ok(())
}

pub fn build() -> Result<PathBuf> {
    let source = native_root();
    anyhow::ensure!(
        source.join("CMakeLists.txt").is_file(),
        "NULL-VI native engine sources are missing at {}",
        source.display()
    );
    std::fs::create_dir_all(build_root())
        .with_context(|| format!("creating {}", build_root().display()))?;

    info!("Configuring NULL-VI native Direct3D 12 host with CMake.");
    let mut configure = Command::new("cmake");
    configure
        .arg("-S")
        .arg(&source)
        .arg("-B")
        .arg(build_root())
        .arg("-A")
        .arg("x64");
    run_checked(configure, "CMake configure")?;

    info!("Building NULL-VI native D3D12 host (MSVC Release).");
    let mut build = Command::new("cmake");
    build
        .arg("--build")
        .arg(build_root())
        .arg("--config")
        .arg("Release")
        .arg("--parallel");
    run_checked(build, "NULL-VI native C++ build")?;

    let exe = binary_path();
    anyhow::ensure!(
        exe.is_file(),
        "CMake succeeded but native host executable was not found at {}",
        exe.display()
    );
    info!("Built native host: {}", exe.display());
    Ok(exe)
}

pub fn preflight() -> Result<()> {
    let exe = if binary_path().is_file() {
        binary_path()
    } else {
        build()?
    };
    info!("Running native DXGI/D3D12 adapter and VRAM preflight.");
    let status = Command::new(&exe)
        .status()
        .with_context(|| format!("starting native host {}", exe.display()))?;
    if !status.success() {
        bail!("NULL-VI native D3D12 preflight failed with {status}; game launch stopped before starting the Xbox runtime.");
    }
    Ok(())
}
