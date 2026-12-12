//! A gesture offers specific open file handles. The peer can redeem the ticket
//! once, after resolving a destination locally. Paths never cross the wire.
use crate::{
    link::{self, Link, Result},
    random, report, status, CLIENT,
};
use std::{
    ffi::{c_char, CStr, CString},
    path::PathBuf,
    sync::{Mutex, Once},
    thread,
    time::{Duration, Instant},
};
pub type Ticket = [u8; 16];
const ICON_BYTES: usize = 32 * 32 * 4;
type Icon = [u8; ICON_BYTES];
static ICON: Mutex<(u64, Option<Icon>)> = Mutex::new((1, None));

static PREVIEW_SIZE: std::sync::atomic::AtomicU8 = std::sync::atomic::AtomicU8::new(32);

#[no_mangle]
pub extern "C" fn seamless_preview_size() -> u8 {
    PREVIEW_SIZE.load(std::sync::atomic::Ordering::Relaxed)
}

fn set_icon(image: Option<Icon>) {
    let mut slot = ICON.lock().unwrap();
    slot.0 += 1;
    slot.1 = image;
}

#[no_mangle]
pub unsafe extern "C" fn seamless_set_icon(pixels: *const Icon) {
    set_icon(pixels.as_ref().copied());
}

// Return the generation, copying pixels only when the renderer cache is stale.
#[no_mangle]
pub unsafe extern "C" fn seamless_read_icon(generation: u64, out: *mut Icon) -> u64 {
    let slot = ICON.lock().unwrap();
    if slot.0 != generation {
        *out = slot.1.unwrap_or([0; ICON_BYTES]);
    }
    slot.0
}
struct Offer {
    size: u8,
    icon: Option<Icon>,
    tint: u32,
    id: Ticket,
    key: [u8; 32],
    files: Vec<link::Item>,
    at: Instant,
}
static OFFERS: Mutex<Vec<Offer>> = Mutex::new(Vec::new());
static REAPER: Once = Once::new();
const LIFETIME: Duration = Duration::from_secs(300);
static LANDING: Mutex<Option<(Ticket, Instant)>> = Mutex::new(None);
extern "C" {
    fn drop_directory(x: i32, y: i32, out: *mut c_char, capacity: usize) -> i32;
}
extern "C" {
    fn ui_gesture(phase: i32, name: *const c_char, source_mac: i32);
    fn drag_set_tint(tint: u32);
    fn drag_badge_name(name: *const c_char);
    fn drag_badge(x: i32, y: i32, visible: i32);
}
pub const EDGE: i32 = 2;
pub const PULL: i32 = 3;
pub const WAIT: i32 = 5;
pub const DONE: i32 = 6;
pub const CANCEL: i32 = 7;
const NAME: i32 = 8;
pub fn visual(p: i32, name: &str, local: bool) {
    if let Ok(s) = CString::new(name) {
        unsafe { ui_gesture(p, s.as_ptr(), (cfg!(target_os = "macos") == local) as i32) }
    }
}
static PREVIEW: Mutex<Option<Ticket>> = Mutex::new(None);
pub fn preview(id: Ticket) {
    let Some(c) = CLIENT.get() else { return };
    let key = *c.key.read().unwrap();
    {
        let mut slot = PREVIEW.lock().unwrap();
        *slot = Some(id);
        PREVIEW_SIZE.store(32, std::sync::atomic::Ordering::Relaxed);
        set_icon(None);
    }
    let generic = CString::new("Файл").unwrap();
    unsafe {
        drag_set_tint(0x4681e4);
        drag_badge_name(generic.as_ptr())
    };
    visual(PULL, "Файл", false);
    thread::spawn(move || {
        let _ = (|| -> Result<()> {
            let mut buf = [0; ICON_BYTES + 260];
            let mut metadata = None;
            for version in [3, 2, 1, 0] {
                let mut conn = c.connect_peer(&key)?;
                let mut req = vec![b'V'];
                req.extend(id);
                if version != 0 {
                    req.push(version);
                }
                conn.write(&req)?;
                let n = conn.read(&mut buf)?;
                let (rgb, icon, start) = match version {
                    3 if n > 5 + ICON_BYTES && buf[0] == 3 => (
                        u32::from_be_bytes([0, buf[1], buf[2], buf[3]]),
                        Some(buf[4..4 + ICON_BYTES].try_into()?),
                        5 + ICON_BYTES,
                    ),
                    2 if n > 4 + ICON_BYTES && buf[0] == 2 => (
                        u32::from_be_bytes([0, buf[1], buf[2], buf[3]]),
                        Some(buf[4..4 + ICON_BYTES].try_into()?),
                        4 + ICON_BYTES,
                    ),
                    1 if n > 4 && buf[0] == 0 => (
                        u32::from_be_bytes([0, buf[1], buf[2], buf[3]]), None, 4,
                    ),
                    0 => (0x4681e4, None, 0),
                    _ => continue,
                };
                let size = if version == 3 { buf[4 + ICON_BYTES].clamp(8, 96) } else { 32 };
                metadata = Some((rgb, icon, size, link::filename(std::str::from_utf8(&buf[start..n])?)?.to_owned()));
                break;
            }
            let Some((rgb, icon, size, name)) = metadata else { return Ok(()) };
            let slot = PREVIEW.lock().unwrap();
            if *slot == Some(id) {
                PREVIEW_SIZE.store(size, std::sync::atomic::Ordering::Relaxed);
                set_icon(icon);
                let s = CString::new(name.as_str())?;
                unsafe {
                    drag_set_tint(rgb);
                    drag_badge_name(s.as_ptr())
                };
                visual(NAME, &name, false);
            }
            Ok(())
        })();
    });
}
fn dismiss_remote(id: Ticket) {
    let Some(c) = CLIENT.get() else { return };
    let key = *c.key.read().unwrap();
    thread::spawn(move || {
        if let Ok(mut conn) = c.connect_peer(&key) {
            let mut req = vec![b'X'];
            req.extend(id);
            let _ = conn.write(&req);
        }
    });
}
pub fn cancel_preview() {
    let id = PREVIEW.lock().unwrap().take();
    if let Some(id) = id {
        visual(CANCEL, "", false);
        dismiss_remote(id);
    }
}
const MAX_FILES: usize = 64;

#[no_mangle]
pub unsafe extern "C" fn seamless_drag_offer(
    paths: *const *const c_char,
    count: usize,
    along: i32,
    tint: u32,
    size: i32,
) -> i32 {
    let Some(c) = CLIENT.get() else { return 0 };
    if paths.is_null() || !(1..=MAX_FILES).contains(&count) {
        return 0;
    }
    let result = (|| -> Result<bool> {
        let mut files = Vec::with_capacity(count);
        for &raw in std::slice::from_raw_parts(paths, count) {
            if raw.is_null() {
                return Ok(false);
            }
            let path = PathBuf::from(CStr::from_ptr(raw).to_str()?);
            if !path.is_absolute() {
                return Err("Недопустимый путь".into());
            }
            files.push(link::Item::open(&path)?);
        }
        let title = files[0].name().to_owned();
        let id = random()?;
        let mut offers = OFFERS.lock().unwrap();
        offers.push(Offer {
            size: size.clamp(8, 96) as u8,
            icon: ICON.lock().unwrap().1,
            tint,
            id,
            key: *c.key.read().unwrap(),
            files,
            at: Instant::now(),
        });
        if crate::mouse::offer(id, along) {
            visual(EDGE, &title, true);
            // Abandoned drops can leave an unredeemed offer. Keep the latest gestures.
            if offers.len() > 8 {
                offers.remove(0);
            }
            REAPER.call_once(|| {
                thread::spawn(|| loop {
                    thread::sleep(Duration::from_secs(30));
                    OFFERS.lock().unwrap().retain(|o| o.at.elapsed() < LIFETIME);
                });
            });
            Ok(true)
        } else {
            offers.pop();
            Ok(false)
        }
    })();
    match result {
        Ok(ok) => ok as i32,
        Err(e) => {
            status(format!("Перетаскивание · {e}"));
            0
        }
    }
}

pub fn land(id: Ticket) {
    preview(id);
    *LANDING.lock().unwrap() = Some((id, Instant::now()));
    status("Отпустите файл в открытой папке или на рабочем столе");
}
pub fn cancel_landing() {
    if LANDING.lock().unwrap().take().is_some() {
        cancel_preview();
    }
}
#[no_mangle]
pub extern "C" fn seamless_landing() -> i32 {
    let mut slot = LANDING.lock().unwrap();
    if slot.is_some_and(|(_, at)| at.elapsed() >= LIFETIME) {
        slot.take();
    }
    slot.is_some() as i32
}
#[no_mangle]
pub extern "C" fn seamless_local_drop(x: i32, y: i32) {
    let id = LANDING.lock().unwrap().take();
    if let Some((id, at)) = id {
        if at.elapsed() < LIFETIME {
            finish(id, x, y)
        }
    }
}
pub fn finish(id: Ticket, x: i32, y: i32) {
    *PREVIEW.lock().unwrap() = None;
    visual(WAIT, "", false);
    let Some(c) = CLIENT.get() else { return };
    let key = *c.key.read().unwrap();
    thread::spawn(move || {
        let result = (|| {
            let mut path = vec![0i8; 131072];
            if unsafe { drop_directory(x, y, path.as_mut_ptr(), path.len()) } == 0 {
                return Err(
                    "Отпустите файл в области файлов открытой папки или на рабочем столе".into(),
                );
            }
            let folder = PathBuf::from(unsafe { CStr::from_ptr(path.as_ptr()) }.to_str()?);
            if !folder.is_absolute() || !folder.is_dir() {
                return Err("Папка назначения недоступна".into());
            }
            let mut conn = c.connect_peer(&key)?;
            let mut request = vec![b'D'];
            request.extend(id);
            conn.write(&request)?;
            let mut count = [0];
            if conn.read(&mut count)? != 1 || !(1..=MAX_FILES as u8).contains(&count[0]) {
                return Err("Файлы уже недоступны".into());
            }
            for _ in 0..count[0] {
                let mut header = [0; 512];
                let n = conn.read(&mut header)?;
                let path = link::receive_file(&mut conn, &header[..n], &folder)?;
                status(format!("Сохранён · {}", path.display()));
            }
            Ok(())
        })();
        visual(if result.is_ok() { DONE } else { CANCEL }, "", false);
        if result.is_ok() && PREVIEW.lock().unwrap().is_none() {
            unsafe { drag_badge(x, y, 2) }
        }
        if result.is_err() {
            dismiss_remote(id);
        }
        report(result)
    });
}
pub fn serve(mut link: Link, request: &[u8], key: &[u8; 32]) -> Result<()> {
    let offer = {
        let mut offers = OFFERS.lock().unwrap();
        let index = offers.iter().position(|o| {
            (request.len() == 17
                || (request.first() == Some(&b'V') && matches!(request.get(17..), Some([1] | [2] | [3]))))
                && request.get(1..17) == Some(&o.id[..])
                && o.key == *key
                && o.at.elapsed() < LIFETIME
        });
        if request.first() == Some(&b'V') {
            let mut metadata = Vec::new();
            if let Some(i) = index {
                let o = &offers[i];
                if request.len() == 18 {
                    metadata.extend((o.tint & 0xffffff).to_be_bytes());
                    if request[17] >= 2 {
                        metadata[0] = request[17];
                        metadata.extend_from_slice(o.icon.as_ref().unwrap_or(&[0; ICON_BYTES]));
                        if request[17] == 3 { metadata.push(o.size); }
                    }
                }
                metadata.extend(o.files[0].name().as_bytes());
            }
            drop(offers);
            return link.write(&metadata);
        }
        index.map(|i| offers.remove(i))
    };
    let Some(offer) = offer else {
        link.write(&[0])?;
        return Ok(());
    };
    if request.first() == Some(&b'X') {
        visual(CANCEL, "", true);
        return Ok(());
    }
    link.write(&[offer.files.len() as u8])?;
    for item in offer.files {
        item.send(&mut link)?;
    }
    visual(DONE, "", true);
    status("Перетаскивание завершено");
    Ok(())
}
