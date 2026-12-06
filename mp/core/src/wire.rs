//! Reading and writing the bytes of a datagram. Every read is bounds-checked and returns an error instead of
//! panicking: what comes from the network is never trusted (mp/docs/security.md).

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum WireError {
    /// the datagram ended before the field did
    Truncated,
    /// a field held a value its type doesn't have
    Invalid,
}

pub type WireResult<T> = Result<T, WireError>;

#[derive(Default)]
pub struct Writer {
    buffer: Vec<u8>,
}

impl Writer {
    pub fn new() -> Self {
        Self {
            buffer: Vec::with_capacity(256),
        }
    }

    pub fn len(&self) -> usize {
        self.buffer.len()
    }

    pub fn is_empty(&self) -> bool {
        self.buffer.is_empty()
    }

    pub fn as_slice(&self) -> &[u8] {
        &self.buffer
    }

    pub fn into_vec(self) -> Vec<u8> {
        self.buffer
    }

    pub fn u8(&mut self, value: u8) {
        self.buffer.push(value);
    }

    pub fn u16(&mut self, value: u16) {
        self.buffer.extend_from_slice(&value.to_le_bytes());
    }

    pub fn u32(&mut self, value: u32) {
        self.buffer.extend_from_slice(&value.to_le_bytes());
    }

    pub fn u64(&mut self, value: u64) {
        self.buffer.extend_from_slice(&value.to_le_bytes());
    }

    pub fn f32(&mut self, value: f32) {
        self.buffer.extend_from_slice(&value.to_le_bytes());
    }

    pub fn bytes(&mut self, value: &[u8]) {
        self.buffer.extend_from_slice(value);
    }

    /// a string of at most 255 bytes, with its length first; a longer one is cut at a character boundary
    pub fn short_string(&mut self, value: &str) {
        let mut end = value.len().min(255);
        while !value.is_char_boundary(end) {
            end -= 1;
        }
        self.u8(end as u8);
        self.bytes(&value.as_bytes()[..end]);
    }
}

pub struct Reader<'a> {
    buffer: &'a [u8],
    position: usize,
}

impl<'a> Reader<'a> {
    pub fn new(buffer: &'a [u8]) -> Self {
        Self {
            buffer,
            position: 0,
        }
    }

    pub fn remaining(&self) -> usize {
        self.buffer.len() - self.position
    }

    pub fn is_empty(&self) -> bool {
        self.remaining() == 0
    }

    pub fn bytes(&mut self, length: usize) -> WireResult<&'a [u8]> {
        if self.remaining() < length {
            return Err(WireError::Truncated);
        }
        let slice = &self.buffer[self.position..self.position + length];
        self.position += length;
        Ok(slice)
    }

    pub fn array<const N: usize>(&mut self) -> WireResult<[u8; N]> {
        let mut array = [0u8; N];
        array.copy_from_slice(self.bytes(N)?);
        Ok(array)
    }

    pub fn rest(&mut self) -> &'a [u8] {
        let slice = &self.buffer[self.position..];
        self.position = self.buffer.len();
        slice
    }

    pub fn u8(&mut self) -> WireResult<u8> {
        Ok(self.bytes(1)?[0])
    }

    pub fn u16(&mut self) -> WireResult<u16> {
        Ok(u16::from_le_bytes(self.array()?))
    }

    pub fn u32(&mut self) -> WireResult<u32> {
        Ok(u32::from_le_bytes(self.array()?))
    }

    pub fn u64(&mut self) -> WireResult<u64> {
        Ok(u64::from_le_bytes(self.array()?))
    }

    pub fn f32(&mut self) -> WireResult<f32> {
        Ok(f32::from_le_bytes(self.array()?))
    }

    pub fn short_string(&mut self) -> WireResult<String> {
        let length = self.u8()? as usize;
        let bytes = self.bytes(length)?;
        String::from_utf8(bytes.to_vec()).map_err(|_| WireError::Invalid)
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn round_trip() {
        let mut writer = Writer::new();
        writer.u8(7);
        writer.u16(65_000);
        writer.u32(4_000_000_000);
        writer.u64(u64::MAX - 1);
        writer.f32(-1.5);
        writer.short_string("Grove");
        let bytes = writer.into_vec();
        let mut reader = Reader::new(&bytes);
        assert_eq!(reader.u8(), Ok(7));
        assert_eq!(reader.u16(), Ok(65_000));
        assert_eq!(reader.u32(), Ok(4_000_000_000));
        assert_eq!(reader.u64(), Ok(u64::MAX - 1));
        assert_eq!(reader.f32(), Ok(-1.5));
        assert_eq!(reader.short_string().as_deref(), Ok("Grove"));
        assert!(reader.is_empty());
    }

    #[test]
    fn truncated_is_an_error() {
        let mut reader = Reader::new(&[1, 2, 3]);
        assert_eq!(reader.u32(), Err(WireError::Truncated));
        let mut reader = Reader::new(&[5, b'a']);
        assert_eq!(reader.short_string(), Err(WireError::Truncated));
    }

    #[test]
    fn a_long_string_is_cut_at_a_character() {
        let long = "é".repeat(200); // 400 bytes
        let mut writer = Writer::new();
        writer.short_string(&long);
        let bytes = writer.into_vec();
        let text = Reader::new(&bytes).short_string().unwrap();
        assert_eq!(text.len(), 254);
    }
}
