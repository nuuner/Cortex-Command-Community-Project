mod proto;
mod state;

use std::fs::{create_dir_all, File, OpenOptions};
use std::io::{ErrorKind, Read, Write};
use std::net::{SocketAddr, SocketAddrV4, ToSocketAddrs, UdpSocket};
use std::time::{Duration, Instant, SystemTime, UNIX_EPOCH};

const DEFAULT_BIND: &str = "0.0.0.0:27650";
const BUF: usize = 2048;

fn die(msg: String) -> ! {
    eprintln!("lobby_server: {msg}");
    std::process::exit(1)
}

/// A closed stdout (log collector gone) must never stop the server.
fn say(line: &str) {
    let mut out = std::io::stdout().lock();
    let _ = writeln!(out, "{line}");
    let _ = out.flush();
}

/// `YYYY-MM-DD-HH.log` (UTC) for a Unix time; the date is Hinnant's civil-from-days.
fn stats_file(unix: u64) -> String {
    let z = (unix / 86400 + 719468) as i64;
    let era = z / 146097;
    let doe = z - era * 146097;
    let yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    let doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    let mp = (5 * doy + 2) / 153;
    let day = doy - (153 * mp + 2) / 5 + 1;
    let month = if mp < 10 { mp + 3 } else { mp - 9 };
    let year = yoe + era * 400 + i64::from(month <= 2);
    format!(
        "{year:04}-{month:02}-{day:02}-{:02}.log",
        unix % 86400 / 3600
    )
}

fn store_stats(dir: &str, lines: &[(SocketAddrV4, String)]) -> std::io::Result<()> {
    create_dir_all(dir)?;
    let unix = SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .map_or(0, |d| d.as_secs());
    let mut file = OpenOptions::new()
        .create(true)
        .append(true)
        .open(std::path::Path::new(dir).join(stats_file(unix)))?;
    let mut text = String::new();
    for (from, line) in lines {
        text += &format!("{unix}\t{}\t{line}\n", from.ip());
    }
    file.write_all(text.as_bytes())
}

fn bind_arg() -> String {
    let mut args = std::env::args().skip(1);
    while let Some(a) = args.next() {
        if a == "--bind" {
            return args
                .next()
                .unwrap_or_else(|| die("--bind needs host:port".into()));
        }
    }
    std::env::var("LOBBY_BIND").unwrap_or_else(|_| DEFAULT_BIND.to_string())
}

fn main() {
    let bind = bind_arg();
    let addr = bind
        .to_socket_addrs()
        .unwrap_or_else(|e| die(format!("cannot resolve {bind}: {e}")))
        .find(SocketAddr::is_ipv4)
        .unwrap_or_else(|| die(format!("{bind} has no IPv4 address")));
    let socket = UdpSocket::bind(addr).unwrap_or_else(|e| die(format!("cannot bind {addr}: {e}")));
    socket
        .set_read_timeout(Some(Duration::from_millis(250)))
        .unwrap_or_else(|e| die(format!("cannot set timeout: {e}")));
    let mut urandom = File::open("/dev/urandom")
        .unwrap_or_else(|e| die(format!("cannot open /dev/urandom: {e}")));
    // Keys, codes and secrets all come from here: no fallback to anything predictable.
    let random = move || {
        let mut b = [0u8; 8];
        urandom
            .read_exact(&mut b)
            .unwrap_or_else(|e| die(format!("cannot read /dev/urandom: {e}")));
        u64::from_le_bytes(b)
    };
    let mut state = state::State::new(Box::new(random));
    let stats_dir = std::env::var("STATS_DIR").ok();
    let mut stats_error_said: Option<Instant> = None;

    match socket.local_addr() {
        Ok(a) => say(&format!("listening on {a}")),
        Err(e) => die(format!("local_addr: {e}")),
    }

    let start = Instant::now();
    let mut next_tick = start + Duration::from_secs(1);
    let mut buf = [0u8; BUF];
    loop {
        match socket.recv_from(&mut buf) {
            // A read that fills the buffer may have been cut short: oversized, dropped.
            Ok((n, SocketAddr::V4(from))) if n < BUF => {
                for (to, bytes) in state.handle(start.elapsed(), from, &buf[..n]) {
                    let _ = socket.send_to(&bytes, SocketAddr::V4(to));
                }
                let lines = state.take_stats();
                if let (Some(dir), false) = (&stats_dir, lines.is_empty()) {
                    if let Err(e) = store_stats(dir, &lines) {
                        if stats_error_said.is_none_or(|t| t.elapsed() >= Duration::from_secs(60)) {
                            stats_error_said = Some(Instant::now());
                            say(&format!("cannot store stats in {dir}: {e}"));
                        }
                    }
                }
            }
            Ok(_) => {}
            Err(e) if matches!(e.kind(), ErrorKind::WouldBlock | ErrorKind::TimedOut) => {}
            Err(e) => {
                say(&format!("receive error: {e}"));
                std::thread::sleep(Duration::from_millis(10)); // no spin on a persistent error
            }
        }
        if Instant::now() >= next_tick {
            next_tick = Instant::now() + Duration::from_secs(1);
            state.expire(start.elapsed());
            for line in state.take_log() {
                say(&line);
            }
        }
    }
}

#[cfg(test)]
mod tests {
    #[test]
    fn stats_file_names() {
        assert_eq!(super::stats_file(0), "1970-01-01-00.log");
        assert_eq!(super::stats_file(1709250000), "2024-02-29-23.log");
        assert_eq!(super::stats_file(1798761599), "2026-12-31-23.log");
    }
}
