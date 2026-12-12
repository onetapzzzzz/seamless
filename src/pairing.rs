// Public discovery is separate from the pinned, authenticated file and input channels.
use crate::{discovery, link::Result, read_key, save_key, Client};
use curve25519_dalek::montgomery::MontgomeryPoint;
use hkdf::Hkdf;
use hmac::{Hmac, KeyInit, Mac};
use sha2::Sha256;
use std::{
    ffi::CString,
    fs,
    net::{Ipv4Addr, SocketAddr, UdpSocket},
    path::Path,
    sync::{Condvar, Mutex},
    time::{Duration, Instant},
};

type Key = [u8; 32];
const EMPTY: Key = [0; 32];
const FIND: &[u8; 8] = b"SEAM-6-Q";
const ANSWER: &[u8; 8] = b"SEAM-6-R";
const PLATFORM: u8 = if cfg!(windows) { 1 } else { 2 };
const QUERY: usize = 89;
#[derive(Clone)]
struct Peer {
    public: Key,
    ip: Ipv4Addr,
    name: String,
    wants: Key,
    ready: bool,
}
struct State {
    pinned: Option<Key>,
    legacy: bool,
    awaiting_peer: bool,
    chosen: Option<Key>,
    blocked: Option<Key>,
    proposed: Key,
    peers: Vec<Peer>,
    revision: u64,
}
pub struct Pairing {
    private: Key,
    public: Key,
    name: String,
    state: Mutex<State>,
    wake: Condvar,
}
extern "C" {
    fn ui_neighbor(text: *const std::ffi::c_char, online: i32);
}
fn local_name() -> String {
    #[cfg(windows)]
    let name = std::env::var("COMPUTERNAME").unwrap_or_default();
    #[cfg(not(windows))]
    let name = {
        extern "C" {
            fn gethostname(buf: *mut i8, len: usize) -> i32;
        }
        let mut buf = [0u8; 256];
        unsafe {
            gethostname(buf.as_mut_ptr().cast(), 255);
        }
        String::from_utf8_lossy(&buf[..buf.iter().position(|&b| b == 0).unwrap_or(255)])
            .trim_end_matches(".local")
            .to_string()
    };
    let name: String = name.chars().filter(|c| !c.is_control()).take(24).collect();
    if name.is_empty() {
        if PLATFORM == 1 {
            "Windows PC".into()
        } else {
            "Mac".into()
        }
    } else {
        name
    }
}
fn derive(private: Key, public: Key, peer: Key) -> Option<Key> {
    let dh = MontgomeryPoint(peer).mul_clamped(private).to_bytes();
    if dh == EMPTY || peer == public {
        return None;
    }
    let mut context = Vec::from(b"Seamless LAN pair v6".as_slice());
    context.extend(public.min(peer));
    context.extend(public.max(peer));
    let mut key = EMPTY;
    Hkdf::<Sha256>::new(None, &dh)
        .expand(&context, &mut key)
        .ok()?;
    Some(key)
}
fn allowed(ip: Ipv4Addr) -> bool {
    if std::env::var("SEAMLESS_PEER")
        .ok()
        .and_then(|v| v.parse().ok())
        == Some(ip)
    {
        return true;
    }
    if_addrs::get_if_addrs()
        .unwrap_or_default()
        .iter()
        .any(|i| match &i.addr {
            if_addrs::IfAddr::V4(a) if !a.ip.is_loopback() => {
                (u32::from(a.ip) & u32::from(a.netmask)) == (u32::from(ip) & u32::from(a.netmask))
            }
            _ => false,
        })
}
impl Pairing {
    pub fn load(storage: &Path, old: Key) -> Result<(Self, Key)> {
        let path = storage.join("identity");
        if !path.try_exists()? {
            save_key(&path, &crate::random()?, false)?;
        }
        let private = read_key(&path)?;
        let public = MontgomeryPoint::mul_base_clamped(private).to_bytes();
        let marker = storage.join("neighbor");
        let entry = if marker.try_exists()? {
            Some(fs::read(&marker)?)
        } else {
            None
        };
        let legacy = entry.is_none() && storage.join("peer.ip").try_exists()?;
        let blocked = match entry.as_deref() {
            Some([0, k @ ..]) if k.len() == 32 => Some(Key::try_from(k)?),
            _ => None,
        };
        let pinned = match entry.as_deref() {
            _ if blocked.is_some() => None,
            None | Some([]) => None,
            Some(b) => Some(Key::try_from(b)?),
        };
        let key = match pinned {
            Some(k) => derive(private, public, k).ok_or("Некорректный ключ соседа")?,
            None if legacy => old,
            None => crate::random()?,
        };
        Ok((
            Self {
                private,
                public,
                name: local_name(),
                state: Mutex::new(State {
                    pinned,
                    legacy,
                    awaiting_peer: false,
                    proposed: EMPTY,
                    chosen: None,
                    blocked,
                    peers: Vec::new(),
                    revision: 0,
                }),
                wake: Condvar::new(),
            },
            key,
        ))
    }
    pub fn reply(&self, query: &[u8], addr: SocketAddr) -> Option<Vec<u8>> {
        if query.len() != QUERY || &query[..8] != FIND || query[8] != 3 - PLATFORM {
            return None;
        }
        let std::net::IpAddr::V4(ip) = addr.ip() else {
            return None;
        };
        let other: Key = query[9..41].try_into().ok()?;
        let s = self.state.lock().unwrap();
        if s.legacy || s.pinned.is_some_and(|k| k != other) {
            return None;
        }
        let wants = s.pinned.unwrap_or(s.proposed);
        let ready = s.pinned.is_some();
        drop(s);
        if !allowed(ip) {
            return None;
        }
        let key = derive(self.private, self.public, other)?;
        let mut reply = Vec::from(ANSWER.as_slice());
        reply.push(PLATFORM);
        reply.extend(self.public);
        reply.extend(wants);
        reply.extend(&query[73..]);
        reply.push(ready as u8);
        reply.extend(self.name.as_bytes());
        let mut tag = Hmac::<Sha256>::new_from_slice(&key).ok()?;
        tag.update(query);
        tag.update(&reply);
        reply.extend(tag.finalize().into_bytes());
        Some(reply)
    }
    fn scan(&self, wants: Key) -> Result<Vec<Peer>> {
        let s = UdpSocket::bind((Ipv4Addr::UNSPECIFIED, 0))?;
        s.set_broadcast(true)?;
        let mut query = Vec::from(FIND.as_slice());
        query.push(PLATFORM);
        query.extend(self.public);
        query.extend(wants);
        query.extend(crate::random::<16>()?);
        let destinations = if let Ok(ip) = std::env::var("SEAMLESS_PEER") {
            vec![ip.parse()?]
        } else {
            discovery::broadcasts()
        };
        discovery::announce(&s, &destinations, &query)?;
        let until = Instant::now() + Duration::from_millis(550);
        let mut peers = Vec::<Peer>::new();
        while let Some(left) = until.checked_duration_since(Instant::now()) {
            s.set_read_timeout(Some(left.max(Duration::from_millis(1))))?;
            let mut buf = [0; 256];
            let (n, addr) = match s.recv_from(&mut buf) {
                Ok(a) => a,
                Err(e)
                    if matches!(
                        e.kind(),
                        std::io::ErrorKind::TimedOut | std::io::ErrorKind::WouldBlock
                    ) =>
                {
                    break
                }
                Err(_) => continue,
            };
            if !(123..=218).contains(&n)
                || addr.port() != discovery::PORT
                || &buf[..8] != ANSWER
                || buf[8] != 3 - PLATFORM
                || buf[73..89] != query[73..]
                || buf[89] > 1
            {
                continue;
            }
            let public: Key = buf[9..41].try_into()?;
            let remote: Key = buf[41..73].try_into()?;
            if remote != EMPTY && remote != self.public || peers.iter().any(|p| p.public == public)
            {
                continue;
            }
            let std::net::IpAddr::V4(ip) = addr.ip() else {
                continue;
            };
            if !allowed(ip) {
                continue;
            }
            let Some(key) = derive(self.private, self.public, public) else {
                continue;
            };
            let mut tag = Hmac::<Sha256>::new_from_slice(&key)?;
            tag.update(&query);
            tag.update(&buf[..n - 32]);
            if tag.verify_slice(&buf[n - 32..n]).is_err() {
                continue;
            }
            let Ok(name) = std::str::from_utf8(&buf[90..n - 32]) else {
                continue;
            };
            if name.chars().any(char::is_control) {
                continue;
            }
            peers.push(Peer {
                public,
                ip,
                name: name.to_owned(),
                wants: remote,
                ready: buf[89] == 1,
            });
            if peers.len() >= 16 {
                break;
            }
        }
        peers.sort_by_key(|p| p.public);
        Ok(peers)
    }
    pub fn monitor(&self, c: &Client) {
        let mut last = (String::new(), false);
        loop {
            let (legacy, want, rev) = {
                let s = self.state.lock().unwrap();
                (s.legacy, s.pinned.unwrap_or(s.proposed), s.revision)
            };
            let result = (|| -> Result<(String, bool)> {
                if legacy {
                    let key = *c.key.read().unwrap();
                    let peer = discovery::peer(&c.id, &key)?;
                    c.remember(peer.ip());
                    return Ok((format!("Связано · {}", peer.ip()), true));
                }
                let peers = self.scan(want)?;
                let mut s = self.state.lock().unwrap();
                if s.revision != rev {
                    return Ok(last.clone());
                }
                s.peers = peers;
                if s.peers.len() > 1 {
                    self.wake.notify_all();
                }
                let selected = s.pinned.or(s.chosen).or_else(|| {
                    (s.peers.len() == 1 && Some(s.peers[0].public) != s.blocked)
                        .then(|| s.peers[0].public)
                });
                s.proposed = selected.unwrap_or(EMPTY);
                let found = s.peers.iter().find(|p| Some(p.public) == selected).cloned();
                if let Some(p) = found {
                    if p.wants == self.public && want == p.public {
                        if s.pinned != Some(p.public) {
                            let key = derive(self.private, self.public, p.public)
                                .ok_or("Некорректный ключ")?;
                            save_key(&c.storage.join("neighbor"), &p.public, true)?;
                            *c.key.write().unwrap() = key;
                            s.pinned = Some(p.public);
                            s.awaiting_peer = true;
                        }
                        if !p.ready {
                            return Ok((format!("Подключение · {}", p.name), false));
                        }
                        s.awaiting_peer = false;
                        self.wake.notify_all();
                        c.remember(p.ip.into());
                        return Ok((format!("Подключено · {}", p.name), true));
                    }
                    return Ok((format!("Подключение · {}", p.name), false));
                }
                Ok((
                    if s.pinned.is_some() {
                        "Ожидаем знакомое устройство"
                    } else if !s.peers.is_empty() {
                        "Выберите устройство в настройках"
                    } else {
                        "Ищем устройство в локальной сети"
                    }
                    .into(),
                    false,
                ))
            })()
            .unwrap_or_else(|_| {
                (
                    if legacy {
                        "Ожидаем знакомое устройство"
                    } else {
                        "Поиск недоступен · проверьте локальную сеть"
                    }
                    .into(),
                    false,
                )
            });
            if result != last {
                if let Ok(v) = CString::new(result.0.as_str()) {
                    unsafe { ui_neighbor(v.as_ptr(), result.1 as i32) }
                }
                last = result;
            }
            let s = self.state.lock().unwrap();
            let delay = if last.1 { 5 } else { 2 };
            let _ = self
                .wake
                .wait_timeout_while(s, Duration::from_secs(delay), |s| s.revision == rev);
        }
    }
    pub fn transfer_key(&self, c: &Client) -> Result<Key> {
        let s = self.state.lock().unwrap();
        let (s, _) = self
            .wake
            .wait_timeout_while(s, Duration::from_secs(12), |s| {
                !s.legacy && (s.awaiting_peer || s.pinned.is_none()) && s.peers.len() <= 1
            })
            .unwrap();
        if !s.legacy && (s.pinned.is_none() || s.awaiting_peer) {
            return Err(if s.peers.len() > 1 {
                "Выберите устройство в настройках"
            } else {
                "Сосед не подключён · откройте Seamless на втором компьютере"
            }
            .into());
        }
        Ok(*c.key.read().unwrap())
    }
    pub fn forget(&self, c: &Client) -> Result<()> {
        let mut s = self.state.lock().unwrap();
        // Keep a forgotten device available for explicit selection only.
        let mut marker = tempfile::NamedTempFile::new_in(&c.storage)?;
        use std::io::Write;
        let blocked = s.pinned.or(s.blocked);
        if let Some(k) = blocked {
            marker.write_all(&[0])?;
            marker.write_all(&k)?;
        }
        marker.flush()?;
        marker.as_file().sync_all()?;
        marker.persist(c.storage.join("neighbor"))?;
        *c.key.write().unwrap() = crate::random()?;
        crate::mouse::seamless_mouse_cancel();
        *c.last_peer.write().unwrap() = None;
        s.blocked = blocked;
        s.legacy = false;
        s.awaiting_peer = false;
        s.pinned = None;
        s.chosen = None;
        s.proposed = EMPTY;
        s.revision += 1;
        self.wake.notify_all();
        Ok(())
    }
}
#[no_mangle]
pub unsafe extern "C" fn seamless_candidate(
    index: usize,
    out: *mut i8,
    capacity: usize,
    identity: *mut u8,
) -> i32 {
    let Some(c) = crate::CLIENT.get() else {
        return 0;
    };
    let s = c.pair.state.lock().unwrap();
    if s.pinned.is_some() || s.legacy {
        return 0;
    }
    let Some(p) = s.peers.get(index) else {
        return 0;
    };
    let name = CString::new(format!("{} · {}", p.name, p.ip)).unwrap();
    let bytes = name.as_bytes_with_nul();
    if bytes.len() > capacity {
        return 0;
    }
    std::ptr::copy_nonoverlapping(bytes.as_ptr().cast(), out, bytes.len());
    std::ptr::copy_nonoverlapping(p.public.as_ptr(), identity, 32);
    1
}
#[no_mangle]
pub unsafe extern "C" fn seamless_select(identity: *const u8) {
    if let Some(c) = crate::CLIENT.get() {
        let key = std::slice::from_raw_parts(identity, 32);
        let mut s = c.pair.state.lock().unwrap();
        if s.pinned.is_none() && s.peers.iter().any(|p| p.public == key) {
            s.chosen = Some(key.try_into().unwrap());
            s.revision += 1;
            c.pair.wake.notify_all();
        }
    }
}
