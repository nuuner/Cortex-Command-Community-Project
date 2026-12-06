//! Hosted games, join codes and the public list. No clock or socket in here.
//! Every request costs O(log n) in the number of held games (list: O(listed games)).
use crate::proto::{parse, GameLine, Reply, Request, CODE_ALPHABET, CODE_LEN, MAGIC};
use std::collections::{BTreeSet, HashMap};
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
    listed: bool,
    listed_until: Duration,
    held_until: Duration,
}

/// `games` is the truth. The other collections are indexes that only
/// `put` and `detach` touch, so they cannot drift from it.
pub struct State {
    random: Box<dyn FnMut() -> u64>,
    games: HashMap<String /* secret */, Game>,
    codes: HashMap<String /* code */, String /* secret */>,
    /// Listed games by code: the stable order of the list.
    listed_codes: BTreeSet<String>,
    /// Listed games by when they stop being listed.
    expiry: BTreeSet<(Duration, String)>,
    /// Listed games per source IP.
    by_ip: HashMap<Ipv4Addr, usize>,
    /// Unlisted games by last-heard order (their `held_until`).
    unlisted_order: BTreeSet<(Duration, String)>,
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
            listed_codes: BTreeSet::new(),
            expiry: BTreeSet::new(),
            by_ip: HashMap::new(),
            unlisted_order: BTreeSet::new(),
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

    /// The LAN address of a game that is listed right now (for the join step).
    #[allow(dead_code)]
    pub(crate) fn lan_of(&self, now: Duration, code: &str) -> Option<SocketAddrV4> {
        let g = self.games.get(self.codes.get(code)?)?;
        (g.listed && g.listed_until > now).then_some(g.lan)
    }

    /// Takes a game out of the games map and every index.
    fn detach(&mut self, secret: &str) -> Option<Game> {
        let g = self.games.remove(secret)?;
        self.codes.remove(&g.code);
        if g.listed {
            self.expiry.remove(&(g.listed_until, secret.to_string()));
            self.listed_codes.remove(&g.code);
            if let Some(n) = self.by_ip.get_mut(g.addr.ip()) {
                *n -= 1;
                if *n == 0 {
                    self.by_ip.remove(g.addr.ip());
                }
            }
        } else {
            self.unlisted_order
                .remove(&(g.held_until, secret.to_string()));
        }
        Some(g)
    }

    /// Stores a game and indexes it by its `listed` state; the cap evicts the oldest unlisted.
    fn put(&mut self, secret: String, g: Game) {
        self.codes.insert(g.code.clone(), secret.clone());
        if g.listed {
            self.expiry.insert((g.listed_until, secret.clone()));
            self.listed_codes.insert(g.code.clone());
            *self.by_ip.entry(*g.addr.ip()).or_insert(0) += 1;
        } else {
            self.unlisted_order.insert((g.held_until, secret.clone()));
        }
        self.games.insert(secret, g);
        while self.unlisted_order.len() > self.held_cap {
            let Some((_, k)) = self.unlisted_order.first().cloned() else {
                break;
            };
            self.detach(&k);
        }
    }

    /// Moves a listed game to the unlisted state.
    fn unlist(&mut self, secret: &str, now: Duration) {
        if let Some(mut g) = self.detach(secret) {
            g.listed = false;
            g.listed_until = g.listed_until.min(now);
            self.put(secret.to_string(), g);
        }
    }

    /// Applies the passing of time: unlists lapsed games and forgets games held too long.
    fn sweep(&mut self, now: Duration) {
        while let Some((t, k)) = self.expiry.first().cloned() {
            if t > now {
                break;
            }
            self.unlist(&k, now);
        }
        while let Some((t, k)) = self.unlisted_order.first().cloned() {
            if t > now {
                break;
            }
            self.detach(&k);
        }
    }

    /// Debug builds only: the indexes agree with a recount of the games.
    fn check(&self) {
        if !cfg!(debug_assertions) {
            return;
        }
        let listed = self.games.values().filter(|g| g.listed).count();
        assert_eq!(self.codes.len(), self.games.len());
        assert_eq!(self.expiry.len(), listed);
        assert_eq!(self.listed_codes.len(), listed);
        assert_eq!(self.unlisted_order.len(), self.games.len() - listed);
        assert_eq!(self.by_ip.values().sum::<usize>(), listed);
        let mut recount: HashMap<Ipv4Addr, usize> = HashMap::new();
        for g in self.games.values().filter(|g| g.listed) {
            *recount.entry(*g.addr.ip()).or_insert(0) += 1;
        }
        assert_eq!(recount, self.by_ip);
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
        self.sweep(now);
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
                let game = Game {
                    code: String::new(),
                    addr: from,
                    lan,
                    public,
                    version,
                    name,
                    activity,
                    scene,
                    full,
                    listed: true,
                    listed_until: now + GAME_TTL,
                    held_until: now + CODE_HOLD,
                };
                self.host(from, budget, secret, game, &mut out);
            }
            Request::Unhost { secret } => {
                if self.games.get(&secret).is_some_and(|g| g.listed) {
                    self.unlist(&secret, now);
                    self.note(format!("unhost from {}", short(*from.ip())));
                }
            }
            Request::List { version, page } => {
                let reply = self.list(now, &version, page, budget);
                send(&mut out, from, reply, budget);
            }
            Request::Join { .. } | Request::Relay { .. } => {}
        }
        self.check();
        out
    }

    /// `game` is complete except for its code. Stores it only if the reply fits.
    fn host(
        &mut self,
        from: SocketAddrV4,
        budget: usize,
        secret: String,
        mut game: Game,
        out: &mut Out,
    ) {
        let old = self
            .games
            .get(&secret)
            .map(|g| (g.code.clone(), g.listed, *g.addr.ip()));
        let (was_listed, was_here) = match &old {
            Some((_, l, ip)) => (*l, *l && ip == from.ip()),
            None => (false, false),
        };
        let total = self.expiry.len() - usize::from(was_listed);
        let mine = self.by_ip.get(from.ip()).copied().unwrap_or(0) - usize::from(was_here);
        if total >= MAX_GAMES || mine >= MAX_GAMES_PER_IP {
            self.note(format!("host refused for {}", short(*from.ip())));
            return;
        }
        let existed = old.is_some();
        let secret = match old {
            Some((code, _, _)) => {
                game.code = code;
                secret
            }
            None => {
                let Some((code, secret)) = self.fresh_ids() else {
                    return;
                };
                game.code = code;
                secret
            }
        };
        let reply = Reply::Hosted {
            code: game.code.clone(),
            secret: secret.clone(),
        };
        let before = out.len();
        send(out, from, reply, budget);
        if out.len() == before {
            return;
        }
        if existed {
            self.detach(&secret);
        } else {
            self.note(format!("new game from {}", short(*from.ip())));
        }
        self.put(secret, game);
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
        let empty = |p| Reply::Games {
            page: p,
            more: false,
            games: vec![],
        };
        let base = empty(page).to_bytes().len();
        if base > budget {
            return empty(page);
        }
        let v: Vec<&Game> = self
            .listed_codes
            .iter()
            .filter_map(|c| self.games.get(self.codes.get(c)?))
            .filter(|g| g.public && g.listed_until > now && g.version == version)
            .collect();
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

    pub fn expire(&mut self, now: Duration) {
        self.rates.clear();
        self.sweep(now);
        self.check();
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
    fn hostv_lan(s: &mut State, from: &str, lan: &str) -> (String, String) {
        let l = lines(&host_raw(s, Duration::ZERO, from, "-", lan, "public", "12"));
        (l[1].clone(), l[2].clone())
    }
    #[test]
    fn lan_address_must_be_private_or_the_source_ip() {
        let mut s = st();
        let (code, _) = hostv_lan(&mut s, "9.9.9.9:1000", "8.8.8.8:53");
        assert_eq!(s.lan_of(Duration::ZERO, &code), Some(a("9.9.9.9:1000")));
        let (code, _) = hostv_lan(&mut s, "9.9.9.8:1000", "192.168.1.5:7");
        assert_eq!(s.lan_of(Duration::ZERO, &code), Some(a("192.168.1.5:7")));
        let (code, _) = hostv_lan(&mut s, "9.9.9.7:1000", "9.9.9.7:55");
        assert_eq!(s.lan_of(Duration::ZERO, &code), Some(a("9.9.9.7:55")));
    }
    #[test]
    fn logs_hide_names_and_shorten_addresses() {
        let mut s = st();
        host(&mut s, Duration::ZERO, "9.9.3.4:1000", "-").unwrap();
        let log = s.take_log().join("\n");
        assert!(log.contains("9.9.x.x") && !log.contains("9.9.3") && !log.contains("Bob"));
    }
    #[test]
    fn lan_of_answers_only_for_listed_games() {
        let mut s = st();
        let (code, secret) = hostv_lan(&mut s, "9.9.9.9:1000", "10.0.0.2:5");
        assert!(s.lan_of(Duration::ZERO, &code).is_some());
        assert!(s.lan_of(11 * S, &code).is_none()); // lapsed, even before a sweep
        s.handle(
            S,
            a("9.9.9.9:1000"),
            format!("CCO1 unhost\n{secret}").as_bytes(),
        );
        assert!(s.lan_of(S, &code).is_none());
        assert!(s.lan_of(S, "NOSUCH").is_none());
    }
    #[test]
    fn refresh_of_an_unlisted_game_respects_the_limits() {
        let mut s = st();
        let (code, secret) = host(&mut s, Duration::ZERO, "1.1.1.1:1", "-").unwrap();
        s.handle(
            S,
            a("1.1.1.1:1"),
            format!("CCO1 unhost\n{secret}").as_bytes(),
        );
        for i in 0..MAX_GAMES_PER_IP {
            assert!(host(&mut s, S, &format!("1.1.1.1:{}", 10 + i), "-").is_some());
        }
        assert!(host(&mut s, 2 * S, "1.1.1.1:99", &secret).is_none());
        assert!(!s.games[&secret].listed); // still held, not listed
        assert_eq!(
            codes_of(&list(&mut s, 2 * S, "12", 0, 1200)).len(),
            MAX_GAMES_PER_IP
        );
        assert!(host(&mut s, 2 * S, "1.1.1.2:1", &secret).is_some_and(|(c, _)| c == code));
        s.check();
    }
    #[test]
    fn refresh_does_not_count_against_itself() {
        let mut s = st();
        let mut last = None;
        for i in 0..=MAX_GAMES_PER_IP {
            last = host(&mut s, Duration::ZERO, &format!("1.1.1.1:{}", 1 + i), "-");
        }
        assert!(last.is_none());
        let first = s.games.keys().next().unwrap().clone();
        assert!(host(&mut s, S, "1.1.1.1:2000", &first).is_some()); // a port change still works
    }
    #[test]
    fn a_game_too_big_for_any_page_is_skipped() {
        let mut s = st();
        let long = format!(
            "CCO1 host\n-\npublic\n12\n{}\n{}\n{}\n0\n10.0.0.2:5",
            "N".repeat(32),
            "A".repeat(64),
            "S".repeat(64)
        );
        assert_eq!(
            s.handle(Duration::ZERO, a("2.2.2.2:1"), long.as_bytes())
                .len(),
            1
        );
        let mut shorts = vec![];
        for i in 0..2 {
            shorts.push(host(&mut s, Duration::ZERO, &ip(i), "-").unwrap().0);
        }
        let mut seen = vec![];
        for p in 0..10 {
            let l = list(&mut s, Duration::ZERO, "12", p, 62);
            seen.extend(codes_of(&l));
            if l[2] == "0" {
                break;
            }
        }
        seen.sort();
        shorts.sort();
        assert_eq!(seen, shorts);
    }
    #[test]
    fn list_with_a_budget_below_an_empty_reply_gets_nothing() {
        let mut s = st();
        hostv(&mut s, Duration::ZERO, "1.1.1.1:1", "-", "public", "1").unwrap();
        assert!(s
            .handle(Duration::ZERO, a("7.7.7.7:7"), b"CCO1 list\n1\n0")
            .is_empty());
    }
    #[test]
    fn churn_keeps_the_maps_within_their_caps() {
        let mut s = st();
        s.held_cap = 50;
        for i in 0..5000 {
            let now = Duration::from_millis(i as u64);
            let from = ip(i);
            let (_, secret) = host(&mut s, now, &from, "-").unwrap();
            s.handle(now, a(&from), format!("CCO1 unhost\n{secret}").as_bytes());
            assert!(s.games.len() <= 50);
        }
        s.expire(Duration::from_secs(5));
        s.check();
        assert_eq!((s.games.len(), s.codes.len()), (50, 50));
        assert_eq!(s.unlisted_order.len(), 50);
        assert!(s.by_ip.is_empty() && s.expiry.is_empty() && s.listed_codes.is_empty());
        s.expire(Duration::from_secs(4 * 3600));
        assert!(s.games.is_empty() && s.codes.is_empty() && s.unlisted_order.is_empty());
    }
}
