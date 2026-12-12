#![cfg_attr(target_os = "windows", windows_subsystem = "windows")]
mod discovery;
mod drag;
mod link;
mod progress;
mod mouse;
mod window_stream;
mod pairing;
use link::{Link, Result};
use std::{
    ffi::{c_char, CStr, CString},
    fs,
    io::{Read, Write},
    net::{Ipv4Addr, TcpListener},
    path::{Path, PathBuf},
    sync::{
        atomic::{AtomicUsize, Ordering},
        mpsc, Arc, OnceLock, RwLock,
    },
    thread,
};

extern "C" {
    fn ui_run();
    fn ui_status(text: *const c_char);
    fn ui_open_directory(path: *const c_char);
}
struct Client {
    id: [u8; 16],
    key: RwLock<[u8; 32]>,
    pair: pairing::Pairing,
    last_peer: RwLock<Option<Ipv4Addr>>,
    storage: PathBuf,
    inbox: PathBuf,
    outgoing: mpsc::SyncSender<PathBuf>,
}
impl Client {
    fn connect_peer(&self, key: &[u8; 32]) -> Result<Link> {
        let cached = std::env::var("SEAMLESS_PEER")
            .ok()
            .and_then(|v| v.parse().ok())
            .or(*self.last_peer.read().unwrap());
        let (addr, conn) = if let Some((addr, conn)) = cached.and_then(|ip| {
            let addr = (ip, discovery::PORT).into();
            link::connect(addr, key).ok().map(|conn| (addr, conn))
        }) {
            (addr, conn)
        } else {
            let addr = discovery::peer(&self.id, key)?;
            (addr, link::connect(addr, key)?)
        };
        self.remember(addr.ip());
        Ok(conn)
    }
    fn remember(&self, ip: std::net::IpAddr) {
        if let std::net::IpAddr::V4(ip) = ip {
            let mut stored = self.last_peer.write().unwrap();
            if *stored != Some(ip) {
                *stored = Some(ip);
                let _ = fs::write(self.storage.join("peer.ip"), ip.to_string());
            }
        }
    }
}
static CLIENT: OnceLock<Client> = OnceLock::new();
fn status(message: impl AsRef<str>) {
    if let Ok(s) = CString::new(message.as_ref()) {
        unsafe { ui_status(s.as_ptr()) }
    }
}
fn report(r: Result<()>) {
    if let Err(e) = r {
        status(format!("Ошибка · {e}"))
    }
}
fn random<const N: usize>() -> Result<[u8; N]> {
    let mut data = [0; N];
    getrandom::fill(&mut data).map_err(|e| e.to_string())?;
    Ok(data)
}
fn read_key(path: &Path) -> Result<[u8; 32]> {
    let mut key = [0; 32];
    let mut file = fs::File::open(path)?;
    if file.metadata()?.len() != 32 {
        return Err("ожидается файл ключа Seamless".into());
    }
    file.read_exact(&mut key)?;
    Ok(key)
}
fn save_key(path: &Path, key: &[u8; 32], replace: bool) -> Result<()> {
    let mut tmp = tempfile::NamedTempFile::new_in(path.parent().ok_or("invalid path")?)?;
    tmp.write_all(key)?;
    tmp.as_file().sync_all()?;
    if replace {
        tmp.persist(path)?;
    } else {
        tmp.persist_noclobber(path)?;
    }
    Ok(())
}
fn start() -> Result<()> {
    let home = PathBuf::from(
        std::env::var_os(if cfg!(windows) { "USERPROFILE" } else { "HOME" })
            .ok_or("home unavailable")?,
    );
    #[cfg(windows)]
    let storage =
        PathBuf::from(std::env::var_os("LOCALAPPDATA").ok_or("LOCALAPPDATA unavailable")?)
            .join("Seamless");
    #[cfg(not(windows))]
    let storage = home.join("Library/Application Support/Seamless");
    fs::create_dir_all(&storage)?;
    let path = storage.join("device.pair");
    if !path.try_exists()? {
        save_key(&path, &random()?, false)?;
    }
    let inbox = home.join("Downloads").join("Seamless");
    fs::create_dir_all(&inbox)?;
    let (outgoing, queue) = mpsc::sync_channel(64);
    let listener = TcpListener::bind((Ipv4Addr::UNSPECIFIED, discovery::PORT))?;
    let id = random()?;
    let (pair, key) = pairing::Pairing::load(&storage, read_key(&path)?)?;
    CLIENT
        .set(Client {
            id,
            key: RwLock::new(key),
            pair,
            last_peer: RwLock::new(
                fs::read_to_string(storage.join("peer.ip"))
                    .ok()
                    .and_then(|v| v.parse().ok()),
            ),
            storage,
            inbox,
            outgoing,
        })
        .map_err(|_| "already started")?;
    let client = CLIENT.get().unwrap();
    thread::spawn(move || client.pair.monitor(client));
    thread::spawn(move || report(discovery::listen(id, &client.key, &client.pair)));
    thread::spawn(move || {
        let active = Arc::new(AtomicUsize::new(0));
        for stream in listener.incoming() {
            let Ok(stream) = stream else { break };
            if active.load(Ordering::Relaxed) >= 4 {
                continue;
            }
            let active = active.clone();
            active.fetch_add(1, Ordering::Relaxed);
            thread::spawn(move || {
                let _ = stream.set_read_timeout(Some(std::time::Duration::from_secs(3)));
                let key = *client.key.read().unwrap();
                // Only authenticated peers can change the UI or create files.
                if let Ok(mut link) = Link::open(stream, &key, false) {
                    report((|| {
                        let mut header = [0; 512];
                        let n = link.read(&mut header)?;
                        if &header[..n] == b"W\x01" { return window_stream::receive(link); }
                        if header.first() == Some(&b'M') {
                            return mouse::receive(client, &key, link, &header[..n]);
                        }
                        if matches!(header.first(), Some(b'D' | b'V' | b'X')) {
                            return drag::serve(link, &header[..n], &key);
                        }
                        let path = link::receive_file(&mut link, &header[..n], &client.inbox)?;
                        drag::visual(
                            drag::DONE,
                            path.file_name().unwrap().to_string_lossy().as_ref(),
                            false,
                        );
                        status(format!(
                            "Получен · {}",
                            path.file_name().unwrap().to_string_lossy()
                        ));
                        Ok(())
                    })());
                }
                active.fetch_sub(1, Ordering::Relaxed);
            });
        }
    });
    thread::spawn(move || {
        for path in queue {
            let result = (|| {
                let name = path.file_name().unwrap_or_default().to_string_lossy();
                status(format!("Отправка · {name}"));
                let key = client.pair.transfer_key(client)?;
                let conn = client.connect_peer(&key)?;
                link::send(conn, &path)?;
                drag::visual(drag::DONE, &name, true);
                status(format!("Доставлен · {name}"));
                Ok(())
            })();
            if result.is_err() {
                drag::visual(drag::CANCEL, "", true)
            }
            report(result)
        }
    });
    status("Файлы появятся во «Входящих» соседнего компьютера");
    Ok(())
}
#[no_mangle]
extern "C" fn seamless_start() {
    report(start())
}
#[no_mangle]
unsafe extern "C" fn seamless_action(action: i32, path: *const c_char) {
    report((|| {
        let Some(c) = CLIENT.get() else {
            return Err(
                "Клиент не запущен. Закройте другие копии Seamless и откройте приложение снова"
                    .into(),
            );
        };
        if action == 3 {
            let p = CString::new(c.inbox.to_str().ok_or("invalid directory")?)?;
            ui_open_directory(p.as_ptr());
            return Ok(());
        }
        if action == 2 {
            return c.pair.forget(c);
        }
        if path.is_null() {
            return Err("missing path".into());
        }
        let p = Path::new(CStr::from_ptr(path).to_str()?);
        match action {
            0 => c
                .outgoing
                .try_send(p.to_owned())
                .map_err(|_| "очередь передачи заполнена")?,
            _ => return Err("unknown action".into()),
        }
        Ok(())
    })())
}
fn main() {
    unsafe { ui_run() }
}

#[no_mangle]
extern "C" fn seamless_addresses() {
    let ips: Vec<_> = if_addrs::get_if_addrs()
        .unwrap_or_default()
        .into_iter()
        .filter_map(|i| match i.addr {
            if_addrs::IfAddr::V4(a) if !a.ip.is_loopback() => Some(a.ip.to_string()),
            _ => None,
        })
        .collect();
    if !ips.is_empty() {
        status(format!("IP этого компьютера · {}", ips.join(", ")))
    }
}
