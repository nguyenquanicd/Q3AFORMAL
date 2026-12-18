//! Read the gzip-compressed POSIX USTAR payload emitted by CPack.

use crate::MAX_ARCHIVE_BYTES;
use crate::install_stage::{MAX_FILES, MAX_PAYLOAD_BYTES, safe_member};
use flate2::bufread::GzDecoder;
use std::collections::BTreeSet;
use std::fs::{self, File};
use std::io::{self, BufRead, BufReader, Read, Seek, SeekFrom};
use std::path::Path;

const BLOCK: usize = 512;
const MAX_TAR_PADDING: usize = 64 * 1024;

pub(super) fn extract(
    mut archive: File,
    destination: &Path,
    case_fold: bool,
) -> Result<(), String> {
    if archive.metadata().map_err(io_error)?.len() > MAX_ARCHIVE_BYTES {
        return Err("gzip archive exceeds installation limit".into());
    }
    archive.seek(SeekFrom::Start(0)).map_err(io_error)?;
    let mut reader = GzDecoder::new(BufReader::new(archive));
    extract_ustar(&mut reader, destination, case_fold)?;
    if !reader.into_inner().fill_buf().map_err(io_error)?.is_empty() {
        return Err("Unexpected data after the package gzip stream".into());
    }
    Ok(())
}

fn extract_ustar(
    reader: &mut impl Read,
    destination: &Path,
    case_fold: bool,
) -> Result<(), String> {
    let mut header = [0_u8; BLOCK];
    let mut seen = BTreeSet::new();
    let mut total = 0_u64;
    for index in 0..=MAX_FILES {
        reader.read_exact(&mut header).map_err(io_error)?;
        if header.iter().all(|&byte| byte == 0) {
            return finish_ustar(reader);
        }
        if index == MAX_FILES {
            return Err("USTAR archive exceeds installation member limit".into());
        }
        if &header[257..265] != b"ustar\0\x30\x30" {
            return Err("Unsupported TAR header format".into());
        }
        let checksum = header[..148]
            .iter()
            .chain(&header[156..])
            .map(|&byte| u64::from(byte))
            .sum::<u64>()
            + 8 * u64::from(b' ');
        if octal(&header[148..156]) != Some(checksum) {
            return Err("Invalid USTAR header checksum".into());
        }
        let name = tar_text(&header[..100])?;
        let prefix = tar_text(&header[345..500])?;
        let name = if prefix.is_empty() {
            name.to_owned()
        } else {
            format!("{prefix}/{name}")
        };
        let directory = match header[156] {
            b'0' | 0 => false,
            b'5' => true,
            _ => return Err(format!("Unsupported archive member type for {name:?}")),
        };
        let size = octal(&header[124..136]).ok_or("Invalid USTAR member size")?;
        if directory && size != 0 {
            return Err(format!("Directory member has data: {name:?}"));
        }
        if directory && matches!(name.as_str(), "." | "./") {
            continue;
        }
        let relative = name.strip_prefix("./").unwrap_or(&name);
        let relative = if directory {
            relative.strip_suffix('/').unwrap_or(relative)
        } else {
            relative
        };
        if !safe_member(relative) {
            return Err(format!("Unsafe archive member {name:?}"));
        }
        let key = if case_fold {
            relative.to_ascii_lowercase()
        } else {
            relative.to_owned()
        };
        if !seen.insert(key) {
            return Err(format!("Duplicate archive path {name:?}"));
        }
        let output = destination.join(relative);
        if directory {
            fs::create_dir_all(output).map_err(io_error)?;
            continue;
        }
        total = total
            .checked_add(size)
            .filter(|&bytes| bytes <= MAX_PAYLOAD_BYTES)
            .ok_or("USTAR payload exceeds installation limit")?;
        fs::create_dir_all(
            output
                .parent()
                .expect("archive member has a staging parent"),
        )
        .map_err(io_error)?;
        let mut target = File::options()
            .write(true)
            .create_new(true)
            .open(output)
            .map_err(io_error)?;
        if io::copy(&mut reader.by_ref().take(size), &mut target).map_err(io_error)? != size {
            return Err(format!("Truncated USTAR member {name:?}"));
        }
        let padding = (BLOCK - (size % BLOCK as u64) as usize) % BLOCK;
        reader
            .read_exact(&mut header[..padding])
            .map_err(io_error)?;
        if header[..padding].iter().any(|&byte| byte != 0) {
            return Err(format!("Invalid USTAR member padding for {name:?}"));
        }
    }
    unreachable!("the USTAR entry loop stops at its explicit bound")
}

fn finish_ustar(reader: &mut impl Read) -> Result<(), String> {
    let mut block = [0_u8; BLOCK];
    reader.read_exact(&mut block).map_err(io_error)?;
    if block.iter().any(|&byte| byte != 0) {
        return Err("Missing second USTAR end block".into());
    }
    let mut padding = 0_usize;
    loop {
        let count = reader.read(&mut block).map_err(io_error)?;
        if count == 0 {
            return padding
                .is_multiple_of(BLOCK)
                .then_some(())
                .ok_or_else(|| "Incomplete USTAR block after the end marker".into());
        }
        padding += count;
        if padding > MAX_TAR_PADDING || block[..count].iter().any(|&byte| byte != 0) {
            return Err("Unexpected data after the USTAR end marker".into());
        }
    }
}

fn tar_text(field: &[u8]) -> Result<&str, String> {
    let end = field
        .iter()
        .position(|&byte| byte == 0)
        .unwrap_or(field.len());
    if field[end..].iter().any(|&byte| byte != 0) {
        return Err("Invalid USTAR name field".into());
    }
    std::str::from_utf8(&field[..end]).map_err(|_| "Invalid UTF-8 in USTAR name field".into())
}

fn octal(field: &[u8]) -> Option<u64> {
    let digits = std::str::from_utf8(field).ok()?.trim_matches([' ', '\0']);
    if !digits.bytes().all(|byte| matches!(byte, b'0'..=b'7')) {
        return None;
    }
    u64::from_str_radix(digits, 8).ok()
}

fn io_error(error: io::Error) -> String {
    error.to_string()
}

#[cfg(test)]
mod tests {
    use super::*;
    use flate2::{Compression, write::GzEncoder};
    use std::io::Write;

    fn append(raw: &mut Vec<u8>, name: &str, prefix: &str, kind: u8, payload: &[u8]) {
        let mut header = [0_u8; BLOCK];
        header[..name.len()].copy_from_slice(name.as_bytes());
        header[345..345 + prefix.len()].copy_from_slice(prefix.as_bytes());
        header[124..135].copy_from_slice(format!("{:011o}", payload.len()).as_bytes());
        header[148..156].fill(b' ');
        header[156] = kind;
        header[257..265].copy_from_slice(b"ustar\x0000");
        let checksum = header.iter().map(|&byte| u64::from(byte)).sum::<u64>();
        header[148..154].copy_from_slice(format!("{checksum:06o}").as_bytes());
        header[154] = 0;
        raw.extend_from_slice(&header);
        raw.extend_from_slice(payload);
        raw.resize(raw.len().next_multiple_of(BLOCK), 0);
    }

    #[test]
    fn ustar_reads_directory_and_prefixed_file() {
        let destination = tempfile::tempdir().unwrap();
        let mut raw = Vec::new();
        append(&mut raw, "prototype/", "", b'5', b"");
        append(&mut raw, "example.txt", "prototype", b'0', b"input");
        raw.extend([0; BLOCK * 2]);

        extract_ustar(&mut raw.as_slice(), destination.path(), false).unwrap();
        assert_eq!(
            fs::read(destination.path().join("prototype/example.txt")).unwrap(),
            b"input"
        );
    }

    #[test]
    fn ustar_rejects_bad_checksums_unsafe_members_and_nonzero_trailer() {
        let destination = tempfile::tempdir().unwrap();
        for (name, kind, expected) in [
            ("../escape", b'0', "Unsafe archive member"),
            ("linked", b'2', "Unsupported archive member type"),
        ] {
            let mut raw = Vec::new();
            append(&mut raw, name, "", kind, b"");
            raw.extend([0; BLOCK * 2]);
            assert!(
                extract_ustar(&mut raw.as_slice(), destination.path(), false)
                    .unwrap_err()
                    .contains(expected)
            );
        }
        let mut raw = Vec::new();
        append(&mut raw, "safe.txt", "", b'0', b"");
        raw[0] ^= 1;
        assert!(
            extract_ustar(&mut raw.as_slice(), destination.path(), false)
                .unwrap_err()
                .contains("checksum")
        );
        let mut trailer = vec![0; BLOCK * 2];
        trailer.push(1);
        assert!(
            extract_ustar(&mut trailer.as_slice(), destination.path(), false)
                .unwrap_err()
                .contains("after the USTAR end marker")
        );
    }

    #[test]
    fn ustar_rejects_case_aliases_when_using_macos_paths() {
        let destination = tempfile::tempdir().unwrap();
        let mut raw = Vec::new();
        append(&mut raw, "a", "", b'0', b"");
        append(&mut raw, "A", "", b'0', b"");
        assert!(
            extract_ustar(&mut raw.as_slice(), destination.path(), true)
                .unwrap_err()
                .contains("Duplicate archive path")
        );
    }

    #[test]
    fn gzip_footer_and_extra_compressed_data_are_checked() {
        let destination = tempfile::tempdir().unwrap();
        let archive = destination.path().join("payload.tar.gz");
        let mut encoder = GzEncoder::new(Vec::new(), Compression::fast());
        encoder.write_all(&[0; BLOCK * 2]).unwrap();
        let mut raw = encoder.finish().unwrap();
        fs::write(&archive, &raw).unwrap();
        extract(File::open(&archive).unwrap(), destination.path(), false).unwrap();

        raw.push(1);
        fs::write(&archive, &raw).unwrap();
        assert!(
            extract(File::open(&archive).unwrap(), destination.path(), false)
                .unwrap_err()
                .contains("after the package gzip stream")
        );

        raw.pop();
        let crc = raw.len() - 8;
        raw[crc] ^= 1;
        fs::write(&archive, &raw).unwrap();
        assert!(extract(File::open(&archive).unwrap(), destination.path(), false).is_err());
    }
}
