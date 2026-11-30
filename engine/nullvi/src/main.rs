// SPDX-License-Identifier: GPL-3.0-or-later
mod profile;
mod runtime;
mod system;
mod telemetry;

use std::path::PathBuf;

use anyhow::{Context, Result, bail};
use clap::{Parser, Subcommand};
use tracing::{info, warn};
use tracing_subscriber::EnvFilter;

#[derive(Parser, Debug)]
#[command(name = "nullvi", version, about = "NULL-VI Xbox Series compatibility runtime for low-memory Windows GPUs")]
struct Cli {
    #[command(subcommand)]
    command: Action,
}

#[derive(Subcommand, Debug)]
enum Action {
    /// Read the real Windows commit limit and the selected NVIDIA/DXGI adapter.
    Probe,
    /// Print the tuned profile for the detected adapter without starting the game.
    Profile {
        #[arg(long, default_value_t = 8)]
        physical_cores: usize,
    },
    /// Build the pinned Vice-Tay runtime from the recursive submodule.
    Build,
    /// Translate the title's shader containers into the upstream disk cache.
    Shaders {
        #[arg(long)]
        game: PathBuf,
        #[arg(long)]
        runtime: Option<PathBuf>,
        #[arg(long, default_value_t = 3)]
        jobs: usize,
    },
    /// Translate shaders and warm previously observed D3D12 pipelines.
    Preload {
        #[arg(long)]
        game: PathBuf,
        #[arg(long)]
        runtime: Option<PathBuf>,
        #[arg(long, default_value_t = 3)]
        jobs: usize,
    },
    /// Run the title with the conservative 4 GB-class profile and record memory telemetry.
    Run {
        #[arg(long)]
        game: PathBuf,
        #[arg(long)]
        runtime: Option<PathBuf>,
        #[arg(long, default_value_t = 8)]
        physical_cores: usize,
        /// Run upstream shader and pipeline preparation before starting the title.
        #[arg(long)]
        preload_shaders: bool,
    },
    /// Run the upstream PE import census against the title folder.
    Census {
        #[arg(long)]
        game: PathBuf,
        #[arg(long)]
        runtime: Option<PathBuf>,
    },
}

fn main() -> Result<()> {
    tracing_subscriber::fmt()
        .with_env_filter(EnvFilter::try_from_default_env().unwrap_or_else(|_| EnvFilter::new("info")))
        .with_target(false)
        .init();

    match Cli::parse().command {
        Action::Probe => {
            let snapshot = system::collect()?;
            println!("{}", serde_json::to_string_pretty(&snapshot)?);
            print_memory_warning(&snapshot);
        }
        Action::Profile { physical_cores } => {
            let snapshot = system::collect()?;
            let selected = profile::for_machine(&snapshot, physical_cores);
            println!("{}", selected.describe(&snapshot));
            print_memory_warning(&snapshot);
        }
        Action::Build => runtime::build_upstream()?,
        Action::Shaders { game, runtime: named, jobs } => {
            validate_game(&game)?;
            let exe = runtime::ensure_runtime(named.as_deref())?;
            runtime::shader_compile(&exe, &game, jobs.max(1))?;
        }
        Action::Preload { game, runtime: named, jobs } => {
            validate_game(&game)?;
            let exe = runtime::ensure_runtime(named.as_deref())?;
            runtime::preload(&exe, &game, jobs.max(1))?;
        }
        Action::Run { game, runtime: named, physical_cores, preload_shaders } => {
            validate_game(&game)?;
            let snapshot = system::collect()?;
            print_memory_warning(&snapshot);

            let selected = profile::for_machine(&snapshot, physical_cores);
            info!("{}", selected.one_line());
            if snapshot.gpu.as_ref().is_none_or(|gpu| gpu.vendor_id != 0x10de) {
                warn!("An NVIDIA adapter was not selected. The profile is experimental on this GPU.");
            }
            let exe = runtime::ensure_runtime(named.as_deref())?;
            if preload_shaders {
                runtime::preload(&exe, &game, selected.pipeline_workers)?;
            }
            let status = telemetry::run_and_record(
                runtime::play_command(&exe, &game, &selected, &snapshot),
                &snapshot,
            )?;
            if !status.success() {
                bail!("Vice-Tay exited with {status}. See the run CSV and %LOCALAPPDATA%\\vice-tay\\logs.");
            }
            info!("Game process exited successfully.");
        }
        Action::Census { game, runtime: named } => {
            validate_game(&game)?;
            let exe = runtime::ensure_runtime(named.as_deref())?;
            runtime::census(&exe, &game)?;
        }
    }
    Ok(())
}

fn validate_game(game: &PathBuf) -> Result<()> {
    let path = if game.is_dir() { game.join("game_scarlett_master.exe") } else { game.clone() };
    if !path.is_file() {
        bail!("Cannot find game_scarlett_master.exe at {}. Give --game the EXE or its containing folder.", path.display());
    }
    Ok(())
}

fn print_memory_warning(snapshot: &system::Snapshot) {
    let required = profile::SERIES_X_COMMIT_REQUIRED;
    if snapshot.commit_limit_bytes < required {
        let short = required.saturating_sub(snapshot.commit_limit_bytes);
        warn!(
            commit_limit_gib = format_args!("{:.1}", snapshot.commit_limit_bytes as f64 / profile::GIB as f64),
            shortfall_gib = format_args!("{:.1}", short as f64 / profile::GIB as f64),
            "Vice-Tay's current Series X notes cite about 48 GiB of RAM + page-file commit; this PC reports a smaller Windows commit limit. The game may fail allocation or page heavily."
        );
    } else {
        info!("Windows commit limit meets the upstream 48 GiB reference point; this is not a guarantee that the title will fit.");
    }
}
