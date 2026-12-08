//! The connection's cryptography, all from audited libraries: X25519 for the key exchange, HKDF-SHA256 to derive
//! one key for each direction, ChaCha20-Poly1305 to encrypt and authenticate every datagram, and HMAC-SHA256 for the
//! server's address-proof cookie (mp/docs/security.md, "The connection").

use chacha20poly1305::aead::{Aead, KeyInit, Payload};
use chacha20poly1305::{ChaCha20Poly1305, Key, Nonce};
use hkdf::Hkdf;
use hmac::{Hmac, Mac};
use rand_core::{OsRng, RngCore};
use sha2::Sha256;
use x25519_dalek::{PublicKey, StaticSecret};

pub const PUBLIC_KEY_LENGTH: usize = 32;
pub const COOKIE_LENGTH: usize = 32;
/// what ChaCha20-Poly1305 adds to a message
pub const TAG_LENGTH: usize = 16;

/// One side's key pair for the exchange. The client makes one for each connection; the server keeps one.
pub struct KeyPair {
    secret: StaticSecret,
    pub public: [u8; PUBLIC_KEY_LENGTH],
}

impl KeyPair {
    pub fn generate() -> Self {
        let secret = StaticSecret::random_from_rng(OsRng);
        let public = PublicKey::from(&secret).to_bytes();
        Self { secret, public }
    }

    /// The pair a kept secret gives (a player's identity).
    pub fn from_secret(secret: [u8; 32]) -> Self {
        let secret = StaticSecret::from(secret);
        let public = PublicKey::from(&secret).to_bytes();
        Self { secret, public }
    }

    pub fn secret_bytes(&self) -> [u8; 32] {
        self.secret.to_bytes()
    }
}

/// A player's identity: a key pair its machine keeps, whose public half a server knows the player by. Nothing is
/// typed and nothing is sent that somebody else could use: what a connection carries is the public key and a proof
/// that only the secret's holder can make for that connection and that server.
pub const IDENTITY_PROOF_LENGTH: usize = 32;

/// The proof that the holder of one key of the exchange is talking, for `context` (the connection: the client's
/// key for it, the server's, the cookie). Each side makes it from its own secret and the other's public key; `None`
/// for a public key that gives a known secret.
pub fn identity_proof(
    own: &KeyPair,
    their_public: &[u8; PUBLIC_KEY_LENGTH],
    context: &[u8],
) -> Option<[u8; IDENTITY_PROOF_LENGTH]> {
    let shared = own.secret.diffie_hellman(&PublicKey::from(*their_public));
    if !shared.was_contributory() {
        return None;
    }
    let mut proof = [0u8; IDENTITY_PROOF_LENGTH];
    Hkdf::<Sha256>::new(Some(context), shared.as_bytes())
        .expand(b"sao identity proof", &mut proof)
        .ok()?;
    Some(proof)
}

/// Two proofs compared without telling, by the time it takes, where they differ.
pub fn same_proof(a: &[u8; IDENTITY_PROOF_LENGTH], b: &[u8; IDENTITY_PROOF_LENGTH]) -> bool {
    a.iter().zip(b).fold(0u8, |all, (x, y)| all | (x ^ y)) == 0
}

/// What a server calls an identity: 32 hex letters of its public key's hash, the same on every server.
pub fn identity_text(public: &[u8; PUBLIC_KEY_LENGTH]) -> String {
    use sha2::Digest;
    let mut hash = Sha256::new();
    hash.update(b"sao identity");
    hash.update(public);
    hash.finalize()[..16]
        .iter()
        .map(|byte| format!("{byte:02x}"))
        .collect()
}

/// The identity kept in a file (its 32 secret bytes), made and written there the first time. The file is the
/// player: who copies it is that player, and one that is lost can't be made again.
pub fn load_identity(path: &std::path::Path) -> std::io::Result<KeyPair> {
    if let Ok(bytes) = std::fs::read(path) {
        if let Ok(secret) = <[u8; 32]>::try_from(bytes.as_slice()) {
            return Ok(KeyPair::from_secret(secret));
        }
        return Err(std::io::Error::new(
            std::io::ErrorKind::InvalidData,
            "the identity file isn't 32 bytes",
        ));
    }
    let keys = KeyPair::generate();
    if let Some(folder) = path.parent() {
        std::fs::create_dir_all(folder)?;
    }
    let mut options = std::fs::OpenOptions::new();
    options.write(true).create_new(true);
    #[cfg(unix)]
    {
        use std::os::unix::fs::OpenOptionsExt;
        options.mode(0o600);
    }
    use std::io::Write;
    options.open(path)?.write_all(&keys.secret_bytes())?;
    Ok(keys)
}

/// The two keys of a connection: one for what the client sends, one for what the server sends.
#[derive(Clone)]
pub struct SessionKeys {
    client_to_server: [u8; 32],
    server_to_client: [u8; 32],
}

/// The keys both sides derive from the exchange, or `None` if the other side's public key is one that gives a
/// known secret (a low-order point).
pub fn derive_session_keys(
    own: &KeyPair,
    their_public: &[u8; PUBLIC_KEY_LENGTH],
    client_public: &[u8; PUBLIC_KEY_LENGTH],
    server_public: &[u8; PUBLIC_KEY_LENGTH],
) -> Option<SessionKeys> {
    let shared = own.secret.diffie_hellman(&PublicKey::from(*their_public));
    if !shared.was_contributory() {
        return None;
    }
    let mut salt = [0u8; PUBLIC_KEY_LENGTH * 2];
    salt[..PUBLIC_KEY_LENGTH].copy_from_slice(client_public);
    salt[PUBLIC_KEY_LENGTH..].copy_from_slice(server_public);
    let hkdf = Hkdf::<Sha256>::new(Some(&salt), shared.as_bytes());
    let mut keys = SessionKeys {
        client_to_server: [0; 32],
        server_to_client: [0; 32],
    };
    hkdf.expand(b"sao client to server", &mut keys.client_to_server)
        .ok()?;
    hkdf.expand(b"sao server to client", &mut keys.server_to_client)
        .ok()?;
    Some(keys)
}

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum Direction {
    ClientToServer,
    ServerToClient,
}

/// Encrypts in one direction and decrypts in the other.
pub struct Cipher {
    send: ChaCha20Poly1305,
    receive: ChaCha20Poly1305,
}

impl Cipher {
    /// `sending` is the direction this side sends in
    pub fn new(keys: &SessionKeys, sending: Direction) -> Self {
        let client = ChaCha20Poly1305::new(Key::from_slice(&keys.client_to_server));
        let server = ChaCha20Poly1305::new(Key::from_slice(&keys.server_to_client));
        match sending {
            Direction::ClientToServer => Self {
                send: client,
                receive: server,
            },
            Direction::ServerToClient => Self {
                send: server,
                receive: client,
            },
        }
    }

    /// `sequence` must never repeat for one key: it's the datagram's number
    pub fn seal(&self, sequence: u64, header: &[u8], plain: &[u8]) -> Vec<u8> {
        self.send
            .encrypt(
                &nonce(sequence),
                Payload {
                    msg: plain,
                    aad: header,
                },
            )
            .expect("ChaCha20-Poly1305 encrypts any message of a datagram's size")
    }

    /// `None` if the datagram wasn't made with this connection's key, or was changed on the way
    pub fn open(&self, sequence: u64, header: &[u8], sealed: &[u8]) -> Option<Vec<u8>> {
        self.receive
            .decrypt(
                &nonce(sequence),
                Payload {
                    msg: sealed,
                    aad: header,
                },
            )
            .ok()
    }
}

fn nonce(sequence: u64) -> Nonce {
    let mut bytes = [0u8; 12];
    bytes[4..].copy_from_slice(&sequence.to_le_bytes());
    Nonce::from(bytes)
}

/// The server's proof that a client receives at the address it claims: a keyed hash of the address, the client's
/// public key and the time, which the server can check later without having kept anything.
pub struct CookieSecret {
    key: [u8; 32],
}

impl CookieSecret {
    pub fn generate() -> Self {
        let mut key = [0u8; 32];
        OsRng.fill_bytes(&mut key);
        Self { key }
    }

    fn mac(
        &self,
        address: &[u8],
        client_public: &[u8; PUBLIC_KEY_LENGTH],
        time: u32,
    ) -> Hmac<Sha256> {
        let mut mac = <Hmac<Sha256> as Mac>::new_from_slice(&self.key)
            .expect("HMAC takes a key of any length");
        mac.update(&(address.len() as u32).to_le_bytes());
        mac.update(address);
        mac.update(client_public);
        mac.update(&time.to_le_bytes());
        mac
    }

    pub fn make(
        &self,
        address: &[u8],
        client_public: &[u8; PUBLIC_KEY_LENGTH],
        time: u32,
    ) -> [u8; COOKIE_LENGTH] {
        self.mac(address, client_public, time)
            .finalize()
            .into_bytes()
            .into()
    }

    /// compared in constant time
    pub fn check(
        &self,
        address: &[u8],
        client_public: &[u8; PUBLIC_KEY_LENGTH],
        time: u32,
        cookie: &[u8; COOKIE_LENGTH],
    ) -> bool {
        self.mac(address, client_public, time)
            .verify_slice(cookie)
            .is_ok()
    }
}

pub fn random_u32() -> u32 {
    OsRng.next_u32()
}

#[cfg(test)]
mod tests {
    use super::*;

    fn pair() -> (Cipher, Cipher) {
        let client = KeyPair::generate();
        let server = KeyPair::generate();
        let client_keys =
            derive_session_keys(&client, &server.public, &client.public, &server.public).unwrap();
        let server_keys =
            derive_session_keys(&server, &client.public, &client.public, &server.public).unwrap();
        (
            Cipher::new(&client_keys, Direction::ClientToServer),
            Cipher::new(&server_keys, Direction::ServerToClient),
        )
    }

    #[test]
    fn both_sides_derive_the_same_keys() {
        let (client, server) = pair();
        let sealed = client.seal(1, b"header", b"hello");
        assert_eq!(
            server.open(1, b"header", &sealed).as_deref(),
            Some(&b"hello"[..])
        );
        let sealed = server.seal(9, b"h", b"welcome");
        assert_eq!(
            client.open(9, b"h", &sealed).as_deref(),
            Some(&b"welcome"[..])
        );
    }

    #[test]
    fn a_changed_datagram_is_refused() {
        let (client, server) = pair();
        let mut sealed = client.seal(1, b"header", b"hello");
        assert!(
            server.open(2, b"header", &sealed).is_none(),
            "another number"
        );
        assert!(
            server.open(1, b"other", &sealed).is_none(),
            "another header"
        );
        sealed[0] ^= 1;
        assert!(
            server.open(1, b"header", &sealed).is_none(),
            "a changed byte"
        );
    }

    #[test]
    fn a_side_cannot_read_its_own_direction() {
        let (client, _server) = pair();
        let sealed = client.seal(1, b"", b"hello");
        assert!(client.open(1, b"", &sealed).is_none());
    }

    #[test]
    fn a_low_order_key_is_refused() {
        let own = KeyPair::generate();
        assert!(derive_session_keys(&own, &[0u8; 32], &[0u8; 32], &own.public).is_none());
    }

    #[test]
    fn a_cookie_holds_for_its_address_key_and_time_only() {
        let secret = CookieSecret::generate();
        let key = [7u8; 32];
        let cookie = secret.make(b"1.2.3.4:5", &key, 100);
        assert!(secret.check(b"1.2.3.4:5", &key, 100, &cookie));
        assert!(!secret.check(b"1.2.3.4:6", &key, 100, &cookie));
        assert!(!secret.check(b"1.2.3.4:5", &[8u8; 32], 100, &cookie));
        assert!(!secret.check(b"1.2.3.4:5", &key, 101, &cookie));
        assert!(!CookieSecret::generate().check(b"1.2.3.4:5", &key, 100, &cookie));
    }
}
