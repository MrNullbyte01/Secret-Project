// SPDX-License-Identifier: GPL-3.0-or-later
use anyhow::Result;
use serde::Serialize;

#[derive(Clone, Debug, Serialize)]
pub struct GpuSnapshot {
    pub name: String,
    pub vendor_id: u32,
    pub dedicated_bytes: u64,
    pub local_budget_bytes: Option<u64>,
    pub local_usage_bytes: Option<u64>,
}

#[derive(Clone, Debug, Serialize)]
pub struct Snapshot {
    pub ram_total_bytes: u64,
    pub ram_available_bytes: u64,
    pub commit_limit_bytes: u64,
    pub commit_available_bytes: u64,
    pub logical_processors: usize,
    pub gpu: Option<GpuSnapshot>,
}

#[cfg(windows)]
mod platform {
    use super::{GpuSnapshot, Snapshot};
    use anyhow::{Context, Result, bail};
    use std::mem::size_of;
    use windows::Win32::Graphics::Dxgi::Common::{DXGI_MEMORY_SEGMENT_GROUP_LOCAL, DXGI_QUERY_VIDEO_MEMORY_INFO};
    use windows::Win32::Graphics::Dxgi::{
        CreateDXGIFactory1, DXGI_ADAPTER_FLAG_SOFTWARE, IDXGIAdapter1, IDXGIAdapter3, IDXGIFactory1,
    };
    use windows::core::Interface;

    #[repr(C)]
    #[derive(Default)]
    struct MemoryStatusEx {
        dw_length: u32,
        dw_memory_load: u32,
        ull_total_phys: u64,
        ull_avail_phys: u64,
        ull_total_page_file: u64,
        ull_avail_page_file: u64,
        ull_total_virtual: u64,
        ull_avail_virtual: u64,
        ull_avail_extended_virtual: u64,
    }

    #[link(name = "kernel32")]
    unsafe extern "system" {
        fn GlobalMemoryStatusEx(status: *mut MemoryStatusEx) -> i32;
    }

    fn windows_memory() -> Result<(u64, u64, u64, u64)> {
        let mut status = MemoryStatusEx { dw_length: size_of::<MemoryStatusEx>() as u32, ..Default::default() };
        // SAFETY: pointer refers to a correctly sized MEMORYSTATUSEX structure.
        if unsafe { GlobalMemoryStatusEx(&mut status) } == 0 {
            bail!("GlobalMemoryStatusEx failed; cannot read physical RAM or Windows commit limit");
        }
        anyhow::ensure!(size_of::<MemoryStatusEx>() == 64, "unexpected MEMORYSTATUSEX layout");
        Ok((
            status.ull_total_phys,
            status.ull_avail_phys,
            status.ull_total_page_file,
            status.ull_avail_page_file,
        ))
    }

    fn adapter_name(desc: &windows::Win32::Graphics::Dxgi::DXGI_ADAPTER_DESC1) -> String {
        let end = desc.Description.iter().position(|&c| c == 0).unwrap_or(desc.Description.len());
        String::from_utf16_lossy(&desc.Description[..end])
    }

    fn read_adapters() -> Result<Vec<GpuSnapshot>> {
        // SAFETY: DXGI factory creation is a documented system API call.
        let factory: IDXGIFactory1 = unsafe { CreateDXGIFactory1() }.context("CreateDXGIFactory1")?;
        let mut cards = Vec::new();
        for index in 0..32 {
            // DXGI returns an error when the adapter index is past the last adapter.
            let adapter: IDXGIAdapter1 = match unsafe { factory.EnumAdapters1(index) } {
                Ok(value) => value,
                Err(_) => break,
            };
            let desc = unsafe { adapter.GetDesc1() }.context("IDXGIAdapter1::GetDesc1")?;
            if desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE.0 != 0 {
                continue;
            }

            let local = unsafe { adapter.cast::<IDXGIAdapter3>() }.ok().and_then(|adapter3| {
                let mut info = DXGI_QUERY_VIDEO_MEMORY_INFO::default();
                // SAFETY: QueryVideoMemoryInfo fills the local segment snapshot.
                unsafe { adapter3.QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &mut info) }.ok()?;
                Some((info.Budget, info.CurrentUsage))
            });
            cards.push(GpuSnapshot {
                name: adapter_name(&desc),
                vendor_id: desc.VendorId,
                dedicated_bytes: desc.DedicatedVideoMemory as u64,
                local_budget_bytes: local.map(|v| v.0),
                local_usage_bytes: local.map(|v| v.1),
            });
        }
        Ok(cards)
    }

    fn choose_adapter(cards: Vec<GpuSnapshot>) -> Option<GpuSnapshot> {
        let preferred = std::env::var("NULL_VI_ADAPTER").ok().map(|v| v.to_lowercase());
        if let Some(query) = preferred.as_deref() {
            if let Some(found) = cards.iter().find(|g| g.name.to_lowercase().contains(query)) {
                return Some(found.clone());
            }
        }
        cards.iter()
            .filter(|g| g.vendor_id == 0x10de && g.dedicated_bytes > 0)
            .max_by_key(|g| g.dedicated_bytes)
            .or_else(|| cards.iter().max_by_key(|g| g.dedicated_bytes))
            .cloned()
    }

    pub fn collect() -> Result<Snapshot> {
        let (ram_total_bytes, ram_available_bytes, commit_limit_bytes, commit_available_bytes) = windows_memory()?;
        let gpu = choose_adapter(read_adapters()?);
        Ok(Snapshot {
            ram_total_bytes,
            ram_available_bytes,
            commit_limit_bytes,
            commit_available_bytes,
            logical_processors: std::thread::available_parallelism().map_or(1, |n| n.get()),
            gpu,
        })
    }
}

#[cfg(not(windows))]
mod platform {
    use super::Snapshot;
    use anyhow::{Result, bail};

    pub fn collect() -> Result<Snapshot> {
        bail!("NULL-VI's hardware probe requires Windows 10/11 and DXGI. Build/test policy logic on other systems only.")
    }
}

pub fn collect() -> Result<Snapshot> {
    platform::collect()
}
