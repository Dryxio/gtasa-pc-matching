//! The directory, asked as a launcher, a maker and a game server would, and as somebody who shouldn't.

use std::net::IpAddr;
use std::path::PathBuf;

use sao_directory::{picture_size, Directory, Request, Response, PARTY_LIFE_MS};
use serde_json::{json, Value};

struct Bench {
    directory: Directory,
    folder: PathBuf,
    now_ms: u64,
}

fn bench(name: &str) -> Bench {
    let folder =
        std::env::temp_dir().join(format!("sao-directory-test-{name}-{}", std::process::id()));
    let _ = std::fs::remove_dir_all(&folder);
    Bench {
        directory: Directory::open(&folder).unwrap(),
        folder,
        now_ms: 1_800_000_000_000,
    }
}

impl Bench {
    fn ask_from(
        &mut self,
        from: &str,
        method: &str,
        path: &str,
        body: &[u8],
        bearer: Option<&str>,
    ) -> Response {
        let from: IpAddr = from.parse().unwrap();
        self.directory.handle(&Request {
            method,
            path,
            body,
            bearer,
            from,
            now_ms: self.now_ms,
        })
    }
    fn ask(&mut self, method: &str, path: &str, body: Value, bearer: Option<&str>) -> Response {
        let body = if body.is_null() {
            Vec::new()
        } else {
            body.to_string().into_bytes()
        };
        self.ask_from("203.0.113.7", method, path, &body, bearer)
    }
    /// A game, and its key.
    fn make(&mut self, title: &str) -> (String, String) {
        let made = self.ask("POST", "/v1/games", game(title), None);
        assert_eq!(made.status, 201, "{}", made.text());
        let made = made.value();
        (
            made["id"].as_str().unwrap().into(),
            made["key"].as_str().unwrap().into(),
        )
    }
    fn announce(
        &mut self,
        from: &str,
        id: &str,
        key: &str,
        port: u16,
        players: u32,
        capacity: u32,
        protocol: u32,
    ) -> Response {
        let body = json!({ "game": id, "key": key, "port": port, "players": players, "capacity": capacity, "protocol": protocol });
        self.ask_from(
            from,
            "POST",
            "/v1/announce",
            body.to_string().as_bytes(),
            None,
        )
    }
}

fn game(title: &str) -> Value {
    json!({ "title": title, "tagline": "One runs, one chases", "description": "Ninety seconds.", "genre": "chase",
            "tags": ["1v1", "ranked"], "author": "somebody" })
}

/// A PNG's first bytes, of that size: all the directory reads of one.
fn png(width: u32, height: u32) -> Vec<u8> {
    let mut bytes = b"\x89PNG\r\n\x1a\n\0\0\0\rIHDR".to_vec();
    bytes.extend(width.to_be_bytes());
    bytes.extend(height.to_be_bytes());
    bytes.extend([8, 2, 0, 0, 0, 0, 0, 0, 0]);
    bytes
}

#[test]
fn a_game_is_made_listed_and_kept() {
    let mut bench = bench("made");
    let (id, key) = bench.make("Course de rue !");
    assert_eq!(id, "course-de-rue");
    assert_eq!(key.len(), 48);
    // the same title again is another game, with another id
    assert_eq!(bench.make("Course de rue").0, "course-de-rue-2");
    let list = bench.ask("GET", "/v1/games", Value::Null, None).value();
    assert_eq!(list["games"].as_array().unwrap().len(), 2);
    assert_eq!(list["games"][0]["players"], 0);
    // nothing shown says its key, or its hash
    assert!(!list.to_string().contains("key"));
    let whole = bench
        .ask("GET", "/v1/games/course-de-rue", Value::Null, None)
        .value();
    assert_eq!(whole["description"], "Ninety seconds.");
    // opened again from its folder, it is all there, and the key still holds
    let mut again = Bench {
        directory: Directory::open(&bench.folder).unwrap(),
        folder: bench.folder.clone(),
        now_ms: bench.now_ms,
    };
    assert_eq!(
        again.ask("GET", "/v1/games", Value::Null, None).value()["games"]
            .as_array()
            .unwrap()
            .len(),
        2
    );
    let mut changed = game("Street race");
    changed["genre"] = json!("race");
    assert_eq!(
        again
            .ask("PUT", "/v1/games/course-de-rue", changed, Some(&key))
            .status,
        200
    );
    assert_eq!(
        again
            .ask("GET", "/v1/games/course-de-rue", Value::Null, None)
            .value()["title"],
        "Street race"
    );
}

#[test]
fn what_is_made_is_checked() {
    let mut bench = bench("checked");
    for (field, value) in [
        ("title", json!("ab")),
        ("title", json!("x".repeat(33))),
        ("title", json!("bad\u{7}bell")),
        ("genre", json!("anything")),
        ("author", json!("")),
        ("tagline", json!("x".repeat(81))),
        ("tags", json!(["1", "2", "3", "4", "5", "6"])),
        ("tags", json!(["x".repeat(21)])),
    ] {
        let mut body = game("A fine game");
        // each try counts against the address's minute
        bench.now_ms += 60_000;
        body[field] = value;
        assert_eq!(
            bench.ask("POST", "/v1/games", body, None).status,
            400,
            "{field}"
        );
    }
    assert_eq!(
        bench
            .ask_from("203.0.113.7", "POST", "/v1/games", b"not json", None)
            .status,
        400
    );
    assert_eq!(
        bench
            .ask_from(
                "203.0.113.7",
                "POST",
                "/v1/games",
                &vec![b' '; 17 * 1024],
                None
            )
            .status,
        413
    );
    assert_eq!(
        bench.ask("GET", "/v1/games", Value::Null, None).value()["games"]
            .as_array()
            .unwrap()
            .len(),
        0
    );
}

#[test]
fn only_its_key_changes_a_game() {
    let mut bench = bench("key");
    let (id, key) = bench.make("Mine");
    let (_, other) = bench.make("Theirs");
    let path = format!("/v1/games/{id}");
    for bearer in [None, Some("guess"), Some(other.as_str())] {
        assert_eq!(bench.ask("PUT", &path, game("Stolen"), bearer).status, 403);
        assert_eq!(bench.ask("DELETE", &path, Value::Null, bearer).status, 403);
        assert_eq!(
            bench
                .ask_from(
                    "203.0.113.7",
                    "PUT",
                    &format!("{path}/picture"),
                    &png(1920, 1080),
                    bearer
                )
                .status,
            403
        );
        assert_eq!(
            bench
                .ask("POST", &format!("{path}/approve"), Value::Null, bearer)
                .status,
            403
        );
    }
    assert_eq!(
        bench
            .announce("203.0.113.9", &id, &other, 7777, 1, 8, 23)
            .status,
        403
    );
    assert_eq!(
        bench.ask("GET", &path, Value::Null, None).value()["title"],
        "Mine"
    );
    assert_eq!(
        bench.ask("DELETE", &path, Value::Null, Some(&key)).status,
        200
    );
    assert_eq!(bench.ask("GET", &path, Value::Null, None).status, 404);
}

#[test]
fn a_picture_is_a_wide_png_or_jpeg() {
    let mut bench = bench("picture");
    let (id, key) = bench.make("Pictured");
    let path = format!("/v1/games/{id}/picture");
    assert_eq!(picture_size(&png(1920, 1080)), Some(("png", 1920, 1080)));
    // a JPEG: its start, a segment to skip, then the frame that says 1280 × 720
    let jpeg = [
        &[0xff, 0xd8, 0xff, 0xe0, 0, 4, 0, 0, 0xff, 0xc0, 0, 17, 8][..],
        &720u16.to_be_bytes(),
        &1280u16.to_be_bytes(),
        &[3, 0, 0, 0],
    ]
    .concat();
    assert_eq!(picture_size(&jpeg), Some(("jpg", 1280, 720)));
    for wrong in [
        b"GIF89a, not ours".to_vec(),
        png(1080, 1080),
        png(320, 180),
        png(3840, 2160),
        b"<svg onload=alert(1)>".to_vec(),
    ] {
        assert_eq!(
            bench
                .ask_from("203.0.113.7", "PUT", &path, &wrong, Some(&key))
                .status,
            400
        );
    }
    assert_eq!(
        bench
            .ask_from(
                "203.0.113.7",
                "PUT",
                &path,
                &vec![0; 2 * 1024 * 1024 + 1],
                Some(&key)
            )
            .status,
        413
    );
    assert_eq!(bench.ask("GET", &path, Value::Null, None).status, 404);
    assert_eq!(
        bench
            .ask_from("203.0.113.7", "PUT", &path, &png(1920, 1080), Some(&key))
            .status,
        200
    );
    let shown = bench
        .ask("GET", &format!("/v1/games/{id}"), Value::Null, None)
        .value();
    assert_eq!(shown["picture"], format!("/v1/games/{id}/picture?v=1"));
    let got = bench.ask("GET", &path, Value::Null, None);
    assert_eq!(
        (got.status, got.content_type, got.body),
        (200, "image/png", png(1920, 1080))
    );
    // changed for a JPEG: the old file goes, the version moves on
    assert_eq!(
        bench
            .ask_from("203.0.113.7", "PUT", &path, &jpeg, Some(&key))
            .status,
        200
    );
    assert_eq!(
        bench.ask("GET", &path, Value::Null, None).content_type,
        "image/jpeg"
    );
    assert!(!bench.folder.join(format!("{id}.png")).exists());
}

#[test]
fn parties_are_announced_counted_and_forgotten() {
    let mut bench = bench("parties");
    let (id, key) = bench.make("Busy");
    assert_eq!(
        bench
            .announce("198.51.100.1", &id, &key, 7777, 5, 8, 23)
            .value()["address"],
        "198.51.100.1:7777"
    );
    assert_eq!(
        bench
            .announce("198.51.100.2", &id, &key, 7777, 8, 8, 23)
            .status,
        200
    );
    assert_eq!(
        bench
            .announce("198.51.100.3", &id, &key, 7778, 2, 8, 23)
            .status,
        200
    );
    // said again, a party is the same party
    assert_eq!(
        bench
            .announce("198.51.100.1", &id, &key, 7777, 6, 8, 23)
            .status,
        200
    );
    let shown = bench.ask("GET", "/v1/games", Value::Null, None).value()["games"][0].clone();
    assert_eq!(
        (
            shown["players"].as_u64(),
            shown["parties"].as_u64(),
            shown["capacity"].as_u64()
        ),
        (Some(16), Some(3), Some(24))
    );
    assert_eq!(shown["protocols"], json!([23]));
    // a player is sent to the fullest party that has room: not the full one, not the emptiest
    let path = format!("/v1/games/{id}/join");
    assert_eq!(
        bench
            .ask("POST", &path, json!({ "protocol": 23 }), None)
            .value()["address"],
        "198.51.100.1:7777"
    );
    // an older game is told to update, a newer one that the game is behind
    let old = bench.ask("POST", &path, json!({ "protocol": 22 }), None);
    assert_eq!(
        (
            old.status,
            old.value()["reason"].as_str(),
            old.value()["protocol"].as_u64()
        ),
        (409, Some("update"), Some(23))
    );
    assert_eq!(
        bench
            .ask("POST", &path, json!({ "protocol": 24 }), None)
            .value()["reason"],
        "behind"
    );
    // the one with room falls silent: the others are full or nearly, then gone too
    bench.now_ms += PARTY_LIFE_MS - 1000;
    assert_eq!(
        bench
            .announce("198.51.100.2", &id, &key, 7777, 8, 8, 23)
            .status,
        200
    );
    bench.now_ms += 2000;
    let full = bench.ask("POST", &path, json!({ "protocol": 23 }), None);
    assert_eq!(
        (full.status, full.value()["reason"].as_str()),
        (409, Some("full"))
    );
    bench.now_ms += PARTY_LIFE_MS;
    assert_eq!(
        bench
            .ask("POST", &path, json!({ "protocol": 23 }), None)
            .value()["reason"],
        "closed"
    );
    assert_eq!(
        bench.ask("GET", "/v1/games", Value::Null, None).value()["games"][0]["players"],
        0
    );
}

#[test]
fn an_announce_is_checked() {
    let mut bench = bench("announce");
    let (id, key) = bench.make("Checked");
    for body in [
        json!({ "game": id, "key": key, "port": 0, "players": 1, "capacity": 8, "protocol": 23 }),
        json!({ "game": id, "key": key, "port": 70000, "players": 1, "capacity": 8, "protocol": 23 }),
        json!({ "game": id, "key": key, "port": 7777, "players": 1, "capacity": 0, "protocol": 23 }),
        json!({ "game": id, "key": key, "port": 7777, "players": -1, "capacity": 8, "protocol": 23 }),
        json!({ "game": id, "key": key, "port": 7777, "players": 1, "capacity": 8, "protocol": 23, "host": "a b/c" }),
        json!({ "game": id, "key": key, "port": 7777 }),
    ] {
        assert_eq!(bench.ask("POST", "/v1/announce", body, None).status, 400);
    }
    let named = json!({ "game": id, "key": key, "port": 7777, "players": 1, "capacity": 8, "protocol": 23, "host": "play.example.org" });
    assert_eq!(
        bench.ask("POST", "/v1/announce", named, None).value()["address"],
        "play.example.org:7777"
    );
    assert_eq!(
        bench
            .announce("203.0.113.9", "nothing", &key, 7777, 1, 8, 23)
            .status,
        403
    );
}

#[test]
fn a_reviewed_directory_hides_a_game_until_it_is_approved() {
    let mut bench = bench("review");
    bench.directory.review = true;
    bench.directory.admin = Some("the admin's".into());
    let (id, key) = bench.make("Waiting");
    let path = format!("/v1/games/{id}");
    assert_eq!(
        bench.ask("GET", "/v1/games", Value::Null, None).value()["games"]
            .as_array()
            .unwrap()
            .len(),
        0
    );
    assert_eq!(bench.ask("GET", &path, Value::Null, None).status, 404);
    // its maker sees it, and can try it
    assert_eq!(
        bench.ask("GET", &path, Value::Null, Some(&key)).value()["listed"],
        false
    );
    assert_eq!(
        bench
            .announce("198.51.100.1", &id, &key, 7777, 0, 8, 23)
            .status,
        200
    );
    assert_eq!(
        bench
            .ask(
                "POST",
                &format!("{path}/join"),
                json!({ "protocol": 23 }),
                None
            )
            .status,
        404
    );
    assert_eq!(
        bench
            .ask(
                "POST",
                &format!("{path}/join"),
                json!({ "protocol": 23 }),
                Some(&key)
            )
            .status,
        200
    );
    // its own key doesn't approve it; the administrator's does, hides it again, removes it
    assert_eq!(
        bench
            .ask("POST", &format!("{path}/approve"), Value::Null, Some(&key))
            .status,
        403
    );
    assert_eq!(
        bench
            .ask(
                "POST",
                &format!("{path}/approve"),
                Value::Null,
                Some("the admin's")
            )
            .status,
        200
    );
    assert_eq!(
        bench.ask("GET", "/v1/games", Value::Null, None).value()["games"]
            .as_array()
            .unwrap()
            .len(),
        1
    );
    assert_eq!(
        bench
            .ask(
                "POST",
                &format!("{path}/hide"),
                Value::Null,
                Some("the admin's")
            )
            .status,
        200
    );
    assert_eq!(bench.ask("GET", &path, Value::Null, None).status, 404);
    assert_eq!(
        bench
            .ask("DELETE", &path, Value::Null, Some("the admin's"))
            .status,
        200
    );
}

#[test]
fn an_address_can_only_do_so_much_in_a_minute() {
    let mut bench = bench("minute");
    for number in 0..5 {
        bench.make(&format!("Game {number}"));
    }
    assert_eq!(
        bench
            .ask("POST", "/v1/games", game("One too many"), None)
            .status,
        429
    );
    // another address isn't held back by it, and reading never is
    assert_eq!(
        bench
            .ask_from(
                "203.0.113.8",
                "POST",
                "/v1/games",
                game("Somebody else's").to_string().as_bytes(),
                None
            )
            .status,
        201
    );
    assert_eq!(bench.ask("GET", "/v1/games", Value::Null, None).status, 200);
    bench.now_ms += 60_000;
    assert_eq!(
        bench
            .ask("POST", "/v1/games", game("A minute later"), None)
            .status,
        201
    );
}
