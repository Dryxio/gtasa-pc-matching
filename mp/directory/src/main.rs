//! The directory's program: `sao-directory [address] [folder]`, by default 127.0.0.1:7780 and `./directory-data`.
//!
//! `$SAO_DIRECTORY_ADMIN` is the administrator's key (approves, hides and removes games); `$SAO_DIRECTORY_REVIEW=1`
//! keeps a new game out of the catalogue until it is approved. It speaks plain HTTP: in front of the world it goes
//! behind a proxy that does TLS, and `$SAO_DIRECTORY_PROXIED=1` then takes a request's address from the proxy's
//! `X-Forwarded-For` (never set it without a proxy: anybody could then say they are anybody).

use std::io::Read;
use std::net::IpAddr;
use std::path::Path;
use std::process::ExitCode;
use std::time::{SystemTime, UNIX_EPOCH};

use sao_directory::{Directory, Request, MAX_PICTURE};

fn main() -> ExitCode {
    let mut arguments = std::env::args().skip(1);
    let address = arguments.next().unwrap_or_else(|| "127.0.0.1:7780".into());
    let folder = arguments.next().unwrap_or_else(|| "directory-data".into());
    let mut directory = match Directory::open(Path::new(&folder)) {
        Ok(directory) => directory,
        Err(error) => {
            eprintln!("directory: can't open {folder}: {error}");
            return ExitCode::FAILURE;
        }
    };
    directory.admin = std::env::var("SAO_DIRECTORY_ADMIN")
        .ok()
        .filter(|key| !key.is_empty());
    directory.review = std::env::var("SAO_DIRECTORY_REVIEW").is_ok_and(|review| review == "1");
    let proxied = std::env::var("SAO_DIRECTORY_PROXIED").is_ok_and(|proxied| proxied == "1");
    let server = match tiny_http::Server::http(&address) {
        Ok(server) => server,
        Err(error) => {
            eprintln!("directory: can't listen on {address}: {error}");
            return ExitCode::FAILURE;
        }
    };
    println!(
        "directory: listening on {address}, kept in {folder}{}",
        if directory.review {
            ", games reviewed"
        } else {
            ""
        }
    );
    for mut request in server.incoming_requests() {
        let header = |name: &str| {
            request
                .headers()
                .iter()
                .find(|header| header.field.as_str().as_str().eq_ignore_ascii_case(name))
                .map(|header| header.value.as_str().to_string())
        };
        let forwarded = header("X-Forwarded-For").and_then(|list| {
            list.split(',')
                .next_back()
                .and_then(|last| last.trim().parse::<IpAddr>().ok())
        });
        let from = match (proxied, forwarded, request.remote_addr()) {
            (true, Some(address), _) => address,
            (_, _, Some(address)) => address.ip(),
            _ => continue,
        };
        let bearer = header("Authorization")
            .and_then(|value| value.strip_prefix("Bearer ").map(str::to_string));
        let method = request.method().as_str().to_string();
        let url = request.url().to_string();
        let path = url.split('?').next().unwrap_or("");
        // one byte more than the most we take, so what is too large is seen to be
        let mut body = Vec::new();
        if request
            .as_reader()
            .take(MAX_PICTURE as u64 + 1)
            .read_to_end(&mut body)
            .is_err()
        {
            continue;
        }
        let now_ms = SystemTime::now()
            .duration_since(UNIX_EPOCH)
            .map_or(0, |since| since.as_millis() as u64);
        let answer = directory.handle(&Request {
            method: &method,
            path,
            body: &body,
            bearer: bearer.as_deref(),
            from,
            now_ms,
        });
        let response = tiny_http::Response::from_data(answer.body)
            .with_status_code(answer.status)
            .with_header(
                tiny_http::Header::from_bytes("Content-Type", answer.content_type).unwrap(),
            )
            .with_header(
                tiny_http::Header::from_bytes(
                    "Cache-Control",
                    if answer.content_type.starts_with("image/") {
                        "public, max-age=86400"
                    } else {
                        "no-store"
                    },
                )
                .unwrap(),
            );
        let _ = request.respond(response);
    }
    ExitCode::SUCCESS
}
