// Streams only a locally selected window. Source handles and PIDs never cross the link.
use crate::{
    link::{Link, Result},
    report, status, CLIENT,
};
use std::{
    ffi::c_void,
    sync::atomic::{AtomicBool, Ordering},
    thread,
    time::{Duration, Instant},
};
const FRAME_LIMIT: usize = 2 * 1024 * 1024;
const AUDIO_LIMIT: usize = 96 * 1024;
const CHUNK: usize = 32768;
static SENDING: AtomicBool = AtomicBool::new(false);
static STOP: AtomicBool = AtomicBool::new(false);
#[no_mangle]
pub extern "C" fn seamless_stop_stream() -> i32 {
    if !SENDING.load(Ordering::Acquire) {
        return 0;
    }
    STOP.store(true, Ordering::Release);
    1
}
static VIEWING: AtomicBool = AtomicBool::new(false);
#[repr(C)]
#[derive(Default, Copy, Clone)]
struct Input {
    kind: u16,
    x: u16,
    y: u16,
    value: u16,
}
extern "C" {
    fn stream_source(window: u64, pid: u32) -> *mut c_void;
    fn stream_frame(s: *mut c_void, jpeg: *mut u8, cap: i32) -> i32;
    fn stream_control(s: *mut c_void, e: *const Input);
    fn stream_source_close(s: *mut c_void);
    fn stream_view() -> *mut c_void;
    fn stream_present(v: *mut c_void, jpeg: *const u8, n: i32, events: *mut Input, cap: i32)
        -> i32;
    fn stream_view_close(v: *mut c_void);
    #[cfg(target_os = "macos")]
    fn stream_audio_available(pid: u32) -> i32;
    fn stream_audio_open(pid: u32) -> *mut c_void;
    fn stream_audio_read(r: *mut c_void, pcm: *mut u8, cap: i32, rate: *mut i32) -> i32;
    fn stream_audio_close(r: *mut c_void);
    fn stream_speaker() -> *mut c_void;
    fn stream_play(v: *mut c_void, pcm: *const u8, n: i32, rate: i32);
    fn stream_speaker_close(v: *mut c_void);
}
struct Handle(*mut c_void, unsafe extern "C" fn(*mut c_void));
impl Drop for Handle {
    fn drop(&mut self) {
        if !self.0.is_null() {
            unsafe { (self.1)(self.0) }
        }
    }
}
// Balance every forwarded down even if the viewer loses focus or the link drops.
struct Controls<'a> {
    source: &'a Handle,
    keys: [bool; 256],
    buttons: [bool; 3],
    point: (u16, u16),
}
impl Controls<'_> {
    fn apply(&mut self, e: Input) {
        match e.kind {
            1..=4 => {
                self.point = (e.x, e.y);
                if e.kind == 2 || e.kind == 3 {
                    let Some(b) = self.buttons.get_mut(e.value as usize) else {
                        return;
                    };
                    *b = e.kind == 2;
                }
            }
            5 | 6 => {
                let Some(k) = self.keys.get_mut(e.value as usize) else {
                    return;
                };
                *k = e.kind == 5;
            }
            7 => {
                self.release();
                return;
            }
            _ => return,
        }
        unsafe { stream_control(self.source.0, &e) }
    }
    fn release(&mut self) {
        for (vk, held) in self.keys.iter_mut().enumerate() {
            if std::mem::take(held) {
                unsafe {
                    stream_control(
                        self.source.0,
                        &Input {
                            kind: 6,
                            value: vk as u16,
                            ..Input::default()
                        },
                    )
                }
            }
        }
        for (b, held) in self.buttons.iter_mut().enumerate() {
            if std::mem::take(held) {
                unsafe {
                    stream_control(
                        self.source.0,
                        &Input {
                            kind: 3,
                            x: self.point.0,
                            y: self.point.1,
                            value: b as u16,
                        },
                    )
                }
            }
        }
    }
}
impl Drop for Controls<'_> {
    fn drop(&mut self) {
        self.release()
    }
}
// Audio devices (and permission dialogs) may start slowly. Their owning thread
// keeps reading during video encoding. Only recent samples are worth playing.
struct AudioFeed {
    data: std::sync::Arc<std::sync::Mutex<(Vec<u8>, i32)>>,
    stopped: std::sync::Arc<AtomicBool>,
    worker: Option<thread::JoinHandle<()>>,
}
impl AudioFeed {
    fn start(pid: u32, enabled: bool) -> Self {
        let data = std::sync::Arc::new(std::sync::Mutex::new((
            Vec::with_capacity(AUDIO_LIMIT),
            48000,
        )));
        let stopped = std::sync::Arc::new(AtomicBool::new(false));
        let worker = enabled.then(|| {
            let data = data.clone();
            let stopped = stopped.clone();
            thread::spawn(move || {
                #[cfg(target_os = "macos")]
                while unsafe { stream_audio_available(pid) } == 0 {
                    if stopped.load(Ordering::Acquire) {
                        return;
                    }
                    thread::park_timeout(Duration::from_millis(750));
                }
                if stopped.load(Ordering::Acquire) {
                    return;
                }
                let route = Handle(unsafe { stream_audio_open(pid) }, stream_audio_close);
                if stopped.load(Ordering::Acquire) {
                    return;
                }
                if route.0.is_null() {
                    status("Трансляция окна · звук приложения недоступен");
                    return;
                }
                status("Трансляция окна со звуком");
                let mut pcm = vec![0; AUDIO_LIMIT];
                while !stopped.load(Ordering::Acquire) {
                    let mut rate = 48000;
                    let count = unsafe {
                        stream_audio_read(route.0, pcm.as_mut_ptr(), AUDIO_LIMIT as i32, &mut rate)
                    };
                    if count > 0 && count as usize <= AUDIO_LIMIT {
                        let mut lock = data.lock().unwrap();
                        if lock.0.len() + count as usize > AUDIO_LIMIT || lock.1 != rate {
                            lock.0.clear();
                        }
                        lock.1 = rate;
                        lock.0.extend_from_slice(&pcm[..count as usize]);
                    }
                    thread::park_timeout(Duration::from_millis(12));
                }
            })
        });
        Self {
            data,
            stopped,
            worker,
        }
    }
    fn take(&self, pcm: &mut Vec<u8>) -> i32 {
        pcm.clear();
        let mut lock = self.data.lock().unwrap();
        std::mem::swap(pcm, &mut lock.0);
        lock.1
    }
}
impl Drop for AudioFeed {
    fn drop(&mut self) {
        self.stopped.store(true, Ordering::Release);
        if let Some(worker) = self.worker.take() {
            worker.thread().unpark();
            let _ = worker.join();
        }
    }
}
struct Busy(&'static AtomicBool);
impl Drop for Busy {
    fn drop(&mut self) {
        self.0.store(false, Ordering::Release)
    }
}

#[no_mangle]
pub extern "C" fn seamless_share_window(window: u64, pid: u32) {
    let Some(c) = CLIENT.get() else { return };
    if SENDING.swap(true, Ordering::AcqRel) {
        return;
    }
    STOP.store(false, Ordering::Release);
    thread::spawn(move || {
        let _busy = Busy(&SENDING);
        report((|| -> Result<()> {
            let key = c.pair.transfer_key(c)?;
            let source = Handle(unsafe { stream_source(window, pid) }, stream_source_close);
            if source.0.is_null() {
                return Err(
                    "Окно недоступно для захвата. На Mac проверьте разрешение на запись экрана."
                        .into(),
                );
            }
            let mut link = c.connect_peer(&key)?;
            let mut jpeg = vec![0; FRAME_LIMIT];
            let mut pcm = Vec::with_capacity(AUDIO_LIMIT);
            link.write(b"W\x01")?;
            let mut ack = [0; 512];
            if link.read(&mut ack)? != 2 || ack[0] != b'Y' {
                return Err(
                    "Обновите клиент на втором устройстве или закройте текущую трансляцию".into(),
                );
            }
            let mut controls = Controls {
                source: &source,
                keys: [false; 256],
                buttons: [false; 3],
                point: (0, 0),
            };
            status("Трансляция окна");
            let audio = AudioFeed::start(pid, ack[1] == 1);
            loop {
                if STOP.load(Ordering::Acquire) || *c.key.read().unwrap() != key {
                    link.write(b"X")?;
                    break;
                }
                let start = Instant::now();
                let n = unsafe { stream_frame(source.0, jpeg.as_mut_ptr(), jpeg.len() as i32) };
                if n < 0 {
                    link.write(b"X")?;
                    break;
                }
                let rate = audio.take(&mut pcm);
                let a = pcm.len() as i32;
                let mut h = vec![b'F'];
                for value in [n, a, rate] {
                    h.extend(value.to_be_bytes())
                }
                link.write(&h)?;
                for buf in [&jpeg[..n as usize], &pcm[..a as usize]] {
                    for chunk in buf.chunks(CHUNK) {
                        link.write(chunk)?
                    }
                }
                let len = link.read(&mut ack)?;
                if len == 1 && ack[0] == b'X' {
                    break;
                }
                if len % 8 != 0 {
                    return Err("Некорректные события окна".into());
                }
                for entry in ack[..len].chunks_exact(8) {
                    let word = |i: usize| u16::from_be_bytes([entry[i], entry[i + 1]]);
                    let e = Input {
                        kind: word(0),
                        x: word(2),
                        y: word(4),
                        value: word(6),
                    };
                    if (1..=7).contains(&e.kind) {
                        controls.apply(e)
                    }
                }
                thread::sleep(Duration::from_millis(40).saturating_sub(start.elapsed()));
            }
            status("Трансляция окна завершена");
            Ok(())
        })())
    });
}
fn read_body(link: &mut Link, buf: &mut Vec<u8>, n: usize) -> Result<()> {
    buf.resize(n, 0);
    for chunk in buf.chunks_mut(CHUNK) {
        if link.read(chunk)? != chunk.len() {
            return Err("Неполный кадр окна".into());
        }
    }
    Ok(())
}
pub fn receive(mut link: Link) -> Result<()> {
    if VIEWING.swap(true, Ordering::AcqRel) {
        return link.write(b"N");
    }
    let _busy = Busy(&VIEWING);
    let view = Handle(unsafe { stream_view() }, stream_view_close);
    if view.0.is_null() {
        return link.write(b"N");
    }
    let (mut side, mut along) = (0, 0);
    if unsafe { crate::mouse::seamless_mouse_state(&mut side, &mut along) } == 2 {
        crate::mouse::seamless_mouse_cancel();
    }
    let speaker = Handle(unsafe { stream_speaker() }, stream_speaker_close);
    link.write(&[b'Y', (!speaker.0.is_null()) as u8])?;
    let (mut jpg, mut pcm) = (Vec::new(), Vec::new());
    let mut events = [Input::default(); 64];
    loop {
        let mut h = [0; 13];
        let n = link.read(&mut h)?;
        if n == 1 && h[0] == b'X' {
            break;
        }
        if n != 13 || h[0] != b'F' {
            return Err("Неизвестный кадр окна".into());
        }
        let field = |i: usize| u32::from_be_bytes(h[i..i + 4].try_into().unwrap()) as usize;
        let (j, a, rate) = (field(1), field(5), field(9));
        if j > FRAME_LIMIT || a > AUDIO_LIMIT || a % 4 != 0 || !(8000..=192000).contains(&rate) {
            return Err("Некорректный формат кадра".into());
        }
        read_body(&mut link, &mut jpg, j)?;
        read_body(&mut link, &mut pcm, a)?;
        let count =
            unsafe { stream_present(view.0, jpg.as_ptr(), j as i32, events.as_mut_ptr(), 64) };
        if count < 0 {
            link.write(b"X")?;
            break;
        }
        if a > 0 && !speaker.0.is_null() {
            unsafe { stream_play(speaker.0, pcm.as_ptr(), a as i32, rate as i32) }
        }
        let mut reply = Vec::with_capacity(count as usize * 8);
        for e in &events[..count as usize] {
            for w in [e.kind, e.x, e.y, e.value] {
                reply.extend(w.to_be_bytes())
            }
        }
        link.write(&reply)?;
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::net::{TcpListener, TcpStream};

    #[test]
    fn encrypted_frame_audio_and_input_round_trip() -> Result<()> {
        let listener = TcpListener::bind("127.0.0.1:0")?;
        let addr = listener.local_addr()?;
        let key = [42; 32];
        let frame = vec![0xa5; CHUNK * 3 + 13];
        let pcm = vec![0x4c; CHUNK + 4];
        let worker = thread::spawn(move || -> Result<()> {
            let mut link = Link::open(listener.accept()?.0, &key, false)?;
            let mut buf = Vec::new();
            read_body(&mut link, &mut buf, CHUNK * 3 + 13)?;
            assert!(buf.iter().all(|v| *v == 0xa5));
            read_body(&mut link, &mut buf, CHUNK + 4)?;
            assert!(buf.iter().all(|v| *v == 0x4c));
            link.write(&[0, 2, 0, 10, 0, 20, 0, 0])?;
            assert!(read_body(&mut link, &mut buf, 123).is_err());
            Ok(())
        });
        let mut link = Link::open(TcpStream::connect(addr)?, &key, true)?;
        for data in [&frame, &pcm] {
            for chunk in data.chunks(CHUNK) {
                link.write(chunk)?;
            }
        }
        let mut input = [0; 8];
        assert_eq!(link.read(&mut input)?, 8);
        assert_eq!(input, [0, 2, 0, 10, 0, 20, 0, 0]);
        link.write(b"short")?;
        worker.join().unwrap()
    }
}
