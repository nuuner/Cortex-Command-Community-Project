//! Wire messages. Every byte of a request is hostile: nothing here panics or indexes.
use std::net::SocketAddrV4;

pub const MAGIC: &[u8] = b"CCO3 ";
pub const DATA_PREFIX: &[u8] = b"CCO3 data\n";
pub const NAME_MAX: usize = 32;
pub const TITLE_MAX: usize = 64;
pub const VERSION_MAX: usize = 32;
pub const CODE_ALPHABET: &str = "ABCDEFGHJKMNPQRSTUVWXYZ23456789";
pub const CODE_LEN: usize = 6;

pub struct AdmissionUpdate {
    pub revision: u64,
    pub capacity: u8,
    /// Complete snapshot. Occupancy includes the host, so is always 1 + accepted.len().
    pub accepted: Vec<String>,
    /// Explicit refusals of pending introductions. Repeating a release is harmless.
    pub released: Vec<String>,
}

pub enum Request {
    WhoAmI,
    /// The initial secret is a dash. Refreshes carry the assigned 16-digit hex secret.
    Host {
        secret: String,
        public: bool,
        version: String,
        name: String,
        activity: String,
        scene: String,
        full: bool,
        lan: SocketAddrV4,
        update: AdmissionUpdate,
    },
    Unhost {
        disband: bool,
        secret: String,
        revision: u64,
    },
    List {
        version: String,
        page: u16,
    },
    Join {
        code: String,
        lan: SocketAddrV4,
        version: String,
    },
    /// Frozen slots, independent of host admission. Empty tokens close all pairs.
    #[allow(dead_code)] // Decoded but not issued until the pair handler is installed.
    Pairs {
        secret: String,
        revision: u64,
        match_id: u64,
        tokens: [Option<String>; 4],
        /// P2–P3, P2–P4, P3–P4. Absent iff either seat is vacant.
        pair_ids: [Option<u64>; 3],
    },
    /// The private key from this machine's own peer notice.
    Relay {
        key: String,
    },
    /// Validated match numbers in STATS_KEYS order, joined by tabs.
    Stats {
        line: String,
    },
    /// A validated log piece in DESYNC_KEYS order, prefixed with desync.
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
    pub occupied: u8,
    pub capacity: u8,
}

pub enum Reply {
    YouAre(SocketAddrV4),
    Expired {
        secret: String,
        token: String,
        revision: u64,
    },
    Hosted {
        code: String,
        secret: String,
        revision: u64,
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
    /// Only the pair token and this recipient's own key are disclosed.
    #[allow(dead_code)] // Reserved for the pair handler.
    Pair {
        match_id: u64,
        revision: u64,
        pair_id: u64,
        peer_slot: u8,
        token: String,
        key: String,
        public: SocketAddrV4,
        lan: SocketAddrV4,
    },
    NoGame(String),
    Full(String),
    Mismatch(String),
    RelayAsked(String),
    Relayed(String),
}

impl Reply {
    pub fn to_bytes(&self) -> Vec<u8> {
        let bit = |b: &bool| if *b { "1" } else { "0" };
        let text = match self {
            Reply::YouAre(a) => format!("CCO3 youare\n{a}"),
            Reply::Expired {
                secret,
                token,
                revision,
            } => format!("CCO3 expired\n{secret}\n{token}\n{revision}"),
            Reply::Hosted {
                code,
                secret,
                revision,
            } => format!("CCO3 hosted\n{code}\n{secret}\n{revision}"),
            Reply::Games { page, more, games } => {
                let mut s = format!("CCO3 games\n{page}\n{}", bit(more));
                for g in games {
                    s += &format!(
                        "\n{}\n{}\n{}\n{}\n{}\n{}\n{}",
                        g.code,
                        g.name,
                        g.activity,
                        g.scene,
                        bit(&g.full),
                        g.occupied,
                        g.capacity,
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
                format!("CCO3 peer\n{role}\n{code}\n{token}\n{key}\n{public}\n{lan}\n{name}")
            }
            Reply::Pair {
                match_id, revision, pair_id, peer_slot, token, key, public, lan,
            } => format!("CCO3 pair\n{match_id:016x}\n{revision}\n{pair_id:016x}\n{peer_slot}\n{token}\n{key}\n{public}\n{lan}"),
            Reply::NoGame(c) => format!("CCO3 nogame\n{c}"),
            Reply::Mismatch(c) => format!("CCO3 mismatch\n{c}"),
            Reply::Full(c) => format!("CCO3 full\n{c}"),
            Reply::RelayAsked(t) => format!("CCO3 relayasked\n{t}"),
            Reply::Relayed(t) => format!("CCO3 relayed\n{t}"),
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

fn is_hex16(s: &str) -> bool {
    s.len() == 16 && s.bytes().all(|b| matches!(b, b'0'..=b'9' | b'a'..=b'f'))
}

fn hex16(s: &str) -> Option<String> {
    is_hex16(s).then(|| s.to_string())
}

/// Relay data has a 44-byte header. The rest is binary, including any trailing spaces.
pub struct RelayData<'a> {
    pub token: &'a str,
    pub key: &'a str,
    payload: &'a [u8],
}

pub fn parse_data(datagram: &[u8]) -> Option<RelayData<'_>> {
    if datagram.len() > crate::state::MAX_DATAGRAM {
        return None;
    }
    let body = datagram.strip_prefix(DATA_PREFIX)?;
    let mut fields = body.splitn(3, |b| *b == b'\n');
    let token = std::str::from_utf8(fields.next()?).ok()?;
    let key = std::str::from_utf8(fields.next()?).ok()?;
    let payload = fields.next()?;
    (is_hex16(token) && is_hex16(key) && !payload.is_empty()).then_some(RelayData {
        token,
        key,
        payload,
    })
}

impl RelayData<'_> {
    /// Build a fresh header so the sender's key never reaches the other peer.
    pub fn with_key(&self, recipient_key: &str) -> Vec<u8> {
        debug_assert!(is_hex16(recipient_key));
        [
            DATA_PREFIX,
            self.token.as_bytes(),
            b"\n",
            recipient_key.as_bytes(),
            b"\n",
            self.payload,
        ]
        .concat()
    }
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
        "player" => matches!(v, "1" | "2" | "3" | "4"),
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
            "player" => matches!(v, "1" | "2" | "3" | "4"),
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

fn revision(text: &str) -> Option<u64> {
    text.bytes()
        .all(|b| b.is_ascii_digit())
        .then(|| text.parse().ok())?
}

fn tokens(text: &str) -> Option<Vec<String>> {
    let mut result = Vec::new();
    if text != "-" {
        for t in text.split(',') {
            let token = hex16(t)?;
            if result.len() >= 3 || result.contains(&token) {
                return None;
            }
            result.push(token);
        }
    }
    Some(result)
}

fn pairs(secret: &str, rev: &str, game: &str, seats: [&str; 3], ids: [&str; 3]) -> Option<Request> {
    let parse_id = |s: &str| is_hex16(s).then(|| u64::from_str_radix(s, 16).ok())?;
    let match_id = parse_id(game)?;
    let mut tokens = [None, None, None, None];
    for (index, value) in seats.into_iter().enumerate() {
        if value != "-" {
            let token = hex16(value)?;
            if match_id == 0 || tokens.iter().flatten().any(|other| other == &token) {
                return None;
            }
            tokens[index + 1] = Some(token);
        }
    }
    let mut pair_ids = [None; 3];
    for (i, (a, b)) in [(1, 2), (1, 3), (2, 3)].into_iter().enumerate() {
        if tokens[a].is_some() && tokens[b].is_some() {
            let id = parse_id(ids[i])?;
            if id == 0 || pair_ids.contains(&Some(id)) {
                return None;
            }
            pair_ids[i] = Some(id);
        } else if ids[i] != "-" {
            return None;
        }
    }
    Some(Request::Pairs {
        secret: hex16(secret)?,
        revision: revision(rev).filter(|r| *r != 0)?,
        match_id,
        tokens,
        pair_ids,
    })
}

/// A build tag must match exactly. Truncation could turn a mismatch into a match.
fn version(text: &str) -> Option<String> {
    (text.len() <= VERSION_MAX && !text.is_empty() && clean(text, VERSION_MAX) == text)
        .then(|| text.to_string())
}

/// Accept only well-formed current requests within the UDP payload limit.
pub fn parse(datagram: &[u8]) -> Option<Request> {
    if datagram.len() > crate::state::MAX_DATAGRAM || !datagram.is_ascii() {
        return None;
    }
    let body = std::str::from_utf8(datagram.strip_prefix(MAGIC)?).ok()?;
    let fields = body.trim_end_matches(' ').split('\n').collect::<Vec<_>>();
    match fields.as_slice() {
        ["pairs", secret, rev, game, a, b, c, ab, ac, bc] => {
            pairs(secret, rev, game, [a, b, c], [ab, ac, bc])
        }
        ["relay", key] => Some(Request::Relay { key: hex16(key)? }),
        ["stats", pairs @ ..] => stats(pairs),
        ["desync", pairs @ ..] => desync(pairs),
        ["whoami"] => Some(Request::WhoAmI),
        ["host", secret, vis, ver, name, activity, scene, full, occupied, capacity, lan, rev, accepted, released] =>
        {
            let accepted = tokens(accepted)?;
            let released = tokens(released)?;
            let capacity = match *capacity {
                "2" => 2,
                "3" => 3,
                "4" => 4,
                _ => return None,
            };
            let count = 1 + accepted.len();
            if count > usize::from(capacity)
                || count.to_string() != *occupied
                || released.iter().any(|t| accepted.contains(t))
            {
                return None;
            }
            Some(Request::Host {
                secret: if *secret == "-" {
                    "-".into()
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
                update: AdmissionUpdate {
                    revision: revision(rev)?,
                    capacity,
                    accepted,
                    released,
                },
            })
        }
        [verb @ ("unhost" | "disband"), secret, rev] => Some(Request::Unhost {
            disband: *verb == "disband",
            secret: hex16(secret)?,
            revision: revision(rev)?,
        }),
        ["list", ver, page] if page.bytes().all(|b| b.is_ascii_digit()) => Some(Request::List {
            version: version(ver)?,
            page: page.parse().ok()?,
        }),
        ["join", c, lan, ver] => Some(Request::Join {
            code: code(c)?,
            lan: addr(lan)?,
            version: version(ver)?,
        }),
        _ => None,
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn scoped_pairs() {
        assert!(parse(b"CCO2 list\n22\n0").is_none());
        let request = "CCO3 pairs\n0123456789abcdef\n42\nf123456789abcdef\n1111111111111111\n2222222222222222\n3333333333333333\n00000000000000ab\n00000000000000cd\n00000000000000ef";
        let padded = format!("{request:<1200}");
        let Some(Request::Pairs {
            secret,
            revision,
            match_id,
            tokens,
            pair_ids,
        }) = parse(padded.as_bytes())
        else {
            panic!("missing scoped request")
        };
        assert_eq!(secret, SECRET);
        assert_eq!((revision, match_id), (42, 0xf123456789abcdef));
        assert_eq!(tokens[0], None);
        assert_eq!(
            tokens[1..],
            ["1111111111111111", "2222222222222222", "3333333333333333"].map(|s| Some(s.into()))
        );
        assert_eq!(pair_ids, [Some(0xab), Some(0xcd), Some(0xef)]);
        assert!(
            parse(b"CCO3 pairs\n0123456789abcdef\n43\n0000000000000000\n-\n-\n-\n-\n-\n-")
                .is_some()
        );
        assert!(parse(b"CCO3 pairs\n0123456789abcdef\n42\n0000000000000001\n1111111111111111\n-\n3333333333333333\n-\n00000000000000cd\n-").is_some());
        for (field, invalid) in [
            (SECRET, "-"),
            ("42", "0"),
            ("f123456789abcdef", "0000000000000000"),
            ("1111111111111111", "2222222222222222"),
            ("2222222222222222", "-"),
            ("00000000000000ab", "-"),
            ("00000000000000ab", "0000000000000000"),
            ("00000000000000cd", "00000000000000ef"),
            ("00000000000000ef", "ef"),
        ] {
            assert!(
                parse(request.replace(field, invalid).as_bytes()).is_none(),
                "{field}"
            );
        }
        assert!(parse(format!("{padded} ").as_bytes()).is_none());
        assert!(parse(format!("{request}\n-").as_bytes()).is_none());
        let reply = Reply::Pair {
            match_id,
            revision,
            pair_id: 0xab,
            peer_slot: 3,
            token: SECRET.into(),
            key: "fedcba9876543210".into(),
            public: "8.8.4.4:5000".parse().unwrap(),
            lan: "192.168.1.5:5000".parse().unwrap(),
        };
        assert_eq!(reply.to_bytes(), b"CCO3 pair\nf123456789abcdef\n42\n00000000000000ab\n3\n0123456789abcdef\nfedcba9876543210\n8.8.4.4:5000\n192.168.1.5:5000");
        let largest = Reply::Pair {
            match_id: u64::MAX,
            revision: u64::MAX,
            pair_id: u64::MAX,
            peer_slot: 3,
            token: SECRET.into(),
            key: "fedcba9876543210".into(),
            public: "199.199.199.199:65535".parse().unwrap(),
            lan: "192.168.111.111:65535".parse().unwrap(),
        };
        assert!(6 * largest.to_bytes().len() <= padded.len());
    }

    #[test]
    fn v3_data_has_fixed_credentials_and_opaque_payload() {
        let d = b"CCO3 data\n0123456789abcdef\n123456789abcdef0\n\xff\0\n ";
        for n in 0..=44 {
            assert!(parse_data(&d[..n]).is_none());
        }
        let data = parse_data(d).unwrap();
        assert_eq!(data.token, "0123456789abcdef");
        assert_eq!(data.key, "123456789abcdef0");
        assert_eq!(
            data.with_key("aaaaaaaaaaaaaaaa"),
            b"CCO3 data\n0123456789abcdef\naaaaaaaaaaaaaaaa\n\xff\0\n "
        );
        for pos in 0..44 {
            let mut bad = *d;
            bad[pos] = b'A';
            assert!(parse_data(&bad).is_none());
        }
        let mut too_big = d.to_vec();
        too_big.resize(1201, 0);
        assert!(parse_data(&too_big).is_none());
    }

    #[test]
    fn v3_validates_counts_revision_and_token_lists() {
        let request = |seats: &str, revision: &str, accepted: &str, released: &str| {
            let d = format!("CCO3 host\n-\npublic\n12\nBob\nDuel\nHills\n0\n{seats}\n10.0.0.2:1\n{revision}\n{accepted}\n{released}");
            parse(d.as_bytes())
        };
        assert!(request("1\n2", "1", "-", "-").is_some());
        assert!(request("2\n4", "2", SECRET, "-").is_some());
        for seats in ["0\n2", "1\n1", "1\n5", "3\n2", "2\n2", "+1\n2", "1\n02"] {
            assert!(request(seats, "1", "-", "-").is_none());
        }
        for revision in ["", "+1", "18446744073709551616"] {
            assert!(request("1\n4", revision, "-", "-").is_none());
        }
        assert!(request("2\n4", "1", SECRET, SECRET).is_none());
        assert!(request("3\n4", "1", &format!("{SECRET},{SECRET}"), "-").is_none());
        assert!(request(
            "1\n4",
            "1",
            "-",
            "0000000000000001,0000000000000002,0000000000000003,0000000000000004"
        )
        .is_none());
        assert!(parse(b"CCO3 join\nK7M2QX\n10.0.0.2:1\n").is_none());
        assert!(parse(b"CCO3 list\n12\n+1").is_none());
        assert!(parse(b"CCO1 whoami").is_none());
        assert!(parse(&format!("CCO3 whoami{}", " ".repeat(1200)).into_bytes()).is_none());
    }

    #[test]
    fn parses_host() {
        let r =
            parse(b"CCO3 host\n-\npublic\n12\nDomen\nDuel\nKetanot Hills\n0\n1\n4\n192.168.1.5:5000\n1\n-\n-   ");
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
            b"CCO3",
            b"CCO3 ",
            b"CCO3 host",
            b"CCO3 host\n-\nmaybe\n12\nn\na\ns\n0\n1\n4\n1.2.3.4:5\n1\n-\n-",
            b"CCO3 host\n-\npublic\n12\nn\na\ns\n0\n1\n4\nnot-an-address\n1\n-\n-",
            b"CCO3 list\n12\n-1",
            b"CCO3 list\n12\n70000",
            b"hello",
            b"12 a\n",
            b"CCO3 join\nABC\n1.2.3.4:5\n12",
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
        let d = format!("CCO3 host\n-\nprivate\n12\n{long}\nA\nS\n1\n1\n4\n10.0.0.2:1\n1\n-\n-");
        match parse(d.as_bytes()) {
            Some(Request::Host { name, .. }) => assert_eq!(name.len(), 32),
            _ => panic!(),
        }
    }
    #[test]
    fn names_keep_letters_and_digits_only() {
        let d = "CCO3 host\n-\nprivate\n12\nMr / Bl=ob!\nA\nS\n1\n1\n4\n10.0.0.2:1\n1\n-\n-";
        match parse(d.as_bytes()) {
            Some(Request::Host { name, .. }) => assert_eq!(name, "MrBlob"),
            _ => panic!(),
        }
    }
    #[test]
    fn code_must_be_six_from_the_alphabet() {
        assert!(parse(b"CCO3 join\nK7M2QX\n10.0.0.2:1\n12").is_some());
        assert!(parse(b"CCO3 join\nk7m2qx\n10.0.0.2:1\n12").is_some()); // taken in any case, stored upper
        assert!(parse(b"CCO3 join\nK7M2Q0\n10.0.0.2:1\n12").is_none()); // 0 isn't in the alphabet
    }
    #[test]
    fn replies_round_trip_as_text() {
        let b = Reply::Hosted {
            code: "K7M2QX".into(),
            secret: "0123456789abcdef".into(),
            revision: 1,
        }
        .to_bytes();
        assert_eq!(b, b"CCO3 hosted\nK7M2QX\n0123456789abcdef\n1");
    }

    // Additional cases.
    const SECRET: &str = "0123456789abcdef";
    fn addr(s: &str) -> SocketAddrV4 {
        s.parse().unwrap()
    }

    #[test]
    fn parses_each_request_kind() {
        assert!(matches!(parse(b"CCO3 whoami"), Some(Request::WhoAmI)));
        assert!(matches!(parse(b"CCO3 whoami   "), Some(Request::WhoAmI)));
        let h = parse(
            format!(
                "CCO3 host\n{SECRET}\nprivate\nv1\nBob\nDuel\nHills\n1\n1\n4\n10.0.0.2:77\n1\n-\n-"
            )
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
                ..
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
        match parse(format!("CCO3 unhost\n{SECRET}\n1").as_bytes()) {
            Some(Request::Unhost {
                disband: false,
                secret,
                revision: 1,
            }) => assert_eq!(secret, SECRET),
            _ => panic!(),
        }
        match parse(b"CCO3 list\nv1\n65535 ") {
            Some(Request::List { version, page }) => {
                assert_eq!((version.as_str(), page), ("v1", 65535))
            }
            _ => panic!(),
        }
        match parse(b"CCO3 join\nk7m2qx\n10.0.0.2:1\n12") {
            Some(Request::Join { code, lan, .. }) => {
                assert_eq!((code.as_str(), lan), ("K7M2QX", addr("10.0.0.2:1")))
            }
            _ => panic!(),
        }
        match parse(format!("CCO3 relay\n{SECRET}  ").as_bytes()) {
            Some(Request::Relay { key }) => assert_eq!(key, SECRET),
            _ => panic!(),
        }
    }
    #[test]
    fn first_host_secret_is_a_dash_and_empty_text_fields_are_allowed() {
        match parse(b"CCO3 host\n-\npublic\nv\n\n\n\n0\n1\n4\n1.2.3.4:5\n1\n-\n-") {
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
            &b"CCO3 whoami\nx"[..],
            b"CCO3 whoami\n",
            b"CCO3 unhost",
            b"CCO3 unhost\n0123456789abcdef\nextra",
            b"CCO3 list\nv1",
            b"CCO3 list\nv1\n0\n0",
            b"CCO3 join\nK7M2QX",
            b"CCO3 relay",
            b"CCO3 host\n-\npublic\nv\nn\na\ns\n0",
            b"CCO3 host\n-\npublic\nv\nn\na\ns\n0\n1\n4\n1.2.3.4:5\n1\n-\n-\nx",
            b"CCO3 nonsense",
            b"CCO3  whoami",
            b"cco2 whoami",
        ] {
            assert!(parse(bad).is_none(), "{:?}", bad);
        }
    }
    #[test]
    fn rejects_bad_ports_secrets_and_versions() {
        for bad in [
            &b"CCO3 join\nK7M2QX\n1.2.3.4:0\n12"[..],
            b"CCO3 join\nK7M2QX\n1.2.3.4:65536\n12",
            b"CCO3 join\nK7M2QX\n1.2.3.4\n12",
            b"CCO3 join\nK7M2QX\n[::1]:5\n12",
            b"CCO3 unhost\n-\n1",
            b"CCO3 unhost\n0123456789ABCDEF\n1",
            b"CCO3 unhost\n0123456789abcde\n1",
            b"CCO3 relay\n0123456789abcdeg",
            b"CCO3 list\n\n0",
            b"CCO3 list\n\x07\n0",
            b"CCO3 list\nv\n+1",
            b"CCO3 list\nv\n",
            b"CCO3 host\nxyz\npublic\nv\nn\na\ns\n0\n1\n4\n1.2.3.4:5\n1\n-\n-",
            b"CCO3 host\n-\npublic\n\nn\na\ns\n0\n1\n4\n1.2.3.4:5\n1\n-\n-",
            b"CCO3 host\n-\npublic\nv\nn\na\ns\n2\n1\n4\n1.2.3.4:5\n1\n-\n-",
            b"CCO3 host\n-\npublic\nv\nn\na\ns\n0\n1\n4\n1.2.3.4:0\n1\n-\n-",
        ] {
            assert!(parse(bad).is_none(), "{:?}", bad);
        }
    }
    #[test]
    fn rejects_non_ascii_anywhere() {
        assert!(parse(
            "CCO3 host\n-\npublic\nv\nDom\u{e9}n\na\ns\n0\n1\n4\n1.2.3.4:5\n1\n-\n-".as_bytes()
        )
        .is_none());
        assert!(parse("CCO3 list\nv\u{e9}\n0".as_bytes()).is_none());
        assert!(parse(b"CCO3 whoami\xff").is_none());
    }
    #[test]
    fn rejects_long_versions() {
        let d = format!("CCO3 list\n{}\n3", "v".repeat(100));
        assert!(parse(d.as_bytes()).is_none());
    }
    #[test]
    fn never_panics_on_any_prefix_or_byte() {
        let d = b"CCO3 host\n-\npublic\n12\nDomen\nDuel\nHills\n0\n1\n4\n192.168.1.5:5000\n1\n-\n-";
        for i in 0..=d.len() {
            let _ = parse(&d[..i]);
        }
        for b in 0..=255u8 {
            let _ = parse(&[b'C', b'C', b'O', b'2', b' ', b]);
        }
    }
    #[test]
    fn every_reply_has_its_text() {
        let a = addr("1.2.3.4:5");
        assert_eq!(Reply::YouAre(a).to_bytes(), b"CCO3 youare\n1.2.3.4:5");
        let g = |c: &str, full| GameLine {
            code: c.into(),
            name: "n".into(),
            activity: "a".into(),
            scene: "s".into(),
            full,
            occupied: 1,
            capacity: 4,
        };
        assert_eq!(
            Reply::Games {
                page: 2,
                more: true,
                games: vec![g("AAAAAA", false), g("BBBBBB", true)]
            }
            .to_bytes(),
            b"CCO3 games\n2\n1\nAAAAAA\nn\na\ns\n0\n1\n4\nBBBBBB\nn\na\ns\n1\n1\n4"
        );
        assert_eq!(
            Reply::Games {
                page: 0,
                more: false,
                games: vec![]
            }
            .to_bytes(),
            b"CCO3 games\n0\n0"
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
            b"CCO3 peer\njoiner\nK7M2QX\n0123456789abcdef\nfedcba9876543210\n1.2.3.4:5\n10.0.0.2:6\nBob"
        );
        assert_eq!(
            Reply::NoGame("K7M2QX".into()).to_bytes(),
            b"CCO3 nogame\nK7M2QX"
        );
        assert_eq!(
            Reply::Full("K7M2QX".into()).to_bytes(),
            b"CCO3 full\nK7M2QX"
        );
        assert_eq!(
            Reply::RelayAsked(SECRET.into()).to_bytes(),
            b"CCO3 relayasked\n0123456789abcdef"
        );
        assert_eq!(
            Reply::Relayed(SECRET.into()).to_bytes(),
            b"CCO3 relayed\n0123456789abcdef"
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
        let mut d = b"CCO3 whoami".to_vec();
        d.resize(1200, b' ');
        assert!(parse(&d).is_some());
        d.push(b' ');
        assert!(parse(&d).is_none());
    }
    #[test]
    fn clean_trims_spaces() {
        assert_eq!(clean("  1 2 \u{7} ", 32), "1 2");
        assert!(parse(b"CCO3 list\n 12\n0").is_none());
    }
    #[test]
    fn activity_and_scene_are_cut() {
        let long = "A".repeat(100);
        let d =
            format!("CCO3 host\n-\npublic\n12\nn\n{long}\n{long}\n0\n1\n4\n10.0.0.2:1\n1\n-\n-");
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
        let mut d = String::from("CCO3 stats");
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
        let d = format!("CCO3 stats\n{}", rows.join("\n"));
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
        assert!(parse(b"CCO3 stats").is_none());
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
        let mut d = String::from("CCO3 desync");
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
        let d = format!("CCO3 desync\n{}", rows.join("\n"));
        match parse(d.as_bytes()) {
            Some(Request::Desync { line }) => assert_eq!(line, want),
            _ => panic!(),
        }
        let max = "A".repeat(1100);
        assert!(parse(&desync_with(&[("data", &max)])).is_some());
    }
    #[test]
    fn only_current_protocol_accepts_reports_from_seats_one_to_four() {
        for player in ["1", "2", "3", "4", "0", "5", "01", "-1"] {
            let valid = matches!(player, "1" | "2" | "3" | "4");
            for mut packet in [
                stats_with(&[("player", player)]),
                desync_with(&[("player", player)]),
            ] {
                assert_eq!(parse(&packet).is_some(), valid, "player {player}");
                packet[3] = b'1';
                assert!(parse(&packet).is_none());
            }
        }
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
