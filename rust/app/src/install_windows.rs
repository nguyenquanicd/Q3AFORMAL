//! Extract the Windows release ZIP into an empty staging directory.

use crate::MAX_ARCHIVE_BYTES;
use crate::install_stage::{MAX_FILES, MAX_PAYLOAD_BYTES, safe_member};
use async_zip::Compression;
use async_zip::base::read::seek::ZipFileReader;
use futures_lite::{future, io::AsyncReadExt, io::BufReader};
use futures_util::io::AllowStdIo;
use std::collections::BTreeSet;
use std::fs::{self, File};
use std::io::{Read, Seek, SeekFrom, Write};
use std::path::Path;

pub(super) fn extract(mut archive: File, destination: &Path) -> Result<(), String> {
    let expected_entries = check_directory_bounds(&mut archive)?;
    future::block_on(extract_zip(archive, destination, expected_entries))
}

/// The release writer emits a single-disk ZIP with an uncommented footer.
/// Bound the entry count before the parser sizes its central-directory index.
fn check_directory_bounds(archive: &mut File) -> Result<usize, String> {
    let length = archive.metadata().map_err(|error| error.to_string())?.len();
    if !(42..=MAX_ARCHIVE_BYTES).contains(&length) {
        return Err("ZIP archive size is outside the Windows installation limits".into());
    }
    let mut end = [0_u8; 42];
    archive
        .seek(SeekFrom::End(-42))
        .and_then(|_| archive.read_exact(&mut end))
        .map_err(|error| error.to_string())?;
    let footer = &end[20..];
    let read16 = |n| u16::from_le_bytes([footer[n], footer[n + 1]]);
    let read32 = |n| {
        u64::from(u32::from_le_bytes(
            footer[n..n + 4].try_into().expect("ZIP footer field"),
        ))
    };
    let entries = read16(10) as usize;
    if end[..4] == *b"PK\x06\x07"
        || footer[..4] != *b"PK\x05\x06"
        || read16(4) != 0
        || read16(6) != 0
        || read16(8) != read16(10)
        || read16(20) != 0
        || !(1..=MAX_FILES).contains(&entries)
        || read32(16) + read32(12) != length - 22
        || read32(12) < entries as u64 * 46
    {
        return Err("Unsupported ZIP central directory".into());
    }
    Ok(entries)
}

async fn extract_zip(
    archive: File,
    destination: &Path,
    expected_entries: usize,
) -> Result<(), String> {
    let reader = BufReader::new(AllowStdIo::new(archive));
    let mut zip = ZipFileReader::new(reader)
        .await
        .map_err(|error| error.to_string())?;
    if zip.file().entries().len() != expected_entries {
        return Err("ZIP central directory entry count differs".into());
    }
    let mut seen = BTreeSet::new();
    let mut total = 0_u64;
    let mut buffer = vec![0_u8; 64 * 1024];
    for index in 0..expected_entries {
        let metadata = &zip.file().entries()[index];
        let archive_name = metadata
            .filename()
            .as_str()
            .map_err(|error| error.to_string())?;
        let directory = metadata.dir().map_err(|error| error.to_string())?;
        let archive_name = if directory {
            archive_name.strip_suffix('/').unwrap_or(archive_name)
        } else {
            archive_name
        };
        if !safe_member(archive_name) {
            return Err(format!("Unsafe archive member {archive_name:?}"));
        }
        if !seen.insert(archive_name.to_ascii_lowercase()) {
            return Err(format!("Duplicate archive path {archive_name:?}"));
        }
        let mode = (metadata.external_file_attribute() >> 16) & 0o170_000;
        if mode != 0 && mode != if directory { 0o040_000 } else { 0o100_000 } {
            return Err(format!(
                "Unsupported archive member type for {archive_name:?}"
            ));
        }
        let output = destination.join(archive_name);
        let size = metadata.uncompressed_size();
        if directory {
            if size != 0 {
                return Err(format!("Directory member has data: {archive_name:?}"));
            }
            fs::create_dir_all(output).map_err(|error| error.to_string())?;
            continue;
        }
        if !matches!(
            metadata.compression(),
            Compression::Stored | Compression::Deflate
        ) {
            return Err(format!("Unsupported ZIP compression for {archive_name:?}"));
        }
        total = total
            .checked_add(size)
            .filter(|total| *total <= MAX_PAYLOAD_BYTES)
            .ok_or("ZIP payload exceeds installation limit")?;
        let checksum = metadata.crc32();
        let mut entry = zip
            .reader_without_entry(index)
            .await
            .map_err(|error| error.to_string())?;
        fs::create_dir_all(
            output
                .parent()
                .expect("archive member has a staging parent"),
        )
        .map_err(|error| error.to_string())?;
        let mut file = fs::OpenOptions::new()
            .write(true)
            .create_new(true)
            .open(&output)
            .map_err(|error| error.to_string())?;
        let mut written = 0_u64;
        loop {
            let count = entry
                .read(&mut buffer)
                .await
                .map_err(|error| error.to_string())?;
            if count == 0 {
                break;
            }
            written += count as u64;
            if written > size {
                return Err(format!(
                    "ZIP payload exceeds its declared size: {}",
                    output.display()
                ));
            }
            file.write_all(&buffer[..count])
                .map_err(|error| error.to_string())?;
        }
        if written != size || entry.compute_hash() != checksum {
            return Err(format!(
                "ZIP payload length or CRC mismatch: {}",
                output.display()
            ));
        }
    }
    Ok(())
}
