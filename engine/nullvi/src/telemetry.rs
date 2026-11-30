// SPDX-License-Identifier: GPL-3.0-or-later
use std::fs::{self, File};
use std::io::{BufWriter, Write};
use std::path::PathBuf;
use std::process::{Child, Command, ExitStatus};
use std::thread;
use std::time::{Duration, Instant, SystemTime, UNIX_EPOCH};

use anyhow::{Context, Result};
use tracing::{info, warn};

use crate::system;

pub fn run_and_record(mut command: Command, initial: &system::Snapshot) -> Result<ExitStatus> {
    let out_dir = crate::runtime::repository_root().join("logs");
    fs::create_dir_all(&out_dir).with_context(|| format!("creating {}", out_dir.display()))?;
    let csv = out_dir.join(format!("run-{}.csv", unix_seconds()));
    let file = File::create(&csv).with_context(|| format!("creating {}", csv.display()))?;
    let mut writer = BufWriter::new(file);
    writeln!(writer, "elapsed_ms,ram_free_mib,commit_available_mib,gpu_name,gpu_dedicated_mib,gpu_budget_mib,gpu_usage_mib")?;
    info!("Telemetry CSV: {}", csv.display());
    info!("Starting the game runtime. Use Vice-Tay F3 for Render FPS and frame time; this CSV records memory, not FPS.");

    let mut child = command.spawn().context("starting Vice-Tay")?;
    let started = Instant::now();
    write_sample(&mut writer, 0, initial)?;
    loop {
        if let Some(status) = child.try_wait()? {
            write_current_sample(&mut writer, started.elapsed().as_millis(), &csv)?;
            writer.flush()?;
            info!("Telemetry saved: {}", csv.display());
            return Ok(status);
        }
        thread::sleep(Duration::from_secs(1));
        write_current_sample(&mut writer, started.elapsed().as_millis(), &csv)?;
    }
}

fn write_current_sample(writer: &mut BufWriter<File>, elapsed_ms: u128, csv: &PathBuf) -> Result<()> {
    match system::collect() {
        Ok(snapshot) => write_sample(writer, elapsed_ms, &snapshot)?,
        Err(error) => warn!("Telemetry sample failed: {error:#}"),
    }
    writer.flush().with_context(|| format!("flushing {}", csv.display()))?;
    Ok(())
}

fn write_sample(writer: &mut BufWriter<File>, elapsed_ms: u128, snapshot: &system::Snapshot) -> Result<()> {
    let mib = |bytes: u64| bytes / (1 << 20);
    let (name, dedicated, budget, usage) = snapshot.gpu.as_ref().map_or(
        (String::new(), 0, 0, 0),
        |gpu| (
            csv_field(&gpu.name),
            mib(gpu.dedicated_bytes),
            gpu.local_budget_bytes.map_or(0, mib),
            gpu.local_usage_bytes.map_or(0, mib),
        ),
    );
    writeln!(
        writer,
        "{},{},{},{},{},{},{}",
        elapsed_ms,
        mib(snapshot.ram_available_bytes),
        mib(snapshot.commit_available_bytes),
        name,
        dedicated,
        budget,
        usage
    )?;
    Ok(())
}

fn csv_field(value: &str) -> String {
    format!("\"{}\"", value.replace('"', "\"\""))
}

fn unix_seconds() -> u64 {
    SystemTime::now().duration_since(UNIX_EPOCH).map_or(0, |d| d.as_secs())
}
