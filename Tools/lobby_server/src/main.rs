mod proto;
mod state;

use std::fs::File;
use std::io::{ErrorKind, Read, Write};
use std::net::{SocketAddr, ToSocketAddrs, UdpSocket};
use std::time::{Duration, Instant};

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
