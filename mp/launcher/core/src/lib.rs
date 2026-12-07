//! What the launcher does, with no window in it (mp/README.md, The launcher and the directory): what it keeps, the
//! directory of games it reads, the game it installs and keeps up to date, itself it keeps up to date, and the game
//! it starts. The window (../app) and the command line (src/bin/sao-launcher-cli.rs) both call this, so what is
//! tested here is what a player runs.
//!
//! **What is downloaded is never trusted for where it came from.** A release is a manifest signed with the
//! project's release key (ed25519; its public half is `release.pub`, compiled in): it names each package's size and
//! SHA-256. A manifest whose signature doesn't hold is refused, and so is a package that isn't byte for byte the
//! one the manifest names, whoever served it. A release older than what is installed is never taken.

use std::fs;
use std::io::{self, Read, Write};
use std::path::{Path, PathBuf};
use std::process::{Child, Command, Stdio};
use std::time::Duration;

use ed25519_dalek::{Signature, Signer, SigningKey, Verifier, VerifyingKey};
use serde::{Deserialize, Serialize};
use serde_json::{json, Value};
use sha2::{Digest, Sha256};

/// The release key's public half, in hexadecimal: what a manifest's signature is checked against.
pub const RELEASE_KEY: &str = include_str!("../../release.pub");
/// Where the directory and the releases are when nothing says otherwise: set at build time for a public build
/// (`$SAO_DEFAULT_DIRECTORY`, `$SAO_DEFAULT_RELEASES`), this machine otherwise.
pub const DEFAULT_DIRECTORY: &str = match option_env!("SAO_DEFAULT_DIRECTORY") {
    Some(url) => url,
    None => "http://127.0.0.1:7780",
};
pub const DEFAULT_RELEASES: &str = match option_env!("SAO_DEFAULT_RELEASES") {
    Some(url) => url,
    None => "http://127.0.0.1:7781/manifest.json",
};
pub const LAUNCHER_VERSION: &str = env!("CARGO_PKG_VERSION");
const GAME_APP: &str = "gtasa-pc.app";
const TIMEOUT: Duration = Duration::from_secs(15);

fn hex(bytes: &[u8]) -> String {
    bytes.iter().map(|byte| format!("{byte:02x}")).collect()
}

fn unhex(text: &str) -> Option<Vec<u8>> {
    let text = text.trim();
    if text.len() & 1 == 1 || !text.is_ascii() {
        return None;
    }
    (0..text.len())
        .step_by(2)
        .map(|at| u8::from_str_radix(&text[at..at + 2], 16).ok())
        .collect()
}

/// `0.10.2` is newer than `0.9`: numbers, compared one by one.
pub fn newer(version: &str, than: &str) -> bool {
    let numbers = |text: &str| -> Vec<u64> {
        text.split('.')
            .map(|part| part.trim().parse().unwrap_or(0))
            .collect()
    };
    let (mut a, mut b) = (numbers(version), numbers(than));
    let length = a.len().max(b.len());
    a.resize(length, 0);
    b.resize(length, 0);
    a > b
}

// ---------------------------------------------------------------------------------------------- what is kept

/// The launcher's own folder: `~/Library/Application Support/San Andreas Online`, or `$SAO_HOME`.
#[derive(Clone)]
pub struct Home {
    pub root: PathBuf,
}

#[derive(Clone, Serialize, Deserialize)]
#[serde(default)]
pub struct Settings {
    /// the player's own copy of the game's data (models, audio, text…): we ship none of it
    pub data: Option<String>,
    pub name: String,
    pub directory: String,
    pub releases: String,
    pub windowed: bool,
    pub favourites: Vec<String>,
    /// the games played last, the latest first
    pub recent: Vec<String>,
    /// the keys of the games this player made, by the game's id
    pub keys: std::collections::BTreeMap<String, String>,
}

impl Default for Settings {
    fn default() -> Self {
        Settings {
            data: None,
            name: String::new(),
            directory: DEFAULT_DIRECTORY.into(),
            releases: DEFAULT_RELEASES.into(),
            windowed: false,
            favourites: Vec::new(),
            recent: Vec::new(),
            keys: Default::default(),
        }
    }
}

/// A name others will see: 2 to 20 of letters, digits, `_`, `-`, `.`.
pub fn check_name(name: &str) -> Result<(), String> {
    let length = name.chars().count();
    if !(2..=20).contains(&length) {
        return Err("name-length".into());
    }
    if !name
        .chars()
        .all(|c| c.is_alphanumeric() || matches!(c, '_' | '-' | '.'))
    {
        return Err("name-characters".into());
    }
    Ok(())
}

/// Whether a folder is a copy of the game's data: what the game opens first is there.
pub fn check_data(folder: &Path) -> Result<(), String> {
    for needed in [
        "models/gta3.img",
        "data/gta.dat",
        "anim/ped.ifp",
        "audio",
        "text",
    ] {
        if !folder.join(needed).exists() {
            return Err(needed.into());
        }
    }
    Ok(())
}

/// Where a copy of the game usually is on this machine, if it is.
pub fn find_data() -> Option<PathBuf> {
    let home = PathBuf::from(std::env::var_os("HOME")?);
    [
        "Documents/GTA-SanAndreas",
        "Documents/GTA San Andreas",
        "Library/Application Support/Steam/steamapps/common/Grand Theft Auto San Andreas",
        "Games/GTA San Andreas",
    ]
    .iter()
    .map(|place| home.join(place))
    .find(|folder| check_data(folder).is_ok())
}

impl Home {
    pub fn open() -> io::Result<Self> {
        let root = match std::env::var_os("SAO_HOME") {
            Some(root) => PathBuf::from(root),
            None => PathBuf::from(std::env::var_os("HOME").ok_or(io::ErrorKind::NotFound)?)
                .join("Library/Application Support/San Andreas Online"),
        };
        Self::at(&root)
    }

    pub fn at(root: &Path) -> io::Result<Self> {
        for folder in ["game", "downloads", "user", "logs"] {
            fs::create_dir_all(root.join(folder))?;
        }
        Ok(Home {
            root: root.to_path_buf(),
        })
    }

    pub fn settings(&self) -> Settings {
        fs::read(self.root.join("settings.json"))
            .ok()
            .and_then(|bytes| serde_json::from_slice(&bytes).ok())
            .unwrap_or_default()
    }

    pub fn save(&self, settings: &Settings) -> io::Result<()> {
        write_whole(
            &self.root.join("settings.json"),
            &serde_json::to_vec_pretty(settings)?,
        )
    }

    /// The game that is installed, if one is: `$SAO_GAME_APP` (a build of one's own, with `$SAO_GAME_PROTOCOL`)
    /// before the one the launcher downloaded.
    pub fn game(&self) -> Option<Installed> {
        if let Some(app) = std::env::var_os("SAO_GAME_APP") {
            return Some(Installed {
                version: "local".into(),
                protocol: std::env::var("SAO_GAME_PROTOCOL").ok()?.parse().ok()?,
                app: PathBuf::from(app),
            });
        }
        let current: Value =
            serde_json::from_slice(&fs::read(self.root.join("game/current.json")).ok()?).ok()?;
        let version = current["version"].as_str()?.to_string();
        let app = self.root.join("game").join(&version).join(GAME_APP);
        app.join("Contents/MacOS/gtasa-pc")
            .exists()
            .then_some(Installed {
                protocol: current["protocol"].as_u64()? as u32,
                version,
                app,
            })
    }
}

/// Written beside and renamed: a stop in the middle leaves the old file whole.
fn write_whole(path: &Path, bytes: &[u8]) -> io::Result<()> {
    let beside = path.with_extension("new");
    fs::write(&beside, bytes)?;
    fs::rename(beside, path)
}

#[derive(Clone, Debug, Serialize)]
pub struct Installed {
    pub version: String,
    pub protocol: u32,
    pub app: PathBuf,
}

// ---------------------------------------------------------------------------------------------- releases

#[derive(Clone, Debug, Serialize, Deserialize, PartialEq)]
pub struct Package {
    pub version: String,
    /// the game's network protocol (the game's package only): what a party must speak for it to join
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub protocol: Option<u32>,
    /// where the archive is: whole, or beside the manifest
    pub url: String,
    pub sha256: String,
    pub size: u64,
}

#[derive(Clone, Debug, Default, Serialize, Deserialize, PartialEq)]
pub struct Manifest {
    #[serde(default)]
    pub launcher: Option<Package>,
    #[serde(default)]
    pub game: Option<Package>,
}

pub fn keygen() -> (String, String) {
    let key = SigningKey::generate(&mut rand_core::OsRng);
    (hex(&key.to_bytes()), hex(key.verifying_key().as_bytes()))
}

/// The signature of a manifest's bytes with the release key's secret half, in hexadecimal.
pub fn sign(manifest: &[u8], secret: &str) -> Result<String, String> {
    let bytes: [u8; 32] = unhex(secret)
        .and_then(|bytes| bytes.try_into().ok())
        .ok_or("the release key isn't 32 bytes in hexadecimal")?;
    Ok(hex(&SigningKey::from_bytes(&bytes)
        .sign(manifest)
        .to_bytes()))
}

/// A manifest, if its signature is the release key's.
pub fn verify(manifest: &[u8], signature: &str, public: &str) -> Result<Manifest, String> {
    let key: [u8; 32] = unhex(public)
        .and_then(|bytes| bytes.try_into().ok())
        .ok_or("no release key")?;
    let signature: [u8; 64] = unhex(signature)
        .and_then(|bytes| bytes.try_into().ok())
        .ok_or("signature")?;
    VerifyingKey::from_bytes(&key)
        .map_err(|_| "no release key")?
        .verify(manifest, &Signature::from_bytes(&signature))
        .map_err(|_| "signature")?;
    serde_json::from_slice(manifest).map_err(|_| "manifest".into())
}

fn get(url: &str) -> Result<ureq::Response, String> {
    ureq::get(url)
        .timeout(TIMEOUT)
        .call()
        .map_err(|error| match error {
            ureq::Error::Status(status, _) => format!("http {status}"),
            _ => "unreachable".into(),
        })
}

/// The release that is out, checked against `public` (in the launcher, [`RELEASE_KEY`]).
pub fn fetch_manifest(url: &str, public: &str) -> Result<Manifest, String> {
    let read = |url: &str| -> Result<Vec<u8>, String> {
        let mut bytes = Vec::new();
        get(url)?
            .into_reader()
            .take(64 * 1024)
            .read_to_end(&mut bytes)
            .map_err(|_| "unreachable".to_string())?;
        Ok(bytes)
    };
    let manifest = read(url)?;
    let signature = read(&format!("{url}.sig"))?;
    verify(&manifest, &String::from_utf8_lossy(&signature), public)
}

fn beside(manifest_url: &str, url: &str) -> String {
    if url.contains("://") {
        url.to_string()
    } else {
        match manifest_url.rfind('/') {
            Some(at) => format!("{}/{url}", &manifest_url[..at]),
            None => url.to_string(),
        }
    }
}

/// Downloads a package to `to` and checks it is the one the manifest names, to the byte. `progress` is told how
/// much is there, of how much.
pub fn download(
    manifest_url: &str,
    package: &Package,
    to: &Path,
    progress: &mut dyn FnMut(u64, u64),
) -> Result<(), String> {
    let part = to.with_extension("part");
    let mut reader = get(&beside(manifest_url, &package.url))?.into_reader();
    let mut file = fs::File::create(&part).map_err(|error| format!("disk: {error}"))?;
    let mut hash = Sha256::new();
    let mut buffer = vec![0u8; 256 * 1024];
    let mut done = 0u64;
    loop {
        let read = reader.read(&mut buffer).map_err(|_| "unreachable")?;
        if read == 0 {
            break;
        }
        done += read as u64;
        // more than it was said to be: not the package, stop before filling the disk
        if done > package.size {
            let _ = fs::remove_file(&part);
            return Err("not the package".into());
        }
        hash.update(&buffer[..read]);
        file.write_all(&buffer[..read])
            .map_err(|error| format!("disk: {error}"))?;
        progress(done, package.size);
    }
    drop(file);
    if done != package.size || hex(&hash.finalize()) != package.sha256.to_lowercase() {
        let _ = fs::remove_file(&part);
        return Err("not the package".into());
    }
    fs::rename(&part, to).map_err(|error| format!("disk: {error}"))
}

/// Opens an archive made by `ditto -c -k` into a folder: bundles keep their links and their signature.
fn unpack(archive: &Path, into: &Path) -> Result<(), String> {
    let _ = fs::remove_dir_all(into);
    fs::create_dir_all(into).map_err(|error| format!("disk: {error}"))?;
    let done = Command::new("/usr/bin/ditto")
        .args(["-x", "-k"])
        .arg(archive)
        .arg(into)
        .output()
        .map_err(|error| format!("disk: {error}"))?;
    if !done.status.success() {
        let _ = fs::remove_dir_all(into);
        return Err("not an archive".into());
    }
    Ok(())
}

/// Whether the release has a game newer than the one installed (or one, when none is).
pub fn game_update<'a>(home: &Home, manifest: &'a Manifest) -> Option<&'a Package> {
    let package = manifest.game.as_ref()?;
    match home.game() {
        Some(installed) if installed.version == "local" => None,
        Some(installed) => newer(&package.version, &installed.version).then_some(package),
        None => Some(package),
    }
}

pub fn launcher_update(manifest: &Manifest) -> Option<&Package> {
    manifest
        .launcher
        .as_ref()
        .filter(|package| newer(&package.version, LAUNCHER_VERSION))
}

/// Downloads, checks and installs the game of a release in the launcher's folder, then forgets older ones.
pub fn install_game(
    home: &Home,
    manifest_url: &str,
    package: &Package,
    progress: &mut dyn FnMut(u64, u64),
) -> Result<Installed, String> {
    let protocol = package.protocol.ok_or("manifest")?;
    if package.version.is_empty()
        || !package
            .version
            .chars()
            .all(|c| c.is_ascii_digit() || c == '.')
    {
        return Err("manifest".into());
    }
    let disk = |error: io::Error| format!("disk: {error}");
    let archive = home.root.join("downloads").join("game.zip");
    download(manifest_url, package, &archive, progress)?;
    let games = home.root.join("game");
    let fresh = games.join(format!("{}.new", package.version));
    unpack(&archive, &fresh)?;
    let _ = fs::remove_file(&archive);
    if !fresh
        .join(GAME_APP)
        .join("Contents/MacOS/gtasa-pc")
        .exists()
    {
        let _ = fs::remove_dir_all(&fresh);
        return Err("not the game".into());
    }
    let place = games.join(&package.version);
    let _ = fs::remove_dir_all(&place);
    fs::rename(&fresh, &place).map_err(disk)?;
    write_whole(
        &games.join("current.json"),
        json!({ "version": package.version, "protocol": protocol })
            .to_string()
            .as_bytes(),
    )
    .map_err(disk)?;
    for entry in fs::read_dir(&games).map_err(disk)?.flatten() {
        if entry.path().is_dir() && entry.file_name() != package.version.as_str() {
            let _ = fs::remove_dir_all(entry.path());
        }
    }
    home.game().ok_or_else(|| "not the game".into())
}

/// The bundle a program runs from: `…/X.app` for `…/X.app/Contents/MacOS/x`.
pub fn bundle_of(program: &Path) -> Option<PathBuf> {
    let bundle = program.parent()?.parent()?.parent()?;
    (bundle.extension()? == "app").then(|| bundle.to_path_buf())
}

/// Replaces the launcher's bundle by a release's: downloaded and checked, opened beside the bundle, then put in
/// its place (the old one is kept as `.old` until [`after_update`]). The caller opens the bundle again and ends.
pub fn update_launcher(
    home: &Home,
    bundle: &Path,
    manifest_url: &str,
    package: &Package,
    progress: &mut dyn FnMut(u64, u64),
) -> Result<(), String> {
    // macOS runs an app it hasn't cleared from a copy elsewhere, read-only: there is nothing to replace
    if bundle.to_string_lossy().contains("/AppTranslocation/") {
        return Err("move to applications".into());
    }
    let parent = bundle.parent().ok_or("move to applications")?;
    let archive = home.root.join("downloads").join("launcher.zip");
    download(manifest_url, package, &archive, progress)?;
    let stage = parent.join(".sao-update");
    unpack(&archive, &stage).map_err(|error| {
        if error.starts_with("disk") {
            "move to applications".to_string()
        } else {
            error
        }
    })?;
    let _ = fs::remove_file(&archive);
    let fresh = fs::read_dir(&stage)
        .ok()
        .and_then(|entries| {
            entries
                .flatten()
                .map(|entry| entry.path())
                .find(|path| path.extension().is_some_and(|extension| extension == "app"))
        })
        .filter(|app| {
            app.join("Contents/Info.plist").exists() && app.join("Contents/MacOS").is_dir()
        });
    let Some(fresh) = fresh else {
        let _ = fs::remove_dir_all(&stage);
        return Err("not the launcher".into());
    };
    let old = bundle.with_extension("app.old");
    let _ = fs::remove_dir_all(&old);
    fs::rename(bundle, &old).map_err(|_| "move to applications")?;
    if fs::rename(&fresh, bundle).is_err() {
        // put back what was there
        let _ = fs::rename(&old, bundle);
        let _ = fs::remove_dir_all(&stage);
        return Err("move to applications".into());
    }
    let _ = fs::remove_dir_all(&stage);
    Ok(())
}

/// At the launcher's start: what an update left behind goes.
pub fn after_update(bundle: &Path) {
    let _ = fs::remove_dir_all(bundle.with_extension("app.old"));
    if let Some(parent) = bundle.parent() {
        let _ = fs::remove_dir_all(parent.join(".sao-update"));
    }
}

// ---------------------------------------------------------------------------------------------- the directory

/// Asks the directory: its status and what it answered, or that it couldn't be reached.
pub fn ask(
    directory: &str,
    method: &str,
    path: &str,
    body: Option<&Value>,
    key: Option<&str>,
) -> Result<(u16, Value), String> {
    let mut request = ureq::request(
        method,
        &format!("{}{path}", directory.trim_end_matches('/')),
    )
    .timeout(TIMEOUT);
    if let Some(key) = key {
        request = request.set("Authorization", &format!("Bearer {key}"));
    }
    let answer = match body {
        Some(body) => request.send_json(body),
        None => request.call(),
    };
    match answer {
        Ok(answer) | Err(ureq::Error::Status(_, answer)) => {
            let status = answer.status();
            Ok((status, answer.into_json().unwrap_or(Value::Null)))
        }
        Err(_) => Err("unreachable".into()),
    }
}

/// Sends a game's picture (a PNG or a JPEG, 16:9).
pub fn send_picture(
    directory: &str,
    id: &str,
    key: &str,
    bytes: &[u8],
) -> Result<(u16, Value), String> {
    let answer = ureq::put(&format!(
        "{}/v1/games/{id}/picture",
        directory.trim_end_matches('/')
    ))
    .timeout(Duration::from_secs(60))
    .set("Authorization", &format!("Bearer {key}"))
    .send_bytes(bytes);
    match answer {
        Ok(answer) | Err(ureq::Error::Status(_, answer)) => {
            let status = answer.status();
            Ok((status, answer.into_json().unwrap_or(Value::Null)))
        }
        Err(_) => Err("unreachable".into()),
    }
}

/// Where to go to play a game: the party's address, or why not (`closed`, `full`, `update`, `behind`, `gone`).
pub fn join(settings: &Settings, id: &str, protocol: u32) -> Result<String, String> {
    let key = settings.keys.get(id).map(String::as_str);
    let (status, answer) = ask(
        &settings.directory,
        "POST",
        &format!("/v1/games/{id}/join"),
        Some(&json!({ "protocol": protocol })),
        key,
    )?;
    match (
        status,
        answer["address"].as_str(),
        answer["reason"].as_str(),
    ) {
        (200, Some(address), _) => Ok(address.to_string()),
        (409, _, Some(reason)) => Err(reason.to_string()),
        (404, _, _) => Err("gone".into()),
        _ => Err("unreachable".into()),
    }
}

// ---------------------------------------------------------------------------------------------- the game

/// Starts the game on a party: the player's data, name and folder, the server's address. Its output goes to
/// `logs/game.log`.
pub fn launch(
    home: &Home,
    settings: &Settings,
    game: &Installed,
    address: &str,
) -> Result<Child, String> {
    let data = settings.data.as_deref().ok_or("no data")?;
    check_data(Path::new(data)).map_err(|_| "no data")?;
    check_name(&settings.name).map_err(|_| "no name")?;
    let log = fs::File::create(home.root.join("logs/game.log"))
        .map_err(|error| format!("disk: {error}"))?;
    let mut command = Command::new(game.app.join("Contents/MacOS/gtasa-pc"));
    command
        .args(["--data", data])
        .env("GTASA_MP_SERVER", address)
        .env("GTASA_MP_NAME", &settings.name)
        .env("GTASA_USER_DIR", home.root.join("user"))
        .env("GTASA_PORT_SELECT", "skip")
        .env("GTASA_PORT_PLAY", "1")
        .env("GTASA_PORT_NO_MESSAGE_BOX", "1")
        .stdin(Stdio::null())
        .stdout(log.try_clone().map_err(|error| format!("disk: {error}"))?)
        .stderr(log);
    if settings.windowed {
        command.env("GTASA_PORT_WINDOWED", "1");
    }
    command
        .spawn()
        .map_err(|error| format!("can't start the game: {error}"))
}

/// Notes a game as the one played last.
pub fn played(home: &Home, id: &str) -> io::Result<()> {
    let mut settings = home.settings();
    settings.recent.retain(|recent| recent != id);
    settings.recent.insert(0, id.to_string());
    settings.recent.truncate(8);
    home.save(&settings)
}
