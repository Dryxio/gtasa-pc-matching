//! The launcher's window (mp/README.md, The launcher and the directory). The page (ui/) draws; everything it does
//! is asked here, and done by the launcher's core (../core), which is what the tests run.
//!
//! What a command answers is the core's own words (`unreachable`, `signature`, `not the package`, `full`…): the
//! page says them in the player's language.

#![cfg_attr(not(debug_assertions), windows_subsystem = "windows")]

use std::path::Path;
use std::process::{Child, Command};
use std::sync::Mutex;
use std::time::Duration;

use sao_launcher_core::*;
use serde_json::{json, Value};
use tauri::{AppHandle, Emitter, Manager, State};
use tauri_plugin_deep_link::DeepLinkExt;
use tauri_plugin_dialog::DialogExt;

struct Launcher {
    home: Home,
    /// the game that runs, and which game of the catalogue it plays
    playing: Mutex<Option<(String, Child)>>,
    /// a link opened before the page was there to hear of it
    link: Mutex<Option<String>>,
}

type Answer = Result<Value, String>;

fn disk(error: std::io::Error) -> String {
    format!("disk: {error}")
}

/// `sao://jeu/bust`, `sao://play/bust`, `sao://bust`: the game's id, if it is one.
fn linked(url: &str) -> Option<String> {
    let rest = url.strip_prefix("sao://")?;
    let id = rest.trim_matches('/').rsplit('/').next()?;
    (!id.is_empty() && id.len() <= 64 && id.chars().all(|c| c.is_ascii_alphanumeric() || c == '-'))
        .then(|| id.to_string())
}

#[tauri::command(async)]
fn state(launcher: State<Launcher>) -> Answer {
    let settings = launcher.home.settings();
    let data_ok = settings
        .data
        .as_deref()
        .is_some_and(|data| check_data(Path::new(data)).is_ok());
    Ok(json!({
        "launcher": LAUNCHER_VERSION,
        "game": launcher.home.game(),
        "data": settings.data, "data_ok": data_ok,
        "found": find_data(),
        "name": settings.name,
        "setup": !data_ok || check_name(&settings.name).is_err(),
        "windowed": settings.windowed,
        "favourites": settings.favourites, "recent": settings.recent,
        "mine": settings.keys.keys().collect::<Vec<_>>(),
        "directory": settings.directory, "releases": settings.releases,
        "playing": launcher.playing.lock().unwrap().as_ref().map(|(id, _)| id.clone()),
    }))
}

#[tauri::command(async)]
fn pick_data(app: AppHandle) -> Answer {
    Ok(json!(app
        .dialog()
        .file()
        .blocking_pick_folder()
        .map(|folder| folder.to_string())))
}

#[tauri::command(async)]
fn set_data(launcher: State<Launcher>, folder: String) -> Answer {
    check_data(Path::new(&folder)).map_err(|missing| format!("not data: {missing}"))?;
    let mut settings = launcher.home.settings();
    settings.data = Some(folder);
    launcher.home.save(&settings).map_err(disk)?;
    Ok(Value::Null)
}

#[tauri::command(async)]
fn set_name(launcher: State<Launcher>, name: String) -> Answer {
    let name = name.trim().to_string();
    check_name(&name)?;
    let mut settings = launcher.home.settings();
    settings.name = name;
    launcher.home.save(&settings).map_err(disk)?;
    Ok(Value::Null)
}

#[tauri::command(async)]
fn set_windowed(launcher: State<Launcher>, windowed: bool) -> Answer {
    let mut settings = launcher.home.settings();
    settings.windowed = windowed;
    launcher.home.save(&settings).map_err(disk)?;
    Ok(Value::Null)
}

#[tauri::command(async)]
fn set_favourite(launcher: State<Launcher>, id: String, on: bool) -> Answer {
    let mut settings = launcher.home.settings();
    settings.favourites.retain(|favourite| *favourite != id);
    if on {
        settings.favourites.insert(0, id);
    }
    launcher.home.save(&settings).map_err(disk)?;
    Ok(Value::Null)
}

/// The catalogue, and the games this player made that aren't in it yet.
#[tauri::command(async)]
fn games(launcher: State<Launcher>) -> Answer {
    let settings = launcher.home.settings();
    let (status, mut answer) = ask(&settings.directory, "GET", "/v1/games", None, None)?;
    if status != 200 || !answer["games"].is_array() {
        return Err("unreachable".into());
    }
    let listed: Vec<String> = answer["games"]
        .as_array()
        .into_iter()
        .flatten()
        .filter_map(|game| game["id"].as_str().map(str::to_string))
        .collect();
    for (id, key) in &settings.keys {
        if !listed.contains(id) {
            if let Ok((200, game)) = ask(
                &settings.directory,
                "GET",
                &format!("/v1/games/{id}"),
                None,
                Some(key),
            ) {
                answer["games"].as_array_mut().unwrap().push(game);
            }
        }
    }
    Ok(answer)
}

#[tauri::command(async)]
fn game(launcher: State<Launcher>, id: String) -> Answer {
    let settings = launcher.home.settings();
    let key = settings.keys.get(&id).map(String::as_str);
    match ask(
        &settings.directory,
        "GET",
        &format!("/v1/games/{id}"),
        None,
        key,
    )? {
        (200, game) => Ok(game),
        (404, _) => Err("gone".into()),
        _ => Err("unreachable".into()),
    }
}

/// What the release has that this machine hasn't: the game, the launcher, each or neither.
#[tauri::command(async)]
fn check_updates(launcher: State<Launcher>) -> Answer {
    let settings = launcher.home.settings();
    let manifest = fetch_manifest(&settings.releases, RELEASE_KEY)?;
    Ok(
        json!({ "game": game_update(&launcher.home, &manifest), "launcher": launcher_update(&manifest) }),
    )
}

fn progress<'a>(app: &'a AppHandle, what: &'static str) -> impl FnMut(u64, u64) + 'a {
    let mut last = u64::MAX;
    move |done, total| {
        // a hundred steps, not one for each block read
        let step = done * 100 / total.max(1);
        if step != last {
            last = step;
            let _ = app.emit(
                "progress",
                json!({ "what": what, "done": done, "total": total }),
            );
        }
    }
}

#[tauri::command(async)]
fn install_game_update(app: AppHandle, launcher: State<Launcher>) -> Answer {
    let settings = launcher.home.settings();
    let manifest = fetch_manifest(&settings.releases, RELEASE_KEY)?;
    let Some(package) = game_update(&launcher.home, &manifest) else {
        return Ok(json!(launcher.home.game()));
    };
    stop_game(&launcher);
    let installed = install_game(
        &launcher.home,
        &settings.releases,
        package,
        &mut progress(&app, "game"),
    )?;
    Ok(json!(installed))
}

/// Replaces this launcher by the release's and opens it again.
#[tauri::command(async)]
fn install_launcher_update(app: AppHandle, launcher: State<Launcher>) -> Answer {
    let settings = launcher.home.settings();
    let manifest = fetch_manifest(&settings.releases, RELEASE_KEY)?;
    let Some(package) = launcher_update(&manifest) else {
        return Ok(Value::Null);
    };
    let bundle = std::env::current_exe()
        .ok()
        .and_then(|program| bundle_of(&program))
        .ok_or("move to applications")?;
    update_launcher(
        &launcher.home,
        &bundle,
        &settings.releases,
        package,
        &mut progress(&app, "launcher"),
    )?;
    stop_game(&launcher);
    // the new one, once this one has ended (a second launcher would be sent back to the first)
    let _ = Command::new("/bin/sh")
        .args(["-c", "sleep 1; /usr/bin/open -n \"$0\""])
        .arg(&bundle)
        .spawn();
    app.exit(0);
    Ok(Value::Null)
}

fn stop_game(launcher: &Launcher) {
    if let Some((_, mut child)) = launcher.playing.lock().unwrap().take() {
        let _ = child.kill();
        let _ = child.wait();
    }
}

/// Play: asks the directory where, and starts the game there. A game already running is ended first: it changes
/// games by being started again.
#[tauri::command(async)]
fn play(app: AppHandle, launcher: State<Launcher>, id: String) -> Answer {
    let settings = launcher.home.settings();
    let game = launcher.home.game().ok_or("no game")?;
    let address = join(&settings, &id, game.protocol)?;
    stop_game(&launcher);
    let child = launch(&launcher.home, &settings, &game, &address)?;
    *launcher.playing.lock().unwrap() = Some((id.clone(), child));
    played(&launcher.home, &id).map_err(disk)?;
    let _ = app.emit("playing", json!(id));
    Ok(json!({ "address": address }))
}

#[tauri::command(async)]
fn stop(app: AppHandle, launcher: State<Launcher>) -> Answer {
    stop_game(&launcher);
    let _ = app.emit("playing", Value::Null);
    Ok(Value::Null)
}

/// Makes a game in the directory, and keeps its key: `{title, tagline, description, genre, tags, author}`.
#[tauri::command(async)]
fn create_game(launcher: State<Launcher>, fields: Value) -> Answer {
    let mut settings = launcher.home.settings();
    match ask(
        &settings.directory,
        "POST",
        "/v1/games",
        Some(&fields),
        None,
    )? {
        (201, made) => {
            let (Some(id), Some(key)) = (made["id"].as_str(), made["key"].as_str()) else {
                return Err("unreachable".into());
            };
            settings.keys.insert(id.to_string(), key.to_string());
            launcher.home.save(&settings).map_err(disk)?;
            Ok(
                json!({ "id": id, "key": key, "listed": made["listed"], "directory": settings.directory }),
            )
        }
        (429, _) => Err("slow down".into()),
        (_, refused) => Err(format!(
            "refused: {}",
            refused["error"].as_str().unwrap_or("")
        )),
    }
}

#[tauri::command(async)]
fn update_game(launcher: State<Launcher>, id: String, fields: Value) -> Answer {
    let settings = launcher.home.settings();
    let key = settings.keys.get(&id).ok_or("not yours")?;
    match ask(
        &settings.directory,
        "PUT",
        &format!("/v1/games/{id}"),
        Some(&fields),
        Some(key),
    )? {
        (200, _) => Ok(Value::Null),
        (_, refused) => Err(format!(
            "refused: {}",
            refused["error"].as_str().unwrap_or("")
        )),
    }
}

/// What a maker gives a server to run their game: its key, and where the directory is.
#[tauri::command(async)]
fn game_key(launcher: State<Launcher>, id: String) -> Answer {
    let settings = launcher.home.settings();
    let key = settings.keys.get(&id).ok_or("not yours")?;
    Ok(json!({ "id": id, "key": key, "directory": settings.directory }))
}

/// Asks for a picture and sends it as the game's.
#[tauri::command(async)]
fn pick_picture(app: AppHandle, launcher: State<Launcher>, id: String) -> Answer {
    let settings = launcher.home.settings();
    let key = settings.keys.get(&id).ok_or("not yours")?;
    let Some(file) = app
        .dialog()
        .file()
        .add_filter("PNG, JPEG", &["png", "jpg", "jpeg"])
        .blocking_pick_file()
    else {
        return Ok(json!(false));
    };
    let path = file.into_path().map_err(|_| "picture")?;
    let bytes = std::fs::read(path).map_err(|_| "picture")?;
    if bytes.len() > 2 * 1024 * 1024 {
        return Err("picture too large".into());
    }
    match send_picture(&settings.directory, &id, key, &bytes)? {
        (200, _) => Ok(json!(true)),
        _ => Err("picture".into()),
    }
}

#[tauri::command(async)]
fn delete_game(launcher: State<Launcher>, id: String) -> Answer {
    let mut settings = launcher.home.settings();
    let key = settings.keys.get(&id).ok_or("not yours")?.clone();
    match ask(
        &settings.directory,
        "DELETE",
        &format!("/v1/games/{id}"),
        None,
        Some(&key),
    )? {
        (200 | 404, _) => {
            settings.keys.remove(&id);
            launcher.home.save(&settings).map_err(disk)?;
            Ok(Value::Null)
        }
        _ => Err("unreachable".into()),
    }
}

/// The link the launcher was opened with, once.
#[tauri::command(async)]
fn take_link(launcher: State<Launcher>) -> Answer {
    Ok(json!(launcher.link.lock().unwrap().take()))
}

fn open_link(app: &AppHandle, url: &str) {
    if let Some(id) = linked(url) {
        *app.state::<Launcher>().link.lock().unwrap() = Some(id.clone());
        let _ = app.emit("link", id);
        if let Some(window) = app.get_webview_window("main") {
            let _ = window.set_focus();
        }
    }
}

fn main() {
    let home = match Home::open() {
        Ok(home) => home,
        Err(error) => {
            eprintln!("launcher: can't open its folder: {error}");
            std::process::exit(1);
        }
    };
    if let Some(bundle) = std::env::current_exe()
        .ok()
        .and_then(|program| bundle_of(&program))
    {
        after_update(&bundle);
    }
    tauri::Builder::default()
        // opened a second time (a link clicked while it runs): the first one is told, and shown
        .plugin(tauri_plugin_single_instance::init(|app, arguments, _| {
            for argument in &arguments {
                open_link(app, argument);
            }
            if let Some(window) = app.get_webview_window("main") {
                let _ = window.set_focus();
            }
        }))
        .plugin(tauri_plugin_deep_link::init())
        .plugin(tauri_plugin_dialog::init())
        .manage(Launcher {
            home,
            playing: Mutex::new(None),
            link: Mutex::new(None),
        })
        .setup(|app| {
            let handle = app.handle().clone();
            app.deep_link().on_open_url(move |event| {
                for url in event.urls() {
                    open_link(&handle, url.as_str());
                }
            });
            // the game ended by itself: the page is told
            let handle = app.handle().clone();
            std::thread::spawn(move || loop {
                std::thread::sleep(Duration::from_millis(500));
                let launcher = handle.state::<Launcher>();
                let mut playing = launcher.playing.lock().unwrap();
                if playing
                    .as_mut()
                    .is_some_and(|(_, child)| !matches!(child.try_wait(), Ok(None)))
                {
                    *playing = None;
                    let _ = handle.emit("playing", Value::Null);
                }
            });
            Ok(())
        })
        .on_window_event(|window, event| {
            // the launcher closed: the game it started goes on, it is the player's now
            if let tauri::WindowEvent::Destroyed = event {
                if let Some((_, child)) = window.state::<Launcher>().playing.lock().unwrap().take()
                {
                    drop(child);
                }
            }
        })
        .invoke_handler(tauri::generate_handler![
            state,
            pick_data,
            set_data,
            set_name,
            set_windowed,
            set_favourite,
            games,
            game,
            check_updates,
            install_game_update,
            install_launcher_update,
            play,
            stop,
            create_game,
            update_game,
            game_key,
            pick_picture,
            delete_game,
            take_link
        ])
        .run(tauri::generate_context!())
        .expect("the launcher's window");
}
