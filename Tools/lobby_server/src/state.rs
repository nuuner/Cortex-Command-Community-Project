//! Hosted games, join codes and the public list. No clock or socket in here.
use crate::proto::{parse, GameLine, Reply, Request, CODE_ALPHABET, CODE_LEN, MAGIC};
use std::collections::HashMap;
use std::net::{Ipv4Addr, SocketAddrV4};
use std::time::Duration;

/// Biggest datagram we read; keeps every parse and reply small.
pub const MAX_DATAGRAM: usize = 1200;
/// A game vanishes from the list this long after its last `host`.
pub const GAME_TTL: Duration = Duration::from_secs(10);
/// A code and secret stay reserved this long so a host can come back after a hiccup.
pub const CODE_HOLD: Duration = Duration::from_secs(3 * 3600);
/// Caps listed games, so the list and memory stay small.
pub const MAX_GAMES: usize = 2000;
/// One source IP can't flood the list (two players behind one router still fit).
pub const MAX_GAMES_PER_IP: usize = 4;
/// Caps what one IP can make us parse and answer.
pub const REQUESTS_PER_SEC_PER_IP: u32 = 50;
const LOG_MAX: usize = 1000;
const CODE_TRIES: usize = 100;

pub type Out = Vec<(SocketAddrV4, Vec<u8>)>;

struct Game {
    code: String,
    addr: SocketAddrV4,
    lan: SocketAddrV4,
    public: bool,
    version: String,
    name: String,
    activity: String,
    scene: String,
    full: bool,
    listed_until: Duration,
    held_until: Duration,
}

pub struct State {
    random: Box<dyn FnMut() -> u64>,
    games: HashMap<String, Game>,
    codes: HashMap<String, String>,
    rates: HashMap<Ipv4Addr, (u64, u32)>,
    /// Games held but no longer listed are capped at this many.
    held_cap: usize,
    log: Vec<String>,
}

fn short(a: Ipv4Addr) -> String {
    let o = a.octets();
    format!("{}.{}.x.x", o[0], o[1])
}

/// The one place the size rule lives: never send more than the request was long.
fn send(out: &mut Out, to: SocketAddrV4, reply: Reply, budget: usize) {
    let bytes = reply.to_bytes();
    if bytes.len() <= budget {
        out.push((to, bytes));
    }
}

impl State {
    pub fn new(random: Box<dyn FnMut() -> u64>) -> State {
        State {
            random,
            games: HashMap::new(),
            codes: HashMap::new(),
            rates: HashMap::new(),
            held_cap: 10 * MAX_GAMES,
            log: Vec::new(),
        }
    }

    fn note(&mut self, line: String) {
        if self.log.len() < LOG_MAX {
            self.log.push(line);
        }
    }

    pub fn take_log(&mut self) -> Vec<String> {
        std::mem::take(&mut self.log)
    }

    /// The LAN address a game was hosted with (for the join step).
    pub(crate) fn lan_of(&self, code: &str) -> Option<SocketAddrV4> {
        self.games.get(self.codes.get(code)?).map(|g| g.lan)
    }

    fn rate_ok(&mut self, now: Duration, ip: Ipv4Addr) -> bool {
        let secs = now.as_secs();
        let e = self.rates.entry(ip).or_insert((secs, 0));
        if e.0 != secs {
            *e = (secs, 0);
        }
        e.1 = e.1.saturating_add(1);
        let n = e.1;
        if n == REQUESTS_PER_SEC_PER_IP + 1 {
            self.note(format!("rate limit hit by {}", short(ip)));
        }
        n <= REQUESTS_PER_SEC_PER_IP
    }

    pub fn handle(&mut self, now: Duration, from: SocketAddrV4, datagram: &[u8]) -> Out {
        let mut out = Vec::new();
        if !datagram.starts_with(MAGIC) || !self.rate_ok(now, *from.ip()) {
            return out;
        }
        let Some(req) = parse(datagram) else {
            return out;
        };
        let budget = datagram.len();
        match req {
            Request::WhoAmI => send(&mut out, from, Reply::YouAre(from), budget),
            Request::Host {
                secret,
                public,
                version,
                name,
                activity,
                scene,
                full,
                lan,
            } => {
                let lan_ip = lan.ip();
                let lan = if lan_ip.is_private()
                    || lan_ip.is_loopback()
                    || lan_ip.is_link_local()
                    || lan_ip == from.ip()
                {
                    lan
                } else {
                    from
                };
                if self.games.get(&secret).is_some_and(|g| g.held_until <= now) {
                    self.drop_game(&secret);
                }
                let known = self.games.contains_key(&secret);
                let listed = |(k, g): &(&String, &Game)| g.listed_until > now && **k != secret;
                let (total, mine) = self
                    .games
                    .iter()
                    .filter(|kv| listed(&(kv.0, kv.1)))
                    .fold((0, 0), |(t, m), (_, g)| {
                        (t + 1, m + usize::from(g.addr.ip() == from.ip()))
                    });
                if total >= MAX_GAMES || mine >= MAX_GAMES_PER_IP {
                    self.note(format!("host refused for {}", short(*from.ip())));
                    return out;
                }
                let secret = if known {
                    secret
                } else {
                    let Some((code, secret)) = self.fresh_ids() else {
                        return out;
                    };
                    self.codes.insert(code.clone(), secret.clone());
                    self.games.insert(
                        secret.clone(),
                        Game {
                            code,
                            addr: from,
                            lan,
                            public,
                            version: String::new(),
                            name: String::new(),
                            activity: String::new(),
                            scene: String::new(),
                            full,
                            listed_until: now,
                            held_until: now,
                        },
                    );
                    self.note(format!("new game from {}", short(*from.ip())));
                    secret
                };
                let Some(g) = self.games.get_mut(&secret) else {
                    return out;
                };
                *g = Game {
                    code: g.code.clone(),
                    addr: from,
                    lan,
                    public,
                    version,
                    name,
                    activity,
                    scene,
                    full,
                    listed_until: now + GAME_TTL,
                    held_until: now + CODE_HOLD,
                };
                let code = g.code.clone();
                send(&mut out, from, Reply::Hosted { code, secret }, budget);
                if self.games.len() > self.held_cap {
                    self.trim(now);
                }
            }
            Request::Unhost { secret } => {
                if let Some(g) = self.games.get_mut(&secret) {
                    g.listed_until = now;
                    self.note(format!("unhost from {}", short(*from.ip())));
                }
            }
            Request::List { version, page } => {
                let reply = self.list(now, &version, page, budget);
                send(&mut out, from, reply, budget);
            }
            Request::Join { .. } | Request::Relay { .. } => {}
        }
        out
    }

    fn drop_game(&mut self, secret: &str) {
        if let Some(g) = self.games.remove(secret) {
            self.codes.remove(&g.code);
        }
    }

    /// A free code and a new secret, or None if the random source can't find one.
    fn fresh_ids(&mut self) -> Option<(String, String)> {
        let alphabet: Vec<char> = CODE_ALPHABET.chars().collect();
        for _ in 0..CODE_TRIES {
            let code: String = (0..CODE_LEN)
                .map(|_| alphabet[((self.random)() % alphabet.len() as u64) as usize])
                .collect();
            let secret = format!("{:016x}", (self.random)());
            if !self.codes.contains_key(&code) && !self.games.contains_key(&secret) {
                return Some((code, secret));
            }
        }
        None
    }

    /// Greedy pages of the same budget, so page n continues where page n-1 ended.
    fn list(&self, now: Duration, version: &str, page: u16, budget: usize) -> Reply {
        let mut v: Vec<&Game> = self
            .games
            .values()
            .filter(|g| g.public && g.listed_until > now && g.version == version)
            .collect();
        v.sort_by(|a, b| a.code.cmp(&b.code));
        let empty = |p| Reply::Games {
            page: p,
            more: false,
            games: vec![],
        };
        let line = |g: &Game| GameLine {
            code: g.code.clone(),
            name: g.name.clone(),
            activity: g.activity.clone(),
            scene: g.scene.clone(),
            full: g.full,
        };
        let mut i = 0;
        for p in 0..=page {
            if i >= v.len() {
                return empty(page);
            }
            let base = empty(p).to_bytes().len();
            let mut used = base;
            let mut games = Vec::new();
            while let Some(g) = v.get(i) {
                let one = Reply::Games {
                    page: p,
                    more: false,
                    games: vec![line(g)],
                };
                let cost = one.to_bytes().len() - base;
                if used + cost > budget {
                    if games.is_empty() {
                        i += 1; // can never fit, skip it
                        continue;
                    }
                    break;
                }
                used += cost;
                games.push(line(g));
                i += 1;
            }
            if p == page {
                return Reply::Games {
                    page,
                    more: i < v.len(),
                    games,
                };
            }
        }
        empty(page)
    }

    /// Drops the unlisted games heard from longest ago when over the cap.
    fn trim(&mut self, now: Duration) {
        let mut held: Vec<(Duration, String)> = self
            .games
            .iter()
            .filter(|(_, g)| g.listed_until <= now)
            .map(|(k, g)| (g.held_until, k.clone()))
            .collect();
        if held.len() > self.held_cap {
            held.sort();
            for (_, k) in held.iter().take(held.len() - self.held_cap) {
                self.drop_game(k);
            }
        }
    }

    pub fn expire(&mut self, now: Duration) {
        self.rates.clear();
        let gone: Vec<String> = self
            .games
            .iter()
            .filter(|(_, g)| g.held_until <= now)
            .map(|(k, _)| k.clone())
            .collect();
        for k in gone {
            self.drop_game(&k);
        }
        self.trim(now);
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    const S: Duration = Duration::from_secs(1);

    fn st() -> State {
        let mut x = 88172645463325252u64;
        State::new(Box::new(move || {
            x ^= x << 13;
            x ^= x >> 7;
            x ^= x << 17;
            x
        }))
    }
    fn a(s: &str) -> SocketAddrV4 {
        s.parse().unwrap()
    }
    fn pad(mut d: String, n: usize) -> Vec<u8> {
        while d.len() < n {
            d.push(' ');
        }
        d.into_bytes()
    }
    fn lines(out: &Out) -> Vec<String> {
        match out.first() {
            Some((_, b)) => String::from_utf8(b.clone())
                .unwrap()
                .split('\n')
                .map(String::from)
                .collect(),
            None => vec![],
        }
    }
    fn host_raw(
        s: &mut State,
        now: Duration,
        from: &str,
        secret: &str,
        lan: &str,
        vis: &str,
        ver: &str,
    ) -> Out {
        let d = format!("CCO1 host\n{secret}\n{vis}\n{ver}\nBob\nDuel\nHills\n0\n{lan}");
        s.handle(now, a(from), &pad(d, 64))
    }
    fn hostv(
        s: &mut State,
        now: Duration,
        from: &str,
        secret: &str,
        vis: &str,
        ver: &str,
    ) -> Option<(String, String)> {
        let l = lines(&host_raw(s, now, from, secret, "10.0.0.2:5000", vis, ver));
        (l.len() == 3).then(|| (l[1].clone(), l[2].clone()))
    }
    fn host(s: &mut State, now: Duration, from: &str, secret: &str) -> Option<(String, String)> {
        hostv(s, now, from, secret, "public", "12")
    }
    fn list(s: &mut State, now: Duration, ver: &str, page: u16, size: usize) -> Vec<String> {
        let o = s.handle(
            now,
            a("7.7.7.7:7"),
            &pad(format!("CCO1 list\n{ver}\n{page}"), size),
        );
        if let Some((_, b)) = o.first() {
            assert!(b.len() <= size);
        }
        lines(&o)
    }
    fn codes_of(l: &[String]) -> Vec<String> {
        l.iter().skip(3).step_by(5).cloned().collect()
    }
    fn ip(i: usize) -> String {
        format!("20.{}.{}.1:1000", i / 250, i % 250 + 1)
    }

    #[test]
    fn first_host_gets_a_code() {
        let mut s = st();
        let (code, secret) = host(&mut s, Duration::ZERO, "1.1.1.1:1000", "-").unwrap();
        assert_eq!(code.len(), CODE_LEN);
        assert!(code.chars().all(|c| CODE_ALPHABET.contains(c)));
        assert_eq!(secret.len(), 16);
        assert!(secret
            .bytes()
            .all(|b| b.is_ascii_digit() || (b'a'..=b'f').contains(&b)));
    }
    #[test]
    fn same_secret_keeps_the_code_from_a_new_address() {
        let mut s = st();
        let (code, secret) = host(&mut s, Duration::ZERO, "1.1.1.1:1000", "-").unwrap();
        let later = Duration::from_secs(2 * 3600);
        assert_eq!(
            host(&mut s, later, "1.1.1.1:2000", &secret),
            Some((code.clone(), secret))
        );
        let l = list(&mut s, later, "12", 0, 1200);
        assert_eq!(codes_of(&l), vec![code.clone()]);
        assert_eq!(s.games.values().next().unwrap().addr, a("1.1.1.1:2000"));
    }
    #[test]
    fn two_players_behind_one_router_are_two_games() {
        let mut s = st();
        let x = host(&mut s, Duration::ZERO, "1.1.1.1:1000", "-").unwrap();
        let y = host(&mut s, Duration::ZERO, "1.1.1.1:1001", "-").unwrap();
        assert_ne!(x, y);
        assert_eq!(
            codes_of(&list(&mut s, Duration::ZERO, "12", 0, 1200)).len(),
            2
        );
    }
    #[test]
    fn unknown_secret_gets_a_new_code() {
        let mut s = st();
        let made_up = "0123456789abcdef";
        let (_, secret) = host(&mut s, Duration::ZERO, "1.1.1.1:1000", made_up).unwrap();
        assert_ne!(secret, made_up);
    }
    #[test]
    fn list_shows_public_games_of_the_version_only() {
        let mut s = st();
        let (code, _) = hostv(&mut s, Duration::ZERO, "1.1.1.1:1", "-", "public", "12").unwrap();
        hostv(&mut s, Duration::ZERO, "2.2.2.2:1", "-", "private", "12").unwrap();
        hostv(&mut s, Duration::ZERO, "3.3.3.3:1", "-", "public", "11").unwrap();
        assert_eq!(
            codes_of(&list(&mut s, Duration::ZERO, "12", 0, 1200)),
            vec![code]
        );
    }
    #[test]
    fn game_leaves_the_list_after_ttl() {
        let mut s = st();
        let (code, secret) = host(&mut s, Duration::ZERO, "1.1.1.1:1", "-").unwrap();
        s.expire(11 * S);
        assert!(codes_of(&list(&mut s, 11 * S, "12", 0, 1200)).is_empty());
        let h = Duration::from_secs(3600);
        assert_eq!(host(&mut s, h, "1.1.1.1:1", &secret).unwrap().0, code);
    }
    #[test]
    fn unhost_leaves_the_list_at_once() {
        let mut s = st();
        let (code, secret) = host(&mut s, Duration::ZERO, "1.1.1.1:1", "-").unwrap();
        assert!(s
            .handle(
                S,
                a("1.1.1.1:1"),
                format!("CCO1 unhost\n{secret}").as_bytes()
            )
            .is_empty());
        assert!(codes_of(&list(&mut s, S, "12", 0, 1200)).is_empty());
        assert_eq!(host(&mut s, 2 * S, "1.1.1.1:1", &secret).unwrap().0, code);
    }
    #[test]
    fn list_never_answers_longer_than_asked() {
        let mut s = st();
        for i in 0..50 {
            host(&mut s, Duration::ZERO, &ip(i), "-").unwrap();
        }
        let l0 = list(&mut s, Duration::ZERO, "12", 0, 200);
        assert_eq!(l0[2], "1");
        let l1 = list(&mut s, Duration::ZERO, "12", 1, 200);
        let (c0, c1) = (codes_of(&l0), codes_of(&l1));
        assert!(!c0.is_empty() && !c1.is_empty());
        assert!(c0.iter().all(|c| !c1.contains(c)));
        let mut all = vec![];
        for p in 0..100 {
            let l = list(&mut s, Duration::ZERO, "12", p, 200);
            all.extend(codes_of(&l));
            if l[2] == "0" {
                break;
            }
        }
        all.sort();
        all.dedup();
        assert_eq!(all.len(), 50);
        list(&mut s, Duration::ZERO, "12", 0, 1200);
    }
    #[test]
    fn per_ip_limit() {
        let mut s = st();
        for i in 0..MAX_GAMES_PER_IP {
            assert!(host(
                &mut s,
                Duration::ZERO,
                &format!("1.1.1.1:{}", 1000 + i),
                "-"
            )
            .is_some());
        }
        assert!(host(&mut s, Duration::ZERO, "1.1.1.1:2000", "-").is_none());
        assert!(host(&mut s, Duration::ZERO, "1.1.1.2:2000", "-").is_some());
    }
    #[test]
    fn total_limit() {
        let mut s = st();
        for i in 0..MAX_GAMES {
            assert!(host(&mut s, Duration::ZERO, &ip(i), "-").is_some());
        }
        assert!(host(&mut s, Duration::ZERO, "9.9.9.9:1", "-").is_none());
    }
    #[test]
    fn requests_over_the_rate_are_dropped() {
        let mut s = st();
        let who = pad("CCO1 whoami".into(), 64);
        for i in 0..=REQUESTS_PER_SEC_PER_IP {
            let n = s.handle(Duration::ZERO, a("1.1.1.1:1"), &who).len();
            assert_eq!(n, usize::from(i < REQUESTS_PER_SEC_PER_IP));
        }
        assert_eq!(s.handle(S, a("1.1.1.1:1"), &who).len(), 1);
        for _ in 0..100 {
            s.handle(S, a("1.1.1.1:1"), b"not ours");
        }
        assert_eq!(s.handle(S, a("1.1.1.1:1"), &who).len(), 1); // non-CCO1 isn't counted
        s.expire(S);
        assert!(s.rates.is_empty());
    }
    #[test]
    fn whoami_answers_with_the_source() {
        let mut s = st();
        let o = s.handle(
            Duration::ZERO,
            a("9.8.7.6:1234"),
            &pad("CCO1 whoami".into(), 64),
        );
        assert_eq!(
            o,
            vec![(a("9.8.7.6:1234"), b"CCO1 youare\n9.8.7.6:1234".to_vec())]
        );
    }
    #[test]
    fn reply_is_never_longer_than_request() {
        let mut s = st();
        assert!(s
            .handle(Duration::ZERO, a("1.1.1.1:1"), b"CCO1 whoami")
            .is_empty());
        assert_eq!(
            s.handle(
                Duration::ZERO,
                a("1.1.1.1:1"),
                &pad("CCO1 whoami".into(), 64)
            )
            .len(),
            1
        );
    }
    #[test]
    fn held_but_unlisted_games_are_capped() {
        let mut s = st();
        s.held_cap = 3;
        let mut secrets = vec![];
        for i in 0..6 {
            let now = Duration::from_secs(i as u64);
            secrets.push(host(&mut s, now, &ip(i), "-").unwrap().1);
        }
        s.expire(Duration::from_secs(100));
        assert_eq!(s.games.len(), 3);
        assert_eq!(s.codes.len(), 3);
        assert!(secrets[3..].iter().all(|k| s.games.contains_key(k)));
    }
    #[test]
    fn lan_address_must_be_private_or_the_source_ip() {
        let mut s = st();
        let (code, _) = hostv_lan(&mut s, "9.9.9.9:1000", "8.8.8.8:53");
        assert_eq!(s.lan_of(&code), Some(a("9.9.9.9:1000")));
        let (code, _) = hostv_lan(&mut s, "9.9.9.8:1000", "192.168.1.5:7");
        assert_eq!(s.lan_of(&code), Some(a("192.168.1.5:7")));
        let (code, _) = hostv_lan(&mut s, "9.9.9.7:1000", "9.9.9.7:55");
        assert_eq!(s.lan_of(&code), Some(a("9.9.9.7:55")));
    }
    fn hostv_lan(s: &mut State, from: &str, lan: &str) -> (String, String) {
        let l = lines(&host_raw(s, Duration::ZERO, from, "-", lan, "public", "12"));
        (l[1].clone(), l[2].clone())
    }
    #[test]
    fn logs_hide_names_and_shorten_addresses() {
        let mut s = st();
        host(&mut s, Duration::ZERO, "9.9.3.4:1000", "-").unwrap();
        let log = s.take_log().join("\n");
        assert!(log.contains("9.9.x.x") && !log.contains("9.9.3") && !log.contains("Bob"));
    }
}
