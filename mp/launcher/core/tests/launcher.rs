//! The launcher's core against a release served from this machine: what it installs, what it refuses, what it
//! starts. The bundles are stand-ins (a folder shaped as an app, with a script for a program); the archives, the
//! manifest, its signature and the download are the real ones.

use std::fs;
use std::os::unix::fs::PermissionsExt;
use std::path::{Path, PathBuf};
use std::process::Command;
use std::sync::{Arc, Mutex};

use sao_launcher_core::*;
use sha2::{Digest, Sha256};

struct Bench {
    folder: PathBuf,
    home: Home,
    /// where the release is served from, and its manifest's address
    release: PathBuf,
    url: String,
    secret: String,
    public: String,
    /// bytes appended to every archive served, when a test wants what is served not to be what was signed
    spoil: Arc<Mutex<Vec<u8>>>,
}

fn bench(name: &str) -> Bench {
    let folder =
        std::env::temp_dir().join(format!("sao-launcher-test-{name}-{}", std::process::id()));
    let _ = fs::remove_dir_all(&folder);
    let release = folder.join("release");
    fs::create_dir_all(&release).unwrap();
    let server = tiny_http::Server::http("127.0.0.1:0").unwrap();
    let url = format!("http://{}/manifest.json", server.server_addr());
    let spoil = Arc::new(Mutex::new(Vec::new()));
    let (served, spoiled) = (release.clone(), spoil.clone());
    std::thread::spawn(move || {
        for request in server.incoming_requests() {
            let name = request.url().trim_start_matches('/').to_string();
            match fs::read(served.join(&name)) {
                Ok(mut bytes) => {
                    if name.ends_with(".zip") {
                        bytes.extend(spoiled.lock().unwrap().iter());
                    }
                    let _ = request.respond(tiny_http::Response::from_data(bytes));
                }
                Err(_) => {
                    let _ = request.respond(tiny_http::Response::empty(404));
                }
            }
        }
    });
    let (secret, public) = keygen();
    Bench {
        home: Home::at(&folder.join("home")).unwrap(),
        folder,
        release,
        url,
        secret,
        public,
        spoil,
    }
}

/// A folder shaped as an app's bundle, whose program is a script.
fn bundle(at: &Path, program: &str, script: &str) {
    fs::create_dir_all(at.join("Contents/MacOS")).unwrap();
    fs::write(at.join("Contents/Info.plist"), "<plist/>").unwrap();
    let path = at.join("Contents/MacOS").join(program);
    fs::write(&path, format!("#!/bin/sh\n{script}\n")).unwrap();
    fs::set_permissions(&path, fs::Permissions::from_mode(0o755)).unwrap();
}

impl Bench {
    /// Archives a bundle into the release as `sao-release pack` does, and signs the manifest.
    fn release(&self, kind: &str, bundle: &Path, version: &str) {
        let file = format!("{kind}-{version}.zip");
        assert!(Command::new("/usr/bin/ditto")
            .args(["-c", "-k", "--keepParent"])
            .arg(bundle)
            .arg(self.release.join(&file))
            .status()
            .unwrap()
            .success());
        let bytes = fs::read(self.release.join(&file)).unwrap();
        let package = Package {
            version: version.into(),
            protocol: (kind == "game").then_some(23),
            url: file,
            sha256: Sha256::digest(&bytes)
                .iter()
                .map(|byte| format!("{byte:02x}"))
                .collect(),
            size: bytes.len() as u64,
        };
        let mut manifest: Manifest = fs::read(self.release.join("manifest.json"))
            .ok()
            .and_then(|bytes| serde_json::from_slice(&bytes).ok())
            .unwrap_or_default();
        if kind == "game" {
            manifest.game = Some(package);
        } else {
            manifest.launcher = Some(package);
        }
        let bytes = serde_json::to_vec(&manifest).unwrap();
        fs::write(
            self.release.join("manifest.json.sig"),
            sign(&bytes, &self.secret).unwrap(),
        )
        .unwrap();
        fs::write(self.release.join("manifest.json"), bytes).unwrap();
    }

    fn game(&self, version: &str, says: &str) {
        let made = self.folder.join("made").join("gtasa-pc.app");
        let _ = fs::remove_dir_all(&made);
        bundle(&made, "gtasa-pc", &format!("echo {says} \"$@\" \"$GTASA_MP_SERVER\" \"$GTASA_MP_NAME\" > \"$GTASA_USER_DIR/said\""));
        self.release("game", &made, version);
    }

    fn manifest(&self) -> Manifest {
        fetch_manifest(&self.url, &self.public).unwrap()
    }
}

#[test]
fn versions_names_and_data_are_told_apart() {
    assert!(newer("0.10", "0.9") && newer("1.0.1", "1") && newer("23.1", "23"));
    assert!(!newer("0.9", "0.10") && !newer("1.0", "1") && !newer("1", "1.0.0"));
    assert!(check_name("Dryxio").is_ok() && check_name("a_b-c.9").is_ok());
    for bad in [
        "a",
        "",
        "this name is far too long",
        "sp ace",
        "semi;colon",
        "new\nline",
    ] {
        assert!(check_name(bad).is_err(), "{bad:?}");
    }
    let bench = bench("told");
    let data = bench.folder.join("data");
    assert_eq!(check_data(&data), Err("models/gta3.img".into()));
    for file in [
        "models/gta3.img",
        "data/gta.dat",
        "anim/ped.ifp",
        "audio/x",
        "text/x",
    ] {
        fs::create_dir_all(data.join(file).parent().unwrap()).unwrap();
        fs::write(data.join(file), "").unwrap();
    }
    assert_eq!(check_data(&data), Ok(()));
}

#[test]
fn a_manifest_is_taken_only_with_the_release_keys_signature() {
    let manifest =
        br#"{"game":{"version":"23.1","protocol":23,"url":"game.zip","sha256":"00","size":1}}"#;
    let (secret, public) = keygen();
    let signature = sign(manifest, &secret).unwrap();
    assert_eq!(
        verify(manifest, &signature, &public)
            .unwrap()
            .game
            .unwrap()
            .version,
        "23.1"
    );
    // a byte changed, somebody else's key, no signature, a signature of something else
    let mut changed = manifest.to_vec();
    changed[20] ^= 1;
    assert_eq!(
        verify(&changed, &signature, &public),
        Err("signature".into())
    );
    let (theirs, their_public) = keygen();
    assert_eq!(
        verify(manifest, &sign(manifest, &theirs).unwrap(), &public),
        Err("signature".into())
    );
    assert_eq!(
        verify(manifest, &signature, &their_public),
        Err("signature".into())
    );
    assert_eq!(verify(manifest, "", &public), Err("signature".into()));
    assert_eq!(
        verify(manifest, &sign(b"other", &secret).unwrap(), &public),
        Err("signature".into())
    );
    // the key compiled into the launcher is a key
    assert!(verify(manifest, &signature, RELEASE_KEY).is_err_and(|error| error == "signature"));
}

#[test]
fn the_game_is_installed_updated_and_never_swapped_for_something_else() {
    let bench = bench("game");
    assert!(bench.home.game().is_none());
    bench.game("23.1", "first");
    let manifest = bench.manifest();
    let package =
        game_update(&bench.home, &manifest).expect("none installed: the release's is to install");
    let mut steps = Vec::new();
    let installed = install_game(&bench.home, &bench.url, package, &mut |done, total| {
        steps.push((done, total))
    })
    .unwrap();
    assert_eq!(
        (installed.version.as_str(), installed.protocol),
        ("23.1", 23)
    );
    assert_eq!(steps.last(), Some(&(package.size, package.size)));
    assert!(game_update(&bench.home, &manifest).is_none(), "up to date");

    // a newer one replaces it, and the old one goes
    bench.game("23.2", "second");
    let manifest = bench.manifest();
    let package = game_update(&bench.home, &manifest).unwrap();
    install_game(&bench.home, &bench.url, package, &mut |_, _| {}).unwrap();
    assert_eq!(bench.home.game().unwrap().version, "23.2");
    assert!(!bench.home.root.join("game/23.1").exists());

    // an older release isn't an update
    bench.game("23.0", "older");
    assert!(game_update(&bench.home, &bench.manifest()).is_none());

    // a newer one whose archive isn't the one that was signed: refused, and what was installed stays
    bench.game("23.3", "third");
    let manifest = bench.manifest();
    let package = game_update(&bench.home, &manifest).unwrap();
    *bench.spoil.lock().unwrap() = b"x".to_vec();
    assert_eq!(
        install_game(&bench.home, &bench.url, package, &mut |_, _| {}).unwrap_err(),
        "not the package"
    );
    *bench.spoil.lock().unwrap() = Vec::new();
    let mut lied = package.clone();
    lied.sha256 = "0".repeat(64);
    assert_eq!(
        install_game(&bench.home, &bench.url, &lied, &mut |_, _| {}).unwrap_err(),
        "not the package"
    );
    assert_eq!(bench.home.game().unwrap().version, "23.2");
    assert!(
        fs::read_dir(bench.home.root.join("downloads"))
            .unwrap()
            .next()
            .is_none(),
        "nothing left behind"
    );

    // a manifest that was changed on the way is refused before anything is downloaded
    let mut bytes = fs::read(bench.release.join("manifest.json")).unwrap();
    let at = bytes
        .windows(4)
        .position(|window| window == b"23.3")
        .unwrap();
    bytes[at + 3] = b'9';
    fs::write(bench.release.join("manifest.json"), bytes).unwrap();
    assert_eq!(
        fetch_manifest(&bench.url, &bench.public),
        Err("signature".into())
    );
    // and one signed by another key
    assert_eq!(
        fetch_manifest(&bench.url, RELEASE_KEY),
        Err("signature".into())
    );
}

#[test]
fn the_game_is_started_with_the_players_data_name_and_party() {
    let bench = bench("start");
    bench.game("23.1", "started");
    let manifest = bench.manifest();
    let game = install_game(
        &bench.home,
        &bench.url,
        game_update(&bench.home, &manifest).unwrap(),
        &mut |_, _| {},
    )
    .unwrap();
    let mut settings = bench.home.settings();
    assert_eq!(
        launch(&bench.home, &settings, &game, "198.51.100.1:7777").unwrap_err(),
        "no data"
    );
    let data = bench.folder.join("data");
    for file in [
        "models/gta3.img",
        "data/gta.dat",
        "anim/ped.ifp",
        "audio/x",
        "text/x",
    ] {
        fs::create_dir_all(data.join(file).parent().unwrap()).unwrap();
        fs::write(data.join(file), "").unwrap();
    }
    settings.data = Some(data.to_string_lossy().into_owned());
    assert_eq!(
        launch(&bench.home, &settings, &game, "198.51.100.1:7777").unwrap_err(),
        "no name"
    );
    settings.name = "Dryxio".into();
    bench.home.save(&settings).unwrap();
    assert!(launch(&bench.home, &settings, &game, "198.51.100.1:7777")
        .unwrap()
        .wait()
        .unwrap()
        .success());
    let said = fs::read_to_string(bench.home.root.join("user/said")).unwrap();
    assert_eq!(
        said.trim(),
        format!("started --data {} 198.51.100.1:7777 Dryxio", data.display())
    );
    // what was played last comes first, once
    for id in ["bust", "trial", "bust"] {
        played(&bench.home, id).unwrap();
    }
    assert_eq!(bench.home.settings().recent, ["bust", "trial"]);
    assert_eq!(bench.home.settings().name, "Dryxio");
}

#[test]
fn the_launcher_replaces_itself_or_stays_as_it_was() {
    let bench = bench("self");
    let installed = bench.folder.join("Applications/San Andreas Online.app");
    bundle(&installed, "sao-launcher", "echo old");
    assert_eq!(
        bundle_of(&installed.join("Contents/MacOS/sao-launcher")),
        Some(installed.clone())
    );
    assert_eq!(bundle_of(Path::new("/usr/local/bin/sao-launcher")), None);
    let fresh = bench.folder.join("made/San Andreas Online.app");
    bundle(&fresh, "sao-launcher", "echo new");
    bench.release("launcher", &fresh, "99.0");
    let manifest = bench.manifest();
    let package = launcher_update(&manifest).expect("99.0 is newer than this");
    let program = installed.join("Contents/MacOS/sao-launcher");

    // what is served isn't what was signed: nothing moves
    *bench.spoil.lock().unwrap() = b"x".to_vec();
    assert_eq!(
        update_launcher(&bench.home, &installed, &bench.url, package, &mut |_, _| {}).unwrap_err(),
        "not the package"
    );
    *bench.spoil.lock().unwrap() = Vec::new();
    assert!(fs::read_to_string(&program).unwrap().contains("echo old"));

    // a copy macOS runs from elsewhere can't be replaced, and says so
    let moved = Path::new("/private/var/folders/x/AppTranslocation/ABC/d/San Andreas Online.app");
    assert_eq!(
        update_launcher(&bench.home, moved, &bench.url, package, &mut |_, _| {}).unwrap_err(),
        "move to applications"
    );

    update_launcher(&bench.home, &installed, &bench.url, package, &mut |_, _| {}).unwrap();
    assert!(fs::read_to_string(&program).unwrap().contains("echo new"));
    assert!(
        installed.with_extension("app.old").exists(),
        "the old one is kept until the new one has started"
    );
    after_update(&installed);
    assert!(
        !installed.with_extension("app.old").exists()
            && !installed.parent().unwrap().join(".sao-update").exists()
    );

    // a release that isn't newer than this launcher isn't an update, and an archive with no app in it isn't one
    bench.release("launcher", &fresh, LAUNCHER_VERSION);
    assert!(launcher_update(&bench.manifest()).is_none());
    let empty = bench.folder.join("made/nothing");
    fs::create_dir_all(&empty).unwrap();
    fs::write(empty.join("readme"), "no app here").unwrap();
    bench.release("launcher", &empty, "99.1");
    let manifest = bench.manifest();
    assert_eq!(
        update_launcher(
            &bench.home,
            &installed,
            &bench.url,
            launcher_update(&manifest).unwrap(),
            &mut |_, _| {}
        )
        .unwrap_err(),
        "not the launcher"
    );
    assert!(fs::read_to_string(&program).unwrap().contains("echo new"));
}
