// SPDX-License-Identifier: GPL-3.0-or-later
use crate::system::Snapshot;

pub const GIB: u64 = 1 << 30;
pub const SERIES_X_COMMIT_REQUIRED: u64 = 48 * GIB;

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Profile {
    pub series_s: bool,
    pub output: &'static str,
    pub dlss: &'static str,
    pub frame_generation: u32,
    pub texture_room_percent: Option<u32>,
    pub card_buffers_mb: Option<u32>,
    pub pipeline_workers: usize,
    pub physical_cores: usize,
    pub ram_gib_floor: u64,
    pub vram_gib_rounded: u64,
}

impl Profile {
    pub fn one_line(&self) -> String {
        format!(
            "NULL-VI profile: console={}, output={}, DLSS={}, frame-generation={}x, texture-room={}%, workers={}, RAM={} GiB, VRAM={} GiB",
            if self.series_s { "Series S" } else { "Series X" },
            self.output,
            self.dlss,
            self.frame_generation,
            self.texture_room_percent.map_or_else(|| "upstream-default".to_owned(), |v| v.to_string()),
            self.pipeline_workers,
            self.ram_gib_floor,
            self.vram_gib_rounded,
        )
    }

    pub fn describe(&self, snapshot: &Snapshot) -> String {
        let gpu = snapshot.gpu.as_ref().map_or_else(|| "not detected".to_owned(), |g| g.name.clone());
        let mut out = vec![
            self.one_line(),
            format!("GPU: {gpu}"),
            format!("RAM total/free: {:.2}/{:.2} GiB", snapshot.ram_total_bytes as f64 / GIB as f64, snapshot.ram_available_bytes as f64 / GIB as f64),
            format!("Windows commit limit/available: {:.2}/{:.2} GiB", snapshot.commit_limit_bytes as f64 / GIB as f64, snapshot.commit_available_bytes as f64 / GIB as f64),
            format!("Dedicated VRAM: {:.2} GiB", snapshot.gpu.as_ref().map_or(0, |g| g.dedicated_bytes) as f64 / GIB as f64),
        ];
        if snapshot.commit_limit_bytes < SERIES_X_COMMIT_REQUIRED {
            out.push(format!("WARNING: about 48 GiB commit is cited by upstream for Series X. Current shortfall: {:.2} GiB.", (SERIES_X_COMMIT_REQUIRED - snapshot.commit_limit_bytes) as f64 / GIB as f64));
        }
        out.push("Frame generation remains OFF for honest rendered-FPS measurement.".to_owned());
        out.push("This is a conservative profile, not a 30 FPS benchmark or guarantee.".to_owned());
        out.join("\n")
    }

    pub fn vice_tay_args(&self) -> Vec<String> {
        let mut args = vec![
            "--res".to_owned(), self.output.to_owned(),
            "--dlss".to_owned(), self.dlss.to_owned(),
            "--framegen".to_owned(), self.frame_generation.to_string(),
            "--fps".to_owned(), "1000".to_owned(),
            "--set".to_owned(), format!("VICE_TAY_MACHINE_RAM_GB={}", self.ram_gib_floor.max(1)),
            "--set".to_owned(), format!("VICE_TAY_MACHINE_CARD_GB={}", self.vram_gib_rounded.max(1)),
            "--set".to_owned(), format!("VICE_TAY_MACHINE_CORES={}", self.physical_cores.max(1)),
            "--set".to_owned(), "VICE_TAY_BVH_BUILDER=0".to_owned(),
        ];
        if self.series_s {
            args.push("--series-s".to_owned());
        }
        if let Some(percent) = self.texture_room_percent {
            args.extend(["--set".to_owned(), format!("VICE_TAY_TEXTURE_ROOM_PERCENT={percent}")]);
        }
        if let Some(buffers) = self.card_buffers_mb {
            args.extend(["--set".to_owned(), format!("VICE_TAY_CARD_BUFFERS_MB={buffers}")]);
        }
        args
    }
}

/// 4 GiB-class cards use Series S (720p internal), not the Series X workload.
/// Under 5 GiB gets a 75% texture residency line; under 8 GiB uses 256 MiB
/// title-buffer copies. Frame generation stays off for honest rendered-FPS data.
pub fn for_machine(snapshot: &Snapshot, physical_cores: usize) -> Profile {
    let dedicated = snapshot.gpu.as_ref().map_or(0, |g| g.dedicated_bytes);
    let rounded_vram = if dedicated == 0 { 0 } else { (dedicated + GIB / 2) / GIB };
    let tiny = dedicated > 0 && dedicated < 5 * GIB;
    let small = dedicated > 0 && dedicated < 8 * GIB;
    let constrained = dedicated == 0 || dedicated < 8 * GIB;
    Profile {
        series_s: tiny,
        output: if constrained { "1080to1440" } else { "1440" },
        dlss: if constrained { "performance" } else if dedicated < 12 * GIB { "balanced" } else { "quality" },
        frame_generation: 0,
        texture_room_percent: if tiny { Some(75) } else if small { Some(85) } else { None },
        card_buffers_mb: if small { Some(256) } else { None },
        pipeline_workers: if physical_cores <= 8 { 3 } else { (physical_cores * 3 / 4).clamp(2, 8) },
        physical_cores,
        ram_gib_floor: snapshot.ram_total_bytes / GIB,
        vram_gib_rounded: rounded_vram,
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::system::{GpuSnapshot, Snapshot};

    fn machine(ram_gib: u64, vram_gib: u64) -> Snapshot {
        Snapshot {
            ram_total_bytes: ram_gib * GIB,
            ram_available_bytes: ram_gib * GIB / 2,
            commit_limit_bytes: 32 * GIB,
            commit_available_bytes: 16 * GIB,
            logical_processors: 12,
            gpu: Some(GpuSnapshot {
                name: "NVIDIA GeForce RTX 3050 Ti Laptop GPU".to_owned(),
                vendor_id: 0x10de,
                dedicated_bytes: vram_gib * GIB,
                local_budget_bytes: Some(vram_gib * GIB),
                local_usage_bytes: Some(512 * (1 << 20)),
            }),
        }
    }

    #[test]
    fn four_gib_3050_ti_uses_series_s_and_conservative_memory_profile() {
        let p = for_machine(&machine(23, 4), 8);
        assert!(p.series_s);
        assert_eq!(p.output, "1080to1440");
        assert_eq!(p.dlss, "performance");
        assert_eq!(p.frame_generation, 0);
        assert_eq!(p.texture_room_percent, Some(75));
        assert_eq!(p.card_buffers_mb, Some(256));
        assert_eq!(p.pipeline_workers, 3);
        assert_eq!(p.ram_gib_floor, 23);
        assert_eq!(p.vram_gib_rounded, 4);
        let args = p.vice_tay_args();
        assert!(args.iter().any(|v| v == "--series-s"));
        let framegen = args.iter().position(|v| v == "--framegen").unwrap();
        assert_eq!(args.get(framegen + 1).map(String::as_str), Some("0"));
    }

    #[test]
    fn six_gib_card_gets_the_small_card_policy_not_the_tiny_policy() {
        let p = for_machine(&machine(32, 6), 8);
        assert!(!p.series_s);
        assert_eq!(p.texture_room_percent, Some(85));
        assert_eq!(p.card_buffers_mb, Some(256));
        assert_eq!(p.dlss, "performance");
    }

    #[test]
    fn large_card_is_not_forced_into_the_four_gib_policy() {
        let p = for_machine(&machine(48, 16), 16);
        assert!(!p.series_s);
        assert_eq!(p.texture_room_percent, None);
        assert_eq!(p.card_buffers_mb, None);
        assert_eq!(p.dlss, "quality");
        assert_eq!(p.pipeline_workers, 8);
    }

    #[test]
    fn unknown_adapter_is_conservative_and_never_enables_frame_generation() {
        let mut s = machine(24, 4);
        s.gpu = None;
        let p = for_machine(&s, 8);
        assert!(!p.series_s);
        assert_eq!(p.frame_generation, 0);
        assert_eq!(p.output, "1080to1440");
    }
}
