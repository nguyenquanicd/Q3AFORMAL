#[cfg(any(windows, target_os = "macos"))]
use std::ffi::c_void;
#[cfg(target_os = "macos")]
use std::ffi::{CString, c_char, c_int, c_long};
#[cfg(any(target_os = "linux", target_os = "macos"))]
use std::fs;
#[cfg(target_os = "linux")]
use std::path::{Component, Path, PathBuf};

const MIB: u64 = 1024 * 1024;

#[derive(Clone, Copy)]
struct Sample {
    available: Option<u64>,
    private: Option<u64>,
    available_source: &'static str,
    #[allow(
        dead_code,
        reason = "proofcheck does not emit product run configuration"
    )]
    peak_resident: Option<u64>,
}

pub(crate) struct MemoryBudget {
    configured_limit: u64,
    private_limit: u64,
    host_limit: u64,
    baseline: u64,
    available_at_start: u64,
    #[allow(
        dead_code,
        reason = "proofcheck does not emit product run configuration"
    )]
    available_source: &'static str,
    reserve: u64,
}

#[allow(
    dead_code,
    reason = "proofcheck does not emit product run configuration"
)]
pub(crate) struct MemoryTelemetry {
    pub(crate) configured_limit: u64,
    pub(crate) private_limit: u64,
    pub(crate) host_limit: u64,
    pub(crate) baseline: u64,
    pub(crate) available_at_start: u64,
    pub(crate) available_source: &'static str,
    pub(crate) reserve: u64,
    pub(crate) peak_resident: Option<u64>,
}

impl MemoryBudget {
    pub(crate) fn new() -> Result<Self, String> {
        let sample = sample();
        let configured_limit = env_mib("Q3A_MEMORY_LIMIT_MIB")?;
        let configured_reserve = env_mib("Q3A_MEMORY_RESERVE_MIB")?;
        let baseline = sample.private.unwrap_or(0);
        let available_at_start = sample.available.unwrap_or(0);
        let host_limit = if sample.private.is_some() {
            sample
                .available
                .map_or(0, |available| baseline.saturating_add(available / 2))
        } else {
            0
        };
        let private_limit = match (host_limit, configured_limit) {
            (0, configured) => configured,
            (host, 0) => host,
            (host, configured) => host.min(configured),
        };
        if configured_limit != 0 && sample.private.is_none() {
            return Err("cannot monitor process private memory for Q3A_MEMORY_LIMIT_MIB".into());
        }
        if configured_reserve != 0 && sample.available.is_none() {
            return Err(
                "cannot monitor available physical memory for Q3A_MEMORY_RESERVE_MIB".into(),
            );
        }
        let default_reserve = sample
            .available
            .map_or(0, |available| (512 * MIB).min(available / 4));
        Ok(Self {
            configured_limit,
            private_limit,
            host_limit,
            baseline,
            available_at_start,
            available_source: sample.available_source,
            reserve: if configured_reserve == 0 {
                default_reserve
            } else {
                configured_reserve
            },
        })
    }

    pub(crate) fn check(&self, pending: u64) -> Result<(), String> {
        if self.private_limit == 0 && self.reserve == 0 {
            return Ok(());
        }
        let snapshot = sample();
        if self.private_limit != 0 {
            let limit = self.private_limit;
            let used = snapshot
                .private
                .ok_or_else(|| "process private memory measurement unavailable".to_owned())?;
            if exceeds(used, pending, limit) {
                return Err(format!(
                    "process private memory budget reached (used={used} pending={pending} limit={limit} bytes; configured_limit={} bytes; host_limit={} bytes; baseline={} bytes; available_at_start={} bytes)",
                    self.configured_limit, self.host_limit, self.baseline, self.available_at_start
                ));
            }
        }
        if self.reserve != 0 {
            let available = snapshot
                .available
                .ok_or_else(|| "available physical memory measurement unavailable".to_owned())?;
            if exceeds(self.reserve, pending, available) {
                return Err(format!(
                    "available physical memory reserve reached (available={available} pending={pending} reserve={} bytes; effective_private_limit={} bytes; configured_private_limit={} bytes; host_private_limit={} bytes; baseline={} bytes; available_at_start={} bytes)",
                    self.reserve,
                    self.private_limit,
                    self.configured_limit,
                    self.host_limit,
                    self.baseline,
                    self.available_at_start
                ));
            }
        }
        Ok(())
    }

    /// Return the current headroom for allocations governed by the process and host limits.
    pub(crate) fn remaining(&self) -> Result<u64, String> {
        if self.private_limit == 0 && self.reserve == 0 {
            return Ok(0);
        }
        let snapshot = sample();
        let mut remaining = u64::MAX;
        if self.private_limit != 0 {
            let used = snapshot
                .private
                .ok_or_else(|| "process private memory measurement unavailable".to_owned())?;
            remaining = remaining.min(self.private_limit.saturating_sub(used));
        }
        if self.reserve != 0 {
            let available = snapshot
                .available
                .ok_or_else(|| "available physical memory measurement unavailable".to_owned())?;
            remaining = remaining.min(available.saturating_sub(self.reserve));
        }
        if remaining == u64::MAX {
            return Ok(0);
        }
        if remaining == 0 {
            self.check(1)?;
            return Ok(1);
        }
        Ok(remaining)
    }

    pub(crate) fn reported_limit(&self) -> u64 {
        if self.configured_limit != 0 {
            self.configured_limit
        } else {
            self.private_limit
        }
    }

    #[allow(
        dead_code,
        reason = "proofcheck does not emit product run configuration"
    )]
    pub(crate) fn telemetry(&self) -> MemoryTelemetry {
        MemoryTelemetry {
            configured_limit: self.configured_limit,
            private_limit: self.private_limit,
            host_limit: self.host_limit,
            baseline: self.baseline,
            available_at_start: self.available_at_start,
            available_source: self.available_source,
            reserve: self.reserve,
            peak_resident: sample().peak_resident,
        }
    }
}

fn env_mib(name: &str) -> Result<u64, String> {
    let Some(value) = std::env::var_os(name) else {
        return Ok(0);
    };
    let value = value
        .to_str()
        .ok_or_else(|| format!("{name} must be a positive integer in MiB"))?;
    parse_mib(value).ok_or_else(|| format!("{name} must be a positive integer in MiB"))
}

fn parse_mib(value: &str) -> Option<u64> {
    value
        .parse::<u64>()
        .ok()
        .filter(|mib| *mib > 0 && *mib <= u64::MAX / MIB)
        .map(|mib| mib * MIB)
}

fn exceeds(used_or_reserve: u64, pending: u64, limit: u64) -> bool {
    used_or_reserve > limit || pending > limit.saturating_sub(used_or_reserve)
}

#[cfg(windows)]
fn sample() -> Sample {
    #[repr(C)]
    struct MemoryStatusEx {
        length: u32,
        memory_load: u32,
        total_phys: u64,
        avail_phys: u64,
        total_page_file: u64,
        avail_page_file: u64,
        total_virtual: u64,
        avail_virtual: u64,
        avail_extended_virtual: u64,
    }
    #[repr(C)]
    struct ProcessMemoryCountersEx {
        cb: u32,
        page_fault_count: u32,
        peak_working_set_size: usize,
        working_set_size: usize,
        quota_peak_paged_pool_usage: usize,
        quota_paged_pool_usage: usize,
        quota_peak_non_paged_pool_usage: usize,
        quota_non_paged_pool_usage: usize,
        pagefile_usage: usize,
        peak_pagefile_usage: usize,
        private_usage: usize,
    }
    #[link(name = "kernel32")]
    unsafe extern "system" {
        fn GlobalMemoryStatusEx(status: *mut MemoryStatusEx) -> i32;
        fn GetCurrentProcess() -> *mut c_void;
        fn K32GetProcessMemoryInfo(
            process: *mut c_void,
            counters: *mut ProcessMemoryCountersEx,
            size: u32,
        ) -> i32;
    }

    let mut memory = MemoryStatusEx {
        length: std::mem::size_of::<MemoryStatusEx>() as u32,
        memory_load: 0,
        total_phys: 0,
        avail_phys: 0,
        total_page_file: 0,
        avail_page_file: 0,
        total_virtual: 0,
        avail_virtual: 0,
        avail_extended_virtual: 0,
    };
    let available =
        (unsafe { GlobalMemoryStatusEx(&mut memory) } != 0).then_some(memory.avail_phys);
    let mut counters = ProcessMemoryCountersEx {
        cb: std::mem::size_of::<ProcessMemoryCountersEx>() as u32,
        page_fault_count: 0,
        peak_working_set_size: 0,
        working_set_size: 0,
        quota_peak_paged_pool_usage: 0,
        quota_paged_pool_usage: 0,
        quota_peak_non_paged_pool_usage: 0,
        quota_non_paged_pool_usage: 0,
        pagefile_usage: 0,
        peak_pagefile_usage: 0,
        private_usage: 0,
    };
    let measured = unsafe {
        K32GetProcessMemoryInfo(
            GetCurrentProcess(),
            &mut counters,
            std::mem::size_of::<ProcessMemoryCountersEx>() as u32,
        )
    } != 0;
    Sample {
        available,
        private: measured.then_some(counters.private_usage as u64),
        available_source: if available.is_some() {
            "windows-host"
        } else {
            "unavailable"
        },
        peak_resident: measured.then_some(counters.peak_working_set_size as u64),
    }
}

#[cfg(target_os = "linux")]
fn sample() -> Sample {
    let (available, available_source) = linux_available();
    let status = fs::read_to_string("/proc/self/status").ok();
    Sample {
        available,
        private: status
            .as_deref()
            .and_then(|status| parse_kib_field(status, "VmData:")),
        available_source,
        peak_resident: status
            .as_deref()
            .and_then(|status| parse_kib_field(status, "VmHWM:")),
    }
}

#[cfg(target_os = "macos")]
fn sample() -> Sample {
    let free = sysctl_number("vm.page_free_count");
    let inactive = sysctl_number("vm.page_inactive_count");
    let page_size = sysctl_number("hw.pagesize");
    let available = free
        .zip(inactive)
        .zip(page_size)
        .map(|((free, inactive), page)| free.saturating_add(inactive).saturating_mul(page));
    let peak_resident = macos_peak_rss();
    Sample {
        available,
        private: peak_resident,
        available_source: if available.is_some() {
            "macos-host"
        } else {
            "unavailable"
        },
        peak_resident,
    }
}

#[cfg(not(any(windows, target_os = "linux", target_os = "macos")))]
fn sample() -> Sample {
    Sample {
        available: None,
        private: None,
        available_source: "unavailable",
        peak_resident: None,
    }
}

#[cfg(target_os = "macos")]
fn sysctl_number(name: &str) -> Option<u64> {
    #[link(name = "System")]
    unsafe extern "C" {
        fn sysctlbyname(
            name: *const c_char,
            old_value: *mut c_void,
            old_length: *mut usize,
            new_value: *mut c_void,
            new_length: usize,
        ) -> c_int;
    }
    let name = CString::new(name).ok()?;
    let mut value = 0_u64;
    let mut length = std::mem::size_of::<u64>();
    let status = unsafe {
        sysctlbyname(
            name.as_ptr(),
            (&mut value as *mut u64).cast(),
            &mut length,
            std::ptr::null_mut(),
            0,
        )
    };
    if status != 0 {
        return None;
    }
    match length {
        4 => Some((value as u32) as u64),
        8 => Some(value),
        _ => None,
    }
}

#[cfg(target_os = "macos")]
fn macos_peak_rss() -> Option<u64> {
    #[repr(C)]
    struct TimeVal {
        seconds: c_long,
        microseconds: c_long,
    }
    #[repr(C)]
    struct RUsage {
        user_time: TimeVal,
        system_time: TimeVal,
        max_rss: c_long,
        rest: [c_long; 13],
    }
    unsafe extern "C" {
        fn getrusage(who: c_int, usage: *mut RUsage) -> c_int;
    }
    let mut usage = RUsage {
        user_time: TimeVal {
            seconds: 0,
            microseconds: 0,
        },
        system_time: TimeVal {
            seconds: 0,
            microseconds: 0,
        },
        max_rss: 0,
        rest: [0; 13],
    };
    (unsafe { getrusage(0, &mut usage) } == 0 && usage.max_rss >= 0).then_some(usage.max_rss as u64)
}

#[cfg(target_os = "linux")]
fn parse_kib_field(contents: &str, field: &str) -> Option<u64> {
    contents.lines().find_map(|line| {
        let (name, value) = line.split_once(char::is_whitespace)?;
        if name != field {
            return None;
        }
        value
            .split_whitespace()
            .next()?
            .parse::<u64>()
            .ok()?
            .checked_mul(1024)
    })
}

#[cfg(target_os = "linux")]
fn linux_available() -> (Option<u64>, &'static str) {
    let host = fs::read_to_string("/proc/meminfo")
        .ok()
        .and_then(|meminfo| parse_kib_field(&meminfo, "MemAvailable:"));
    match (host, cgroup_v2_available()) {
        (Some(host), Some(cgroup)) => (Some(host.min(cgroup)), "linux-host-and-cgroup-v2"),
        (Some(host), None) => (Some(host), "linux-host"),
        (None, Some(cgroup)) => (Some(cgroup), "linux-cgroup-v2"),
        (None, None) => (None, "unavailable"),
    }
}

#[cfg(target_os = "linux")]
fn cgroup_v2_available() -> Option<u64> {
    let cgroups = fs::read_to_string("/proc/self/cgroup").ok()?;
    let cgroup = cgroups.lines().find_map(|line| line.strip_prefix("0::"))?;
    let mountinfo = fs::read_to_string("/proc/self/mountinfo").ok()?;
    for line in mountinfo.lines() {
        let fields: Vec<_> = line.split_whitespace().collect();
        let Some(separator) = fields.iter().position(|field| *field == "-") else {
            continue;
        };
        if fields.get(separator + 1).copied() != Some("cgroup2") || fields.len() < 6 {
            continue;
        }
        let root = unescape_mount_path(fields[3]);
        let mount = PathBuf::from(unescape_mount_path(fields[4]));
        let root_prefix = root.trim_end_matches('/');
        let relative = if root == "/" {
            let Some(relative) = cgroup.strip_prefix('/') else {
                continue;
            };
            relative
        } else if cgroup == root || cgroup == root_prefix {
            ""
        } else {
            let Some(relative) = cgroup
                .strip_prefix(root_prefix)
                .and_then(|p| p.strip_prefix('/'))
            else {
                continue;
            };
            relative
        };
        if Path::new(relative)
            .components()
            .any(|component| matches!(component, Component::ParentDir | Component::CurDir))
        {
            continue;
        }
        let mut directory = mount.join(relative);
        let mut available: Option<u64> = None;
        loop {
            let limit = fs::read_to_string(directory.join("memory.max")).ok();
            if let Some(limit) = limit.and_then(|text| text.trim().parse::<u64>().ok()) {
                let usage = fs::read_to_string(directory.join("memory.current"))
                    .ok()?
                    .trim()
                    .parse::<u64>()
                    .ok()?;
                available = Some(available.map_or_else(
                    || limit.saturating_sub(usage),
                    |old| old.min(limit.saturating_sub(usage)),
                ));
            }
            if directory == mount {
                break;
            }
            let parent = directory.parent()?.to_path_buf();
            if !parent.starts_with(&mount) || parent == directory {
                break;
            }
            directory = parent;
        }
        return available;
    }
    None
}

#[cfg(target_os = "linux")]
fn unescape_mount_path(path: &str) -> String {
    path.replace("\\040", " ")
        .replace("\\011", "\t")
        .replace("\\012", "\n")
        .replace("\\134", "\\")
}
