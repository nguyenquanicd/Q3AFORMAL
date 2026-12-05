//! Small dependency-free SHA-256 implementation for portable artifact identity.

use std::fmt;
use std::io::{self, Read};

const INITIAL_STATE: [u32; 8] = [
    0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19,
];

const ROUND_CONSTANTS: [u32; 64] = [
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2,
];

const MAX_INPUT_BYTES: u64 = u64::MAX / 8;

#[derive(Debug)]
pub enum HashError {
    LengthOverflow,
    Io(io::Error),
    InputEndedBeforeDeclaredSize,
    InputHasUnexpectedTrailingBytes,
}

impl fmt::Display for HashError {
    fn fmt(&self, formatter: &mut fmt::Formatter<'_>) -> fmt::Result {
        match self {
            Self::LengthOverflow => {
                formatter.write_str("SHA-256 input exceeds the standard length limit")
            }
            Self::Io(error) => write!(formatter, "SHA-256 input read failed: {error}"),
            Self::InputEndedBeforeDeclaredSize => {
                formatter.write_str("SHA-256 input ended before the declared size")
            }
            Self::InputHasUnexpectedTrailingBytes => {
                formatter.write_str("SHA-256 input does not match the declared size")
            }
        }
    }
}

impl std::error::Error for HashError {
    fn source(&self) -> Option<&(dyn std::error::Error + 'static)> {
        match self {
            Self::Io(error) => Some(error),
            _ => None,
        }
    }
}

#[derive(Clone, Debug)]
pub struct Sha256 {
    state: [u32; 8],
    block: [u8; 64],
    buffered: usize,
    total_bytes: u64,
}

impl Default for Sha256 {
    fn default() -> Self {
        Self::new()
    }
}

impl Sha256 {
    pub const fn new() -> Self {
        Self {
            state: INITIAL_STATE,
            block: [0; 64],
            buffered: 0,
            total_bytes: 0,
        }
    }

    /// Feed another byte slice. Inputs that cannot be represented by the
    /// standard's 64-bit bit-length field are rejected rather than wrapped.
    pub fn update(&mut self, mut input: &[u8]) -> Result<(), HashError> {
        let incoming = u64::try_from(input.len()).map_err(|_| HashError::LengthOverflow)?;
        let total = self
            .total_bytes
            .checked_add(incoming)
            .filter(|value| *value <= MAX_INPUT_BYTES)
            .ok_or(HashError::LengthOverflow)?;
        self.total_bytes = total;

        if self.buffered != 0 {
            let needed = 64 - self.buffered;
            let count = needed.min(input.len());
            self.block[self.buffered..self.buffered + count].copy_from_slice(&input[..count]);
            self.buffered += count;
            input = &input[count..];
            if self.buffered == 64 {
                compress(&mut self.state, &self.block);
                self.buffered = 0;
            } else {
                return Ok(());
            }
        }

        while input.len() >= 64 {
            let (block, remainder) = input.split_at(64);
            let mut complete = [0_u8; 64];
            complete.copy_from_slice(block);
            compress(&mut self.state, &complete);
            input = remainder;
        }

        self.block[..input.len()].copy_from_slice(input);
        self.buffered = input.len();
        Ok(())
    }

    pub fn finalize(mut self) -> [u8; 32] {
        let bit_length = self.total_bytes * 8;
        self.block[self.buffered] = 0x80;
        self.buffered += 1;
        if self.buffered > 56 {
            self.block[self.buffered..].fill(0);
            compress(&mut self.state, &self.block);
            self.block = [0; 64];
            self.buffered = 0;
        }
        self.block[self.buffered..56].fill(0);
        self.block[56..64].copy_from_slice(&bit_length.to_be_bytes());
        compress(&mut self.state, &self.block);

        let mut digest = [0_u8; 32];
        for (index, word) in self.state.iter().enumerate() {
            let start = index * 4;
            digest[start..start + 4].copy_from_slice(&word.to_be_bytes());
        }
        digest
    }
}

fn compress(state: &mut [u32; 8], block: &[u8; 64]) {
    let mut schedule = [0_u32; 64];
    for (index, word) in schedule.iter_mut().take(16).enumerate() {
        let offset = index * 4;
        *word = u32::from_be_bytes([
            block[offset],
            block[offset + 1],
            block[offset + 2],
            block[offset + 3],
        ]);
    }
    for index in 16..64 {
        let x = schedule[index - 15];
        let y = schedule[index - 2];
        let small_sigma_0 = x.rotate_right(7) ^ x.rotate_right(18) ^ (x >> 3);
        let small_sigma_1 = y.rotate_right(17) ^ y.rotate_right(19) ^ (y >> 10);
        schedule[index] = schedule[index - 16]
            .wrapping_add(small_sigma_0)
            .wrapping_add(schedule[index - 7])
            .wrapping_add(small_sigma_1);
    }

    let [mut a, mut b, mut c, mut d, mut e, mut f, mut g, mut h] = *state;
    for index in 0..64 {
        let big_sigma_1 = e.rotate_right(6) ^ e.rotate_right(11) ^ e.rotate_right(25);
        let choose = (e & f) ^ (!e & g);
        let first = h
            .wrapping_add(big_sigma_1)
            .wrapping_add(choose)
            .wrapping_add(ROUND_CONSTANTS[index])
            .wrapping_add(schedule[index]);
        let big_sigma_0 = a.rotate_right(2) ^ a.rotate_right(13) ^ a.rotate_right(22);
        let majority = (a & b) ^ (a & c) ^ (b & c);
        let second = big_sigma_0.wrapping_add(majority);
        h = g;
        g = f;
        f = e;
        e = d.wrapping_add(first);
        d = c;
        c = b;
        b = a;
        a = first.wrapping_add(second);
    }
    state[0] = state[0].wrapping_add(a);
    state[1] = state[1].wrapping_add(b);
    state[2] = state[2].wrapping_add(c);
    state[3] = state[3].wrapping_add(d);
    state[4] = state[4].wrapping_add(e);
    state[5] = state[5].wrapping_add(f);
    state[6] = state[6].wrapping_add(g);
    state[7] = state[7].wrapping_add(h);
}

pub fn sha256_digest(input: &[u8]) -> Result<[u8; 32], HashError> {
    let mut hasher = Sha256::new();
    hasher.update(input)?;
    Ok(hasher.finalize())
}

pub fn sha256_hex(input: &[u8]) -> Result<String, HashError> {
    let digest = sha256_digest(input)?;
    Ok(hex_digest(&digest))
}

pub fn sha256_reader<R: Read>(mut input: R) -> Result<String, HashError> {
    let mut hasher = Sha256::new();
    let mut buffer = [0_u8; 64 * 1024];
    loop {
        match input.read(&mut buffer) {
            Ok(0) => break,
            Ok(count) => hasher.update(&buffer[..count])?,
            Err(error) if error.kind() == io::ErrorKind::Interrupted => continue,
            Err(error) => return Err(HashError::Io(error)),
        }
    }
    Ok(hex_digest(&hasher.finalize()))
}

pub fn sha256_reader_exact<R: Read>(
    mut input: R,
    expected_bytes: u64,
) -> Result<String, HashError> {
    if expected_bytes > MAX_INPUT_BYTES {
        return Err(HashError::LengthOverflow);
    }
    let mut hasher = Sha256::new();
    let mut remaining = expected_bytes;
    let mut buffer = [0_u8; 64 * 1024];
    while remaining != 0 {
        let count = usize::try_from(remaining.min(buffer.len() as u64))
            .map_err(|_| HashError::LengthOverflow)?;
        match input.read(&mut buffer[..count]) {
            Ok(0) => return Err(HashError::InputEndedBeforeDeclaredSize),
            Ok(read) => {
                hasher.update(&buffer[..read])?;
                remaining -= read as u64;
            }
            Err(error) if error.kind() == io::ErrorKind::Interrupted => continue,
            Err(error) => return Err(HashError::Io(error)),
        }
    }
    let mut extra = [0_u8; 1];
    loop {
        match input.read(&mut extra) {
            Ok(0) => break,
            Ok(_) => return Err(HashError::InputHasUnexpectedTrailingBytes),
            Err(error) if error.kind() == io::ErrorKind::Interrupted => continue,
            Err(error) => return Err(HashError::Io(error)),
        }
    }
    Ok(hex_digest(&hasher.finalize()))
}

fn hex_digest(digest: &[u8; 32]) -> String {
    const HEX: &[u8; 16] = b"0123456789abcdef";
    let mut output = String::with_capacity(64);
    for byte in digest {
        output.push(HEX[usize::from(byte >> 4)] as char);
        output.push(HEX[usize::from(byte & 0x0f)] as char);
    }
    output
}

#[cfg(test)]
mod tests {
    use super::{HashError, Sha256, sha256_hex, sha256_reader, sha256_reader_exact};
    use std::io::{self, Cursor, Read};

    #[test]
    fn matches_standard_empty_abc_and_multiblock_vectors() {
        assert_eq!(
            sha256_hex(b"").unwrap(),
            "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"
        );
        assert_eq!(
            sha256_hex(b"abc").unwrap(),
            "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"
        );
        assert_eq!(
            sha256_hex(b"abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq").unwrap(),
            "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1"
        );
    }

    #[test]
    fn handles_one_million_bytes_and_arbitrary_update_boundaries() {
        let million_a = vec![b'a'; 1_000_000];
        assert_eq!(
            sha256_hex(&million_a).unwrap(),
            "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0"
        );

        let bytes: Vec<_> = (0..=255).cycle().take(4097).collect();
        let expected = sha256_hex(&bytes).unwrap();
        let mut hasher = Sha256::new();
        for chunk in bytes.chunks(37) {
            hasher.update(chunk).unwrap();
        }
        let actual = hasher.finalize();
        let mut rendered = String::new();
        for byte in actual {
            use std::fmt::Write as _;
            write!(rendered, "{byte:02x}").unwrap();
        }
        assert_eq!(rendered, expected);
    }

    #[test]
    fn streams_chunks_and_enforces_an_exact_declared_size() {
        let bytes: Vec<_> = (0..=255).cycle().take(170_003).collect();
        let expected = sha256_hex(&bytes).unwrap();
        assert_eq!(sha256_reader(Cursor::new(&bytes)).unwrap(), expected);
        assert_eq!(
            sha256_reader_exact(Cursor::new(&bytes), bytes.len() as u64).unwrap(),
            expected
        );
        assert!(matches!(
            sha256_reader_exact(Cursor::new(&bytes[..10]), 11),
            Err(HashError::InputEndedBeforeDeclaredSize)
        ));
        assert!(matches!(
            sha256_reader_exact(Cursor::new(&bytes), bytes.len() as u64 - 1),
            Err(HashError::InputHasUnexpectedTrailingBytes)
        ));
    }

    #[test]
    fn reader_retries_interrupted_reads() {
        struct InterruptOnce {
            first: bool,
            data: Cursor<Vec<u8>>,
        }
        impl Read for InterruptOnce {
            fn read(&mut self, output: &mut [u8]) -> io::Result<usize> {
                if self.first {
                    self.first = false;
                    return Err(io::ErrorKind::Interrupted.into());
                }
                self.data.read(output)
            }
        }
        let reader = InterruptOnce {
            first: true,
            data: Cursor::new(b"retry-safe".to_vec()),
        };
        assert_eq!(
            sha256_reader(reader).unwrap(),
            sha256_hex(b"retry-safe").unwrap()
        );
    }
}
