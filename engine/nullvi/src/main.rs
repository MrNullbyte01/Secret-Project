// SPDX-License-Identifier: GPL-3.0-or-later
use std::path::PathBuf;

use anyhow::{Result, bail};
use clap::{Parser, Subcommand};
use nullvi_engine::{native, profile, runtime, system, telemetry};
use tracing::{info, warn};
use tracing_subscriber::EnvFilter;

#[derive(Parser, Debug)]
#[command(
    name = "nullvi",
    version,
    about = "NULL-VI Xbox Series compatibility runtime for low-memory Windows GPUs"
)]
struct Cli {
    #[command(subcommand)]
    command: Action,
}

#[derive(Subcommand, Debug)]
enum Action {
    Probe,
    Profile {
        #[arg(long, default_value_t = 8)]
        physical_cores: usize,
    },
    Build,
    CompileHlsl {
        #[arg(long)]
        source: PathBuf,
        #[arg(long, default_value = "ps_6_0")]
        profile: String,
        #[arg(long, default_value = "ps_main")]
        entry: String,
    },
    PipelineSmoke {
        #[arg(long)]
        source: PathBuf,
    },
    RenderSmoke {
        #[arg(long)]
        source: PathBuf,
    },
    Shaders {
        #[arg(long)]
        game: PathBuf,
        #[arg(long)]
        runtime: Option<PathBuf>,
        #[arg(long, default_value_t = 3)]
        jobs: usize,
    },
    Preload {
        #[arg(long)]
        game: PathBuf,
        #[arg(long)]
        runtime: Option<PathBuf>,
        #[arg(long, default_value_t = 3)]
        jobs: usize,
    },
    Run {
        #[arg(long)]
        game: PathBuf,
        #[arg(long)]
        runtime: Option<PathBuf>,
        #[arg(long, default_value_t = 8)]
        physical_cores: usize,
        #[arg(long)]
        preload_shaders: bool,
    },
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
            println!(
                "{}",
                profile::for_machine(&snapshot, physical_cores).describe(&snapshot)
            );
            print_memory_warning(&snapshot);
        }
        Action::Build => runtime::build_upstream()?,
        Action::CompileHlsl {
            source,
            profile,
            entry,
        } => native::compile_hlsl(&source, &profile, &entry)?,
        Action::PipelineSmoke { source } => native::pipeline_smoke(&source)?,
        Action::RenderSmoke { source } => native::render_smoke(&source)?,
        Action::Shaders {
            game,
            runtime: named,
            jobs,
        } => {
            validate_game(&game)?;
            let exe = runtime::ensure_runtime(named.as_deref())?;
            runtime::shader_compile(&exe, &game, jobs.max(1))?;
        }
        Action::Preload {
            game,
            runtime: named,
            jobs,
        } => {
            validate_game(&game)?;
            let exe = runtime::ensure_runtime(named.as_deref())?;
            runtime::preload(&exe, &game, jobs.max(1))?;
        }
        Action::Run {
            game,
            runtime: named,
            physical_cores,
            preload_shaders,
        } => {
            validate_game(&game)?;
            let snapshot = system::collect()?;
            print_memory_warning(&snapshot);
            let selected = profile::for_machine(&snapshot, physical_cores);
            info!("{}", selected.one_line());
            if snapshot
                .gpu
                .as_ref()
                .is_none_or(|gpu| gpu.vendor_id != 0x10de)
            {
                warn!(
                    "An NVIDIA adapter was not selected. The profile is experimental on this GPU."
                );
            }
            // Do not start the game if our independent native D3D12 probe fails.
            runtime::native_preflight()?;
            let exe = runtime::ensure_runtime(named.as_deref())?;
            if preload_shaders {
                runtime::preload(&exe, &game, selected.pipeline_workers)?;
            }
            let status = telemetry::run_and_record(
                runtime::play_command(&exe, &game, &selected, &snapshot),
                &snapshot,
            )?;
            if !status.success() {
                bail!(
                    "Vice-Tay exited with {status}. See the run CSV and %LOCALAPPDATA%\\vice-tay\\logs."
                );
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
    let path = if game.is_dir() {
        game.join("game_scarlett_master.exe")
    } else {
        game.clone()
    };
    if !path.is_file() {
        bail!(
            "Cannot find game_scarlett_master.exe at {}. Give --game the EXE or its containing folder.",
            path.display()
        );
    }
    Ok(())
}

fn print_memory_warning(snapshot: &system::Snapshot) {
    let required = profile::SERIES_X_COMMIT_REQUIRED;
    if snapshot.commit_limit_bytes < required {
        let short = required.saturating_sub(snapshot.commit_limit_bytes);
        warn!(
            commit_limit_gib = format_args!(
                "{:.1}",
                snapshot.commit_limit_bytes as f64 / profile::GIB as f64
            ),
            shortfall_gib = format_args!("{:.1}", short as f64 / profile::GIB as f64),
            "Vice-Tay's current Series X notes cite about 48 GiB of RAM + page-file commit; this PC reports a smaller Windows commit limit. The game may fail allocation or page heavily."
        );
    } else {
        info!(
            "Windows commit limit meets the upstream 48 GiB reference point; this is not a guarantee that the title will fit."
        );
    }
}
