//! The directory of games (mp/README.md, The launcher and the directory).
//!
//! A **game** is what a player picks in the launcher: a title, a line, a picture, an author. Behind it are the
//! **parties**: the game servers running it now, each of which says so every few seconds (`/v1/announce`) with how
//! many players it has. A player never sees an address: the launcher asks to join a game and is given the party to
//! go to (`/v1/games/<id>/join`).
//!
//! Nothing here is trusted by a game server or by a game: the directory only says where to go. What it is told is
//! checked: a game is changed and announced only with its key (given once, when it is made; its hash is what is
//! kept), texts and pictures are bounded, and each address may only do so much in a minute.
//!
//! [`Directory::handle`] is the whole service, with no socket in it: the program (main.rs) reads requests and
//! writes what it answers.

use std::collections::{BTreeMap, HashMap};
use std::fs;
use std::io;
use std::net::IpAddr;
use std::path::{Path, PathBuf};

use rand_core::{OsRng, RngCore};
use serde::{Deserialize, Serialize};
use serde_json::{json, Value};
use sha2::{Digest, Sha256};

/// what a game may be filed under; the launcher names them in the player's language
pub const GENRES: [&str; 6] = ["race", "chase", "roleplay", "combat", "fun", "freeroam"];
/// a party that hasn't said anything for this long is gone
pub const PARTY_LIFE_MS: u64 = 30_000;
pub const MAX_JSON: usize = 16 * 1024;
pub const MAX_PICTURE: usize = 2 * 1024 * 1024;
pub const MAX_PICTURE_WIDTH: u32 = 1920;
pub const MIN_PICTURE_WIDTH: u32 = 640;
const MAX_GAMES: usize = 10_000;
const MAX_PARTIES_PER_GAME: usize = 64;
/// each address, a minute: games made, and everything else that writes
const GAMES_A_MINUTE: u32 = 5;
const WRITES_A_MINUTE: u32 = 240;

#[derive(Clone, Serialize, Deserialize)]
pub struct Game {
    pub id: String,
    pub title: String,
    pub tagline: String,
    pub description: String,
    pub genre: String,
    pub tags: Vec<String>,
    pub author: String,
    /// the hash of its key, in hexadecimal: the key itself is only ever in its maker's hands
    pub key_hash: String,
    /// shown in the catalogue; false until approved when the directory reviews what is made
    pub listed: bool,
    /// seconds since 1970
    pub created: u64,
    pub updated: u64,
    /// its picture's file in the directory's folder, and how many times it was changed (so a launcher that kept
    /// the old one asks again)
    pub picture: Option<String>,
    pub picture_version: u32,
}

#[derive(Clone)]
struct Party {
    address: String,
    players: u32,
    capacity: u32,
    protocol: u32,
    seen_ms: u64,
}

/// a game's texts as they are given: title, tagline, description, genre, tags, author
type Fields = (String, String, String, String, Vec<String>, String);

pub struct Response {
    pub status: u16,
    pub content_type: &'static str,
    pub body: Vec<u8>,
}

impl Response {
    fn json(status: u16, value: Value) -> Self {
        Response {
            status,
            content_type: "application/json",
            body: value.to_string().into_bytes(),
        }
    }
    fn error(status: u16, what: &str) -> Self {
        Self::json(status, json!({ "error": what }))
    }
    pub fn text(&self) -> String {
        String::from_utf8_lossy(&self.body).into_owned()
    }
    pub fn value(&self) -> Value {
        serde_json::from_slice(&self.body).unwrap_or(Value::Null)
    }
}

pub struct Request<'a> {
    pub method: &'a str,
    /// with no query
    pub path: &'a str,
    pub body: &'a [u8],
    /// `Authorization: Bearer <this>`
    pub bearer: Option<&'a str>,
    pub from: IpAddr,
    /// milliseconds since 1970
    pub now_ms: u64,
}

pub struct Directory {
    folder: PathBuf,
    games: BTreeMap<String, Game>,
    parties: HashMap<String, Vec<Party>>,
    /// games are hidden until approved with the administrator's key
    pub review: bool,
    /// the administrator's key: approves and removes games. None: nobody can.
    pub admin: Option<String>,
    /// what each address did in the minute that began at `.0`: games made, writes
    recent: HashMap<IpAddr, (u64, u32, u32)>,
}

fn hash(key: &str) -> String {
    Sha256::digest(key.as_bytes())
        .iter()
        .map(|byte| format!("{byte:02x}"))
        .collect()
}

fn new_key() -> String {
    let mut bytes = [0u8; 24];
    OsRng.fill_bytes(&mut bytes);
    bytes.iter().map(|byte| format!("{byte:02x}")).collect()
}

/// A text of a game, as it is kept: trimmed, of a bounded length, with no control character.
fn text(value: Option<&Value>, name: &str, least: usize, most: usize) -> Result<String, String> {
    let text = value.and_then(Value::as_str).unwrap_or("").trim();
    let length = text.chars().count();
    if length < least || length > most {
        return Err(format!("{name}: {least} to {most} characters"));
    }
    if text.chars().any(|c| c.is_control() && c != '\n') {
        return Err(format!("{name}: no control characters"));
    }
    Ok(text.to_string())
}

fn tags(value: Option<&Value>) -> Result<Vec<String>, String> {
    let Some(list) = value.and_then(Value::as_array) else {
        return Ok(Vec::new());
    };
    if list.len() > 5 {
        return Err("tags: five at most".into());
    }
    list.iter()
        .map(|tag| text(Some(tag), "tag", 1, 20))
        .collect()
}

/// `Course de rue !` is `course-de-rue`.
fn slug(title: &str) -> String {
    let mut slug = String::new();
    for c in title.to_lowercase().chars() {
        if c.is_ascii_alphanumeric() {
            slug.push(c);
        } else if !slug.ends_with('-') && !slug.is_empty() {
            slug.push('-');
        }
    }
    let slug = slug.trim_matches('-').to_string();
    if slug.is_empty() {
        "game".into()
    } else {
        slug
    }
}

/// What a picture is and its size, read from its first bytes: a PNG or a JPEG, or nothing we take.
pub fn picture_size(bytes: &[u8]) -> Option<(&'static str, u32, u32)> {
    if bytes.len() >= 24 && bytes.starts_with(b"\x89PNG\r\n\x1a\n") && &bytes[12..16] == b"IHDR" {
        let number = |at: usize| u32::from_be_bytes(bytes[at..at + 4].try_into().unwrap());
        return Some(("png", number(16), number(20)));
    }
    if bytes.starts_with(&[0xff, 0xd8]) {
        let mut at = 2;
        while at + 9 < bytes.len() {
            if bytes[at] != 0xff {
                return None;
            }
            let marker = bytes[at + 1];
            let length = u16::from_be_bytes([bytes[at + 2], bytes[at + 3]]) as usize;
            // the frames that say the size; the others are skipped
            if matches!(marker, 0xc0..=0xc3 | 0xc5..=0xc7 | 0xc9..=0xcb | 0xcd..=0xcf) {
                let height = u16::from_be_bytes([bytes[at + 5], bytes[at + 6]]) as u32;
                let width = u16::from_be_bytes([bytes[at + 7], bytes[at + 8]]) as u32;
                return Some(("jpg", width, height));
            }
            if length < 2 {
                return None;
            }
            at += 2 + length;
        }
    }
    None
}

impl Directory {
    /// Opens the directory kept in `folder` (made if it isn't there): `games.json` and the pictures.
    pub fn open(folder: &Path) -> io::Result<Self> {
        fs::create_dir_all(folder)?;
        let games = match fs::read(folder.join("games.json")) {
            Ok(bytes) => serde_json::from_slice::<Vec<Game>>(&bytes)
                .map_err(|error| io::Error::new(io::ErrorKind::InvalidData, error))?,
            Err(error) if error.kind() == io::ErrorKind::NotFound => Vec::new(),
            Err(error) => return Err(error),
        };
        Ok(Directory {
            folder: folder.to_path_buf(),
            games: games
                .into_iter()
                .map(|game| (game.id.clone(), game))
                .collect(),
            parties: HashMap::new(),
            review: false,
            admin: None,
            recent: HashMap::new(),
        })
    }

    /// Written beside and renamed, so a stop in the middle leaves the old file whole.
    fn save(&self) -> io::Result<()> {
        let games: Vec<&Game> = self.games.values().collect();
        let beside = self.folder.join("games.json.new");
        fs::write(&beside, serde_json::to_vec_pretty(&games)?)?;
        fs::rename(beside, self.folder.join("games.json"))
    }

    fn is_admin(&self, bearer: Option<&str>) -> bool {
        matches!((&self.admin, bearer), (Some(admin), Some(given)) if hash(admin) == hash(given))
    }

    fn holds(&self, id: &str, key: Option<&str>) -> bool {
        matches!((self.games.get(id), key), (Some(game), Some(key)) if game.key_hash == hash(key))
    }

    /// Whether this address may still write this minute; a game made counts as both.
    fn allowed(&mut self, from: IpAddr, now_ms: u64, making: bool) -> bool {
        let minute = now_ms / 60_000;
        if self.recent.len() > 100_000 {
            self.recent.retain(|_, (at, _, _)| *at == minute);
        }
        let entry = self.recent.entry(from).or_insert((minute, 0, 0));
        if entry.0 != minute {
            *entry = (minute, 0, 0);
        }
        if entry.2 >= WRITES_A_MINUTE || (making && entry.1 >= GAMES_A_MINUTE) {
            return false;
        }
        entry.2 += 1;
        entry.1 += making as u32;
        true
    }

    fn live(&self, id: &str, now_ms: u64) -> Vec<&Party> {
        self.parties
            .get(id)
            .map(|parties| {
                parties
                    .iter()
                    .filter(|party| now_ms.saturating_sub(party.seen_ms) < PARTY_LIFE_MS)
                    .collect()
            })
            .unwrap_or_default()
    }

    fn shown(&self, game: &Game, now_ms: u64, whole: bool) -> Value {
        let parties = self.live(&game.id, now_ms);
        let mut protocols: Vec<u32> = parties.iter().map(|party| party.protocol).collect();
        protocols.sort_unstable();
        protocols.dedup();
        let mut value = json!({
            "id": game.id, "title": game.title, "tagline": game.tagline, "genre": game.genre, "tags": game.tags,
            "author": game.author, "updated": game.updated, "listed": game.listed,
            "players": parties.iter().map(|party| party.players).sum::<u32>(),
            "capacity": parties.iter().map(|party| party.capacity).sum::<u32>(),
            "parties": parties.len(), "protocols": protocols,
            "picture": game.picture.as_ref().map(|_| format!("/v1/games/{}/picture?v={}", game.id, game.picture_version)),
        });
        if whole {
            value["description"] = json!(game.description);
            value["created"] = json!(game.created);
        }
        value
    }

    fn fields(&self, body: &[u8]) -> Result<Fields, String> {
        let value: Value = serde_json::from_slice(body).map_err(|_| "not JSON".to_string())?;
        let genre = value.get("genre").and_then(Value::as_str).unwrap_or("");
        if !GENRES.contains(&genre) {
            return Err(format!("genre: one of {}", GENRES.join(", ")));
        }
        Ok((
            text(value.get("title"), "title", 3, 32)?,
            text(value.get("tagline"), "tagline", 0, 80)?,
            text(value.get("description"), "description", 0, 2000)?,
            genre.to_string(),
            tags(value.get("tags"))?,
            text(value.get("author"), "author", 2, 24)?,
        ))
    }

    pub fn handle(&mut self, request: &Request) -> Response {
        let Request {
            method,
            path,
            body,
            bearer,
            from,
            now_ms,
        } = *request;
        let parts: Vec<&str> = path.trim_matches('/').split('/').collect();
        let writes = method != "GET";
        let picture = writes && parts.len() == 4 && parts[3] == "picture";
        if body.len() > if picture { MAX_PICTURE } else { MAX_JSON } {
            return Response::error(413, "too large");
        }
        if writes && !self.allowed(from, now_ms, method == "POST" && parts == ["v1", "games"]) {
            return Response::error(429, "too many requests, wait a minute");
        }
        let seconds = now_ms / 1000;
        match (method, &parts[..]) {
            ("GET", ["v1", "health"]) => {
                Response::json(200, json!({ "ok": true, "games": self.games.len() }))
            }
            ("GET", ["v1", "games"]) => {
                let mut games: Vec<Value> = self
                    .games
                    .values()
                    .filter(|game| game.listed)
                    .map(|game| self.shown(game, now_ms, false))
                    .collect();
                // the fullest first, then the newest
                games.sort_by_key(|game| {
                    (
                        std::cmp::Reverse(game["players"].as_u64()),
                        std::cmp::Reverse(game["updated"].as_u64()),
                    )
                });
                Response::json(200, json!({ "games": games, "genres": GENRES }))
            }
            ("POST", ["v1", "games"]) => {
                if self.games.len() >= MAX_GAMES {
                    return Response::error(507, "the directory is full");
                }
                let (title, tagline, description, genre, tags, author) = match self.fields(body) {
                    Ok(fields) => fields,
                    Err(error) => return Response::error(400, &error),
                };
                let base = slug(&title);
                let mut id = base.clone();
                let mut number = 2;
                while self.games.contains_key(&id) {
                    id = format!("{base}-{number}");
                    number += 1;
                }
                let key = new_key();
                let game = Game {
                    id: id.clone(),
                    title,
                    tagline,
                    description,
                    genre,
                    tags,
                    author,
                    key_hash: hash(&key),
                    listed: !self.review,
                    created: seconds,
                    updated: seconds,
                    picture: None,
                    picture_version: 0,
                };
                self.games.insert(id.clone(), game);
                if let Err(error) = self.save() {
                    self.games.remove(&id);
                    return Response::error(500, &format!("can't keep it: {error}"));
                }
                Response::json(201, json!({ "id": id, "key": key, "listed": !self.review }))
            }
            ("POST", ["v1", "announce"]) => self.announce(body, from, now_ms),
            (_, ["v1", "games", id, rest @ ..]) => {
                let id = *id;
                let Some(game) = self.games.get(id).cloned() else {
                    return Response::error(404, "no such game");
                };
                let mine = self.holds(id, bearer);
                let admin = self.is_admin(bearer);
                match (method, rest) {
                    // one that isn't listed yet is shown to who holds it, and to nobody else
                    ("GET", []) if game.listed || mine || admin => {
                        Response::json(200, self.shown(&game, now_ms, true))
                    }
                    ("GET", ["picture"]) => match game
                        .picture
                        .as_ref()
                        .map(|file| (file, fs::read(self.folder.join(file))))
                    {
                        Some((file, Ok(bytes))) => Response {
                            status: 200,
                            content_type: if file.ends_with(".png") {
                                "image/png"
                            } else {
                                "image/jpeg"
                            },
                            body: bytes,
                        },
                        _ => Response::error(404, "no picture"),
                    },
                    ("PUT", []) if mine => {
                        let (title, tagline, description, genre, tags, author) =
                            match self.fields(body) {
                                Ok(fields) => fields,
                                Err(error) => return Response::error(400, &error),
                            };
                        let kept = self.games.get_mut(id).unwrap();
                        (kept.title, kept.tagline, kept.description) =
                            (title, tagline, description);
                        (kept.genre, kept.tags, kept.author, kept.updated) =
                            (genre, tags, author, seconds);
                        self.saved(json!({ "id": id }))
                    }
                    ("PUT", ["picture"]) if mine => {
                        let Some((kind, width, height)) = picture_size(body) else {
                            return Response::error(400, "picture: a PNG or a JPEG");
                        };
                        // 16:9, to a hundredth
                        if !(MIN_PICTURE_WIDTH..=MAX_PICTURE_WIDTH).contains(&width)
                            || (width as f32 / height.max(1) as f32 - 16.0 / 9.0).abs() > 0.02
                        {
                            return Response::error(
                                400,
                                "picture: 16:9, 640 to 1920 wide (1920 × 1080 is best)",
                            );
                        }
                        let file = format!("{id}.{kind}");
                        if let Err(error) = fs::write(self.folder.join(&file), body) {
                            return Response::error(500, &format!("can't keep it: {error}"));
                        }
                        let kept = self.games.get_mut(id).unwrap();
                        if kept.picture.as_ref().is_some_and(|old| *old != file) {
                            let _ =
                                fs::remove_file(self.folder.join(kept.picture.as_ref().unwrap()));
                        }
                        kept.picture = Some(file);
                        kept.picture_version += 1;
                        kept.updated = seconds;
                        self.saved(json!({ "id": id, "width": width, "height": height }))
                    }
                    ("DELETE", []) if mine || admin => {
                        if let Some(file) = &game.picture {
                            let _ = fs::remove_file(self.folder.join(file));
                        }
                        self.games.remove(id);
                        self.parties.remove(id);
                        self.saved(json!({ "removed": id }))
                    }
                    ("POST", ["approve"]) if admin => {
                        self.games.get_mut(id).unwrap().listed = true;
                        self.saved(json!({ "id": id, "listed": true }))
                    }
                    ("POST", ["hide"]) if admin => {
                        self.games.get_mut(id).unwrap().listed = false;
                        self.saved(json!({ "id": id, "listed": false }))
                    }
                    ("POST", ["join"]) if game.listed || mine => self.join(id, body, now_ms),
                    ("GET", []) | ("POST", ["join"]) => Response::error(404, "no such game"),
                    ("POST", ["approve" | "hide"]) => {
                        Response::error(403, "not the administrator's key")
                    }
                    ("PUT" | "DELETE" | "POST", _) if !mine && !admin => {
                        Response::error(403, "not this game's key")
                    }
                    _ => Response::error(404, "nothing here"),
                }
            }
            _ => Response::error(404, "nothing here"),
        }
    }

    fn saved(&mut self, answer: Value) -> Response {
        match self.save() {
            Ok(()) => Response::json(200, answer),
            Err(error) => Response::error(500, &format!("can't keep it: {error}")),
        }
    }

    /// A game server says it runs a game: `{game, key, port, players, capacity, protocol}`, and `host` when it
    /// isn't reached at the address it speaks from. It says so again every few seconds; silent, it is forgotten.
    fn announce(&mut self, body: &[u8], from: IpAddr, now_ms: u64) -> Response {
        let Ok(value) = serde_json::from_slice::<Value>(body) else {
            return Response::error(400, "not JSON");
        };
        let number = |name: &str| value.get(name).and_then(Value::as_u64);
        let (Some(id), Some(port), Some(players), Some(capacity), Some(protocol)) = (
            value.get("game").and_then(Value::as_str),
            number("port").filter(|port| (1..=65535).contains(port)),
            number("players").filter(|players| *players <= 100_000),
            number("capacity").filter(|capacity| (1..=100_000).contains(capacity)),
            number("protocol").filter(|protocol| *protocol <= u32::MAX as u64),
        ) else {
            return Response::error(
                400,
                "announce: game, key, port, players, capacity, protocol",
            );
        };
        if !self.holds(id, value.get("key").and_then(Value::as_str)) {
            return Response::error(403, "not this game's key");
        }
        // a name of its own (a server behind a router's forwarded port, a domain): letters, digits, dots, dashes
        let host = match value.get("host").and_then(Value::as_str) {
            Some(host)
                if !host.is_empty()
                    && host.len() <= 253
                    && host
                        .chars()
                        .all(|c| c.is_ascii_alphanumeric() || matches!(c, '.' | '-' | ':')) =>
            {
                if host.contains(':') {
                    format!("[{host}]")
                } else {
                    host.to_string()
                }
            }
            Some(_) => return Response::error(400, "announce: host isn't a name or an address"),
            None => match from {
                IpAddr::V4(address) => address.to_string(),
                IpAddr::V6(address) => format!("[{address}]"),
            },
        };
        let address = format!("{host}:{port}");
        let parties = self.parties.entry(id.to_string()).or_default();
        parties.retain(|party| now_ms.saturating_sub(party.seen_ms) < PARTY_LIFE_MS);
        let party = Party {
            address: address.clone(),
            players: players as u32,
            capacity: capacity as u32,
            protocol: protocol as u32,
            seen_ms: now_ms,
        };
        match parties.iter().position(|party| party.address == address) {
            Some(at) => parties[at] = party,
            None if parties.len() < MAX_PARTIES_PER_GAME => parties.push(party),
            None => return Response::error(507, "too many parties of this game"),
        }
        Response::json(
            200,
            json!({ "address": address, "again_in_ms": PARTY_LIFE_MS / 3 }),
        )
    }

    /// Where a player goes to play this game: the fullest party that still has room and speaks its protocol, so
    /// players are put together rather than spread. `{protocol}` in, `{address}` out; or why not.
    fn join(&mut self, id: &str, body: &[u8], now_ms: u64) -> Response {
        let protocol = serde_json::from_slice::<Value>(body)
            .ok()
            .and_then(|value| value.get("protocol").and_then(Value::as_u64));
        let Some(protocol) = protocol else {
            return Response::error(400, "join: protocol");
        };
        let parties = self.live(id, now_ms);
        if parties.is_empty() {
            return Response::json(
                409,
                json!({ "error": "nobody runs this game now", "reason": "closed" }),
            );
        }
        let spoken: Vec<&&Party> = parties
            .iter()
            .filter(|party| party.protocol as u64 == protocol)
            .collect();
        if spoken.is_empty() {
            let newest = parties
                .iter()
                .map(|party| party.protocol)
                .max()
                .unwrap_or(0);
            return Response::json(
                409,
                json!({
                    "error": "this game runs another version",
                    "reason": if newest as u64 > protocol { "update" } else { "behind" },
                    "protocol": newest,
                }),
            );
        }
        match spoken
            .iter()
            .filter(|party| party.players < party.capacity)
            .max_by_key(|party| party.players)
        {
            Some(party) => Response::json(
                200,
                json!({ "address": party.address, "players": party.players, "capacity": party.capacity }),
            ),
            None => Response::json(
                409,
                json!({ "error": "every party is full", "reason": "full" }),
            ),
        }
    }
}
