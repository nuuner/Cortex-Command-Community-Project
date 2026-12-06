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
    let mut buf = [0u8; 2048];
    let n = s.recv(&mut buf).unwrap();
    String::from_utf8_lossy(&buf[..n]).into_owned()
}

#[test]
fn whoami_host_join_relay() {
    let (_server, srv) = start();
    let (a, b) = (sock(), sock());

    b.send_to(&padded("CCO1 whoami", 64), srv).unwrap();
    assert_eq!(
        read(&b),
        format!("CCO1 youare\n127.0.0.1:{}", b.local_addr().unwrap().port())
    );

    // Bigger than the receive buffer: dropped, not answered as its first 2,048 bytes.
    b.set_read_timeout(Some(Duration::from_millis(500)))
        .unwrap();
    b.send_to(&padded("CCO1 whoami", 3000), srv).unwrap();
    assert!(b.recv(&mut [0u8; 64]).is_err());
    b.set_read_timeout(Some(Duration::from_secs(2))).unwrap();

    let lan = |s: &UdpSocket| format!("127.0.0.1:{}", s.local_addr().unwrap().port());
    a.send_to(
        &padded(
            &format!("CCO1 host\n-\npublic\n12\nAnn\nDuel\nHills\n0\n{}", lan(&a)),
            64,
        ),
        srv,
    )
    .unwrap();
    let hosted = read(&a);
    let code = hosted.lines().nth(1).unwrap().to_string();
    assert!(hosted.starts_with("CCO1 hosted\n"));

    b.send_to(
        &padded(&format!("CCO1 join\n{code}\n{}", lan(&b)), 300),
        srv,
    )
    .unwrap();
    let key_of = |s: &UdpSocket, role: &str| {
        let n = read(s);
        let f: Vec<&str> = n.split('\n').collect();
        assert_eq!((f[0], f[1], f[2]), ("CCO1 peer", role, code.as_str()));
        f[4].to_string()
    };
    let key_a = key_of(&a, "host");
    let key_b = key_of(&b, "joiner");

    for (s, key) in [(&a, &key_a), (&b, &key_b)] {
        s.send_to(&padded(&format!("CCO1 relay\n{key}"), 64), srv)
            .unwrap();
    }
    // The first side's reply may be `relayasked` for the other; wait for `relayed` on both.
    for s in [&a, &b] {
        while !read(s).starts_with("CCO1 relayed") {}
    }

    b.send_to(b"12 a\n", srv).unwrap();
    assert_eq!(read(&a), "12 a\n");
    a.send_to(b"12 a\n", srv).unwrap();
    assert_eq!(read(&b), "12 a\n");

    b.send_to(&padded("CCO1 whoami", 64), srv).unwrap();
    assert!(read(&b).starts_with("CCO1 youare\n"));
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
            &format!("CCO1 host\n-\npublic\n12\nAnn\nD\nH\n0\n{}", lan(&a)),
            64,
        ),
        srv,
    )
    .unwrap();
    let code = read(&a).lines().nth(1).unwrap().to_string();
    b.send_to(
        &padded(&format!("CCO1 join\n{code}\n{}", lan(&b)), 300),
        srv,
    )
    .unwrap();
    read(&b); // a join is logged, so the next tick writes to the closed pipe
    std::thread::sleep(Duration::from_millis(2500));
    b.send_to(&padded("CCO1 whoami", 64), srv).unwrap();
    assert!(read(&b).starts_with("CCO1 youare\n"));
}
