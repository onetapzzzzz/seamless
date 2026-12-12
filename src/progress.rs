// One monitor sleeps while no transfers are active. The I/O path only counts bytes.
use std::{
    ffi::{c_char, CString},
    sync::{
        atomic::{AtomicU64, Ordering},
        Arc, Condvar, Mutex, Once,
    },
    thread,
    time::{Duration, Instant},
};

const DELAY: Duration = Duration::from_secs(5);
struct Entry {
    start: Instant,
    name: String,
    sending: bool,
    total: Option<u64>,
    bytes: AtomicU64,
}
static ACTIVE: Mutex<Vec<Arc<Entry>>> = Mutex::new(Vec::new());
static WAKE: Condvar = Condvar::new();
static START: Once = Once::new();

pub struct Transfer(Arc<Entry>);

impl Transfer {
    pub fn new(name: &str, sending: bool, total: Option<u64>) -> Self {
        let entry = Arc::new(Entry {
            start: Instant::now(),
            name: name.into(),
            sending,
            total,
            bytes: AtomicU64::new(0),
        });
        ACTIVE.lock().unwrap().push(entry.clone());
        START.call_once(|| {
            thread::spawn(monitor);
        });
        WAKE.notify_one();
        Self(entry)
    }
    pub fn advance(&self, n: usize) {
        self.0.bytes.fetch_add(n as u64, Ordering::Relaxed);
    }
}
impl Drop for Transfer {
    fn drop(&mut self) {
        ACTIVE.lock().unwrap().retain(|e| !Arc::ptr_eq(e, &self.0));
        WAKE.notify_one();
    }
}

fn display(bytes: u64) -> String {
    if bytes >= 1_000_000_000 {
        format!("{:.1} ГБ", bytes as f64 / 1e9)
    } else {
        format!("{:.1} МБ", bytes as f64 / 1e6)
    }
}

extern "C" {
    fn ui_transfer(text: *const c_char, percent: i32);
}

fn monitor() {
    let mut visible = false;
    let mut active = ACTIVE.lock().unwrap();
    loop {
        if let Some(e) = active.iter().find(|e| e.start.elapsed() >= DELAY) {
            let bytes = e.bytes.load(Ordering::Relaxed);
            let verb = if e.sending {
                "Отправка"
            } else {
                "Приём"
            };
            let (detail, percent) = match e.total {
                Some(size) if size > 0 => (
                    format!("{} из {}", display(bytes), display(size)),
                    ((bytes as u128 * 100 / size as u128).min(100)) as i32,
                ),
                _ => (display(bytes), -1),
            };
            let extra = if active.len() > 1 {
                format!("  (+{})", active.len() - 1)
            } else {
                String::new()
            };
            let label = CString::new(format!("{verb} · {}{extra}\n{detail}", e.name)).unwrap();
            unsafe { ui_transfer(label.as_ptr(), percent) };
            visible = true;
        } else if visible {
            unsafe { ui_transfer(std::ptr::null(), 0) };
            visible = false;
        }
        active = match active.first() {
            None => WAKE.wait(active).unwrap(),
            Some(e) => {
                let wait = if visible {
                    Duration::from_millis(200)
                } else {
                    DELAY.saturating_sub(e.start.elapsed())
                };
                WAKE.wait_timeout(active, wait).unwrap().0
            }
        };
    }
}
