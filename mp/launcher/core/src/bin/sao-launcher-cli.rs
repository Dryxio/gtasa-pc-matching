//! The launcher with no window, for tests and for who prefers a terminal:
//!
//!     sao-launcher-cli games                 the catalogue
//!     sao-launcher-cli update                installs the game, or its update, if the release has one
//!     sao-launcher-cli join <game>           the address of the party a player would be sent to
//!     sao-launcher-cli play <game>           starts the game there, and waits for it to end
//!     sao-launcher-cli self-update <bundle>  replaces a launcher's bundle by the release's, if it is newer
//!
//! It reads the same folder and settings as the window does (`$SAO_HOME`).

use std::path::Path;
use std::process::ExitCode;

use sao_launcher_core::*;

fn run(arguments: &[String]) -> Result<(), String> {
    let home = Home::open().map_err(|error| error.to_string())?;
    let settings = home.settings();
    let mut shown = 0;
    let mut progress = |done: u64, total: u64| {
        let percent = done * 100 / total.max(1);
        if percent / 25 != shown {
            shown = percent / 25;
            println!("  {percent} %");
        }
    };
    match arguments.iter().map(String::as_str).collect::<Vec<_>>()[..] {
        ["games"] => {
            let (_, answer) = ask(&settings.directory, "GET", "/v1/games", None, None)?;
            for game in answer["games"].as_array().into_iter().flatten() {
                println!(
                    "{:<24} {:>4} players in {} parties  {}",
                    game["id"].as_str().unwrap_or(""),
                    game["players"],
                    game["parties"],
                    game["title"].as_str().unwrap_or("")
                );
            }
            Ok(())
        }
        ["update"] => {
            let manifest = fetch_manifest(&settings.releases, RELEASE_KEY)?;
            match game_update(&home, &manifest) {
                Some(package) => {
                    println!("game {}: downloading", package.version);
                    let installed =
                        install_game(&home, &settings.releases, package, &mut progress)?;
                    println!(
                        "game {} installed, protocol {}",
                        installed.version, installed.protocol
                    );
                }
                None => println!("game up to date"),
            }
            if let Some(package) = launcher_update(&manifest) {
                println!(
                    "launcher {} is out (this is {LAUNCHER_VERSION})",
                    package.version
                );
            }
            Ok(())
        }
        ["join", id] => {
            let game = home.game().ok_or("no game installed: update first")?;
            println!("{}", join(&settings, id, game.protocol)?);
            Ok(())
        }
        ["play", id] => {
            let game = home.game().ok_or("no game installed: update first")?;
            let address = join(&settings, id, game.protocol)?;
            println!("playing {id} at {address}");
            let mut child = launch(&home, &settings, &game, &address)?;
            played(&home, id).map_err(|error| error.to_string())?;
            child.wait().map_err(|error| error.to_string())?;
            Ok(())
        }
        ["self-update", bundle] => {
            let manifest = fetch_manifest(&settings.releases, RELEASE_KEY)?;
            match launcher_update(&manifest) {
                Some(package) => {
                    update_launcher(
                        &home,
                        Path::new(bundle),
                        &settings.releases,
                        package,
                        &mut progress,
                    )?;
                    println!("launcher {} installed", package.version);
                }
                None => println!("launcher up to date"),
            }
            Ok(())
        }
        _ => Err("games | update | join <game> | play <game> | self-update <bundle>".into()),
    }
}

fn main() -> ExitCode {
    let arguments: Vec<String> = std::env::args().skip(1).collect();
    match run(&arguments) {
        Ok(()) => ExitCode::SUCCESS,
        Err(error) => {
            eprintln!("sao-launcher-cli: {error}");
            ExitCode::FAILURE
        }
    }
}
