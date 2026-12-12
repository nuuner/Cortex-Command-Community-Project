use std::io::{BufRead, BufReader};
use std::net::{SocketAddr, UdpSocket};
use std::process::{Child, ChildStdout, Command, Stdio};
use std::time::Duration;

struct Server(Child, Option<BufReader<ChildStdout>>);
impl Drop for Server {
    fn drop(&mut self) {
        let _ = self.0.kill();
        let _ = self.0.wait();
    }
}

fn start() -> (Server, SocketAddr) {
    let mut child = Command::new(env!("CARGO_BIN_EXE_lobby_server"))
        .args(["--bind", "127.0.0.1:0"])
        .stdout(Stdio::piped())
        .spawn()
        .unwrap();
    let out = child.stdout.take().unwrap();
    let mut reader = BufReader::new(out);
    let mut line = String::new();
    reader.read_line(&mut line).unwrap();
    let guard = Server(child, Some(reader)); // kept open: a closed stdout must not matter, see below
    let addr = line.trim().strip_prefix("listening on ").unwrap();
    (guard, addr.parse().unwrap())
}

fn sock() -> UdpSocket {
    let s = UdpSocket::bind("127.0.0.1:0").unwrap();
    s.set_read_timeout(Some(Duration::from_secs(2))).unwrap();
    s
}

fn padded(text: &str, n: usize) -> Vec<u8> {
    let mut b = text.as_bytes().to_vec();
    b.resize(n.max(b.len()), b' ');
    b
}

fn read(s: &UdpSocket) -> String {
    String::from_utf8(read_bytes(s)).unwrap()
}

fn read_bytes(s: &UdpSocket) -> Vec<u8> {
    let mut buf = [0; 2048];
    let n = s.recv(&mut buf).unwrap();
    buf[..n].to_vec()
}

// Return one complete binary datagram for each sender.
fn establish_relay(
    host: &UdpSocket,
    guest: &UdpSocket,
    srv: SocketAddr,
    code: &str,
) -> (Vec<u8>, Vec<u8>) {
    let credentials = |s: &UdpSocket, role: &str| {
        let n = read(s);
        let f: Vec<&str> = n.split('\n').collect();
        assert_eq!((f[0], f[1], f[2]), ("CCO3 peer", role, code));
        (f[3].to_string(), f[4].to_string())
    };
    let (token, h) = credentials(host, "host");
    let (other, g) = credentials(guest, "joiner");
    assert_eq!(token, other);
    assert_ne!(h, g);
    guest
        .send_to(&padded(&format!("CCO3 relay\n{g}"), 64), srv)
        .unwrap();
    assert_eq!(read(host), format!("CCO3 relayasked\n{token}"));
    host.send_to(&padded(&format!("CCO3 relay\n{h}"), 64), srv)
        .unwrap();
    for socket in [host, guest] {
        assert_eq!(read(socket), format!("CCO3 relayed\n{token}"));
    }
    let frame = |key| {
        let mut d = format!("CCO3 data\n{token}\n{key}\n").into_bytes();
        d.extend_from_slice(&guest.local_addr().unwrap().port().to_be_bytes());
        d.extend_from_slice(b"\xff\n\0");
        d.resize(1200, b' ');
        d
    };
    (frame(h), frame(g))
}

#[test]
fn v3_shared_router_over_udp() {
    let (_server, srv) = start();
    let host = sock();
    let (code, _) = host_v3(&host, srv, "public", 4);
    let guests = [sock(), sock(), sock()];
    let frames = guests.each_ref().map(|guest| {
        guest.send_to(&padded(&join_v3(&code), 300), srv).unwrap();
        establish_relay(&host, guest, srv, &code)
    });
    for (guest, (from_host, from_guest)) in guests.iter().zip(frames) {
        host.send_to(&from_host, srv).unwrap();
        assert_eq!(read_bytes(guest), from_guest);
        guest.send_to(&from_guest, srv).unwrap();
        assert_eq!(read_bytes(&host), from_host);
    }
}

#[test]
fn whoami_host_join_relay() {
    let (_server, srv) = start();
    let (a, b) = (sock(), sock());

    b.send_to(&padded("CCO3 whoami", 64), srv).unwrap();
    assert_eq!(
        read(&b),
        format!("CCO3 youare\n127.0.0.1:{}", b.local_addr().unwrap().port())
    );

    // Bigger than the receive buffer: dropped, not answered as its first 2,048 bytes.
    b.set_read_timeout(Some(Duration::from_millis(500)))
        .unwrap();
    b.send_to(&padded("CCO3 whoami", 3000), srv).unwrap();
    assert!(b.recv(&mut [0u8; 64]).is_err());
    b.set_read_timeout(Some(Duration::from_secs(2))).unwrap();

    let lan = |s: &UdpSocket| format!("127.0.0.1:{}", s.local_addr().unwrap().port());
    a.send_to(
        &padded(
            &format!(
                "CCO3 host\n-\npublic\n23\nAnn\nDuel\nHills\n0\n1\n4\n{}\n1\n-\n-",
                lan(&a)
            ),
            64,
        ),
        srv,
    )
    .unwrap();
    let hosted = read(&a);
    let code = hosted.lines().nth(1).unwrap().to_string();
    assert!(hosted.starts_with("CCO3 hosted\n"));

    b.send_to(
        &padded(&format!("CCO3 join\n{code}\n{}\n23", lan(&b)), 300),
        srv,
    )
    .unwrap();
    let (from_host, from_guest) = establish_relay(&a, &b, srv, &code);
    b.send_to(b"12 a\n", srv).unwrap();
    b.send_to(&from_guest, srv).unwrap();
    assert_eq!(read_bytes(&a), from_host);
    a.send_to(&from_host, srv).unwrap();
    assert_eq!(read_bytes(&b), from_guest);

    // Obsolete service requests must neither receive a reply nor cross a live relay.
    b.send_to(&padded("CCO1 whoami", 64), srv).unwrap();
    b.send_to(&padded("CCO2 whoami", 64), srv).unwrap();
    b.send_to(&padded("CCO3 whoami", 64), srv).unwrap();
    assert!(read(&b).starts_with("CCO3 youare\n"));
    a.set_read_timeout(Some(Duration::from_millis(500)))
        .unwrap();
    assert!(
        a.recv(&mut [0u8; 64]).is_err(),
        "whoami must not be forwarded"
    );
}

#[test]
fn closed_stdout_does_not_stop_the_server() {
    let (mut server, srv) = start();
    server.1 = None; // the read end of the log pipe goes away
    let (a, b) = (sock(), sock());
    let lan = |s: &UdpSocket| format!("127.0.0.1:{}", s.local_addr().unwrap().port());
    a.send_to(
        &padded(
            &format!(
                "CCO3 host\n-\npublic\n23\nAnn\nD\nH\n0\n1\n4\n{}\n1\n-\n-",
                lan(&a)
            ),
            64,
        ),
        srv,
    )
    .unwrap();
    let code = read(&a).lines().nth(1).unwrap().to_string();
    b.send_to(
        &padded(&format!("CCO3 join\n{code}\n{}\n23", lan(&b)), 300),
        srv,
    )
    .unwrap();
    read(&b); // a join is logged, so the next tick writes to the closed pipe
    std::thread::sleep(Duration::from_millis(2500));
    b.send_to(&padded("CCO3 whoami", 64), srv).unwrap();
    assert!(read(&b).starts_with("CCO3 youare\n"));
}

fn request(s: &UdpSocket, srv: SocketAddr, text: &str) -> String {
    s.send_to(&padded(text, 300), srv).unwrap();
    read(s)
}

fn host_v3(host: &UdpSocket, srv: SocketAddr, vis: &str, capacity: u8) -> (String, String) {
    let reply = request(
        host,
        srv,
        &format!(
            "CCO3 host\n-\n{vis}\n23\nAnn\nDuel\nHills\n0\n1\n{capacity}\n127.0.0.1:1\n1\n-\n-"
        ),
    );
    let fields: Vec<_> = reply.lines().collect();
    assert_eq!(fields[0], "CCO3 hosted");
    (fields[1].into(), fields[2].into())
}

fn join_v3(code: &str) -> String {
    format!("CCO3 join\n{code}\n127.0.0.1:2\n23")
}

#[test]
fn v3_competing_joins_repeat_and_shrink() {
    let (_server, srv) = start();
    let (host, b, c, d) = (sock(), sock(), sock(), sock());
    let (code, secret) = host_v3(&host, srv, "public", 4);
    let join = join_v3(&code);
    let first = request(&b, srv, &join);
    let notice = read(&host);
    assert_eq!(request(&b, srv, &join), first);
    assert_eq!(read(&host), notice);
    let token = first.lines().nth(3).unwrap();
    assert_eq!(notice.lines().nth(3), Some(token));
    assert_ne!(notice.lines().nth(4), first.lines().nth(4));
    let refresh = |capacity, rev| {
        format!("CCO3 host\n{secret}\npublic\n23\nAnn\nDuel\nHills\n0\n2\n{capacity}\n127.0.0.1:1\n{rev}\n{token}\n-")
    };
    assert!(request(&host, srv, &refresh(3, 2)).starts_with("CCO3 hosted\n"));
    let gate = std::sync::Barrier::new(2);
    std::thread::scope(|scope| {
        for guest in [&c, &d] {
            let gate = &gate;
            let join = &join;
            scope.spawn(move || {
                gate.wait();
                guest.send_to(&padded(join, 300), srv).unwrap()
            });
        }
    });
    let mut replies = [read(&c), read(&d)];
    replies.sort();
    assert_eq!(replies[0], format!("CCO3 full\n{code}"));
    assert!(replies[1].starts_with("CCO3 peer\njoiner\n"));
    assert_eq!(read(&host).lines().nth(3), replies[1].lines().nth(3));
    assert!(request(&b, srv, "CCO3 list\n23\n0").ends_with("\n1\n3\n3"));
    assert!(request(&host, srv, &refresh(2, 3)).starts_with("CCO3 hosted\n"));
    assert!(request(&b, srv, "CCO3 list\n23\n0").ends_with("\n1\n2\n2"));
    for guest in [&c, &d] {
        assert_eq!(request(guest, srv, &join), format!("CCO3 full\n{code}"));
    }
}

#[test]
fn v3_private_code_and_mismatch() {
    let (_server, srv) = start();
    let (host, guest) = (sock(), sock());
    let (code, _) = host_v3(&host, srv, "private", 4);
    assert_eq!(request(&guest, srv, "CCO3 list\n23\n0"), "CCO3 games\n0\n0");
    let wrong = format!("CCO3 join\n{code}\n127.0.0.1:2\n22");
    assert_eq!(
        request(&guest, srv, &wrong),
        format!("CCO3 mismatch\n{code}")
    );
    assert!(request(&guest, srv, &join_v3(&code)).starts_with("CCO3 peer\njoiner\n"));
    assert!(read(&host).starts_with("CCO3 peer\nhost\n"));
}

#[test]
fn v3_pending_seat_expires_over_udp() {
    let (_server, srv) = start();
    let (host, guest, late) = (sock(), sock(), sock());
    let (code, secret) = host_v3(&host, srv, "public", 2);
    assert!(request(&guest, srv, &join_v3(&code)).starts_with("CCO3 peer\njoiner\n"));
    read(&host);
    assert_eq!(
        request(&late, srv, &join_v3(&code)),
        format!("CCO3 full\n{code}")
    );
    // Exercise the real service clock through the 30-second introduction lease.
    for rev in 2..=7 {
        std::thread::sleep(Duration::from_secs(5));
        let refresh = format!(
            "CCO3 host\n{secret}\npublic\n23\nAnn\nDuel\nHills\n0\n1\n2\n127.0.0.1:1\n{rev}\n-\n-"
        );
        assert_eq!(
            request(&host, srv, &refresh),
            format!("CCO3 hosted\n{code}\n{secret}\n{rev}")
        );
    }
    assert!(request(&late, srv, &join_v3(&code)).starts_with("CCO3 peer\njoiner\n"));
}

#[test]
fn private_guest_pair_over_udp() {
    let (_server, srv) = start();
    let (host, b, d) = (sock(), sock(), sock());
    let (code, secret) = host_v3(&host, srv, "private", 4);
    let [b_token, d_token] = [&b, &d].map(|guest| {
        let p = request(guest, srv, &join_v3(&code));
        let token = p.lines().nth(3).unwrap();
        assert_eq!(read(&host).lines().nth(3), Some(token));
        token.to_owned()
    });
    let refresh = format!("CCO3 host\n{secret}\nprivate\n23\nAnn\nDuel\nHills\n0\n3\n4\n127.0.0.1:1\n2\n{b_token},{d_token}\n-");
    assert_eq!(
        request(&host, srv, &refresh),
        format!("CCO3 hosted\n{code}\n{secret}\n2")
    );
    host.send_to(format!("CCO3 unhost\n{secret}\n3").as_bytes(), srv)
        .unwrap();
    let setup = format!("CCO3 pairs\n{secret}\n4\n000000000000000a\n{b_token}\n-\n{d_token}\n-\n000000000000000b\n-");
    host.send_to(&padded(&setup, 1200), srv).unwrap();
    let [(token, b_key), (other, d_key)] =
        [(&b, &d, "3"), (&d, &b, "1")].map(|(guest, peer, slot)| {
            let reply = read(guest);
            let f: Vec<_> = reply.lines().collect();
            assert_eq!(
                &f[..5],
                [
                    "CCO3 pair",
                    "000000000000000a",
                    "4",
                    "000000000000000b",
                    slot
                ]
            );
            assert_eq!(f[7], peer.local_addr().unwrap().to_string());
            assert_eq!(f[8], "127.0.0.1:2");
            (f[5].to_owned(), f[6].to_owned())
        });
    assert_eq!(token, other);
    assert_ne!(b_key, d_key);
    b.send_to(&padded(&format!("CCO3 relay\n{b_key}"), 64), srv)
        .unwrap();
    assert_eq!(read(&d), format!("CCO3 relayasked\n{token}"));
    assert_eq!(
        request(&d, srv, &format!("CCO3 relay\n{d_key}")),
        format!("CCO3 relayed\n{token}")
    );
    assert_eq!(read(&b), format!("CCO3 relayed\n{token}"));
    let frame = |key| padded(&format!("CCO3 data\n{token}\n{key}\nx"), 1200);
    d.send_to(&frame(&d_key), srv).unwrap();
    assert_eq!(read_bytes(&b), frame(&b_key));
}
