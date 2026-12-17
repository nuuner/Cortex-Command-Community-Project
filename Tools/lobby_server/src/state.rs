//! Hosted games, join codes and the public list. No clock or socket in here.
//! Every request costs O(log n) in the number of held games (list: O(page returned), at most MAX_LIST_PAGES pages).
use crate::proto::{
    parse, parse_data, AdmissionUpdate, GameLine, Reply, Request, CODE_ALPHABET, CODE_LEN,
    DATA_PREFIX, MAGIC,
};
use hmac::{Hmac, Mac};
use sha2::Sha256;
use std::collections::{BTreeMap, BTreeSet, HashMap, VecDeque};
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
/// An introduction that the host has not confirmed lapses, including a relayed one.
pub const SESSION_TTL: Duration = Duration::from_secs(30);
/// Caps introductions in flight (and relayed ones), so memory stays small.
pub const MAX_SESSIONS: usize = 2000;
/// Caps relayed pairs, since we pay the bandwidth for each.
pub const MAX_RELAYS: usize = 200;
/// A relay with either side silent this long ends (the game's own load timeout is 120 s).
pub const RELAY_SILENCE: Duration = Duration::from_secs(150);
/// Per direction; the burst is one second's worth. Bounds what we spend on one pair.
pub const RELAY_BYTES_PER_SEC: u64 = 1_000_000;
/// Total over all relayed pairs; the burst is one second's worth. Bounds what the operator pays for egress.
pub const RELAY_BYTES_PER_SEC_TOTAL: u64 = 2_000_000;
/// Everything the server sends, over any 30 days; the host bills per GB sent. Bounds the monthly bill.
pub const SEND_BUDGET_BYTES_PER_30_DAYS: u64 = 250_000_000_000;
/// Capacity of the send budget; it starts full.
pub const SEND_BUDGET_BURST: u64 = 20_000_000_000;
/// Relayed datagrams stop at this much left in the budget, so the lobby keeps working.
pub const SEND_BUDGET_RELAY_RESERVE: u64 = 1_000_000_000;
/// Added to each sent datagram's length: the host bills wire bytes, IPv4 and UDP headers included.
pub const SEND_OVERHEAD_BYTES: u64 = 28;
/// Nanoseconds that earn one byte of the send budget (exact: 30 days / 250 GB), so refills lose no fraction.
const NS_PER_BUDGET_BYTE: u128 =
    30 * 86_400 * 1_000_000_000 / SEND_BUDGET_BYTES_PER_30_DAYS as u128;
const BUDGET_LOG_EVERY: Duration = Duration::from_secs(3600);
/// The game client accepts at most this many games per list reply.
pub const MAX_GAMES_PER_PAGE: usize = 40;
/// Pages past this are empty (the client asks for 5), which keeps a `list` request cheap.
pub const MAX_LIST_PAGES: u16 = 10;
/// One IP can't take more than this many of a game's session slots.
pub const MAX_GAME_SESSIONS_PER_IP: usize = 3;
/// One IP can't hold more than this many introductions open, however many ports it uses.
pub const MAX_SESSIONS_PER_IP: usize = 8;
/// One IP can't be part of more than this many relayed pairs (a pair between two of its ports counts once).
pub const MAX_RELAYS_PER_IP: usize = 4;
/// One joiner address can't hold many introductions open.
const SESSIONS_PER_JOINER: usize = 4;
/// `stats` reports kept per source IP in any minute.
pub const STATS_PER_IP_PER_MIN: usize = 12;
/// Bytes of `stats` lines kept per 24 hours, all senders together.
pub const STATS_BYTES_PER_DAY: usize = 20_000_000;
/// `desync` pieces kept per source IP in any minute.
pub const DESYNC_PER_IP_PER_MIN: usize = 600;
/// Bytes of `desync` lines kept per 24 hours, all senders together.
pub const DESYNC_BYTES_PER_DAY: usize = 200_000_000;
/// Longest `data` value of a `desync` piece.
pub const DESYNC_DATA_MAX: usize = 1100;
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
    revision: u64,
    capacity: u8,
    listed: bool,
    listed_until: Duration,
    held_until: Duration,
    /// Only exact repeats of the latest pairs operation may reuse its revision.
    snapshot: Option<PairSnapshot>,
}

#[derive(Clone, Copy, PartialEq, Eq)]
enum Admission {
    Pending,
    Confirmed,
}

struct Session {
    admission: Admission,
    code: String,
    token: String,
    joiner_lan: SocketAddrV4,
    host_lan: SocketAddrV4,
    host_name: String,
    expires: Duration,
}

#[derive(PartialEq, Eq)]
struct PairSnapshot {
    match_id: u64,
    tokens: [Option<String>; 4],
    pair_ids: [Option<u64>; 3],
}

#[derive(Clone, PartialEq, Eq, PartialOrd, Ord)]
struct PairScope {
    code: String,
    match_id: u64,
    seats: [String; 2], // sorted admission tokens
}

struct GuestPair {
    scope: PairScope,
    pair_id: u64,
    slots: [u8; 2],
    expires: Duration,
}

/// Host links and guest pairs share a credential namespace and relay handshake.
/// For a guest pair the lower slot occupies the joiner end, the higher the host end.
struct Link {
    token: String,
    pair: Option<GuestPair>,
    joiner: SocketAddrV4,
    host: SocketAddrV4,
    joiner_key: String,
    host_key: String,
    asked_joiner: bool,
    asked_host: bool,
    last_asked_notice: Option<Duration>,
}

/// Traffic and silence are measured independently in each direction of one link.
struct Relay {
    from_host: Direction,
    from_joiner: Direction,
}

impl Relay {
    fn oldest(&self) -> Duration {
        self.from_host.last_heard.min(self.from_joiner.last_heard)
    }
}

struct Direction {
    last_heard: Duration,
    /// Bytes this direction may still send; refilled at `RELAY_BYTES_PER_SEC` up to one second's worth.
    allowance: u64,
    refilled: Duration,
    bytes: u64,
}

/// Per-IP-per-minute and all-senders-per-day limits on one kind of accepted line.
#[derive(Default)]
struct Quota {
    /// When each IP's lines of the last minute were accepted.
    ips: HashMap<Ipv4Addr, VecDeque<Duration>>,
    /// Accepted lines of the last 24 hours: when and how long.
    day: VecDeque<(Duration, usize)>,
    bytes: usize,
}

impl Quota {
    fn forget_day(&mut self, now: Duration) {
        while let Some(&(t, len)) = self.day.front() {
            if now.saturating_sub(t) < Duration::from_secs(24 * 3600) {
                break;
            }
            self.day.pop_front();
            self.bytes -= len;
        }
    }

    fn ok(
        &mut self,
        now: Duration,
        ip: Ipv4Addr,
        len: usize,
        per_min: usize,
        per_day: usize,
    ) -> bool {
        self.forget_day(now);
        let q = self.ips.entry(ip).or_default();
        while q
            .front()
            .is_some_and(|t| now.saturating_sub(*t) >= Duration::from_secs(60))
        {
            q.pop_front();
        }
        if q.len() >= per_min || self.bytes + len > per_day {
            return false;
        }
        q.push_back(now);
        self.day.push_back((now, len));
        self.bytes += len;
        true
    }

    fn expire(&mut self, now: Duration) {
        self.forget_day(now);
        self.ips.retain(|_, q| {
            q.back()
                .is_some_and(|t| now.saturating_sub(*t) < Duration::from_secs(60))
        });
    }
}

/// `games` is the truth. The other collections are indexes that only
/// `put` and `detach` touch, so they cannot drift from it.
pub struct State {
    random: Box<dyn FnMut() -> u64>,
    source_mac: Hmac<Sha256>,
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
    /// Admissions by token, independent of relay lifetime.
    sessions: HashMap<String, Session>,
    /// Sessions by (joiner, code): finds repeats and counts per joiner.
    by_joiner: BTreeMap<(SocketAddrV4, String), String>,
    /// Sessions by (code, joiner IP, token): counts per game and per game and IP.
    by_game: BTreeSet<(String, Ipv4Addr, String)>,
    /// One host link per admission plus at most three guest links per game.
    links: HashMap<String, Link>,
    pairs: BTreeMap<PairScope, String>,
    pair_expiry: BTreeSet<(Duration, String)>,
    /// Endpoint key -> (link token, is it the joiner's).
    by_key: HashMap<String, (String, bool)>,
    /// Introductions with a deadline, by expiry.
    session_expiry: BTreeSet<(Duration, String)>,
    /// Relays by link token. A socket may participate in several pairs.
    relays: HashMap<String, Relay>,
    /// Each token is indexed by the less recently heard direction.
    relay_expiry: BTreeSet<(Duration, String)>,
    /// Relayed pairs each IP is part of.
    relays_by_ip: HashMap<Ipv4Addr, usize>,
    /// Games held but no longer listed are capped at this many.
    held_cap: usize,
    /// Bytes all relayed pairs together may still send, and when it was last refilled.
    relay_total: (u64, Duration),
    // shortcut: the budget is in memory, so each restart starts with a full burst; persist it if restarts become frequent.
    /// Bytes the server may still send in total, and when it was last refilled.
    budget: (u64, Duration),
    /// When relaying / all sending last ran into the budget was logged.
    budget_logged: (Option<Duration>, Option<Duration>),
    log: Vec<String>,
    /// Accepted `stats` lines not yet taken.
    stats: Vec<(String, String)>,
    stats_quota: Quota,
    desync_quota: Quota,
    /// Games `list` looked at, for the complexity test.
    #[cfg(test)]
    visited: std::cell::Cell<usize>,
}

/// The one place the size rule lives: the replies one request causes, together, are
/// never longer than the request. All of them are sent or none.
fn send_all(out: &mut Out, items: Vec<(SocketAddrV4, Reply)>, budget: usize) -> bool {
    let bytes: Vec<_> = items.iter().map(|(to, r)| (*to, r.to_bytes())).collect();
    if bytes.iter().map(|(_, b)| b.len()).sum::<usize>() > budget {
        return false;
    }
    out.extend(bytes);
    true
}

fn send(out: &mut Out, to: SocketAddrV4, reply: Reply, budget: usize) {
    send_all(out, vec![(to, reply)], budget);
}

/// A LAN address is kept only if it can't point us at someone else's machine.
/// Credits only the time that bought whole bytes, so remainders add up; caps at one second's worth.
fn refill(allowance: &mut u64, refilled: &mut Duration, now: Duration, rate: u64) {
    let gained = now.saturating_sub(*refilled).as_micros() * u128::from(rate) / 1_000_000;
    if u128::from(*allowance) + gained >= u128::from(rate) {
        *allowance = rate;
        *refilled = now;
    } else {
        *allowance += gained as u64;
        *refilled += Duration::from_micros((gained * 1_000_000 / u128::from(rate)) as u64);
    }
}

fn lan_or(lan: SocketAddrV4, from: SocketAddrV4) -> SocketAddrV4 {
    let ip = lan.ip();
    if ip.is_private() || ip.is_loopback() || ip.is_link_local() || ip == from.ip() {
        lan
    } else {
        from
    }
}

/// Sends both `peer` notices or neither, so the two sides never disagree.
fn introduce(s: &Session, link: &Link, budget: usize, out: &mut Out) -> bool {
    let to_joiner = Reply::Peer {
        as_host: false,
        code: s.code.clone(),
        token: s.token.clone(),
        key: link.joiner_key.clone(),
        public: link.host,
        lan: s.host_lan,
        name: s.host_name.clone(),
    };
    let to_host = Reply::Peer {
        as_host: true,
        code: s.code.clone(),
        token: s.token.clone(),
        key: link.host_key.clone(),
        public: link.joiner,
        lan: s.joiner_lan,
        name: "-".to_string(),
    };
    send_all(
        out,
        vec![(link.joiner, to_joiner), (link.host, to_host)],
        budget,
    )
}

/// The distinct IPs of a pair (one if both ports are on one IP).
fn pair_ips(a: SocketAddrV4, b: SocketAddrV4) -> Vec<Ipv4Addr> {
    if a.ip() == b.ip() {
        vec![*a.ip()]
    } else {
        vec![*a.ip(), *b.ip()]
    }
}

impl State {
    pub fn new(mut random: Box<dyn FnMut() -> u64>) -> State {
        // A fresh in-memory key per server run. Archive readers never need it.
        let mut key = [0; 32];
        for chunk in key.chunks_exact_mut(8) {
            chunk.copy_from_slice(&random().to_le_bytes());
        }
        State {
            source_mac: Hmac::new_from_slice(&key).unwrap(),
            random,
            games: HashMap::new(),
            codes: HashMap::new(),
            listed_codes: BTreeSet::new(),
            expiry: BTreeSet::new(),
            by_ip: HashMap::new(),
            unlisted_order: BTreeSet::new(),
            rates: HashMap::new(),
            sessions: HashMap::new(),
            by_joiner: BTreeMap::new(),
            by_game: BTreeSet::new(),
            links: HashMap::new(),
            pairs: BTreeMap::new(),
            pair_expiry: BTreeSet::new(),
            by_key: HashMap::new(),
            session_expiry: BTreeSet::new(),
            relays: HashMap::new(),
            relay_expiry: BTreeSet::new(),
            relays_by_ip: HashMap::new(),
            held_cap: 10 * MAX_GAMES,
            relay_total: (RELAY_BYTES_PER_SEC_TOTAL, Duration::ZERO),
            budget: (SEND_BUDGET_BURST, Duration::ZERO),
            budget_logged: (None, None),
            log: Vec::new(),
            stats: Vec::new(),
            stats_quota: Quota::default(),
            desync_quota: Quota::default(),
            #[cfg(test)]
            visited: std::cell::Cell::new(0),
        }
    }

    // Separate the operational log and telemetry IDs. A port change keeps the same ID.
    fn source_id(&self, domain: &str, ip: Ipv4Addr) -> String {
        let mut mac = self.source_mac.clone();
        mac.update(domain.as_bytes());
        mac.update(&ip.octets());
        let bytes = mac.finalize().into_bytes();
        let id = u128::from_be_bytes(bytes[..16].try_into().unwrap());
        format!("{domain}_{id:032x}")
    }

    fn note(&mut self, line: String) {
        if self.log.len() < LOG_MAX {
            self.log.push(line);
        }
    }

    pub fn take_log(&mut self) -> Vec<String> {
        std::mem::take(&mut self.log)
    }

    pub fn take_stats(&mut self) -> Vec<(String, String)> {
        std::mem::take(&mut self.stats)
    }

    fn listed(&self, now: Duration, code: &str) -> Option<&Game> {
        let g = self.games.get(self.codes.get(code)?)?;
        (g.listed && g.listed_until > now).then_some(g)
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
            self.forget(&k);
        }
    }

    fn forget(&mut self, secret: &str) {
        if let Some(game) = self.detach(secret) {
            self.release_sessions(&game.code);
        }
    }

    fn release_sessions(&mut self, code: &str) {
        let tokens: Vec<_> = self.game_tokens(code).cloned().collect();
        for token in tokens {
            self.end_session(&token);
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
            self.forget(&k);
        }
        while let Some((t, k)) = self.session_expiry.first().cloned() {
            if t > now {
                break;
            }
            self.end_session(&k);
            self.note("session expired unconfirmed".to_string());
        }
        while let Some((t, token)) = self.pair_expiry.first().cloned() {
            if t > now {
                break;
            }
            self.end_link(&token);
        }
        // An idle relay never revokes an admission. An expired fallback
        // needs both endpoints to ask again before it can carry traffic.
        while let Some((t, token)) = self.relay_expiry.first().cloned() {
            if t + RELAY_SILENCE > now {
                break;
            }
            if self.sessions.contains_key(&token) {
                self.end_relay(&token);
            } else {
                self.end_link(&token);
            }
        }
    }

    fn put_link(&mut self, link: Link) {
        self.by_key
            .insert(link.joiner_key.clone(), (link.token.clone(), true));
        self.by_key
            .insert(link.host_key.clone(), (link.token.clone(), false));
        self.links.insert(link.token.clone(), link);
    }

    fn put_session(&mut self, s: Session, link: Link) {
        self.by_joiner
            .insert((link.joiner, s.code.clone()), s.token.clone());
        self.by_game
            .insert((s.code.clone(), *link.joiner.ip(), s.token.clone()));
        self.put_link(link);
        if s.admission == Admission::Pending {
            self.session_expiry.insert((s.expires, s.token.clone()));
        }
        self.sessions.insert(s.token.clone(), s);
    }

    /// Retire the entire introduction, including its relay if active.
    fn end_session(&mut self, token: &str) {
        let Some(s) = self.sessions.remove(token) else {
            return;
        };
        let joiner = self.links[token].joiner;
        self.by_joiner.remove(&(joiner, s.code.clone()));
        self.by_game
            .remove(&(s.code.clone(), *joiner.ip(), token.to_string()));
        if s.admission == Admission::Pending {
            self.session_expiry.remove(&(s.expires, token.to_string()));
        }
        let dependent: Vec<_> = self
            .game_pairs(&s.code)
            .filter(|(scope, _)| scope.seats.iter().any(|t| t == token))
            .map(|(_, t)| t.clone())
            .collect();
        for t in dependent {
            self.end_link(&t);
        }
        self.end_link(token);
    }

    fn end_link(&mut self, token: &str) {
        self.end_relay(token);
        let link = self.links.remove(token).unwrap();
        self.by_key.remove(&link.joiner_key);
        self.by_key.remove(&link.host_key);
        if let Some(pair) = link.pair {
            self.pairs.remove(&pair.scope);
            self.pair_expiry.remove(&(pair.expires, link.token));
        }
    }

    fn end_relay(&mut self, token: &str) {
        let Some(relay) = self.relays.remove(token) else {
            return;
        };
        let s = self.links.get_mut(token).unwrap();
        s.asked_host = false;
        s.asked_joiner = false;
        s.last_asked_notice = None;
        self.relay_expiry.remove(&(relay.oldest(), s.token.clone()));
        for ip in pair_ips(s.joiner, s.host) {
            if let Some(n) = self.relays_by_ip.get_mut(&ip) {
                *n -= 1;
                if *n == 0 {
                    self.relays_by_ip.remove(&ip);
                }
            }
        }
        let (joiner, host) = (s.joiner, s.host);
        self.note(format!(
            "relay ended {} <-> {}, {} / {} bytes",
            self.source_id("log1", *joiner.ip()),
            self.source_id("log1", *host.ip()),
            relay.from_joiner.bytes,
            relay.from_host.bytes
        ));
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

        assert!(self.sessions.len() <= MAX_SESSIONS);
        assert_eq!(self.by_joiner.len(), self.sessions.len());
        assert_eq!(self.by_game.len(), self.sessions.len());
        assert_eq!(self.links.len(), self.sessions.len() + self.pairs.len());
        assert_eq!(self.by_key.len(), 2 * self.links.len());
        assert!(self.pairs.len() <= self.sessions.len());
        assert_eq!(
            self.session_expiry.len(),
            self.sessions
                .values()
                .filter(|s| s.admission == Admission::Pending)
                .count()
        );
        assert_eq!(self.relay_expiry.len(), self.relays.len());
        assert!(self.relays.len() <= MAX_RELAYS);
        for s in self.sessions.values() {
            let link = &self.links[&s.token];
            assert!(link.pair.is_none());
            let key = (link.joiner, s.code.clone());
            assert_eq!(self.by_joiner.get(&key), Some(&s.token));
            assert!(self
                .by_game
                .contains(&(s.code.clone(), *link.joiner.ip(), s.token.clone())));
            assert_eq!(
                self.session_expiry.contains(&(s.expires, s.token.clone())),
                s.admission == Admission::Pending
            );
        }
        let mut unused = 0;
        for s in self.links.values() {
            if let Some(p) = &s.pair {
                assert_eq!(self.pairs.get(&p.scope), Some(&s.token));
                assert!(p.scope.seats[0] < p.scope.seats[1]);
                for t in &p.scope.seats {
                    let seat = &self.sessions[t];
                    assert!(seat.admission == Admission::Confirmed && seat.code == p.scope.code);
                    assert!([s.joiner, s.host].contains(&self.links[t].joiner));
                }
                let pending = !self.relays.contains_key(&s.token);
                assert_eq!(
                    pending,
                    self.pair_expiry.contains(&(p.expires, s.token.clone()))
                );
                unused += usize::from(pending);
            }
            assert_eq!(
                self.by_key.get(&s.joiner_key),
                Some(&(s.token.clone(), true))
            );
            assert_eq!(
                self.by_key.get(&s.host_key),
                Some(&(s.token.clone(), false))
            );
            assert_ne!(s.joiner_key, s.host_key);
        }
        assert_eq!(unused, self.pair_expiry.len());
        let mut per_ip: HashMap<Ipv4Addr, usize> = HashMap::new();
        for (token, r) in &self.relays {
            assert!(self.relay_expiry.contains(&(r.oldest(), token.clone())));
            let s = &self.links[token];
            assert!(s.asked_joiner && s.asked_host);
            for ip in pair_ips(s.joiner, s.host) {
                *per_ip.entry(ip).or_insert(0) += 1;
            }
        }
        assert!(per_ip.values().all(|&n| n <= MAX_RELAYS_PER_IP));
        assert_eq!(per_ip, self.relays_by_ip);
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
            self.note(format!("rate limit hit by {}", self.source_id("log1", ip)));
        }
        n <= REQUESTS_PER_SEC_PER_IP
    }

    pub fn handle(&mut self, now: Duration, from: SocketAddrV4, datagram: &[u8]) -> Out {
        let relayed = datagram.starts_with(DATA_PREFIX);
        let out = if relayed {
            let mut out = Vec::new();
            self.forward(now, from, datagram, &mut out);
            out
        } else {
            self.handle_control(now, from, datagram)
        };
        let out = self.spend(now, out, relayed);
        self.check();
        out
    }

    /// Keeps the datagrams the send budget pays for and subtracts them; `relayed` ones stop at the reserve.
    fn spend(&mut self, now: Duration, out: Out, relayed: bool) -> Out {
        let (bytes, at) = &mut self.budget;
        let gained = now.saturating_sub(*at).as_nanos() / NS_PER_BUDGET_BYTE;
        if u128::from(*bytes) + gained >= u128::from(SEND_BUDGET_BURST) {
            *bytes = SEND_BUDGET_BURST;
            *at = now;
        } else {
            *bytes += gained as u64;
            *at += Duration::from_nanos((gained * NS_PER_BUDGET_BYTE) as u64);
        }
        let reserve = if relayed {
            SEND_BUDGET_RELAY_RESERVE
        } else {
            0
        };
        let mut limited = false;
        let kept: Out = out
            .into_iter()
            .filter(|(_, d)| {
                let len = d.len() as u64 + SEND_OVERHEAD_BYTES;
                let ok = self.budget.0 >= len + reserve;
                if ok {
                    self.budget.0 -= len;
                }
                limited |= !ok;
                ok
            })
            .collect();
        let slot = if relayed {
            &mut self.budget_logged.0
        } else {
            &mut self.budget_logged.1
        };
        if limited && slot.is_none_or(|t| now.saturating_sub(t) >= BUDGET_LOG_EVERY) {
            *slot = Some(now);
            let what = if relayed { "relaying" } else { "all sending" };
            self.note(format!("send budget limits {what}"));
        }
        kept
    }

    fn handle_control(&mut self, now: Duration, from: SocketAddrV4, datagram: &[u8]) -> Out {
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
                update,
            } => {
                let lan = lan_or(lan, from);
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
                    revision: update.revision,
                    capacity: update.capacity,
                    listed: true,
                    listed_until: now + GAME_TTL,
                    held_until: now + CODE_HOLD,
                    snapshot: None,
                };
                self.host(budget, secret, game, update, &mut out);
            }
            Request::Unhost {
                secret,
                revision,
                disband,
            } => {
                // A running match can keep its code alive without accepting new guests.
                if self
                    .games
                    .get(&secret)
                    .is_some_and(|g| revision > g.revision && (!disband || g.addr == from))
                {
                    if let Some(mut game) = self.detach(&secret) {
                        game.revision = revision;
                        game.snapshot = None;
                        if disband {
                            // Keep just the revision briefly so delayed refreshes cannot
                            // recreate a closed listing. Return every quota slot at once.
                            self.release_sessions(&game.code);
                            game.held_until = now + GAME_TTL;
                            self.note(format!(
                                "disbanded game from {}",
                                self.source_id("log1", *from.ip())
                            ));
                        } else {
                            game.held_until = now + CODE_HOLD;
                        }
                        game.listed = false;
                        game.listed_until = now;
                        self.put(secret, game);
                    }
                }
            }
            Request::List { version, page } => {
                let reply = self.list(now, &version, page, budget);
                send(&mut out, from, reply, budget);
            }
            Request::Join { code, lan, version } => {
                return self.join(now, from, budget, code, lan, version)
            }
            Request::Pairs {
                secret,
                revision,
                match_id,
                tokens,
                pair_ids,
            } => {
                let snapshot = PairSnapshot {
                    match_id,
                    tokens,
                    pair_ids,
                };
                return self.offer_pairs(now, from, budget, secret, revision, snapshot);
            }
            Request::Relay { key } => self.relay(now, from, budget, key, &mut out),
            Request::Stats { line } => {
                let q = &mut self.stats_quota;
                if q.ok(
                    now,
                    *from.ip(),
                    line.len(),
                    STATS_PER_IP_PER_MIN,
                    STATS_BYTES_PER_DAY,
                ) {
                    self.stats.push((self.source_id("src1", *from.ip()), line));
                }
            }
            Request::Desync { line } => {
                let q = &mut self.desync_quota;
                if q.ok(
                    now,
                    *from.ip(),
                    line.len(),
                    DESYNC_PER_IP_PER_MIN,
                    DESYNC_BYTES_PER_DAY,
                ) {
                    self.stats.push((self.source_id("src1", *from.ip()), line));
                }
            }
        }
        out
    }

    fn game_tokens<'a>(&'a self, code: &'a str) -> impl Iterator<Item = &'a String> + 'a {
        self.by_game
            .range((code.to_string(), Ipv4Addr::UNSPECIFIED, String::new())..)
            .take_while(move |entry| entry.0 == code)
            .map(|entry| &entry.2)
    }

    /// Apply a complete host snapshot. A reordered refresh must never release
    /// a newer admission. Pending notices can cross the refresh in flight.
    fn reconcile(&mut self, game: &Game, update: &AdmissionUpdate) {
        let mut pending = Vec::new();
        let tokens: Vec<_> = self.game_tokens(&game.code).cloned().collect();
        for token in tokens {
            let Some(session) = self.sessions.get_mut(&token) else {
                continue;
            };
            if update.accepted.contains(&token) {
                self.session_expiry.remove(&(session.expires, token));
                session.admission = Admission::Confirmed;
            } else if session.admission == Admission::Confirmed
                || update.released.contains(&token)
                || self.links[&token].host != game.addr
            {
                self.end_session(&token);
            } else {
                pending.push((session.expires, token));
            }
        }
        // On a capacity reduction give priority to accepted guests, then oldest offers.
        let room = usize::from(update.capacity) - 1 - update.accepted.len();
        pending.sort_unstable();
        for (_, token) in pending.into_iter().skip(room) {
            self.end_session(&token);
        }
    }

    /// `game` is complete except for its code. Stores it only if the reply fits.
    fn host(
        &mut self,
        budget: usize,
        secret: String,
        mut game: Game,
        update: AdmissionUpdate,
        out: &mut Out,
    ) {
        let from = game.addr;
        let previous = self.games.get(&secret);
        if previous.is_some_and(|old| game.revision <= old.revision || old.version != game.version)
        {
            return;
        }
        // Validate the entire snapshot before changing any seat or listing.
        for token in &update.accepted {
            let Some(session) = self.sessions.get(token) else {
                // A shrink or timeout can retire an offer while its notice is
                // in flight. Identify that precise refresh, without applying it.
                if previous.is_some_and(|g| g.addr == from) {
                    send(
                        out,
                        from,
                        Reply::Expired {
                            secret,
                            token: token.clone(),
                            revision: game.revision,
                        },
                        budget,
                    );
                }
                return;
            };
            if self.links[token].host != from || previous.is_none_or(|g| g.code != session.code) {
                return;
            }
        }
        let old = previous.map(|g| (g.code.clone(), g.listed, *g.addr.ip()));
        let (was_listed, was_here) = match &old {
            Some((_, l, ip)) => (*l, *l && ip == from.ip()),
            None => (false, false),
        };
        let total = self.expiry.len() - usize::from(was_listed);
        let mine = self.by_ip.get(from.ip()).copied().unwrap_or(0) - usize::from(was_here);
        if total >= MAX_GAMES || mine >= MAX_GAMES_PER_IP {
            self.note(format!(
                "host refused for {}",
                self.source_id("log1", *from.ip())
            ));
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
            revision: game.revision,
        };
        if !send_all(out, vec![(from, reply)], budget) {
            return;
        }
        // Relisting is also a return to the lobby if the explicit close
        // was lost. Keep the code and the host links for the next match.
        if existed && !was_listed {
            let pairs: Vec<_> = self
                .game_pairs(&game.code)
                .map(|(_, t)| t.clone())
                .collect();
            for token in pairs {
                self.end_link(&token);
            }
        }
        self.reconcile(&game, &update);
        if existed {
            self.detach(&secret);
        } else {
            self.note(format!(
                "new game from {}",
                self.source_id("log1", *from.ip())
            ));
        }
        self.put(secret, game);
    }

    fn join(
        &mut self,
        now: Duration,
        from: SocketAddrV4,
        budget: usize,
        code: String,
        lan: SocketAddrV4,
        version: String,
    ) -> Out {
        let mut out = Vec::new();
        let Some(g) = self.listed(now, &code) else {
            send(&mut out, from, Reply::NoGame(code), budget);
            return out;
        };
        if version != g.version {
            send(&mut out, from, Reply::Mismatch(code), budget);
            return out;
        }
        // A retry gets the original keys without extending the lease or taking a seat.
        let known = self.by_joiner.get(&(from, code.clone()));
        if let Some(s) = known.and_then(|t| self.sessions.get(t)) {
            introduce(s, &self.links[&s.token], budget, &mut out);
            return out;
        }
        if !self.session_slot(from, &code) {
            if g.full || self.occupied(&code) >= g.capacity {
                send(&mut out, from, Reply::Full(code), budget);
            } else {
                self.note(format!(
                    "join refused for {}",
                    self.source_id("log1", *from.ip())
                ));
            }
            return out;
        }
        let (host, host_lan, host_name) = (g.addr, g.lan, g.name.clone());
        let Some(link) = self.fresh_link(from, host) else {
            return out;
        };
        let s = Session {
            admission: Admission::Pending,
            code,
            token: link.token.clone(),
            joiner_lan: lan_or(lan, from),
            host_lan,
            host_name,
            expires: now + SESSION_TTL,
        };
        if introduce(&s, &link, budget, &mut out) {
            self.note(format!(
                "joined {} -> {}",
                self.source_id("log1", *from.ip()),
                self.source_id("log1", *host.ip())
            ));
            self.put_session(s, link);
        }
        out
    }

    /// Each token is one seat, whether pending or confirmed. P1 always occupies one.
    fn occupied(&self, code: &str) -> u8 {
        1 + self.game_tokens(code).count() as u8
    }

    /// Room for one more session of `from` on this game? Every count is a range
    /// over an ordered index, cut off at its limit.
    fn session_slot(&self, from: SocketAddrV4, code: &str) -> bool {
        let Some(g) = self
            .codes
            .get(code)
            .and_then(|secret| self.games.get(secret))
        else {
            return false;
        };
        if !g.listed || g.full || g.addr == from || self.occupied(code) >= g.capacity {
            return false;
        }
        let ip = *from.ip();
        let mine = self
            .by_joiner
            .range((from, String::new())..)
            .take_while(|(k, _)| k.0 == from)
            .take(SESSIONS_PER_JOINER)
            .count();
        let from_ip = self
            .by_joiner
            .range((SocketAddrV4::new(ip, 0), String::new())..)
            .take_while(|(k, _)| k.0.ip() == &ip)
            .take(MAX_SESSIONS_PER_IP)
            .count();
        let here_ip = self
            .by_game
            .range((code.to_string(), ip, String::new())..)
            .take_while(|k| k.0 == code && k.1 == ip)
            .take(MAX_GAME_SESSIONS_PER_IP)
            .count();
        self.sessions.len() < MAX_SESSIONS
            && mine < SESSIONS_PER_JOINER
            && from_ip < MAX_SESSIONS_PER_IP
            && here_ip < MAX_GAME_SESSIONS_PER_IP
    }

    fn fresh_link(&mut self, joiner: SocketAddrV4, host: SocketAddrV4) -> Option<Link> {
        let token = self.fresh_token()?;
        let joiner_key = self.fresh_key(&token, "")?;
        let host_key = self.fresh_key(&token, &joiner_key)?;
        Some(Link {
            token,
            pair: None,
            joiner,
            host,
            joiner_key,
            host_key,
            asked_joiner: false,
            asked_host: false,
            last_asked_notice: None,
        })
    }

    fn fresh_token(&mut self) -> Option<String> {
        for _ in 0..CODE_TRIES {
            let t = format!("{:016x}", (self.random)());
            if !self.links.contains_key(&t) && !self.by_key.contains_key(&t) {
                return Some(t);
            }
        }
        None
    }

    /// Keep private endpoint keys distinct from public tokens and each other.
    fn fresh_key(&mut self, token: &str, other: &str) -> Option<String> {
        for _ in 0..CODE_TRIES {
            let k = format!("{:016x}", (self.random)());
            if k != token
                && k != other
                && !self.links.contains_key(&k)
                && !self.by_key.contains_key(&k)
            {
                return Some(k);
            }
        }
        None
    }

    fn game_pairs<'a>(
        &'a self,
        code: &'a str,
    ) -> impl Iterator<Item = (&'a PairScope, &'a String)> + 'a {
        let start = PairScope {
            code: code.to_owned(),
            match_id: 0,
            seats: Default::default(),
        };
        self.pairs
            .range(start..)
            .take_while(move |(scope, _)| scope.code == code)
    }

    /// The host, unhost and pairs verbs share one sequence. Retries may
    /// resend live notices but only a newer revision renews an unused offer.
    fn offer_pairs(
        &mut self,
        now: Duration,
        from: SocketAddrV4,
        budget: usize,
        secret: String,
        revision: u64,
        snapshot: PairSnapshot,
    ) -> Out {
        let mut out = Vec::new();
        let Some(game) = self.games.get(&secret) else {
            return out;
        };
        let retry = revision == game.revision;
        if game.addr != from
            || revision < game.revision
            || (retry && game.snapshot.as_ref() != Some(&snapshot))
        {
            return out;
        }
        let code = game.code.clone();
        for t in snapshot.tokens.iter().flatten() {
            if !self.sessions.get(t).is_some_and(|s| {
                s.admission == Admission::Confirmed && s.code == code && self.links[t].host == from
            }) {
                return out;
            }
        }

        // Reserve new credentials in the shared key namespace, but leave
        // live offers untouched until every reply fits the request.
        let mut created = Vec::new();
        let mut keep = Vec::new();
        let mut replies = Vec::new();
        let match_id = snapshot.match_id;
        for ((a, b), id) in [(1, 2), (1, 3), (2, 3)].into_iter().zip(snapshot.pair_ids) {
            let (Some(left), Some(right), Some(pair_id)) =
                (&snapshot.tokens[a], &snapshot.tokens[b], id)
            else {
                continue;
            };
            let mut seats = [left.clone(), right.clone()];
            seats.sort();
            let scope = PairScope {
                code: code.clone(),
                match_id,
                seats,
            };
            let slots = [a as u8, b as u8];
            let (joiner, host) = (self.links[left].joiner, self.links[right].joiner);
            let existing = self.pairs.get(&scope).filter(|token| {
                let link = &self.links[*token];
                link.joiner == joiner
                    && link.host == host
                    && link
                        .pair
                        .as_ref()
                        .is_some_and(|p| p.slots == slots && p.pair_id == pair_id)
            });
            let token = if let Some(t) = existing {
                keep.push(t.clone());
                t.clone()
            } else if retry {
                continue; // An expired offer cannot be resurrected by a duplicate.
            } else if let Some(link) = self.fresh_link(joiner, host) {
                let token = link.token.clone();
                self.put_link(link);
                created.push((
                    token.clone(),
                    GuestPair {
                        scope,
                        pair_id,
                        slots,
                        expires: now + SESSION_TTL,
                    },
                ));
                token
            } else {
                for (token, _) in created {
                    self.end_link(&token);
                }
                return out;
            };
            let link = &self.links[&token];
            for (to, peer_slot, peer, key, public) in [
                (joiner, slots[1], right, &link.joiner_key, host),
                (host, slots[0], left, &link.host_key, joiner),
            ] {
                replies.push((
                    to,
                    Reply::Pair {
                        match_id,
                        revision,
                        pair_id,
                        peer_slot,
                        token: token.clone(),
                        key: key.clone(),
                        public,
                        lan: self.sessions[peer].joiner_lan,
                    },
                ));
            }
        }
        if !send_all(&mut out, replies, budget) || retry {
            for (token, _) in created {
                self.end_link(&token);
            }
            return out;
        }
        let old: Vec<_> = self.game_pairs(&code).map(|(_, t)| t.clone()).collect();
        for token in old {
            if !keep.contains(&token) {
                self.end_link(&token);
            } else if !self.relays.contains_key(&token) {
                let pair = self.links.get_mut(&token).unwrap().pair.as_mut().unwrap();
                self.pair_expiry.remove(&(pair.expires, token.clone()));
                pair.expires = now + SESSION_TTL;
                self.pair_expiry.insert((pair.expires, token));
            }
        }
        for (token, pair) in created {
            self.pairs.insert(pair.scope.clone(), token.clone());
            self.pair_expiry.insert((pair.expires, token.clone()));
            self.links.get_mut(&token).unwrap().pair = Some(pair);
        }
        let game = self.games.get_mut(&secret).unwrap();
        game.revision = revision;
        game.snapshot = Some(snapshot);
        out
    }

    /// Leave room for this game's host links even if the guest requests arrive first.
    /// No relay is allocated until both endpoints have requested it.
    fn relay_room(&self, token: &str, ips: &[Ipv4Addr]) -> bool {
        let mut reserved = Vec::new();
        if let Some(pair) = &self.links[token].pair {
            for t in self.game_tokens(&pair.scope.code) {
                if !self.relays.contains_key(t) {
                    reserved.push(&self.links[t]);
                }
            }
        }
        self.relays.len() + reserved.len() < MAX_RELAYS
            && ips.iter().all(|ip| {
                let needed = reserved
                    .iter()
                    .filter(|l| l.joiner.ip() == ip || l.host.ip() == ip)
                    .count();
                self.relays_by_ip.get(ip).copied().unwrap_or(0) + needed < MAX_RELAYS_PER_IP
            })
    }

    /// Counts only if the key is right and comes from the address it was sent to.
    fn relay(
        &mut self,
        now: Duration,
        from: SocketAddrV4,
        budget: usize,
        key: String,
        out: &mut Out,
    ) {
        let Some((token, from_joiner)) = self.by_key.get(&key).cloned() else {
            return;
        };
        let Some(s) = self.links.get_mut(&token) else {
            return;
        };
        let (joiner, host) = (s.joiner, s.host);
        if from != if from_joiner { joiner } else { host } {
            return;
        }
        if self.relays.contains_key(&token) {
            send(out, from, Reply::Relayed(token), budget);
            return;
        }
        if from_joiner {
            s.asked_joiner = true;
        } else {
            s.asked_host = true;
        }
        if !(s.asked_joiner && s.asked_host) {
            let due = s
                .last_asked_notice
                .is_none_or(|t| now >= t + Duration::from_secs(1));
            let other = if from_joiner { host } else { joiner };
            let before = out.len();
            if due {
                send(out, other, Reply::RelayAsked(token), budget);
            }
            if out.len() > before {
                s.last_asked_notice = Some(now);
            }
            return;
        }
        let both = vec![
            (joiner, Reply::Relayed(token.clone())),
            (host, Reply::Relayed(token.clone())),
        ];
        let need: usize = both.iter().map(|(_, r)| r.to_bytes().len()).sum();
        if need > budget {
            return;
        }
        let ips = pair_ips(joiner, host);
        if !self.relay_room(&token, &ips) {
            self.note("relay refused".to_string());
            return;
        }
        if let Some(pair) = &self.links[&token].pair {
            self.pair_expiry.remove(&(pair.expires, token.clone()));
        }
        let direction = || Direction {
            last_heard: now,
            allowance: RELAY_BYTES_PER_SEC,
            refilled: now,
            bytes: 0,
        };
        self.relays.insert(
            token.clone(),
            Relay {
                from_host: direction(),
                from_joiner: direction(),
            },
        );
        self.relay_expiry.insert((now, token));
        for ip in ips {
            *self.relays_by_ip.entry(ip).or_insert(0) += 1;
        }
        self.note(format!(
            "relayed {} <-> {}",
            self.source_id("log1", *joiner.ip()),
            self.source_id("log1", *host.ip())
        ));
        send_all(out, both, budget);
    }

    /// Only authenticated traffic can renew a direction or use its byte allowance.
    fn forward(&mut self, now: Duration, from: SocketAddrV4, datagram: &[u8], out: &mut Out) {
        let Some(data) = parse_data(datagram) else {
            return;
        };
        self.sweep(now);
        let Some(relay) = self.relays.get_mut(data.token) else {
            return;
        };
        let s = &self.links[data.token];
        let old = relay.oldest();
        let (r, to, key) = if from == s.host && data.key == s.host_key {
            (&mut relay.from_host, s.joiner, &s.joiner_key)
        } else if from == s.joiner && data.key == s.joiner_key {
            (&mut relay.from_joiner, s.host, &s.host_key)
        } else {
            return;
        };
        r.last_heard = now;
        refill(&mut r.allowance, &mut r.refilled, now, RELAY_BYTES_PER_SEC);
        let (total, total_at) = &mut self.relay_total;
        refill(total, total_at, now, RELAY_BYTES_PER_SEC_TOTAL);
        let len = datagram.len() as u64;
        if r.allowance >= len && *total >= len {
            r.allowance -= len;
            *total -= len;
            r.bytes += len;
            out.push((to, data.with_key(key)));
        }
        let oldest = relay.oldest();
        if old != oldest {
            self.relay_expiry.remove(&(old, s.token.clone()));
            self.relay_expiry.insert((oldest, s.token.clone()));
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
        let empty = |p| Reply::Games {
            page: p,
            more: false,
            games: vec![],
        };
        let base = empty(page).to_bytes().len();
        // shortcut: pages past the cap are empty, so a request never walks far into a big list;
        // no game costs less than 10 + CODE_LEN, so a smaller budget fits none
        if base + 10 + CODE_LEN > budget || page >= MAX_LIST_PAGES {
            return empty(page);
        }
        // Walk the list lazily and add up line lengths; only the returned page's games are cloned.
        let mut it = self
            .listed_codes
            .iter()
            .filter_map(|c| self.games.get(self.codes.get(c)?))
            .inspect(|_| {
                #[cfg(test)]
                self.visited.set(self.visited.get() + 1)
            })
            .filter(|g| g.public && g.listed_until > now && g.version == version)
            .peekable();
        for p in 0..=page {
            if it.peek().is_none() {
                return empty(page);
            }
            let base = empty(p).to_bytes().len();
            let mut used = base;
            let mut games = Vec::new();
            let mut count = 0;
            while count < MAX_GAMES_PER_PAGE {
                let Some(&g) = it.peek() else { break };
                // Seven newlines, one flag and two single-digit counts.
                let cost = 10 + g.code.len() + g.name.len() + g.activity.len() + g.scene.len();
                if used + cost > budget {
                    if count == 0 {
                        it.next(); // can never fit, skip it
                        continue;
                    }
                    break;
                }
                used += cost;
                count += 1;
                if p == page {
                    let occupied = self.occupied(&g.code);
                    games.push(GameLine {
                        code: g.code.clone(),
                        name: g.name.clone(),
                        activity: g.activity.clone(),
                        scene: g.scene.clone(),
                        full: g.full || occupied >= g.capacity,
                        occupied,
                        capacity: g.capacity,
                    });
                }
                it.next();
            }
            if p == page {
                return Reply::Games {
                    page,
                    more: it.peek().is_some() && page + 1 < MAX_LIST_PAGES,
                    games,
                };
            }
        }
        empty(page)
    }

    pub fn expire(&mut self, now: Duration) {
        self.rates.clear();
        self.stats_quota.expire(now);
        self.desync_quota.expire(now);
        self.sweep(now);
        self.check();
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    const S: Duration = Duration::from_secs(1);
    // The byte-rate tests use 1,000-byte datagrams including the relay envelope.
    const RATE_PAYLOAD: &[u8] = &[b'x'; 1000 - 44];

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
        let rev = s.games.get(secret).map_or(1, |g| g.revision + 1);
        let d = format!(
            "CCO3 host\n{secret}\n{vis}\n{ver}\nBob\nDuel\nHills\n0\n1\n4\n{lan}\n{rev}\n-\n-"
        );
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
        (l.len() == 4).then(|| (l[1].clone(), l[2].clone()))
    }
    fn host(s: &mut State, now: Duration, from: &str, secret: &str) -> Option<(String, String)> {
        hostv(s, now, from, secret, "public", "12")
    }
    fn list(s: &mut State, now: Duration, ver: &str, page: u16, size: usize) -> Vec<String> {
        let o = s.handle(
            now,
            a("7.7.7.7:7"),
            &pad(format!("CCO3 list\n{ver}\n{page}"), size),
        );
        if let Some((_, b)) = o.first() {
            assert!(b.len() <= size);
        }
        lines(&o)
    }
    fn codes_of(l: &[String]) -> Vec<String> {
        l.iter().skip(3).step_by(7).cloned().collect()
    }
    fn ip(i: usize) -> String {
        format!("20.{}.{}.1:1000", i / 250, i % 250 + 1)
    }

    const HOST_V2: &str = "1.1.1.1:1000";

    fn host_v2(
        state: &mut State,
        now: Duration,
        secret: &str,
        rev: u64,
        capacity: u8,
        accepted: &str,
        released: &str,
    ) -> Vec<String> {
        let occupied = if accepted == "-" {
            1
        } else {
            1 + accepted.split(',').count()
        };
        let request = format!("CCO3 host\n{secret}\npublic\n12\nBob\nDuel\nHills\n0\n{occupied}\n{capacity}\n10.0.0.2:1\n{rev}\n{accepted}\n{released}");
        let mut reply = lines(&state.handle(now, a(HOST_V2), request.as_bytes()));
        if !reply.is_empty() {
            assert_eq!(reply.pop(), Some(rev.to_string()));
        }
        reply
    }

    fn join_v2(state: &mut State, now: Duration, from: SocketAddrV4, code: &str) -> Out {
        state.handle(
            now,
            from,
            &pad(format!("CCO3 join\n{code}\n{from}\n12"), 300),
        )
    }

    #[test]
    fn v2_reordered_introductions_on_capacity_reduction() {
        let mut state = st();
        let hosted = host_v2(&mut state, S, "-", 1, 4, "-", "-");
        let (code, secret) = (&hosted[1], &hosted[2]);
        let [a, b, c] = [1, 2, 3].map(|p| SocketAddrV4::new(Ipv4Addr::LOCALHOST, p));
        let confirmed = intro_of(&join_v2(&mut state, S, a, code)).token;
        assert_eq!(
            host_v2(&mut state, S, secret, 2, 4, &confirmed, "-"),
            hosted
        );
        let earlier = intro_of(&join_v2(&mut state, S, b, code)).token;
        let delayed = intro_of(&join_v2(&mut state, 2 * S, c, code)).token;
        // P1 saw only the later notice before shrinking, then its hello arrived.
        assert_eq!(
            host_v2(&mut state, 2 * S, secret, 3, 3, &confirmed, "-"),
            hosted
        );
        let wrong = format!("{confirmed},{delayed}");
        let expired = host_v2(&mut state, 2 * S, secret, 4, 3, &wrong, "-");
        assert_eq!(expired, vec!["CCO3 expired", secret, &delayed]);
        assert_eq!(state.games[secret].revision, 3);
        assert!(state.sessions.contains_key(&confirmed));
        let valid = format!("{confirmed},{earlier}");
        assert_eq!(
            host_v2(&mut state, 2 * S, secret, 5, 3, &valid, &delayed),
            hosted
        );
        assert!(host_v2(&mut state, 2 * S, secret, 4, 3, &wrong, "-").is_empty());
        assert_eq!(state.sessions.len(), 2);
    }

    #[test]
    fn v2_disband_releases_direct_sessions_but_unhost_keeps_rematch() {
        let mut state = st();
        for round in 0..3 {
            let hosted = host_v2(&mut state, S, "-", 1, 4, "-", "-");
            let (code, secret) = (&hosted[1], &hosted[2]);
            let accepted = [1, 2, 3]
                .map(|p| {
                    let guest = SocketAddrV4::new(Ipv4Addr::LOCALHOST, round * 3 + p);
                    intro_of(&join_v2(&mut state, S, guest, code)).token
                })
                .join(",");
            assert_eq!(host_v2(&mut state, S, secret, 2, 4, &accepted, "-"), hosted);
            state.handle(
                S,
                a(HOST_V2),
                format!("CCO3 unhost\n{secret}\n3").as_bytes(),
            );
            assert!(codes_of(&list(&mut state, S, "12", 0, 1200)).is_empty());
            assert_eq!(host_v2(&mut state, S, secret, 4, 4, &accepted, "-"), hosted);
            state.handle(
                S,
                a(HOST_V2),
                format!("CCO3 unhost\n{secret}\n5").as_bytes(),
            );
            state.handle(
                S,
                a(HOST_V2),
                format!("CCO3 disband\n{secret}\n4").as_bytes(),
            );
            let disband = format!("CCO3 disband\n{secret}\n6");
            state.handle(S, a("1.1.1.1:1001"), disband.as_bytes());
            assert_eq!(state.sessions.len(), 3);
            state.handle(S, a(HOST_V2), disband.as_bytes());
            state.handle(S, a(HOST_V2), disband.as_bytes());
            assert!(state.sessions.is_empty());
            assert!(host_v2(&mut state, S, secret, 5, 4, "-", "-").is_empty());
            assert!(!state.games[secret].listed);
        }
        state.expire(S + GAME_TTL);
        assert!(state.games.is_empty());
    }

    #[test]
    fn v2_last_seat() {
        let mut state = st();
        let hosted = host_v2(&mut state, S, "-", 1, 4, "-", "-");
        assert_eq!(hosted[0], "CCO3 hosted");
        let (code, secret) = (hosted[1].clone(), &hosted[2]);
        let [b, c, d, late_guest] = [1, 2, 3, 4].map(|p| SocketAddrV4::new(Ipv4Addr::LOCALHOST, p));
        let b_token = lines(&join_v2(&mut state, S, b, &code))[3].clone();
        let c_token = lines(&join_v2(&mut state, S, c, &code))[3].clone();
        let accepted = format!("{b_token},{c_token}");
        assert_eq!(host_v2(&mut state, S, secret, 2, 4, &accepted, "-"), hosted);
        let first = join_v2(&mut state, 2 * S, d, &code);
        let first_token = lines(&first)[3].clone();
        let retry = join_v2(&mut state, 3 * S, d, &code);
        let retry_token = lines(&retry)[3].clone();
        assert_eq!(first_token, retry_token);
        assert_eq!(first, retry);
        assert_eq!(first.len(), 2);
        let occupied = 1 + state
            .sessions
            .values()
            .filter(|s| s.admission == Admission::Confirmed)
            .count();
        let pending = state
            .sessions
            .values()
            .filter(|s| s.admission == Admission::Pending)
            .count();
        assert_eq!(occupied + pending, 4);
        let last_reply = join_v2(&mut state, 3 * S, late_guest, &code)[0].1.clone();
        assert_eq!(last_reply, format!("CCO3 full\n{code}").into_bytes());
        assert!(!state.session_slot(late_guest, &code));
        let now = 2 * S + SESSION_TTL;
        for rev in 3..=6 {
            assert_eq!(
                host_v2(
                    &mut state,
                    (rev as u32 - 2) * 7 * S,
                    secret,
                    rev,
                    4,
                    &accepted,
                    "-"
                ),
                hosted
            );
        }
        state.expire(now);
        assert!(state.session_slot(late_guest, &code));
        assert_eq!(join_v2(&mut state, now, late_guest, &code).len(), 2);
        assert_eq!(state.sessions.len(), 3);
    }

    #[test]
    fn v2_revisions_reject_release_and_relist() {
        let mut state = st();
        let hosted = host_v2(&mut state, S, "-", 1, 3, "-", "-");
        let (code, secret) = (&hosted[1], &hosted[2]);
        let (b, c) = (a("2.2.2.2:2"), a("3.3.3.3:3"));
        let first = join_v2(&mut state, S, b, code);
        let token = &lines(&first)[3];
        let reject = &lines(&join_v2(&mut state, S, c, code))[3];
        assert_eq!(
            host_v2(&mut state, 2 * S, secret, 3, 3, token, reject),
            hosted
        );
        assert!(host_v2(&mut state, 3 * S, secret, 2, 4, "-", token).is_empty());
        assert!(host_v2(&mut state, 3 * S, secret, 3, 4, "-", token).is_empty());
        assert_eq!(
            host_v2(&mut state, 3 * S, secret, 4, 4, reject, "-"),
            vec!["CCO3 expired", secret, reject]
        );
        assert_eq!(state.sessions.len(), 1);
        assert!(state.sessions.contains_key(token));
        state.handle(
            3 * S,
            a(HOST_V2),
            format!("CCO3 unhost\n{secret}\n5").as_bytes(),
        );
        assert!(host_v2(&mut state, 4 * S, secret, 4, 3, token, "-").is_empty());
        assert_eq!(
            lines(&join_v2(&mut state, 4 * S, c, code))[0],
            "CCO3 nogame"
        );
        // An unlisted match can run beyond CODE_HOLD with an unhost keepalive.
        state.handle(
            CODE_HOLD - S,
            a(HOST_V2),
            format!("CCO3 unhost\n{secret}\n6").as_bytes(),
        );
        let later = CODE_HOLD + 300 * S;
        assert_eq!(host_v2(&mut state, later, secret, 7, 3, token, "-"), hosted);
        assert_eq!(join_v2(&mut state, later, b, code), first);
        assert_eq!(host_v2(&mut state, later, secret, 8, 3, "-", "-"), hosted);
        assert!(!state.sessions.contains_key(token));
        let replacement = &lines(&join_v2(&mut state, later, b, code))[3];
        assert_ne!(replacement, token);
        assert_eq!(
            host_v2(&mut state, later, secret, 9, 3, replacement, "-"),
            hosted
        );
        state.expire(later + CODE_HOLD);
        assert!(state.sessions.is_empty());
    }

    #[test]
    fn v2_tokens_belong_to_one_game_and_pending_relays_expire() {
        let mut state = st();
        let first = host_v2(&mut state, S, "-", 1, 2, "-", "-");
        let second = host_v2(&mut state, S, "-", 1, 2, "-", "-");
        let guest = a("2.2.2.2:2");
        let intro = intro_of(&join_v2(&mut state, S, guest, &first[1]));
        assert!(host_v2(&mut state, S, &second[2], 2, 2, &intro.token, "-").is_empty());
        assert_eq!(
            host_v2(&mut state, S, &second[2], 2, 2, "-", &intro.token),
            second
        );
        assert!(state.sessions.contains_key(&intro.token));
        state.handle(S, guest, &relay_req(&intro.joiner_key));
        let out = state.handle(S, a(HOST_V2), &relay_req(&intro.host_key));
        assert_eq!(out.len(), 2);
        state.expire(S + SESSION_TTL);
        assert!(state.sessions.is_empty());
        assert!(state.relays.is_empty());
    }

    #[test]
    fn v2_pages_fit_the_request() {
        let mut state = st();
        let mut codes = Vec::new();
        for _ in 0..4 {
            codes.push(host_v2(&mut state, S, "-", 1, 4, "-", "-")[1].clone());
        }
        codes.sort();
        let size = "CCO3 games\n0\n1\nAAAAAA\nBob\nDuel\nHills\n0\n1\n4".len();
        for (page, code) in codes.iter().enumerate() {
            let req = format!("CCO3 list\n12\n{page}");
            let out = state.handle(S, a("2.2.2.2:2"), &pad(req.clone(), size));
            assert_eq!(out[0].1.len(), size);
            assert_eq!(lines(&out)[3], *code);
            assert_eq!(lines(&out)[2], if page == 3 { "0" } else { "1" });
            assert_eq!(
                lines(&state.handle(S, a("2.2.2.2:2"), &pad(req, size - 1))).len(),
                3
            );
        }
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
                format!("CCO3 unhost\n{secret}\n2").as_bytes()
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
    fn a_page_holds_at_most_forty_games_and_paging_reaches_all() {
        let mut s = st();
        for i in 0..100 {
            host_raw(
                &mut s,
                Duration::ZERO,
                &ip(i),
                "-",
                "10.0.0.2:5",
                "public",
                "12",
            );
        }
        let mut all = vec![];
        for p in 0..10 {
            let l = list(&mut s, Duration::ZERO, "12", p, 1200);
            let c = codes_of(&l);
            assert!(c.len() <= MAX_GAMES_PER_PAGE);
            all.extend(c);
            assert_eq!(l[2] == "0", p == 2, "more is false only on the last page");
            if l[2] == "0" {
                break;
            }
        }
        assert_eq!(all.len(), 100);
        all.sort();
        all.dedup();
        assert_eq!(all.len(), 100);
    }
    #[test]
    fn list_cost_follows_the_page_not_the_list() {
        let mut s = st();
        for i in 0..2000 {
            host(&mut s, Duration::ZERO, &ip(i), "-").unwrap();
        }
        for (page, size) in [(0u16, 1200usize), (0, 17), (0, 64), (9999, 1200), (1, 1200)] {
            s.visited.set(0);
            let l = list(&mut s, Duration::ZERO, "12", page, size);
            let n = codes_of(&l).len();
            assert!(
                s.visited.get() <= (page as usize + 1) * (n.max(MAX_GAMES_PER_PAGE) + 1) + 3,
                "page {page} size {size} visited {}",
                s.visited.get()
            );
            if page == 0 {
                assert!(
                    s.visited.get() <= n + 3,
                    "page 0 size {size} visited {}",
                    s.visited.get()
                );
            }
        }
    }
    #[test]
    fn relay_total_bytes_are_capped_across_pairs() {
        let mut s = st();
        let pairs: Vec<_> = (1..=3)
            .map(|i| {
                let j = format!("2.2.2.{i}:2000");
                let intro = relayed_pair(&mut s, Duration::ZERO, &format!("1.1.1.{i}:1000"), &j);
                (a(&j), intro.guest_data(RATE_PAYLOAD))
            })
            .collect();
        let sent = |s: &mut State, now| {
            pairs
                .iter()
                .map(|(guest, d)| {
                    (0..1000)
                        .filter(|_| !s.handle(now, *guest, d).is_empty())
                        .count()
                        * 1000
                })
                .sum::<usize>()
        };
        assert_eq!(
            sent(&mut s, Duration::ZERO),
            RELAY_BYTES_PER_SEC_TOTAL as usize
        );
        assert_eq!(sent(&mut s, S), RELAY_BYTES_PER_SEC_TOTAL as usize);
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
        let who = pad("CCO3 whoami".into(), 64);
        for i in 0..=REQUESTS_PER_SEC_PER_IP {
            let n = s.handle(Duration::ZERO, a("1.1.1.1:1"), &who).len();
            assert_eq!(n, usize::from(i < REQUESTS_PER_SEC_PER_IP));
        }
        assert_eq!(s.handle(S, a("1.1.1.1:1"), &who).len(), 1);
        for _ in 0..100 {
            s.handle(S, a("1.1.1.1:1"), b"not ours");
        }
        assert_eq!(s.handle(S, a("1.1.1.1:1"), &who).len(), 1); // non-CCO3 isn't counted
        s.expire(S);
        assert!(s.rates.is_empty());
    }
    #[test]
    fn whoami_answers_with_the_source() {
        let mut s = st();
        let o = s.handle(
            Duration::ZERO,
            a("9.8.7.6:1234"),
            &pad("CCO3 whoami".into(), 64),
        );
        assert_eq!(
            o,
            vec![(a("9.8.7.6:1234"), b"CCO3 youare\n9.8.7.6:1234".to_vec())]
        );
    }
    #[test]
    fn reply_is_never_longer_than_request() {
        let mut s = st();
        assert!(s
            .handle(Duration::ZERO, a("1.1.1.1:1"), b"CCO3 whoami")
            .is_empty());
        assert_eq!(
            s.handle(
                Duration::ZERO,
                a("1.1.1.1:1"),
                &pad("CCO3 whoami".into(), 64)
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
        assert_eq!(lan_of(&s, Duration::ZERO, &code), Some(a("9.9.9.9:1000")));
        let (code, _) = hostv_lan(&mut s, "9.9.9.8:1000", "192.168.1.5:7");
        assert_eq!(lan_of(&s, Duration::ZERO, &code), Some(a("192.168.1.5:7")));
        let (code, _) = hostv_lan(&mut s, "9.9.9.7:1000", "9.9.9.7:55");
        assert_eq!(lan_of(&s, Duration::ZERO, &code), Some(a("9.9.9.7:55")));
    }
    #[test]
    fn logs_hide_names_and_addresses() {
        let mut s = st();
        host(&mut s, Duration::ZERO, "9.9.3.4:1000", "-").unwrap();
        let log = s.take_log().join("\n");
        assert!(log.contains("log1_") && !log.contains("9.9.") && !log.contains("Bob"));
    }
    #[test]
    fn lan_of_answers_only_for_listed_games() {
        let mut s = st();
        let (code, secret) = hostv_lan(&mut s, "9.9.9.9:1000", "10.0.0.2:5");
        assert!(lan_of(&s, Duration::ZERO, &code).is_some());
        assert!(lan_of(&s, 11 * S, &code).is_none()); // lapsed, even before a sweep
        s.handle(
            S,
            a("9.9.9.9:1000"),
            format!("CCO3 unhost\n{secret}\n2").as_bytes(),
        );
        assert!(lan_of(&s, S, &code).is_none());
        assert!(lan_of(&s, S, "NOSUCH").is_none());
    }
    #[test]
    fn refresh_of_an_unlisted_game_respects_the_limits() {
        let mut s = st();
        let (code, secret) = host(&mut s, Duration::ZERO, "1.1.1.1:1", "-").unwrap();
        s.handle(
            S,
            a("1.1.1.1:1"),
            format!("CCO3 unhost\n{secret}\n2").as_bytes(),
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
            "CCO3 host\n-\npublic\n12\n{}\n{}\n{}\n0\n1\n4\n10.0.0.2:5\n1\n-\n-",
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
            .handle(Duration::ZERO, a("7.7.7.7:7"), b"CCO3 list\n1\n0")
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
            s.handle(
                now,
                a(&from),
                format!("CCO3 unhost\n{secret}\n2").as_bytes(),
            );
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

    // Introductions and the relay.
    fn lan_of(s: &State, now: Duration, code: &str) -> Option<SocketAddrV4> {
        s.listed(now, code).map(|g| g.lan)
    }
    fn host_at(s: &mut State, now: Duration, from: &str, lan: &str) -> String {
        lines(&host_raw(s, now, from, "-", lan, "public", "12"))[1].clone()
    }
    fn join_req(code: &str, lan: &str, size: usize) -> Vec<u8> {
        pad(format!("CCO3 join\n{code}\n{lan}\n12"), size)
    }
    fn total_len(out: &Out) -> usize {
        out.iter().map(|(_, b)| b.len()).sum()
    }
    struct Intro {
        token: String,
        joiner_key: String,
        host_key: String,
    }
    impl Intro {
        fn frame(&self, key: &str, data: &[u8]) -> Vec<u8> {
            let mut d = format!("CCO3 data\n{}\n{key}\n", self.token).into_bytes();
            d.extend_from_slice(data);
            d
        }
        fn host_data(&self, data: &[u8]) -> Vec<u8> {
            self.frame(&self.host_key, data)
        }
        fn guest_data(&self, data: &[u8]) -> Vec<u8> {
            self.frame(&self.joiner_key, data)
        }
    }

    fn mesh_request(secret: &str, rev: u64, game: u64, peers: &[Intro; 3]) -> Vec<u8> {
        let [b, c, d] = peers;
        pad(format!("CCO3 pairs\n{secret}\n{rev}\n{game:016x}\n{}\n{}\n{}\n0000000000000001\n0000000000000002\n0000000000000003", b.token, c.token, d.token), MAX_DATAGRAM)
    }

    fn mesh_offers(out: &Out) -> Vec<(SocketAddrV4, SocketAddrV4, Intro)> {
        let mut keys = BTreeSet::new();
        let mut tokens = BTreeSet::new();
        let mut pairs = Vec::new();
        for notices in out.chunks_exact(2) {
            let fields = |i: usize| {
                std::str::from_utf8(&notices[i].1)
                    .unwrap()
                    .lines()
                    .collect::<Vec<_>>()
            };
            let (left, right) = (fields(0), fields(1));
            assert_eq!(left[0], "CCO3 pair");
            assert_eq!(left[..4], right[..4]);
            assert_ne!(left[4], right[4]);
            assert_eq!(left[5], right[5]);
            assert!(tokens.insert(left[5]));
            assert!(keys.insert(left[6]) && keys.insert(right[6]));
            assert_eq!(a(left[7]), notices[1].0);
            assert_eq!(a(right[7]), notices[0].0);
            pairs.push((
                notices[0].0,
                notices[1].0,
                Intro {
                    token: left[5].into(),
                    joiner_key: left[6].into(),
                    host_key: right[6].into(),
                },
            ));
        }
        pairs
    }

    #[test]
    fn mesh_pair_lifecycle() {
        let mut s = st();
        let host = a(HOST_V2);
        let hosted = host_v2(&mut s, S, "-", 1, 4, "-", "-");
        let (code, secret) = (&hosted[1], &hosted[2]);
        let guests = ["127.0.0.2:1", "127.0.0.3:2", "127.0.0.4:3"].map(a);
        let peers = guests.map(|guest| intro_of(&join_v2(&mut s, S, guest, code)));
        let accepted = peers.each_ref().map(|p| p.token.clone()).join(",");
        let req = mesh_request(secret, 4, 42, &peers);
        assert!(s.handle(S, host, &req).is_empty()); // pending
        assert_eq!(host_v2(&mut s, S, secret, 2, 4, &accepted, "-"), hosted);
        let other = host_v2(&mut s, S, "-", 1, 4, "-", "-");
        assert!(s
            .handle(S, host, &mesh_request(&other[2], 4, 42, &peers))
            .is_empty());
        s.handle(S, host, format!("CCO3 unhost\n{secret}\n3").as_bytes());
        assert!(s
            .handle(S, host, &mesh_request(secret, 3, 42, &peers))
            .is_empty());
        assert!(s.handle(S, guests[0], &req).is_empty());
        assert!(s.handle(S, host, &req[..150]).is_empty());
        assert_eq!(s.games[secret].revision, 3);
        let out = s.handle(S, host, &req);
        let pairs = mesh_offers(&out);
        assert_eq!(pairs.len(), 3);
        assert!(total_len(&out) <= req.len());
        assert_eq!(s.handle(S, host, &req), out);
        assert!(s
            .handle(S, host, &mesh_request(secret, 4, 43, &peers))
            .is_empty());
        assert_eq!(s.occupied(code), 4);
        assert!(s.relays.is_empty());
        for (addr, intro) in guests.into_iter().zip(&peers) {
            s.handle(S, addr, &relay_req(&intro.joiner_key));
            assert_eq!(s.handle(S, host, &relay_req(&intro.host_key)).len(), 2);
        }
        for (j, h, i) in &pairs {
            assert!(s.handle(S, *h, &relay_req(&i.joiner_key)).is_empty());
            assert_eq!(s.handle(S, *j, &relay_req(&i.joiner_key))[0].0, *h);
            assert_eq!(s.handle(S, *h, &relay_req(&i.host_key)).len(), 2);
            let d = i.guest_data(b"test");
            assert!(s.handle(S, *h, &d).is_empty());
            assert!(s
                .handle(S, *j, &i.frame(&peers[0].joiner_key, b"test"))
                .is_empty());
            assert_eq!(s.handle(S, *j, &d), vec![(*h, i.host_data(b"test"))]);
            assert_eq!(s.handle(S, *h, &i.host_data(b"test")), vec![(*j, d)]);
        }
        assert_eq!(s.relays.len(), 6);
        let (j, _, i) = &pairs[0];
        let now = S + SESSION_TTL;
        s.expire(now);
        assert_eq!(s.relays.len(), 6);
        let renewed = mesh_offers(&s.handle(now, host, &mesh_request(secret, 5, 42, &peers)));
        assert_eq!(renewed[0].2.token, i.token);
        assert_eq!(s.handle(now, *j, &i.guest_data(b"test")).len(), 1);
        let rematch = mesh_request(secret, 6, 43, &peers);
        let fresh = mesh_offers(&s.handle(now, host, &rematch));
        assert_ne!(fresh[0].2.token, i.token);
        assert!(s.handle(now, *j, &i.guest_data(b"test")).is_empty());
        assert_eq!(s.relays.len(), 3);
        let now = now + SESSION_TTL;
        s.expire(now);
        assert!(s
            .handle(now, *j, &relay_req(&fresh[0].2.joiner_key))
            .is_empty());
        assert!(s.handle(now, host, &rematch).is_empty());
        let again = mesh_offers(&s.handle(now, host, &mesh_request(secret, 7, 43, &peers)));
        assert_ne!(fresh[0].2.token, again[0].2.token);
        let close = format!("CCO3 pairs\n{secret}\n8\n0000000000000000\n-\n-\n-\n-\n-\n-");
        s.handle(now, host, close.as_bytes());
        assert!(s.handle(now, host, &rematch).is_empty());
        assert!(s
            .handle(now, *j, &relay_req(&again[0].2.joiner_key))
            .is_empty());
        assert_eq!(host_v2(&mut s, now, secret, 9, 4, &accepted, "-"), hosted);
        let last = mesh_request(secret, 10, 44, &peers);
        let final_pairs = mesh_offers(&s.handle(now, host, &last));
        let remaining = format!("{},{}", peers[0].token, peers[1].token);
        assert_eq!(
            host_v2(&mut s, now, secret, 11, 4, &remaining, &peers[2].token),
            hosted
        );
        assert!(s
            .handle(now, *j, &relay_req(&final_pairs[1].2.joiner_key))
            .is_empty());
        assert_eq!(s.occupied(code), 3);
        s.handle(now, host, format!("CCO3 disband\n{secret}\n12").as_bytes());
        assert!(s.handle(now, host, &last).is_empty());
        assert!(s
            .handle(now, *j, &relay_req(&final_pairs[0].2.joiner_key))
            .is_empty());
        assert!(s.relays.is_empty() && s.by_key.is_empty());
    }

    #[test]
    fn mesh_renewal_and_return() {
        let mut s = st();
        let host = a(HOST_V2);
        let hosted = host_v2(&mut s, S, "-", 1, 4, "-", "-");
        let (code, secret) = (&hosted[1], &hosted[2]);
        let guests = [1, 2, 3].map(|p| SocketAddrV4::new(Ipv4Addr::LOCALHOST, p));
        let mut peers = guests.map(|guest| intro_of(&join_v2(&mut s, S, guest, code)));
        let accepted = peers.each_ref().map(|p| p.token.clone()).join(",");
        assert_eq!(host_v2(&mut s, S, secret, 2, 4, &accepted, "-"), hosted);
        let req = mesh_request(secret, 3, 42, &peers);
        let pairs = mesh_offers(&s.handle(S, host, &req));
        let (j, h, i) = &pairs[0];
        s.handle(S, *j, &relay_req(&i.joiner_key));
        assert_eq!(s.handle(S, *h, &relay_req(&i.host_key)).len(), 2);
        s.handle(2 * S, host, format!("CCO3 unhost\n{secret}\n4").as_bytes());
        assert!(s.handle(2 * S, host, &req).is_empty());
        let renewal = mesh_request(secret, 5, 42, &peers);
        let renewed = mesh_offers(&s.handle(20 * S, host, &renewal));
        assert_eq!(renewed[1].2.token, pairs[1].2.token);
        assert_eq!(s.handle(40 * S, host, &renewal).len(), 6);
        assert_eq!(s.handle(60 * S, host, &renewal).len(), 2);
        assert_eq!(s.handle(60 * S, *j, &i.guest_data(b"x")).len(), 1);
        // Returning to a listed lobby also closes guest links if the close packet was lost.
        assert_eq!(
            host_v2(&mut s, 60 * S, secret, 6, 4, &accepted, "-"),
            hosted
        );
        assert!(s.handle(60 * S, *j, &i.guest_data(b"x")).is_empty());
        assert_eq!(s.occupied(code), 4);
        let stale = mesh_request(secret, 10, 42, &peers);
        let remaining = format!("{},{}", peers[0].token, peers[2].token);
        assert_eq!(
            host_v2(&mut s, 60 * S, secret, 7, 4, &remaining, &peers[1].token),
            hosted
        );
        peers[1] = intro_of(&join_v2(&mut s, 60 * S, *h, code));
        let accepted = peers.each_ref().map(|p| p.token.clone()).join(",");
        assert_eq!(
            host_v2(&mut s, 60 * S, secret, 8, 4, &accepted, "-"),
            hosted
        );
        assert!(s.handle(60 * S, host, &stale).is_empty());
        let rematch = mesh_offers(&s.handle(60 * S, host, &mesh_request(secret, 9, 43, &peers)));
        assert_ne!(rematch[0].2.token, i.token);
        assert!(s.handle(60 * S, *h, &relay_req(&i.host_key)).is_empty());
    }

    #[test]
    fn mesh_shared_ip() {
        let mut s = st();
        let host = a(HOST_V2);
        let hosted = host_v2(&mut s, S, "-", 1, 4, "-", "-");
        let (code, secret) = (&hosted[1], &hosted[2]);
        let guests = [1, 2, 3].map(|p| SocketAddrV4::new(Ipv4Addr::LOCALHOST, p));
        let peers = guests.map(|guest| intro_of(&join_v2(&mut s, S, guest, code)));
        let accepted = peers.each_ref().map(|p| p.token.clone()).join(",");
        assert_eq!(host_v2(&mut s, S, secret, 2, 4, &accepted, "-"), hosted);
        let req = mesh_request(secret, 3, 42, &peers);
        let pairs = mesh_offers(&s.handle(S, host, &req));
        assert_eq!(pairs.len(), 3);
        // Even when guest requests arrive first, reserve room for all three host links.
        for (j, h, i) in &pairs {
            s.handle(S, *j, &relay_req(&i.joiner_key));
            s.handle(S, *h, &relay_req(&i.host_key));
        }
        assert_eq!(s.relays.len(), 1);
        for (addr, intro) in guests.into_iter().zip(&peers) {
            s.handle(S, addr, &relay_req(&intro.joiner_key));
            assert_eq!(s.handle(S, host, &relay_req(&intro.host_key)).len(), 2);
        }
        let relays_for_ip = s.relays_by_ip[guests[0].ip()];
        assert!(relays_for_ip <= 4);
        assert_eq!(s.occupied(code), 4);
        let (j, h, i) = &pairs[0];
        let d = i.guest_data(b"budget");
        s.relay_total = (0, S);
        assert!(s.handle(S, *j, &d).is_empty());
        s.budget = (SEND_BUDGET_RELAY_RESERVE, 2 * S);
        assert!(s.handle(2 * S, *j, &d).is_empty());
        assert_eq!(s.handle(3 * S, *h, &i.host_data(b"budget")).len(), 1);
        s.expire(3 * S + RELAY_SILENCE);
        assert!(s.relays.is_empty());
        assert_eq!(s.occupied(code), 4);
        assert_eq!(
            host_v2(&mut s, 3 * S + RELAY_SILENCE, secret, 4, 4, &accepted, "-"),
            hosted
        );
    }

    #[test]
    fn v2_shared_router() {
        let mut s = st();
        let host = a(HOST_V2);
        let [p2, p3, p4] =
            [2000, 3000, 4000].map(|port| SocketAddrV4::new(Ipv4Addr::new(2, 2, 2, 2), port));
        let hosted = host_v2(&mut s, S, "-", 1, 4, "-", "-");
        let (code, secret) = (&hosted[1], &hosted[2]);
        let peers = [p2, p3, p4].map(|guest| {
            let i = intro_of(&join_v2(&mut s, S, guest, code));
            s.handle(S, guest, &relay_req(&i.joiner_key));
            assert_eq!(s.handle(S, host, &relay_req(&i.host_key)).len(), 2);
            i
        });
        let accepted = format!("{},{},{}", peers[0].token, peers[1].token, peers[2].token);
        assert_eq!(host_v2(&mut s, S, secret, 2, 4, &accepted, "-"), hosted);
        assert_eq!(s.relays_by_ip[host.ip()], 3);
        assert_eq!(s.relays_by_ip[p2.ip()], 3);
        let data = [0xff; 1156];
        let mut wire_sizes = Vec::new();
        let mut destinations = Vec::new();
        for (i, guest) in peers.iter().zip([p2, p3, p4]) {
            let out = s.handle(2 * S, host, &i.host_data(&data));
            assert_eq!(out.len(), 1);
            destinations.push(out[0].0);
            wire_sizes.push(out[0].1.len());
            assert_eq!(out[0].1, i.guest_data(&data));
            assert_eq!(
                s.handle(2 * S, guest, &i.guest_data(b"\n\0 ")),
                vec![(host, i.host_data(b"\n\0 "))]
            );
        }
        assert_eq!(destinations, vec![p2, p3, p4]);
        assert!(wire_sizes.iter().all(|n| *n <= 1200));
        let [b, c, d] = &peers;
        let wrong_key_out = s.handle(2 * S, host, &b.frame(&c.host_key, b"x"));
        assert!(s.handle(2 * S, p3, &b.guest_data(b"x")).is_empty());
        assert!(s.handle(2 * S, host, &b.guest_data(b"x")).is_empty());
        assert!(s.handle(2 * S, p2, b"raw").is_empty());
        // Exhaust the host's P3 direction without charging the host's P2 direction.
        let to_p3 = c.host_data(&data);
        for _ in 1..RELAY_BYTES_PER_SEC / to_p3.len() as u64 {
            assert_eq!(s.handle(2 * S, host, &to_p3).len(), 1);
        }
        assert!(s.handle(2 * S, host, &to_p3).is_empty());
        assert_eq!(s.handle(2 * S, host, &b.host_data(&data)).len(), 1);

        let remaining = format!("{},{}", b.token, d.token);
        assert_eq!(
            host_v2(&mut s, 3 * S, secret, 3, 4, &remaining, &c.token),
            hosted
        );
        let after_p3_left: Vec<_> = peers
            .iter()
            .flat_map(|i| s.handle(3 * S, host, &i.host_data(b"x")))
            .map(|(to, _)| to)
            .collect();
        assert_eq!(after_p3_left, vec![p2, p4]);
        assert!(s.handle(3 * S, p3, &c.guest_data(b"x")).is_empty());
        assert_eq!(s.relays_by_ip[p2.ip()], 2);

        // Only P4 answers the host. P2's invalid traffic cannot renew its lease.
        assert_eq!(s.handle(100 * S, p4, &d.guest_data(b"x")).len(), 1);
        assert!(s.handle(100 * S, p2, &b.guest_data(b"")).is_empty());
        assert!(s
            .handle(100 * S, p2, &b.frame(&d.joiner_key, b"x"))
            .is_empty());
        assert_eq!(s.handle(100 * S, host, &d.host_data(b"x")).len(), 1);
        let expired_out = s.handle(152 * S, p2, &b.guest_data(b"x"));
        assert!(wrong_key_out.is_empty() && expired_out.is_empty());
        assert_eq!(
            s.handle(152 * S, host, &d.host_data(b"x")),
            vec![(p4, d.guest_data(b"x"))]
        );
        assert_eq!(s.relays_by_ip[p2.ip()], 1);
        assert_eq!(s.relays_by_ip[host.ip()], 1);
    }

    fn intro_of(out: &Out) -> Intro {
        let field = |i: usize, n: usize| {
            String::from_utf8(out[i].1.clone())
                .unwrap()
                .split('\n')
                .nth(n)
                .unwrap()
                .to_string()
        };
        assert_eq!(field(0, 3), field(1, 3)); // one token for both
        Intro {
            token: field(0, 3),
            joiner_key: field(0, 4),
            host_key: field(1, 4),
        }
    }
    /// Host at `h` (LAN 192.168.1.5:5000) and joiner at `j`.
    fn intro(s: &mut State, now: Duration, h: &str, j: &str) -> Intro {
        let code = host_at(s, now, h, "192.168.1.5:5000");
        let o = s.handle(now, a(j), &join_req(&code, "192.168.1.6:6000", 300));
        assert_eq!(o.len(), 2);
        intro_of(&o)
    }
    fn relay_req(key: &str) -> Vec<u8> {
        pad(format!("CCO3 relay\n{key}"), 64)
    }
    fn relayed_pair(s: &mut State, now: Duration, h: &str, j: &str) -> Intro {
        let i = intro(s, now, h, j);
        let secret = &s.codes[&s.sessions[&i.token].code];
        let refresh = format!(
            "CCO3 host\n{secret}\npublic\n12\nBob\nDuel\nHills\n0\n2\n4\n10.0.0.2:5\n2\n{}\n-",
            i.token
        );
        assert_eq!(s.handle(now, a(h), refresh.as_bytes()).len(), 1);
        s.handle(now, a(j), &relay_req(&i.joiner_key));
        let o = s.handle(now, a(h), &relay_req(&i.host_key));
        assert_eq!(o.len(), 2);
        i
    }
    fn game(s: &mut State, h: &str) -> String {
        host_at(s, Duration::ZERO, h, "10.0.0.2:5")
    }

    #[test]
    fn join_introduces_both() {
        let mut s = st();
        let code = host_at(&mut s, Duration::ZERO, "1.1.1.1:1000", "192.168.1.5:5000");
        let o = s.handle(
            S,
            a("2.2.2.2:2000"),
            &join_req(&code, "192.168.1.6:6000", 300),
        );
        assert_eq!(o.len(), 2);
        let i = intro_of(&o);
        assert_eq!((i.token.len(), i.joiner_key.len()), (16, 16));
        assert_ne!(i.joiner_key, i.host_key);
        assert_eq!(o[0].0, a("2.2.2.2:2000"));
        assert_eq!(
            o[0].1,
            format!(
                "CCO3 peer\njoiner\n{code}\n{}\n{}\n1.1.1.1:1000\n192.168.1.5:5000\nBob",
                i.token, i.joiner_key
            )
            .into_bytes()
        );
        assert_eq!(o[1].0, a("1.1.1.1:1000"));
        assert_eq!(
            o[1].1,
            format!(
                "CCO3 peer\nhost\n{code}\n{}\n{}\n2.2.2.2:2000\n192.168.1.6:6000\n-",
                i.token, i.host_key
            )
            .into_bytes()
        );
    }
    #[test]
    fn the_two_notices_name_roles_and_one_code() {
        let mut s = st();
        let code = host_at(&mut s, Duration::ZERO, "1.1.1.1:1000", "192.168.1.5:5000");
        let o = s.handle(
            S,
            a("2.2.2.2:2000"),
            &join_req(&code, "192.168.1.6:6000", 300),
        );
        let lines = |i: usize| {
            String::from_utf8(o[i].1.clone())
                .unwrap()
                .split('\n')
                .map(str::to_string)
                .collect::<Vec<_>>()
        };
        let (j, h) = (lines(0), lines(1));
        assert_eq!((j[1].as_str(), h[1].as_str()), ("joiner", "host"));
        assert_eq!((&j[2], &h[2]), (&code, &code));
    }
    #[test]
    fn join_unknown_code_says_nogame() {
        let mut s = st();
        let o = s.handle(
            Duration::ZERO,
            a("2.2.2.2:2"),
            &join_req("ABCDEF", "10.0.0.2:1", 100),
        );
        assert_eq!(o, vec![(a("2.2.2.2:2"), b"CCO3 nogame\nABCDEF".to_vec())]);
    }
    #[test]
    fn join_full_game_says_full() {
        let mut s = st();
        let d = pad(
            "CCO3 host\n-\npublic\n12\nBob\nDuel\nHills\n1\n1\n4\n10.0.0.2:5\n2\n-\n-".into(),
            64,
        );
        let code = lines(&s.handle(Duration::ZERO, a("1.1.1.1:1"), &d))[1].clone();
        let o = s.handle(S, a("2.2.2.2:2"), &join_req(&code, "10.0.0.2:1", 100));
        assert_eq!(
            o,
            vec![(a("2.2.2.2:2"), format!("CCO3 full\n{code}").into_bytes())]
        );
        assert!(s.sessions.is_empty());
    }
    #[test]
    fn join_of_expired_game_says_nogame() {
        let mut s = st();
        let code = game(&mut s, "1.1.1.1:1");
        let o = s.handle(11 * S, a("2.2.2.2:2"), &join_req(&code, "10.0.0.2:1", 100));
        assert!(lines(&o)[0].starts_with("CCO3 nogame"));
    }
    #[test]
    fn join_too_short_is_dropped() {
        let mut s = st();
        let code = game(&mut s, "1.1.1.1:1");
        assert!(s
            .handle(S, a("2.2.2.2:2"), &join_req(&code, "10.0.0.2:1", 40))
            .is_empty());
        let total = total_len(&s.handle(S, a("3.3.3.3:3"), &join_req(&code, "10.0.0.2:1", 300)));
        s.expire(40 * S);
        let code = game_at(&mut s, 40 * S, "1.1.1.1:1");
        // the two notices together must fit: one byte short sends neither, and no session
        let short = join_req(&code, "10.0.0.2:1", total - 1);
        assert!(s.handle(41 * S, a("2.2.2.2:2"), &short).is_empty());
        assert!(s.sessions.is_empty());
        let fits = join_req(&code, "10.0.0.2:1", total);
        assert_eq!(total_len(&s.handle(41 * S, a("2.2.2.2:2"), &fits)), total);
    }
    fn game_at(s: &mut State, now: Duration, h: &str) -> String {
        host_at(s, now, h, "10.0.0.2:5")
    }
    #[test]
    fn join_with_a_foreign_lan_address_uses_the_public_one() {
        let mut s = st();
        let code = game(&mut s, "1.1.1.1:1");
        let o = s.handle(S, a("2.2.2.2:2"), &join_req(&code, "8.8.8.8:53", 300));
        assert!(String::from_utf8_lossy(&o[1].1).contains("\n2.2.2.2:2\n2.2.2.2:2\n-"));
    }
    #[test]
    fn join_lan_with_the_source_ip_is_kept() {
        let mut s = st();
        let code = game(&mut s, "1.1.1.1:1");
        let o = s.handle(S, a("9.9.9.9:2"), &join_req(&code, "9.9.9.9:77", 300));
        assert!(String::from_utf8_lossy(&o[1].1).contains("\n9.9.9.9:2\n9.9.9.9:77\n-"));
    }
    #[test]
    fn join_repeat_resends_the_same_notices_and_keys() {
        let mut s = st();
        let code = game(&mut s, "1.1.1.1:1");
        let req = join_req(&code, "10.0.0.3:1", 300);
        let first = s.handle(S, a("2.2.2.2:2"), &req);
        let again = s.handle(2 * S, a("2.2.2.2:2"), &req);
        assert_eq!(first, again);
        assert_eq!(s.sessions.len(), 1);
    }
    #[test]
    fn repeat_join_on_a_relayed_session_resends_the_notices() {
        let mut s = st();
        let (h, j) = ("1.1.1.1:1000", "2.2.2.2:2000");
        let code = game(&mut s, h);
        let req = join_req(&code, "10.0.0.3:1", 300);
        let first = s.handle(S, a(j), &req);
        let i = intro_of(&first);
        s.handle(S, a(j), &relay_req(&i.joiner_key));
        s.handle(S, a(h), &relay_req(&i.host_key));
        assert_eq!(s.handle(2 * S, a(j), &req), first);
        assert_eq!(s.relays.len(), 1);
    }
    #[test]
    fn repeat_join_resends_if_full_but_not_after_unlisting() {
        let mut s = st();
        let (h, j) = ("1.1.1.1:1000", "2.2.2.2:2000");
        let l = lines(&host_raw(
            &mut s,
            Duration::ZERO,
            h,
            "-",
            "10.0.0.2:5",
            "public",
            "12",
        ));
        let (code, secret) = (l[1].clone(), l[2].clone());
        let req = join_req(&code, "10.0.0.1:1", 300);
        let first = s.handle(S, a(j), &req);
        assert_eq!(first.len(), 2);
        let d = pad(
            format!(
                "CCO3 host\n{secret}\npublic\n12\nBob\nDuel\nHills\n1\n1\n4\n10.0.0.2:5\n2\n-\n-"
            ),
            64,
        );
        s.handle(2 * S, a(h), &d);
        assert_eq!(s.handle(3 * S, a(j), &req), first);
        s.expire(20 * S); // the listing lapsed (the session lives to 31 s)
        assert_eq!(lines(&s.handle(21 * S, a(j), &req))[0], "CCO3 nogame");
    }
    #[test]
    fn join_limits_per_joiner_and_per_game() {
        let mut s = st();
        let codes: Vec<String> = (0..5).map(|i| game(&mut s, &ip(i))).collect();
        for (i, c) in codes.iter().enumerate() {
            let o = s.handle(S, a("2.2.2.2:2"), &join_req(c, "10.0.0.3:1", 300));
            assert_eq!(o.len(), if i < 4 { 2 } else { 0 });
        }
        for i in 0..10 {
            let from = a(&format!("3.3.3.{}:1", i + 1));
            let o = s.handle(S, from, &join_req(&codes[0], "10.0.0.3:1", 300));
            assert_eq!(o.len(), if i < 2 { 2 } else { 1 }); // one slot already taken above
        }
    }
    #[test]
    fn three_guests_from_one_ip_can_fill_a_game() {
        let mut s = st();
        let code = game(&mut s, "1.1.1.1:1000");
        for p in 0..8 {
            let o = s.handle(
                S,
                a(&format!("7.7.7.7:{}", 100 + p)),
                &join_req(&code, "10.0.0.1:1", 300),
            );
            assert_eq!(o.len(), if p < MAX_GAME_SESSIONS_PER_IP { 2 } else { 1 });
        }
        assert_eq!(
            lines(&s.handle(S, a("2.2.2.2:2000"), &join_req(&code, "10.0.0.1:1", 300)))[0],
            "CCO3 full"
        );
    }
    #[test]
    fn one_ip_cannot_hold_all_sessions() {
        let mut s = st();
        let codes: Vec<String> = (0..6).map(|i| game(&mut s, &ip(i))).collect();
        let mut made = 0;
        for (n, c) in codes.iter().enumerate() {
            for p in 0..2 {
                let from = format!("7.7.7.7:{}", 100 + 10 * n + p);
                made += s.handle(S, a(&from), &join_req(c, "10.0.0.1:1", 300)).len() / 2;
            }
        }
        assert_eq!(made, MAX_SESSIONS_PER_IP);
    }
    #[test]
    fn sessions_are_capped_and_never_evict() {
        let mut s = st();
        let codes: Vec<String> = (0..=MAX_SESSIONS / 3)
            .map(|i| game(&mut s, &ip(i)))
            .collect();
        let mut first = None;
        for i in 0..=MAX_SESSIONS {
            let from = a(&format!("30.{}.{}.1:1", i / 250, i % 250));
            let o = s.handle(
                Duration::ZERO,
                from,
                &join_req(&codes[i / 3], "10.0.0.3:1", 300),
            );
            if i == 0 {
                first = Some(intro_of(&o).token);
            }
            assert_eq!(o.len(), if i < MAX_SESSIONS { 2 } else { 0 });
        }
        assert!(s.sessions.contains_key(&first.unwrap()));
    }
    #[test]
    fn relay_needs_both_and_either_may_ask_first() {
        for host_first in [false, true] {
            let mut s = st();
            let (h, j) = ("1.1.1.1:1000", "2.2.2.2:2000");
            let i = intro(&mut s, Duration::ZERO, h, j);
            let (first, fk, second, sk) = if host_first {
                (h, &i.host_key, j, &i.joiner_key)
            } else {
                (j, &i.joiner_key, h, &i.host_key)
            };
            let o = s.handle(S, a(first), &relay_req(fk));
            let wait = format!("CCO3 relayasked\n{}", i.token).into_bytes();
            assert_eq!(o, vec![(a(second), wait)]);
            assert!(s.handle(S, a(j), &i.guest_data(b"L join\n...")).is_empty());
            let o = s.handle(S, a(second), &relay_req(sk));
            let ok = format!("CCO3 relayed\n{}", i.token).into_bytes();
            assert_eq!(o, vec![(a(j), ok.clone()), (a(h), ok)]);
            assert_eq!(
                s.handle(S, a(j), &i.guest_data(b"12 a\n")),
                vec![(a(h), i.host_data(b"12 a\n"))]
            );
            assert_eq!(
                s.handle(S, a(h), &i.host_data(b"12 a\n")),
                vec![(a(j), i.guest_data(b"12 a\n"))]
            );
            assert!(s
                .handle(S, a("9.9.9.9:9"), &i.guest_data(b"12 a\n"))
                .is_empty());
        }
    }
    #[test]
    fn relay_with_the_wrong_key_or_address_changes_nothing() {
        let mut s = st();
        let (h, j) = ("1.1.1.1:1000", "2.2.2.2:2000");
        let i = intro(&mut s, Duration::ZERO, h, j);
        let asked = |s: &State| (s.links[&i.token].asked_joiner, s.links[&i.token].asked_host);
        assert!(s
            .handle(S, a("9.9.9.9:9"), &relay_req(&i.joiner_key))
            .is_empty());
        assert!(s.handle(S, a(h), &relay_req(&i.joiner_key)).is_empty()); // the other side's key
        assert!(s.handle(S, a(j), &relay_req(&i.host_key)).is_empty());
        assert!(s.handle(S, a(j), &relay_req(&i.token)).is_empty()); // the token is no key
        assert!(s.handle(S, a(j), &relay_req("0000000000000000")).is_empty());
        assert_eq!(asked(&s), (false, false));
    }
    #[test]
    fn relay_repeat_answers_relayed_again() {
        let mut s = st();
        let (h, j) = ("1.1.1.1:1000", "2.2.2.2:2000");
        let i = relayed_pair(&mut s, Duration::ZERO, h, j);
        let o = s.handle(S, a(j), &relay_req(&i.joiner_key));
        assert_eq!(
            o,
            vec![(a(j), format!("CCO3 relayed\n{}", i.token).into_bytes())]
        );
        assert_eq!(s.relays.len(), 1);
    }
    #[test]
    fn relay_asked_goes_out_once_a_second() {
        let mut s = st();
        let (h, j) = ("1.1.1.1:1000", "2.2.2.2:2000");
        let i = intro(&mut s, Duration::ZERO, h, j);
        let req = relay_req(&i.joiner_key);
        assert_eq!(s.handle(S, a(j), &req).len(), 1);
        assert!(s.handle(S, a(j), &req).is_empty());
        assert!(s
            .handle(S + Duration::from_millis(999), a(j), &req)
            .is_empty());
        assert_eq!(s.handle(2 * S, a(j), &req).len(), 1);
    }
    #[test]
    fn relayed_pair_must_fit_the_request_together() {
        let mut s = st();
        let (h, j) = ("1.1.1.1:1000", "2.2.2.2:2000");
        let i = intro(&mut s, Duration::ZERO, h, j);
        s.handle(S, a(j), &relay_req(&i.joiner_key));
        let both = 2 * format!("CCO3 relayed\n{}", i.token).len();
        let tight = pad(format!("CCO3 relay\n{}", i.host_key), both - 1);
        assert!(s.handle(S, a(h), &tight).is_empty());
        assert!(s.relays.is_empty());
        let fits = pad(format!("CCO3 relay\n{}", i.host_key), both);
        assert_eq!(total_len(&s.handle(S, a(h), &fits)), both);
    }
    #[test]
    fn relayed_address_can_still_ask() {
        let mut s = st();
        let j = "2.2.2.2:2000";
        relayed_pair(&mut s, Duration::ZERO, "1.1.1.1:1000", j);
        let o = s.handle(S, a(j), &pad("CCO3 whoami".into(), 64));
        assert_eq!(o, vec![(a(j), format!("CCO3 youare\n{j}").into_bytes())]);
    }
    #[test]
    fn relayed_cco3_request_is_handled_not_forwarded() {
        let mut s = st();
        let j = "2.2.2.2:2000";
        relayed_pair(&mut s, Duration::ZERO, "1.1.1.1:1000", j);
        let o = s.handle(S, a(j), &pad("CCO3 list\n12\n0".into(), 100));
        assert_eq!(o.len(), 1);
        assert_eq!(o[0].0, a(j));
    }
    #[test]
    fn relay_drops_over_the_byte_rate() {
        let mut s = st();
        let j = "2.2.2.2:2000";
        let i = relayed_pair(&mut s, Duration::ZERO, "1.1.1.1:1000", j);
        let d = i.guest_data(RATE_PAYLOAD);
        let per = (RELAY_BYTES_PER_SEC / 1000) as usize;
        let sent = |s: &mut State, now| {
            (0..3000)
                .filter(|_| !s.handle(now, a(j), &d).is_empty())
                .count()
        };
        assert_eq!(sent(&mut s, Duration::ZERO), per);
        assert_eq!(sent(&mut s, S), per);
        assert_eq!(
            s.handle(S, a("1.1.1.1:1000"), &i.host_data(RATE_PAYLOAD))
                .len(),
            1
        ); // its own bucket
    }
    #[test]
    fn byte_rate_keeps_the_fraction_of_a_refill() {
        let mut s = st();
        let j = "2.2.2.2:2000";
        let i = relayed_pair(&mut s, Duration::ZERO, "1.1.1.1:1000", j);
        let d = i.guest_data(RATE_PAYLOAD);
        for _ in 0..1000 {
            s.handle(Duration::ZERO, a(j), &d);
        }
        // 1 byte per microsecond: 600 us then 400 us more buy one datagram together
        assert!(s.handle(Duration::from_micros(600), a(j), &d).is_empty());
        assert_eq!(s.handle(Duration::from_micros(1000), a(j), &d).len(), 1);
    }
    fn whoami() -> Vec<u8> {
        pad("CCO3 whoami".into(), 64)
    }
    #[test]
    fn send_budget_stops_relay_at_the_reserve_but_not_replies() {
        let mut s = st();
        let j = "2.2.2.2:2000";
        let i = relayed_pair(&mut s, Duration::ZERO, "1.1.1.1:1000", j);
        s.budget.0 = SEND_BUDGET_RELAY_RESERVE + 1500;
        let d = i.guest_data(RATE_PAYLOAD);
        assert_eq!(s.handle(Duration::ZERO, a(j), &d).len(), 1);
        assert!(s.handle(Duration::ZERO, a(j), &d).is_empty());
        assert_eq!(
            s.handle(Duration::ZERO, a("3.3.3.3:3000"), &whoami()).len(),
            1
        );
        assert!(s.take_log().iter().any(|l| l.contains("limits relaying")));
    }
    #[test]
    fn send_budget_empty_sends_nothing_then_refills() {
        let mut s = st();
        let j = "2.2.2.2:2000";
        relayed_pair(&mut s, Duration::ZERO, "1.1.1.1:1000", j);
        s.budget.0 = 0;
        let w = a("3.3.3.3:3000");
        assert!(s.handle(Duration::ZERO, w, &whoami()).is_empty());
        assert!(s
            .take_log()
            .iter()
            .any(|l| l.contains("limits all sending")));
        // an hour earns about 347 MB: whoami works, relay (reserve 1 GB) does not
        let hour = Duration::from_secs(3600);
        let i = relayed_pair(&mut s, hour, "4.4.4.4:1000", "5.5.5.5:2000"); // the first relay ended in the silence
        let j = "5.5.5.5:2000";
        s.take_log();
        assert_eq!(s.handle(hour, w, &whoami()).len(), 1);
        assert!(s.handle(hour, a(j), &i.guest_data(b"x")).is_empty());
        assert!(s.take_log().iter().any(|l| l.contains("limits relaying")));
        assert!(s.handle(hour, a(j), &i.guest_data(b"x")).is_empty());
        assert!(s.take_log().is_empty()); // logged once per hour
        let day = Duration::from_secs(86_400);
        let i = relayed_pair(&mut s, day, "6.6.6.6:1000", "7.7.7.7:2000");
        assert_eq!(
            s.handle(day, a("7.7.7.7:2000"), &i.guest_data(b"x")).len(),
            1
        );
    }
    #[test]
    fn send_budget_charges_the_header_overhead() {
        let mut s = st();
        s.budget.0 = 1000;
        let w = a("3.3.3.3:3000");
        let out = s.handle(Duration::ZERO, w, &whoami());
        assert_eq!(
            s.budget.0,
            1000 - out[0].1.len() as u64 - SEND_OVERHEAD_BYTES
        );
        s.budget.0 = SEND_OVERHEAD_BYTES + 1;
        assert!(s.handle(Duration::ZERO, w, &whoami()).is_empty()); // the reply is longer than 1 byte
    }
    #[test]
    fn send_budget_refill_keeps_the_fraction() {
        let mut s = st();
        s.budget.0 = 0;
        let mut t = Duration::ZERO;
        while t < Duration::from_secs(3600) {
            t += Duration::from_nanos(100_003); // ~100 us steps: truncating each one would lose a lot
            s.spend(t, Vec::new(), false);
        }
        assert_eq!(u128::from(s.budget.0), t.as_nanos() / NS_PER_BUDGET_BYTE);
    }
    #[test]
    fn relay_ends_after_silence() {
        let mut s = st();
        let (h, j) = ("1.1.1.1:1000", "2.2.2.2:2000");
        let i = relayed_pair(&mut s, Duration::ZERO, h, j);
        s.expire(151 * S);
        assert!(s.handle(151 * S, a(j), &i.guest_data(b"12 a\n")).is_empty());
        assert!(s.relays.is_empty());
        assert!(s.sessions.contains_key(&i.token));
        assert_eq!(
            s.handle(151 * S, a(j), &relay_req(&i.joiner_key))[0].0,
            a(h)
        );
        assert!(s.relays.is_empty());
        assert_eq!(s.handle(151 * S, a(h), &relay_req(&i.host_key)).len(), 2);

        let mut s = st();
        let i = relayed_pair(&mut s, Duration::ZERO, h, j);
        assert_eq!(s.handle(100 * S, a(h), &i.host_data(b"12 a\n")).len(), 1);
        assert_eq!(s.handle(100 * S, a(j), &i.guest_data(b"12 a\n")).len(), 1);
        assert_eq!(s.handle(200 * S, a(j), &i.guest_data(b"12 a\n")).len(), 1);
        assert!(s.take_log().iter().all(|l| !l.contains("ended")));
    }
    #[test]
    fn one_silent_side_ends_the_relay() {
        let mut s = st();
        let (h, j) = ("1.1.1.1:1000", "2.2.2.2:2000");
        let i = relayed_pair(&mut s, Duration::ZERO, h, j);
        let mut to_silent_after = 0;
        for k in 1..=300u64 {
            let o = s.handle(Duration::from_secs(k), a(h), &i.host_data(b"12 a\n"));
            if k > 150 {
                to_silent_after += o.len();
            }
        }
        assert_eq!(to_silent_after, 0);
        assert!(s.relays.is_empty());
        assert!(s.sessions.contains_key(&i.token));
    }
    #[test]
    fn ended_relay_is_logged_with_bytes() {
        let mut s = st();
        let i = relayed_pair(&mut s, Duration::ZERO, "1.1.1.1:1000", "2.2.2.2:2000");
        s.handle(S, a("2.2.2.2:2000"), &i.guest_data(b"12 a\n"));
        s.expire(500 * S);
        let log = s.take_log().join("\n");
        let host = s.source_id("log1", Ipv4Addr::new(1, 1, 1, 1));
        let guest = s.source_id("log1", Ipv4Addr::new(2, 2, 2, 2));
        assert!(log.contains(&format!("joined {guest} -> {host}")));
        assert!(log.contains("relayed"));
        assert!(
            log.contains(&format!("relay ended {host} <-> {guest}, 0 / 49 bytes"))
                || log.contains(&format!("relay ended {guest} <-> {host}, 49 / 0 bytes"))
        );
    }
    #[test]
    fn session_expires_unrelayed() {
        let mut s = st();
        let (h, j) = ("1.1.1.1:1000", "2.2.2.2:2000");
        let i = intro(&mut s, Duration::ZERO, h, j);
        assert!(s.handle(31 * S, a(j), &relay_req(&i.joiner_key)).is_empty());
        assert!(s.sessions.is_empty());
        assert!(s
            .take_log()
            .iter()
            .any(|l| l.contains("expired unconfirmed")));
    }
    #[test]
    fn oversized_is_dropped() {
        let mut s = st();
        let j = "2.2.2.2:2000";
        let i = relayed_pair(&mut s, Duration::ZERO, "1.1.1.1:1000", j);
        assert!(s.handle(S, a(j), &i.guest_data(&[b'x'; 1157])).is_empty());
        assert_eq!(s.handle(S, a(j), &i.guest_data(&[b'x'; 1156])).len(), 1);
    }
    #[test]
    fn forged_host_is_not_a_reflector() {
        let mut s = st();
        let (v, j) = ("6.6.6.6:6", "2.2.2.2:2000");
        let code = game(&mut s, v); // hosted "from" V, who never sends again
        let first = s.handle(S, a(j), &join_req(&code, "10.0.0.3:1", 300));
        let i = intro_of(&first);
        let mut sent = vec![(300, first)];
        for k in 0..100u64 {
            let now = S + Duration::from_millis(100 * k);
            for req in [
                relay_req(&i.joiner_key),
                relay_req(&i.token),
                relay_req(&i.host_key), // J does not have V's key, but even a guess fails
                b"12 a\n".to_vec(),
            ] {
                sent.push((req.len(), s.handle(now, a(j), &req)));
            }
        }
        let mut asked = 0;
        for (len, out) in &sent {
            assert!(total_len(out) <= *len);
            for (to, b) in out.iter().filter(|(to, _)| *to == a(v)) {
                let text = String::from_utf8_lossy(b);
                assert!(text.starts_with("CCO3 peer") || text.starts_with("CCO3 relayasked"));
                asked += usize::from(text.starts_with("CCO3 relayasked"));
                assert_eq!(*to, a(v));
            }
        }
        assert!(asked <= 10); // once a second, ten seconds' worth of attempts
        assert!(s.relays.is_empty());
    }
    #[test]
    fn a_spoofed_relay_cannot_put_a_third_party_in_a_pair() {
        let mut s = st();
        let (v, att) = ("8.8.8.8:53", "6.6.6.6:6000");
        let code = game(&mut s, att);
        let i = intro_of(&s.handle(S, a(v), &join_req(&code, "10.0.0.1:1", 300))); // spoofed join
        assert!(!s.handle(S, a(att), &relay_req(&i.host_key)).is_empty());
        // the attacker only has the host-side key; a relay "from V" with it, or with any
        // other value the attacker knows, is ignored
        assert!(s.handle(S, a(v), &relay_req(&i.host_key)).is_empty());
        assert!(s.handle(S, a(v), &relay_req(&i.token)).is_empty());
        assert!(s.relays.is_empty());
        assert!(s.handle(2 * S, a(att), &vec![b'x'; 1000]).is_empty());
    }
    #[test]
    fn a_spoofed_relay_cannot_take_over_a_live_pair() {
        let mut s = st();
        let (h, b, att) = ("1.1.1.1:1000", "2.2.2.2:2000", "6.6.6.6:6000");
        let live = relayed_pair(&mut s, Duration::ZERO, h, b);
        let y = game(&mut s, att);
        let i = intro_of(&s.handle(2 * S, a(h), &join_req(&y, "10.0.0.1:1", 300))); // spoofed
        s.handle(2 * S, a(att), &relay_req(&i.host_key));
        assert!(s.handle(2 * S, a(h), &relay_req(&i.host_key)).is_empty());
        assert_eq!(
            s.handle(3 * S, a(b), &live.guest_data(b"12 a\n")),
            vec![(a(h), live.host_data(b"12 a\n"))]
        );
        assert_eq!(
            s.handle(3 * S, a(h), &live.host_data(b"12 a\n")),
            vec![(a(b), live.guest_data(b"12 a\n"))]
        );
    }
    #[test]
    fn two_behind_one_router() {
        let mut s = st();
        let (h, j) = ("5.5.5.5:1000", "5.5.5.5:2000");
        let i = relayed_pair(&mut s, Duration::ZERO, h, j);
        assert_eq!(
            s.handle(S, a(j), &i.guest_data(b"12 a\n")),
            vec![(a(h), i.host_data(b"12 a\n"))]
        );
        assert!(s
            .handle(S, a("5.5.5.5:3000"), &i.guest_data(b"12 a\n"))
            .is_empty());
        assert_eq!(s.relays_by_ip[&Ipv4Addr::new(5, 5, 5, 5)], 1); // counts once
    }
    #[test]
    fn one_ip_cannot_hold_all_relays() {
        let mut s = st();
        let mut now = Duration::ZERO;
        for i in 0..MAX_RELAYS {
            if i % 10 == 0 {
                now += S;
            }
            let hp = format!("7.7.7.7:{}", 1000 + i);
            let jp = format!("7.7.7.7:{}", 20000 + i);
            let (code, secret) = host(&mut s, now, &hp, "-").unwrap();
            let o = s.handle(now, a(&jp), &join_req(&code, "10.0.0.1:1", 300));
            if !o.is_empty() {
                let i = intro_of(&o);
                s.handle(now, a(&jp), &relay_req(&i.joiner_key));
                s.handle(now, a(&hp), &relay_req(&i.host_key));
            }
            s.handle(now, a(&hp), format!("CCO3 unhost\n{secret}\n2").as_bytes());
        }
        assert_eq!(s.relays.len(), MAX_RELAYS_PER_IP);
        // honest pairs elsewhere still work
        relayed_pair(&mut s, now + S, "1.1.1.1:1000", "2.2.2.2:2000");
    }
    #[test]
    fn v2_pending_relay_refusal_keeps_direct_guest_and_releases_budget() {
        let mut s = st();
        let host = a(HOST_V2);
        let hosted = host_v2(&mut s, S, "-", 1, 4, "-", "-");
        let (code, secret) = (&hosted[1], &hosted[2]);
        let direct = a("2.2.2.2:1");
        let guest = a("2.2.2.2:2");
        let notice = join_v2(&mut s, S, direct, code);
        let first = intro_of(&notice);
        assert_eq!(host_v2(&mut s, S, secret, 2, 4, &first.token, "-"), hosted);
        let second = intro_of(&join_v2(&mut s, S, guest, code));
        s.handle(S, guest, &relay_req(&second.joiner_key));
        assert_eq!(s.handle(S, host, &relay_req(&second.host_key)).len(), 2);
        assert!(s.handle(S, direct, &first.guest_data(b"x")).is_empty());
        assert_eq!(
            host_v2(&mut s, S, secret, 3, 4, &first.token, &second.token),
            hosted
        );
        assert!(s.handle(S, guest, &second.guest_data(b"x")).is_empty());
        assert!(s.relays.is_empty() && s.relays_by_ip.is_empty() && s.relay_expiry.is_empty());
        assert_eq!(join_v2(&mut s, 2 * S, direct, code), notice);
        assert_eq!(s.occupied(code), 2);
    }
    #[test]
    fn v2_data_and_control_have_independent_limits() {
        let mut s = st();
        let guest = "2.2.2.2:2";
        let i = relayed_pair(&mut s, S, HOST_V2, guest);
        let d = i.guest_data(b"x");
        for _ in 0..REQUESTS_PER_SEC_PER_IP {
            assert_eq!(s.handle(2 * S, a(guest), &d).len(), 1);
            assert_eq!(s.handle(2 * S, a(guest), &whoami()).len(), 1);
        }
        assert!(s.handle(2 * S, a(guest), &whoami()).is_empty());
        assert_eq!(s.handle(2 * S, a(guest), &d).len(), 1);
    }
    #[test]
    fn relays_are_capped_and_never_evict() {
        let mut s = st();
        let mut first = Vec::new();
        for i in 0..=MAX_RELAYS {
            let h = ip(i);
            let j = format!("40.{}.{}.1:1", i / 250, i % 250);
            let n = intro(&mut s, Duration::ZERO, &h, &j);
            if i == 0 {
                first = n.host_data(b"x");
            }
            s.handle(Duration::ZERO, a(&j), &relay_req(&n.joiner_key));
            let o = s.handle(Duration::ZERO, a(&h), &relay_req(&n.host_key));
            assert_eq!(o.len(), if i < MAX_RELAYS { 2 } else { 0 });
        }
        assert_eq!(s.relays.len(), MAX_RELAYS);
        assert_eq!(s.handle(S, a(&ip(0)), &first).len(), 1);
    }
    #[test]
    fn refresh_of_an_unlisted_game_respects_the_total_limit() {
        let mut s = st();
        let (_, secret) = host(&mut s, Duration::ZERO, "1.1.1.1:1", "-").unwrap();
        s.handle(
            S,
            a("1.1.1.1:1"),
            format!("CCO3 unhost\n{secret}\n2").as_bytes(),
        );
        for i in 0..MAX_GAMES {
            assert!(host(&mut s, S, &ip(i), "-").is_some());
        }
        assert!(host(&mut s, 2 * S, "9.9.9.9:1", &secret).is_none());
        assert!(!s.games[&secret].listed);
        s.check();
    }

    fn stats_dgram() -> Vec<u8> {
        let mut d = String::from("CCO3 stats");
        for k in [
            "v=1",
            "match=0123456789abcdef",
            "seq=1",
            "final=0",
            "ver=12",
            "os=mac",
            "player=1",
            "link=relay",
            "activity=Duel",
            "scene=Hills",
            "played_s=60",
            "updates=1",
            "ping_typ=1",
            "ping_worst=1",
            "delay_now=1",
            "delay_max=1",
            "waits=1",
            "wait_ms=1",
            "frame_typ_ms=1",
            "frame_worst_ms=1",
            "desyncs=0",
            "repairs=0",
            "repair_bytes=0",
            "lost=0",
            "sent=1",
            "end=running",
        ] {
            d += &format!("\n{k}");
        }
        d.into_bytes()
    }
    #[test]
    fn stats_are_taken_without_reply() {
        let mut s = st();
        assert!(s.handle(S, a("1.2.3.4:5"), &stats_dgram()).is_empty());
        let got = s.take_stats();
        assert_eq!(got.len(), 1);
        assert_eq!(got[0].0, s.source_id("src1", *a("1.2.3.4:5").ip()));
        assert!(got[0].1.starts_with("v=1\tmatch=0123456789abcdef\tseq=1\t"));
        assert!(s.take_stats().is_empty());
        assert!(s.handle(S, a("1.2.3.4:5"), b"CCO3 stats\nv=1").is_empty());
        assert!(s.take_stats().is_empty());
    }
    #[test]
    fn telemetry_ids_are_scoped_to_the_server_run() {
        let mut s = st();
        let ip = *a("1.2.3.4:5").ip();
        s.handle(S, a("1.2.3.4:5"), &stats_dgram());
        s.handle(S, a("1.2.3.4:77"), &desync_dgram());
        s.handle(S, a("1.2.3.5:5"), &stats_dgram());
        let rows = s.take_stats();
        let id = &rows[0].0;
        assert_eq!(id, &rows[1].0);
        assert_ne!(id, &rows[2].0);
        assert_ne!(id, &s.source_id("log1", ip));
        let restarted = State::new(Box::new(|| 123));
        assert_ne!(id, &restarted.source_id("src1", ip));
        assert_eq!(
            restarted.source_id("src1", ip),
            "src1_16ffdec1b2854349e9a2560d22a4a9e0"
        );
    }
    #[test]
    fn stats_are_limited_per_ip_per_minute() {
        let mut s = st();
        for port in 1..=12 {
            let from = format!("1.2.3.4:{port}");
            s.handle(S, a(&from), &stats_dgram());
        }
        s.handle(S * 30, a("1.2.3.4:99"), &stats_dgram());
        assert_eq!(s.take_stats().len(), 12);
        s.handle(S * 30, a("5.6.7.8:1"), &stats_dgram());
        assert_eq!(s.take_stats().len(), 1);
        s.handle(S * 61, a("1.2.3.4:99"), &stats_dgram());
        assert_eq!(s.take_stats().len(), 1);
    }
    #[test]
    fn stats_are_limited_per_day() {
        let mut s = st();
        let len = String::from_utf8(stats_dgram()).unwrap().len() - "CCO3 stats\n".len();
        let n = STATS_BYTES_PER_DAY / len;
        for i in 0..=n {
            // a new IP each time so only the daily cap can refuse
            let from = format!(
                "{}.{}.{}.1:5",
                1 + i / 65000,
                (i / 250) % 250 + 1,
                i % 250 + 1
            );
            s.handle(S, a(&from), &stats_dgram());
        }
        assert_eq!(s.take_stats().len(), n);
        s.handle(S * 3600, a("9.9.9.9:5"), &stats_dgram());
        assert!(s.take_stats().is_empty());
        s.handle(S * (24 * 3600 + 2), a("9.9.9.9:5"), &stats_dgram());
        assert_eq!(s.take_stats().len(), 1);
    }
    /// Player 2's report 27 of match e4afc3… on 8 Dec, the first that arrived, with the counters of reports 1 to 26.
    #[test]
    fn stats_like_the_missing_8_dec_reports_are_stored() {
        let mut s = st();
        for seq in 1..=26u64 {
            let now = S * (60 * seq as u32);
            for (player, from) in [("2", "203.0.113.2:50001"), ("1", "198.51.100.1:50002")] {
                let line = format!("v=1\tmatch=e4afc3bfcc444d33\tseq={seq}\tfinal=0\tver=16\tos=win\tplayer={player}\tlink=direct\tactivity=Bunker Breach\tscene=Dvorak Caves fortress\tplayed_s={}\tupdates=88377\tping_typ=38\tping_worst=555\tdelay_now=3\tdelay_max=20\twaits=125\twait_ms=15011\tframe_typ_ms=17\tframe_worst_ms=135\tdesyncs=0\trepairs=0\trepair_bytes=0\tlost=0\tsent=97848\tend=running", 60 * seq);
                let datagram = format!("CCO3 stats\n{}", line.replace('\t', "\n"));
                assert!(
                    matches!(parse(datagram.as_bytes()), Some(Request::Stats { line: l }) if l == line)
                );
                assert!(s.handle(now, a(from), datagram.as_bytes()).is_empty());
                assert_eq!(
                    s.take_stats(),
                    vec![(s.source_id("src1", *a(from).ip()), line)],
                    "report {seq} of player {player}"
                );
            }
        }
    }
    #[test]
    fn stats_leave_the_budget_and_forget_old_ips() {
        let mut s = st();
        let before = s.budget.0;
        s.handle(S, a("1.2.3.4:5"), &stats_dgram());
        assert_eq!(s.budget.0, before);
        s.expire(S * 120);
        assert!(s.stats_quota.ips.is_empty());
    }

    fn desync_dgram() -> Vec<u8> {
        let data = "A".repeat(DESYNC_DATA_MAX);
        format!(
            "CCO3 desync\nv=1\nmatch=0123456789abcdef\nplayer=1\nn=1\npart=1\nparts=1\ndata={data}"
        )
        .into_bytes()
    }
    /// The `i`th piece from `ip`, 20 a second so only the desync limits can refuse.
    fn piece(s: &mut State, t0: Duration, ip: &str, i: usize) {
        let t = t0 + Duration::from_millis(50 * i as u64);
        s.handle(t, a(&format!("{ip}:{}", i + 1)), &desync_dgram());
    }
    fn stats_taken(s: &mut State) -> usize {
        s.take_stats()
            .iter()
            .filter(|(_, l)| !l.starts_with("desync\t"))
            .count()
    }
    #[test]
    fn stores_each_seat_behind_one_router_under_the_same_match() {
        let mut s = st();
        for player in 1..=4 {
            let from = a(&format!("1.2.3.4:{player}"));
            for packet in [stats_dgram(), desync_dgram()] {
                let text = String::from_utf8(packet)
                    .unwrap()
                    .replace("player=1", &format!("player={player}"));
                assert!(s.handle(S, from, text.as_bytes()).is_empty());
            }
        }
        let lines = s.take_stats();
        assert_eq!(lines.len(), 8);
        for (i, (source, line)) in lines.iter().enumerate() {
            assert_eq!(source, &lines[0].0);
            assert!(line.contains("match=0123456789abcdef\t"));
            assert!(line.contains(&format!("player={}\t", i / 2 + 1)));
            assert_eq!(line.starts_with("desync\t"), i % 2 == 1);
        }
    }
    #[test]
    fn desync_pieces_are_taken_without_reply() {
        let mut s = st();
        let before = s.budget.0;
        assert!(s.handle(S, a("1.2.3.4:5"), &desync_dgram()).is_empty());
        assert_eq!(s.budget.0, before);
        let got = s.take_stats();
        assert_eq!(got.len(), 1);
        assert_eq!(got[0].0, s.source_id("src1", *a("1.2.3.4:5").ip()));
        assert!(got[0]
            .1
            .starts_with("desync\tv=1\tmatch=0123456789abcdef\t"));
        assert!(s.handle(S, a("1.2.3.4:5"), b"CCO3 desync\nv=1").is_empty());
        assert!(s.take_stats().is_empty());
        s.expire(S * 120);
        assert!(s.desync_quota.ips.is_empty());
    }
    #[test]
    fn desync_pieces_are_limited_per_ip_per_minute() {
        let mut s = st();
        for i in 0..DESYNC_PER_IP_PER_MIN {
            piece(&mut s, S, "1.2.3.4", i);
        }
        s.handle(S * 35, a("1.2.3.4:9999"), &desync_dgram());
        assert_eq!(s.take_stats().len(), DESYNC_PER_IP_PER_MIN);
        s.handle(S * 62, a("1.2.3.4:9999"), &desync_dgram());
        assert_eq!(s.take_stats().len(), 1);
    }
    #[test]
    fn desync_pieces_are_limited_per_day() {
        let mut s = st();
        let len = String::from_utf8(desync_dgram()).unwrap().len() - "CCO3 ".len();
        let n = DESYNC_BYTES_PER_DAY / len;
        for i in 0..=n {
            // 500 pieces per IP, so only the daily cap can refuse
            let ip = format!(
                "{}.{}.{}.1",
                1 + i / 500 / 62500,
                (i / 500 / 250) % 250 + 1,
                (i / 500) % 250 + 1
            );
            piece(&mut s, S, &ip, i % 500);
        }
        assert_eq!(s.take_stats().len(), n);
        s.handle(S * 3600, a("9.9.9.9:5"), &desync_dgram());
        assert!(s.take_stats().is_empty());
        s.handle(S * (24 * 3600 + 2), a("9.9.9.9:5"), &desync_dgram());
        assert_eq!(s.take_stats().len(), 1);
    }
    #[test]
    fn reports_and_pieces_do_not_share_limits() {
        let mut s = st();
        for i in 0..DESYNC_PER_IP_PER_MIN {
            piece(&mut s, S, "1.2.3.4", i);
        }
        s.take_stats();
        for i in 0..STATS_PER_IP_PER_MIN {
            s.handle(S * 40, a(&format!("1.2.3.4:{}", i + 1)), &stats_dgram());
        }
        assert_eq!(stats_taken(&mut s), STATS_PER_IP_PER_MIN);
        for i in 0..STATS_PER_IP_PER_MIN {
            s.handle(S * 40, a(&format!("5.6.7.8:{}", i + 1)), &stats_dgram());
        }
        s.take_stats();
        for i in 0..DESYNC_PER_IP_PER_MIN {
            piece(&mut s, S * 41, "5.6.7.8", i);
        }
        assert_eq!(s.take_stats().len(), DESYNC_PER_IP_PER_MIN);
    }
}
