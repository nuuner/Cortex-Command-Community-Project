//! Wire messages. Every byte of a request is hostile: nothing here panics or indexes.
use std::net::SocketAddrV4;

pub const MAGIC: &[u8] = b"CCO1 ";
pub const NAME_MAX: usize = 32;
pub const TITLE_MAX: usize = 64;
pub const VERSION_MAX: usize = 32;
pub const CODE_ALPHABET: &str = "ABCDEFGHJKMNPQRSTUVWXYZ23456789";
pub const CODE_LEN: usize = 6;

pub enum Request {
    WhoAmI,
    /// `secret` is `-` the first time, else 16 lowercase hex.
    Host {
        secret: String,
        public: bool,
        version: String,
        name: String,
        activity: String,
        scene: String,
        full: bool,
        lan: SocketAddrV4,
    },
    Unhost {
        secret: String,
    },
    List {
        version: String,
        page: u16,
    },
    Join {
        code: String,
        lan: SocketAddrV4,
    },
    /// `key` is the private key from this machine's own `peer` notice.
    Relay {
        key: String,
    },
    /// Match numbers: the validated `key=value` pairs in `STATS_KEYS` order, joined by tabs.
    Stats {
        line: String,
    },
    /// One piece of a desync's log: `desync`, then the validated pairs in `DESYNC_KEYS` order, joined by tabs.
    Desync {
        line: String,
    },
}

pub struct GameLine {
    pub code: String,
    pub name: String,
    pub activity: String,
    pub scene: String,
    pub full: bool,
}

pub enum Reply {
    YouAre(SocketAddrV4),
    Hosted {
        code: String,
        secret: String,
    },
    Games {
        page: u16,
        more: bool,
        games: Vec<GameLine>,
    },
    Peer {
        /// True in the notice to the game's host, false in the one to the joiner.
        as_host: bool,
        code: String,
        token: String,
        /// Private to the recipient: proves a `relay` comes from the machine the notice went to.
        key: String,
        public: SocketAddrV4,
        lan: SocketAddrV4,
        name: String,
    },
    NoGame(String),
    Full(String),
    RelayAsked(String),
    Relayed(String),
}

impl Reply {
    pub fn to_bytes(&self) -> Vec<u8> {
        let bit = |b: &bool| if *b { "1" } else { "0" };
        let text = match self {
            Reply::YouAre(a) => format!("CCO1 youare\n{a}"),
            Reply::Hosted { code, secret } => format!("CCO1 hosted\n{code}\n{secret}"),
            Reply::Games { page, more, games } => {
                let mut s = format!("CCO1 games\n{page}\n{}", bit(more));
                for g in games {
                    s += &format!(
                        "\n{}\n{}\n{}\n{}\n{}",
                        g.code,
                        g.name,
                        g.activity,
                        g.scene,
                        bit(&g.full)
                    );
                }
                s
            }
            Reply::Peer {
                as_host,
                code,
                token,
                key,
                public,
                lan,
                name,
            } => {
                let role = if *as_host { "host" } else { "joiner" };
                format!("CCO1 peer\n{role}\n{code}\n{token}\n{key}\n{public}\n{lan}\n{name}")
            }
            Reply::NoGame(c) => format!("CCO1 nogame\n{c}"),
            Reply::Full(c) => format!("CCO1 full\n{c}"),
            Reply::RelayAsked(t) => format!("CCO1 relayasked\n{t}"),
            Reply::Relayed(t) => format!("CCO1 relayed\n{t}"),
        };
        text.into_bytes()
    }
}

/// Printable ASCII only, trimmed, cut to max bytes.
pub fn clean(text: &str, max: usize) -> String {
    let s: String = text.chars().filter(|c| (' '..='~').contains(c)).collect();
    let s = s.trim_matches(' ');
    s[..s.len().min(max)].trim_end_matches(' ').to_string()
}

/// Player names: letters and digits only, cut to max.
pub fn clean_name(text: &str, max: usize) -> String {
    text.chars()
        .filter(char::is_ascii_alphanumeric)
        .take(max)
        .collect()
}

fn hex16(s: &str) -> Option<String> {
    (s.len() == 16 && s.bytes().all(|b| matches!(b, b'0'..=b'9' | b'a'..=b'f')))
        .then(|| s.to_string())
}

fn code(s: &str) -> Option<String> {
    let up = s.to_ascii_uppercase();
    (up.len() == CODE_LEN && up.chars().all(|c| CODE_ALPHABET.contains(c))).then_some(up)
}

fn addr(s: &str) -> Option<SocketAddrV4> {
    s.parse::<SocketAddrV4>().ok().filter(|a| a.port() != 0)
}

fn flag(s: &str) -> Option<bool> {
    match s {
        "0" => Some(false),
        "1" => Some(true),
        _ => None,
    }
}

fn version(s: &str) -> Option<String> {
    Some(clean(s, VERSION_MAX)).filter(|v| !v.is_empty())
}

/// The keys of a `stats` report, in the order they are stored.
const STATS_KEYS: [&str; 26] = [
    "v",
    "match",
    "seq",
    "final",
    "ver",
    "os",
    "player",
    "link",
    "activity",
    "scene",
    "played_s",
    "updates",
    "ping_typ",
    "ping_worst",
    "delay_now",
    "delay_max",
    "waits",
    "wait_ms",
    "frame_typ_ms",
    "frame_worst_ms",
    "desyncs",
    "repairs",
    "repair_bytes",
    "lost",
    "sent",
    "end",
];

fn stats_value_ok(key: &str, v: &str) -> bool {
    let text = |max: usize| v.len() <= max && v.bytes().all(|b| (b' '..=b'~').contains(&b));
    match key {
        "v" => v == "1",
        "match" => hex16(v).is_some(),
        "final" => flag(v).is_some(),
        "ver" => !v.is_empty() && text(VERSION_MAX),
        "os" => matches!(v, "win" | "mac" | "linux"),
        "player" => matches!(v, "1" | "2"),
        "link" => matches!(v, "relay" | "direct"),
        "activity" | "scene" => text(TITLE_MAX),
        "end" => matches!(v, "running" | "finished" | "left" | "lost" | "desync"),
        _ => (1..=12).contains(&v.len()) && v.bytes().all(|b| b.is_ascii_digit()),
    }
}

/// Every key exactly once with a valid value, else None.
fn stats(pairs: &[&str]) -> Option<Request> {
    let mut found: [Option<&str>; STATS_KEYS.len()] = [None; STATS_KEYS.len()];
    for p in pairs {
        let (k, v) = p.split_once('=')?;
        let i = STATS_KEYS.iter().position(|x| *x == k)?;
        if found[i].is_some() || !stats_value_ok(k, v) {
            return None;
        }
        found[i] = Some(p);
    }
    let all: Option<Vec<&str>> = found.into_iter().collect();
    Some(Request::Stats {
        line: all?.join("\t"),
    })
}

/// The keys of a `desync` piece, in the order they are stored.
const DESYNC_KEYS: [&str; 7] = ["v", "match", "player", "n", "part", "parts", "data"];

/// 1 to 3 digits, no sign.
fn small(v: &str) -> Option<u16> {
    if (1..=3).contains(&v.len()) && v.bytes().all(|b| b.is_ascii_digit()) {
        v.parse().ok()
    } else {
        None
    }
}

/// Standard base64 with padding, a multiple of 4 characters.
fn base64_ok(v: &str) -> bool {
    let body = v.trim_end_matches('=');
    (4..=crate::state::DESYNC_DATA_MAX).contains(&v.len())
        && v.len().is_multiple_of(4)
        && v.len() - body.len() <= 2
        && body
            .bytes()
            .all(|b| b.is_ascii_alphanumeric() || b == b'+' || b == b'/')
}

/// Every key exactly once with a valid value, else None.
fn desync(pairs: &[&str]) -> Option<Request> {
    let mut found: [Option<&str>; DESYNC_KEYS.len()] = [None; DESYNC_KEYS.len()];
    for p in pairs {
        let (k, v) = p.split_once('=')?;
        let i = DESYNC_KEYS.iter().position(|x| *x == k)?;
        let ok = match k {
            "v" => v == "1",
            "match" => hex16(v).is_some(),
            "player" => matches!(v, "1" | "2"),
            "n" => matches!(small(v), Some(1..=3)),
            "part" | "parts" => small(v).is_some(),
            _ => base64_ok(v),
        };
        if found[i].is_some() || !ok {
            return None;
        }
        found[i] = Some(p);
    }
    let all: Vec<&str> = found.into_iter().collect::<Option<_>>()?;
    let num = |i: usize| small(all[i].split_once('=')?.1);
    let (part, parts) = (num(4)?, num(5)?);
    ((1..=256).contains(&parts) && (1..=parts).contains(&part)).then(|| Request::Desync {
        line: format!("desync\t{}", all.join("\t")),
    })
}

/// None for anything that isn't a well-formed request.
pub fn parse(datagram: &[u8]) -> Option<Request> {
    if datagram.len() > crate::state::MAX_DATAGRAM
        || !datagram.starts_with(MAGIC)
        || !datagram.is_ascii()
    {
        return None;
    }
    let text = std::str::from_utf8(datagram).ok()?.trim_end_matches(' ');
    let mut lines = text.get(MAGIC.len()..)?.split('\n');
    let verb = lines.next()?;
    let f: Vec<&str> = lines.collect();
    match (verb, f.as_slice()) {
        ("whoami", []) => Some(Request::WhoAmI),
        ("host", [secret, vis, ver, name, activity, scene, full, lan]) => Some(Request::Host {
            secret: if *secret == "-" {
                "-".to_string()
            } else {
                hex16(secret)?
            },
            public: match *vis {
                "public" => true,
                "private" => false,
                _ => return None,
            },
            version: version(ver)?,
            name: clean_name(name, NAME_MAX),
            activity: clean(activity, TITLE_MAX),
            scene: clean(scene, TITLE_MAX),
            full: flag(full)?,
            lan: addr(lan)?,
        }),
        ("unhost", [secret]) => Some(Request::Unhost {
            secret: hex16(secret)?,
        }),
        ("list", [ver, page]) => {
            if page.is_empty() || !page.bytes().all(|b| b.is_ascii_digit()) {
                return None;
            }
            Some(Request::List {
                version: version(ver)?,
                page: page.parse().ok()?,
            })
        }
        ("join", [c, lan]) => Some(Request::Join {
            code: code(c)?,
            lan: addr(lan)?,
        }),
        ("relay", [key]) => Some(Request::Relay { key: hex16(key)? }),
        ("stats", pairs) => stats(pairs),
        ("desync", pairs) => desync(pairs),
        _ => None,
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn parses_host() {
        let r =
            parse(b"CCO1 host\n-\npublic\n12\nDomen\nDuel\nKetanot Hills\n0\n192.168.1.5:5000   ");
        assert!(matches!(
            r,
            Some(Request::Host {
                public: true,
                full: false,
                ..
            })
        ));
    }
    #[test]
    fn rejects_garbage() {
        for bad in [
            &b""[..],
            b"CCO1",
            b"CCO1 ",
            b"CCO1 host",
            b"CCO1 host\n-\nmaybe\n12\nn\na\ns\n0\n1.2.3.4:5",
            b"CCO1 host\n-\npublic\n12\nn\na\ns\n0\nnot-an-address",
            b"CCO1 list\n12\n-1",
            b"CCO1 list\n12\n70000",
            b"hello",
            b"12 a\n",
            b"CCO1 join\nABC\n1.2.3.4:5",
            &[0xff, 0xfe, 0x00][..],
        ] {
            assert!(parse(bad).is_none(), "{:?}", bad);
        }
    }
    #[test]
    fn cleans_text() {
        assert_eq!(clean("a\u{7}b\u{e9}c", 32), "abc");
        assert_eq!(clean(&"x".repeat(40), 32).len(), 32);
    }
    #[test]
    fn host_fields_are_cleaned_and_cut() {
        let long = "N".repeat(100);
        let d = format!("CCO1 host\n-\nprivate\n12\n{long}\nA\nS\n1\n10.0.0.2:1");
        match parse(d.as_bytes()) {
            Some(Request::Host { name, .. }) => assert_eq!(name.len(), 32),
            _ => panic!(),
        }
    }
    #[test]
    fn names_keep_letters_and_digits_only() {
        let d = "CCO1 host\n-\nprivate\n12\nMr / Bl=ob!\nA\nS\n1\n10.0.0.2:1";
        match parse(d.as_bytes()) {
            Some(Request::Host { name, .. }) => assert_eq!(name, "MrBlob"),
            _ => panic!(),
        }
    }
    #[test]
    fn code_must_be_six_from_the_alphabet() {
        assert!(parse(b"CCO1 join\nK7M2QX\n10.0.0.2:1").is_some());
        assert!(parse(b"CCO1 join\nk7m2qx\n10.0.0.2:1").is_some()); // taken in any case, stored upper
        assert!(parse(b"CCO1 join\nK7M2Q0\n10.0.0.2:1").is_none()); // 0 isn't in the alphabet
    }
    #[test]
    fn replies_round_trip_as_text() {
        let b = Reply::Hosted {
            code: "K7M2QX".into(),
            secret: "0123456789abcdef".into(),
        }
        .to_bytes();
        assert_eq!(b, b"CCO1 hosted\nK7M2QX\n0123456789abcdef");
    }

    // Additional cases.
    const SECRET: &str = "0123456789abcdef";
    fn addr(s: &str) -> SocketAddrV4 {
        s.parse().unwrap()
    }

    #[test]
    fn parses_each_request_kind() {
        assert!(matches!(parse(b"CCO1 whoami"), Some(Request::WhoAmI)));
        assert!(matches!(parse(b"CCO1 whoami   "), Some(Request::WhoAmI)));
        let h = parse(
            format!("CCO1 host\n{SECRET}\nprivate\nv1\nBob\nDuel\nHills\n1\n10.0.0.2:77")
                .as_bytes(),
        );
        match h {
            Some(Request::Host {
                secret,
                public,
                version,
                name,
                activity,
                scene,
                full,
                lan,
            }) => {
                assert_eq!(secret, SECRET);
                assert!(!public && full);
                assert_eq!(
                    (
                        version.as_str(),
                        name.as_str(),
                        activity.as_str(),
                        scene.as_str()
                    ),
                    ("v1", "Bob", "Duel", "Hills")
                );
                assert_eq!(lan, addr("10.0.0.2:77"));
            }
            _ => panic!(),
        }
        match parse(format!("CCO1 unhost\n{SECRET}").as_bytes()) {
            Some(Request::Unhost { secret }) => assert_eq!(secret, SECRET),
            _ => panic!(),
        }
        match parse(b"CCO1 list\nv1\n65535 ") {
            Some(Request::List { version, page }) => {
                assert_eq!((version.as_str(), page), ("v1", 65535))
            }
            _ => panic!(),
        }
        match parse(b"CCO1 join\nk7m2qx\n10.0.0.2:1") {
            Some(Request::Join { code, lan }) => {
                assert_eq!((code.as_str(), lan), ("K7M2QX", addr("10.0.0.2:1")))
            }
            _ => panic!(),
        }
        match parse(format!("CCO1 relay\n{SECRET}  ").as_bytes()) {
            Some(Request::Relay { key }) => assert_eq!(key, SECRET),
            _ => panic!(),
        }
    }
    #[test]
    fn first_host_secret_is_a_dash_and_empty_text_fields_are_allowed() {
        match parse(b"CCO1 host\n-\npublic\nv\n\n\n\n0\n1.2.3.4:5") {
            Some(Request::Host {
                secret,
                name,
                activity,
                scene,
                ..
            }) => {
                assert_eq!(secret, "-");
                assert!(name.is_empty() && activity.is_empty() && scene.is_empty());
            }
            _ => panic!(),
        }
    }
    #[test]
    fn rejects_wrong_line_counts() {
        for bad in [
            &b"CCO1 whoami\nx"[..],
            b"CCO1 whoami\n",
            b"CCO1 unhost",
            b"CCO1 unhost\n0123456789abcdef\nextra",
            b"CCO1 list\nv1",
            b"CCO1 list\nv1\n0\n0",
            b"CCO1 join\nK7M2QX",
            b"CCO1 relay",
            b"CCO1 host\n-\npublic\nv\nn\na\ns\n0",
            b"CCO1 host\n-\npublic\nv\nn\na\ns\n0\n1.2.3.4:5\nx",
            b"CCO1 nonsense",
            b"CCO1  whoami",
            b"cco1 whoami",
        ] {
            assert!(parse(bad).is_none(), "{:?}", bad);
        }
    }
    #[test]
    fn rejects_bad_ports_secrets_and_versions() {
        for bad in [
            &b"CCO1 join\nK7M2QX\n1.2.3.4:0"[..],
            b"CCO1 join\nK7M2QX\n1.2.3.4:65536",
            b"CCO1 join\nK7M2QX\n1.2.3.4",
            b"CCO1 join\nK7M2QX\n[::1]:5",
            b"CCO1 unhost\n-",
            b"CCO1 unhost\n0123456789ABCDEF",
            b"CCO1 unhost\n0123456789abcde",
            b"CCO1 relay\n0123456789abcdeg",
            b"CCO1 list\n\n0",
            b"CCO1 list\n\x07\n0",
            b"CCO1 list\nv\n+1",
            b"CCO1 list\nv\n",
            b"CCO1 host\nxyz\npublic\nv\nn\na\ns\n0\n1.2.3.4:5",
            b"CCO1 host\n-\npublic\n\nn\na\ns\n0\n1.2.3.4:5",
            b"CCO1 host\n-\npublic\nv\nn\na\ns\n2\n1.2.3.4:5",
            b"CCO1 host\n-\npublic\nv\nn\na\ns\n0\n1.2.3.4:0",
        ] {
            assert!(parse(bad).is_none(), "{:?}", bad);
        }
    }
    #[test]
    fn rejects_non_ascii_anywhere() {
        assert!(
            parse("CCO1 host\n-\npublic\nv\nDom\u{e9}n\na\ns\n0\n1.2.3.4:5".as_bytes()).is_none()
        );
        assert!(parse("CCO1 list\nv\u{e9}\n0".as_bytes()).is_none());
        assert!(parse(b"CCO1 whoami\xff").is_none());
    }
    #[test]
    fn long_version_is_cut() {
        let d = format!("CCO1 list\n{}\n3", "v".repeat(100));
        match parse(d.as_bytes()) {
            Some(Request::List { version, .. }) => assert_eq!(version.len(), VERSION_MAX),
            _ => panic!(),
        }
    }
    #[test]
    fn never_panics_on_any_prefix_or_byte() {
        let d = b"CCO1 host\n-\npublic\n12\nDomen\nDuel\nHills\n0\n192.168.1.5:5000";
        for i in 0..=d.len() {
            let _ = parse(&d[..i]);
        }
        for b in 0..=255u8 {
            let _ = parse(&[b'C', b'C', b'O', b'1', b' ', b]);
        }
    }
    #[test]
    fn every_reply_has_its_text() {
        let a = addr("1.2.3.4:5");
        assert_eq!(Reply::YouAre(a).to_bytes(), b"CCO1 youare\n1.2.3.4:5");
        let g = |c: &str, full| GameLine {
            code: c.into(),
            name: "n".into(),
            activity: "a".into(),
            scene: "s".into(),
            full,
        };
        assert_eq!(
            Reply::Games {
                page: 2,
                more: true,
                games: vec![g("AAAAAA", false), g("BBBBBB", true)]
            }
            .to_bytes(),
            b"CCO1 games\n2\n1\nAAAAAA\nn\na\ns\n0\nBBBBBB\nn\na\ns\n1"
        );
        assert_eq!(
            Reply::Games {
                page: 0,
                more: false,
                games: vec![]
            }
            .to_bytes(),
            b"CCO1 games\n0\n0"
        );
        assert_eq!(
            Reply::Peer {
                as_host: false,
                code: "K7M2QX".into(),
                token: SECRET.into(),
                key: "fedcba9876543210".into(),
                public: a,
                lan: addr("10.0.0.2:6"),
                name: "Bob".into()
            }
            .to_bytes(),
            b"CCO1 peer\njoiner\nK7M2QX\n0123456789abcdef\nfedcba9876543210\n1.2.3.4:5\n10.0.0.2:6\nBob"
        );
        assert_eq!(
            Reply::NoGame("K7M2QX".into()).to_bytes(),
            b"CCO1 nogame\nK7M2QX"
        );
        assert_eq!(
            Reply::Full("K7M2QX".into()).to_bytes(),
            b"CCO1 full\nK7M2QX"
        );
        assert_eq!(
            Reply::RelayAsked(SECRET.into()).to_bytes(),
            b"CCO1 relayasked\n0123456789abcdef"
        );
        assert_eq!(
            Reply::Relayed(SECRET.into()).to_bytes(),
            b"CCO1 relayed\n0123456789abcdef"
        );
    }
    #[test]
    fn worst_case_notices_fit_the_join_padding() {
        let a: SocketAddrV4 = "255.255.255.255:65535".parse().unwrap();
        let peer = |as_host| {
            Reply::Peer {
                as_host,
                code: "ZZZZZZ".into(),
                token: SECRET.into(),
                key: SECRET.into(),
                public: a,
                lan: a,
                name: "N".repeat(NAME_MAX),
            }
            .to_bytes()
            .len()
        };
        assert!(peer(true) + peer(false) <= 300);
    }
    #[test]
    fn oversize_datagram_is_rejected() {
        let mut d = b"CCO1 whoami".to_vec();
        d.resize(1200, b' ');
        assert!(parse(&d).is_some());
        d.push(b' ');
        assert!(parse(&d).is_none());
    }
    #[test]
    fn clean_trims_spaces() {
        assert_eq!(clean("  1 2 \u{7} ", 32), "1 2");
        match parse(b"CCO1 list\n 12\n0") {
            Some(Request::List { version, .. }) => assert_eq!(version, "12"),
            _ => panic!(),
        }
    }
    #[test]
    fn activity_and_scene_are_cut() {
        let long = "A".repeat(100);
        let d = format!("CCO1 host\n-\npublic\n12\nn\n{long}\n{long}\n0\n10.0.0.2:1");
        match parse(d.as_bytes()) {
            Some(Request::Host {
                activity, scene, ..
            }) => {
                assert_eq!((activity.len(), scene.len()), (TITLE_MAX, TITLE_MAX))
            }
            _ => panic!(),
        }
    }
    const STATS: [(&str, &str); 26] = [
        ("v", "1"),
        ("match", "0123456789abcdef"),
        ("seq", "1"),
        ("final", "0"),
        ("ver", "12"),
        ("os", "mac"),
        ("player", "1"),
        ("link", "relay"),
        ("activity", "Duel"),
        ("scene", "Hills"),
        ("played_s", "60"),
        ("updates", "3600"),
        ("ping_typ", "20"),
        ("ping_worst", "90"),
        ("delay_now", "2"),
        ("delay_max", "4"),
        ("waits", "1"),
        ("wait_ms", "30"),
        ("frame_typ_ms", "16"),
        ("frame_worst_ms", "40"),
        ("desyncs", "0"),
        ("repairs", "0"),
        ("repair_bytes", "0"),
        ("lost", "0"),
        ("sent", "5000"),
        ("end", "running"),
    ];
    fn stats_with(change: &[(&str, &str)]) -> Vec<u8> {
        let mut d = String::from("CCO1 stats");
        for (k, v) in STATS {
            let v = change.iter().find(|c| c.0 == k).map_or(v, |c| c.1);
            d += &format!("\n{k}={v}");
        }
        d.into_bytes()
    }
    #[test]
    fn parses_stats_in_table_order() {
        let want = STATS.map(|(k, v)| format!("{k}={v}")).join("\t");
        match parse(&stats_with(&[])) {
            Some(Request::Stats { line }) => assert_eq!(line, want),
            _ => panic!(),
        }
        let text = String::from_utf8(stats_with(&[])).unwrap();
        let mut rows: Vec<&str> = text.split('\n').skip(1).collect();
        rows.reverse();
        let d = format!("CCO1 stats\n{}", rows.join("\n"));
        match parse(d.as_bytes()) {
            Some(Request::Stats { line }) => assert_eq!(line, want),
            _ => panic!(),
        }
    }
    #[test]
    fn rejects_bad_stats() {
        let long = "A".repeat(TITLE_MAX + 1);
        let mut unknown = stats_with(&[]);
        unknown.extend(b"\nextra=1");
        let mut dup = stats_with(&[]);
        dup.extend(b"\nsent=1");
        let missing = stats_with(&[]);
        let missing = &missing[..missing.len() - "\nend=running".len()];
        let mut renamed = String::from_utf8(stats_with(&[])).unwrap();
        renamed = renamed.replace("\nlost=", "\nlose=");
        let bad = [
            unknown,
            dup,
            missing.to_vec(),
            renamed.into_bytes(),
            stats_with(&[("v", "2")]),
            stats_with(&[("match", "0123456789ABCDEF")]),
            stats_with(&[("match", "0123456789abcde")]),
            stats_with(&[("sent", "1234567890123")]),
            stats_with(&[("sent", "-1")]),
            stats_with(&[("sent", "")]),
            stats_with(&[("os", "bsd")]),
            stats_with(&[("scene", "a\tb")]),
            stats_with(&[("activity", &long)]),
            stats_with(&[("ver", &"1".repeat(VERSION_MAX + 1))]),
            stats_with(&[("end", "crashed")]),
        ];
        for b in bad {
            assert!(parse(&b).is_none(), "{}", String::from_utf8_lossy(&b));
        }
        assert!(parse(&stats_with(&[("sent", "123456789012")])).is_some());
        assert!(parse(b"CCO1 stats").is_none());
    }
    const DESYNC: [(&str, &str); 7] = [
        ("v", "1"),
        ("match", "0123456789abcdef"),
        ("player", "2"),
        ("n", "3"),
        ("part", "2"),
        ("parts", "5"),
        ("data", "eJwDAAAAAAE="),
    ];
    fn desync_with(change: &[(&str, &str)]) -> Vec<u8> {
        let mut d = String::from("CCO1 desync");
        for (k, v) in DESYNC {
            let v = change.iter().find(|c| c.0 == k).map_or(v, |c| c.1);
            d += &format!("\n{k}={v}");
        }
        d.into_bytes()
    }
    #[test]
    fn parses_desync_in_table_order() {
        let want = format!(
            "desync\t{}",
            DESYNC.map(|(k, v)| format!("{k}={v}")).join("\t")
        );
        assert!(want.starts_with("desync\tv=1\tmatch="));
        match parse(&desync_with(&[])) {
            Some(Request::Desync { line }) => assert_eq!(line, want),
            _ => panic!(),
        }
        let text = String::from_utf8(desync_with(&[])).unwrap();
        let mut rows: Vec<&str> = text.split('\n').skip(1).collect();
        rows.reverse();
        let d = format!("CCO1 desync\n{}", rows.join("\n"));
        match parse(d.as_bytes()) {
            Some(Request::Desync { line }) => assert_eq!(line, want),
            _ => panic!(),
        }
        let max = "A".repeat(1100);
        assert!(parse(&desync_with(&[("data", &max)])).is_some());
    }
    #[test]
    fn rejects_bad_desync() {
        let long = "A".repeat(1101);
        let mut unknown = desync_with(&[]);
        unknown.extend_from_slice(b"\nx=1");
        let mut dup = desync_with(&[]);
        dup.extend_from_slice(b"\nn=1");
        let missing = String::from_utf8(desync_with(&[])).unwrap();
        let missing = missing
            .rsplit_once('\n')
            .unwrap()
            .0
            .to_string()
            .into_bytes();
        for d in [
            desync_with(&[("data", &long)]),
            desync_with(&[("data", "ab-d")]),
            desync_with(&[("data", "abcdef")]),
            desync_with(&[("data", "")]),
            desync_with(&[("data", "a=cd")]),
            desync_with(&[("part", "3"), ("parts", "2")]),
            desync_with(&[("part", "0")]),
            desync_with(&[("parts", "257")]),
            desync_with(&[("n", "4")]),
            desync_with(&[("n", "0")]),
            desync_with(&[("player", "3")]),
            desync_with(&[("v", "2")]),
            desync_with(&[("match", "0123456789ABCDEF")]),
            desync_with(&[("part", "+1")]),
            desync_with(&[("part", "0001")]),
            unknown,
            dup,
            missing,
        ] {
            assert!(parse(&d).is_none(), "{}", String::from_utf8_lossy(&d));
        }
    }
}
