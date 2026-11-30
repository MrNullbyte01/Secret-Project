// SPDX-License-Identifier: GPL-3.0-or-later
use std::path::{Path, PathBuf};
use std::process::{Command, ExitStatus};

use anyhow::{Context, Result, bail};
use tracing::info;

use crate::profile::Profile;
use crate::system::Snapshot;

const UPSTREAM_COMMIT: &str = "cf15675e544645fe566e57f946ae4771a6378755";

pub fn repository_root() -> PathBuf {
    PathBuf::from(env!("CARGO_MANIFEST_DIR"))
        .ancestors()
        .nth(2)
        .expect("manifest is engine/nullvi")
        .to_path_buf()
}

pub fn upstream_root() -> PathBuf {
    repository_root().join("engine").join("vendor").join("vice-tay")
}

/// Builds our native D3D12 host before building the pinned Xbox compatibility runtime.
pub fn build_upstream() -> Result<()> {
    crate::native::build()?;

    let root = upstream_root();
    if !root.join("Cargo.toml").is_file() {
        bail!("Vice-Tay submodule is missing. Clone with --recurse-submodules or run: git submodule update --init --recursive");
    }
    info!("Building Vice-Tay at pinned commit {UPSTREAM_COMMIT} (release/MSVC).");
    let status = Command::new("cargo")
        .args(["build", "--locked", "--release", "-p", "vice-tay"])
        .current_dir(&root)
        .status()
        .context("starting Cargo; install Rust stable and Visual Studio C++ Build Tools first")?;
    if !status.success() {
        bail!("Vice-Tay build failed with {status}");
    }
    let exe = root.join("target").join("release").join("vice-tay.exe");
    anyhow::ensure!(exe.is_file(), "Cargo returned success but {} was not created", exe.display());
    info!("Built {}", exe.display());
    Ok(())
}

pub fn native_preflight() -> Result<()> {
    crate::native::preflight()
}

pub fn ensure_runtime(named: Option<&Path>) -> Result<PathBuf> {
    if let Some(path) = named {
        let path = path.canonicalize().with_context(|| format!("resolving runtime {}", path.display()))?;
        anyhow::ensure!(path.is_file(), "the requested runtime does not exist: {}", path.display());
        return Ok(path);
    }
    if let Some(path) = std::env::var_os("NULL_VI_RUNTIME").map(PathBuf::from) {
        let path = path.canonicalize().with_context(|| format!("resolving NULL_VI_RUNTIME {}", path.display()))?;
        anyhow::ensure!(path.is_file(), "NULL_VI_RUNTIME points to a missing file: {}", path.display());
        return Ok(path);
    }
    let exe = upstream_root().join("target").join("release").join("vice-tay.exe");
    if !exe.is_file() {
        build_upstream()?;
    }
    anyhow::ensure!(exe.is_file(), "Vice-Tay executable was not produced at {}", exe.display());
    Ok(exe)
}

fn execute(runtime: &Path, args: &[String], working_dir: &Path) -> Result<ExitStatus> {
    let mut command = Command::new(runtime);
    command.args(args).current_dir(working_dir);
    info!("Launching {} {}", runtime.display(), args.join(" "));
    Ok(command.status().with_context(|| format!("starting {}", runtime.display()))?)
}

pub fn shader_compile(runtime: &Path, game: &Path, jobs: usize) -> Result<()> {
    let folder = game_folder(game);
    let args = vec![
        "shaders".into(),
        folder.to_string_lossy().into_owned(),
        "--jobs".into(),
        jobs.max(1).to_string(),
    ];
    let status = execute(runtime, &args, &folder)?;
    if !status.success() {
        bail!("Vice-Tay shader translation exited with {status}");
    }
    Ok(())
}

pub fn preload(runtime: &Path, game: &Path, jobs: usize) -> Result<()> {
    let folder = game_folder(game);
    let args = vec![
        "preload".into(),
        folder.to_string_lossy().into_owned(),
        "--jobs".into(),
        jobs.max(1).to_string(),
    ];
    let status = execute(runtime, &args, &folder)?;
    if !status.success() {
        bail!("Vice-Tay shader/pipeline preload exited with {status}");
    }
    Ok(())
}

pub fn census(runtime: &Path, game: &Path) -> Result<()> {
    let folder = game_folder(game);
    let args = vec![
        "census".into(),
        folder.to_string_lossy().into_owned(),
        "--missing".into(),
    ];
    let status = execute(runtime, &args, &folder)?;
    if !status.success() {
        bail!("Vice-Tay import census exited with {status}");
    }
    Ok(())
}

pub fn play_command(runtime: &Path, game: &Path, profile: &Profile, snapshot: &Snapshot) -> Command {
    let mut command = Command::new(runtime);
    command.arg("play").arg(game);
    command.args(profile.vice_tay_args());
    command.env("VICE_TAY_PRELOAD_JOBS", profile.pipeline_workers.to_string());
    command.env("NULL_VI_UPSTREAM_COMMIT", UPSTREAM_COMMIT);
    if let Some(gpu) = &snapshot.gpu {
        command.env("VICE_TAY_ADAPTER", &gpu.name);
    }
    command
}

fn game_folder(game: &Path) -> PathBuf {
    if game.is_dir() {
        game.to_path_buf()
    } else {
        game.parent().unwrap_or_else(|| Path::new(".")).to_path_buf()
    }
}
