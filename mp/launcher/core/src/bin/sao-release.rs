//! Makes a release the launcher will take: `sao-release keygen <secret file>` once, then
//!
//!     sao-release pack <secret file> <out folder> [--game <gtasa-pc.app> <version> <protocol>]
//!                                                  [--launcher <San Andreas Online.app> <version>]
//!
//! writes each bundle's archive, `manifest.json` and `manifest.json.sig` in the folder, which is then put where the
//! launchers look (any static host). A package left out keeps what the folder's manifest already says of it, so
//! the game and the launcher are released each in their own time.
//!
//! The secret file is the project's release key: who holds it decides what every launcher installs. It is never
//! in the repository; its public half is `mp/launcher/release.pub`.

use std::fs;
use std::path::Path;
use std::process::{Command, ExitCode};

use sao_launcher_core::{keygen, sign, Manifest, Package};
use sha2::{Digest, Sha256};

fn archive(
    bundle: &Path,
    out: &Path,
    name: &str,
    version: &str,
    protocol: Option<u32>,
) -> Result<Package, String> {
    if !bundle.join("Contents/Info.plist").exists() {
        return Err(format!("{} isn't an app's bundle", bundle.display()));
    }
    let file = format!("{name}-{version}.zip");
    let made = Command::new("/usr/bin/ditto")
        .args(["-c", "-k", "--keepParent"])
        .arg(bundle)
        .arg(out.join(&file))
        .status()
        .map_err(|error| error.to_string())?;
    if !made.success() {
        return Err(format!("can't archive {}", bundle.display()));
    }
    let bytes = fs::read(out.join(&file)).map_err(|error| error.to_string())?;
    Ok(Package {
        version: version.to_string(),
        protocol,
        url: file,
        sha256: Sha256::digest(&bytes)
            .iter()
            .map(|byte| format!("{byte:02x}"))
            .collect(),
        size: bytes.len() as u64,
    })
}

fn run(arguments: &[String]) -> Result<(), String> {
    match arguments {
        [command, secret] if command == "keygen" => {
            if Path::new(secret).exists() {
                return Err(format!("{secret} is already there: a new key would orphan every launcher out"));
            }
            let (private, public) = keygen();
            fs::write(secret, private).map_err(|error| error.to_string())?;
            println!("{public}");
            Ok(())
        }
        [command, secret, out, rest @ ..] if command == "pack" => {
            let out = Path::new(out);
            fs::create_dir_all(out).map_err(|error| error.to_string())?;
            let mut manifest: Manifest = fs::read(out.join("manifest.json"))
                .ok()
                .and_then(|bytes| serde_json::from_slice(&bytes).ok())
                .unwrap_or_default();
            let mut rest = rest;
            loop {
                match rest {
                    [] => break,
                    [flag, bundle, version, protocol, more @ ..] if flag == "--game" => {
                        let protocol = protocol.parse().map_err(|_| "--game: a protocol number")?;
                        manifest.game = Some(archive(Path::new(bundle), out, "game", version, Some(protocol))?);
                        rest = more;
                    }
                    [flag, bundle, version, more @ ..] if flag == "--launcher" => {
                        manifest.launcher = Some(archive(Path::new(bundle), out, "launcher", version, None)?);
                        rest = more;
                    }
                    _ => return Err("pack: --game <app> <version> <protocol>, --launcher <app> <version>".into()),
                }
            }
            let bytes = serde_json::to_vec_pretty(&manifest).map_err(|error| error.to_string())?;
            let secret = fs::read_to_string(secret).map_err(|error| format!("{secret}: {error}"))?;
            fs::write(out.join("manifest.json.sig"), sign(&bytes, &secret)?).map_err(|error| error.to_string())?;
            fs::write(out.join("manifest.json"), &bytes).map_err(|error| error.to_string())?;
            println!("{}", String::from_utf8_lossy(&bytes));
            Ok(())
        }
        _ => Err("sao-release keygen <secret file> | pack <secret file> <out folder> [--game …] [--launcher …]".into()),
    }
}

fn main() -> ExitCode {
    let arguments: Vec<String> = std::env::args().skip(1).collect();
    match run(&arguments) {
        Ok(()) => ExitCode::SUCCESS,
        Err(error) => {
            eprintln!("sao-release: {error}");
            ExitCode::FAILURE
        }
    }
}
