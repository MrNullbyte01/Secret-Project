// SPDX-License-Identifier: GPL-3.0-or-later
use nullvi_engine::profile::{GIB, for_machine};
use nullvi_engine::system::{GpuSnapshot, Snapshot};

fn snapshot(ram_gib: u64, vram_gib: u64) -> Snapshot {
    Snapshot {
        ram_total_bytes: ram_gib * GIB,
        ram_available_bytes: 8 * GIB,
        commit_limit_bytes: 40 * GIB,
        commit_available_bytes: 20 * GIB,
        logical_processors: 12,
        gpu: Some(GpuSnapshot {
            name: "NVIDIA GeForce RTX 3050 Ti Laptop GPU".into(),
            vendor_id: 0x10de,
            dedicated_bytes: vram_gib * GIB,
            local_budget_bytes: Some(vram_gib * GIB),
            local_usage_bytes: Some(700 * (1 << 20)),
        }),
    }
}

#[test]
fn rtx_3050_ti_4gb_profile_is_not_frame_generated() {
    let p = for_machine(&snapshot(23, 4), 8);
    assert!(p.series_s);
    assert_eq!(p.output, "1080to1440");
    assert_eq!(p.dlss, "performance");
    assert_eq!(p.frame_generation, 0);
    assert_eq!(p.texture_room_percent, Some(75));
    assert_eq!(p.card_buffers_mb, Some(256));
    assert_eq!(p.pipeline_workers, 3);
    assert!(p.vice_tay_args().iter().any(|v| v == "--series-s"));
}

#[test]
fn the_series_x_commit_warning_threshold_is_explicit() {
    let p = for_machine(&snapshot(23, 4), 8);
    assert_eq!(p.ram_gib_floor, 23);
    assert_eq!(p.vram_gib_rounded, 4);
}

#[test]
fn no_small_vram_override_is_applied_to_a_16gb_card() {
    let p = for_machine(&snapshot(48, 16), 16);
    assert!(!p.series_s);
    assert_eq!(p.texture_room_percent, None);
    assert_eq!(p.card_buffers_mb, None);
    assert_eq!(p.dlss, "quality");
}
