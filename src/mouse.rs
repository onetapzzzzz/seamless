//! An authenticated, short-lived lease on the peer's pointer. File traffic uses
//! a separate socket. Only the network worker waits for acknowledgements.
use crate::{
    drag::{self, Ticket},
    link::{Link, Result},
    status, Client, CLIENT,
};
use std::{
    sync::{
        mpsc::{self, Receiver, SyncSender, TryRecvError},
        Mutex,
    },
    thread,
    time::Duration,
};

extern "C" {
    fn mouse_changed();
    fn drag_badge(x: i32, y: i32, visible: i32);
    fn mouse_dimensions(width: *mut i32, height: *mut i32);
    fn mouse_inject(x: i32, y: i32, old: i32, new: i32, vertical: i32, horizontal: i32) -> i32;
}
#[derive(Clone, Copy, PartialEq)]
enum Mode {
    Idle,
    Connecting,
    Sending,
    Receiving,
    Stopping,
}
#[derive(Clone, Copy)]
struct Input {
    kind: i32,
    a: i32,
    b: i32,
}
struct State {
    mode: Mode,
    epoch: u64,
    side: i32,
    active_edge: i32,
    along: i32,
    socket: Option<std::net::TcpStream>,
    tx: Option<SyncSender<Input>>,
    ticket: Option<Ticket>,
    reverse: Option<Ticket>,
}
static STATE: Mutex<State> = Mutex::new(State {
    mode: Mode::Idle,
    epoch: 0,
    side: 0,
    active_edge: 0,
    along: 32768,
    socket: None,
    tx: None,
    ticket: None,
    reverse: None,
});
fn notify() {
    unsafe { mouse_changed() }
}
fn idle(s: &mut State) {
    s.mode = Mode::Idle;
    s.tx = None;
    s.ticket = None;
    s.reverse = None;
    s.socket = None;
    s.epoch = s.epoch.wrapping_add(1);
}
#[no_mangle]
pub extern "C" fn seamless_mouse_cancel() {
    drag::cancel_landing();
    let mut s = STATE.lock().unwrap();
    if let Some(socket) = &s.socket {
        let _ = socket.shutdown(std::net::Shutdown::Both);
    }
    let was_active = s.mode == Mode::Sending;
    match s.mode {
        Mode::Receiving => s.mode = Mode::Stopping,
        Mode::Connecting | Mode::Sending => idle(&mut s),
        _ => return,
    }
    drop(s);
    notify();
    if was_active {
        status("Мышь на этом компьютере")
    }
}
#[no_mangle]
pub extern "C" fn seamless_mouse_side(side: i32) {
    seamless_mouse_cancel();
    STATE.lock().unwrap().side = side.clamp(0, 4);
    if let Some(c) = CLIENT.get() {
        let _ = std::fs::write(c.storage.join("mouse.edge"), side.to_string());
    }
}
#[no_mangle]
pub extern "C" fn seamless_mouse_preference() -> i32 {
    CLIENT
        .get()
        .and_then(|c| std::fs::read_to_string(c.storage.join("mouse.edge")).ok())
        .and_then(|v| v.parse::<i32>().ok())
        .filter(|v| (1..=4).contains(v))
        .unwrap_or(0)
}
#[no_mangle]
pub unsafe extern "C" fn seamless_mouse_state(edge: *mut i32, along: *mut i32) -> i32 {
    let s = STATE.lock().unwrap();
    *edge = s.active_edge;
    *along = s.along;
    match s.mode {
        Mode::Idle => 0,
        Mode::Connecting => 1,
        Mode::Sending => 2,
        Mode::Receiving | Mode::Stopping => 3,
    }
}
#[no_mangle]
pub extern "C" fn seamless_mouse_enter(along: i32) {
    begin(along, None);
}
pub fn offer(ticket: Ticket, along: i32) -> bool {
    {
        let mut s = STATE.lock().unwrap();
        if s.mode == Mode::Receiving {
            if s.reverse.is_some() {
                return false;
            }
            s.reverse = Some(ticket);
            return true;
        }
    }
    begin(along, Some(ticket))
}
#[no_mangle]
pub extern "C" fn seamless_capture_drag() -> i32 {
    STATE.lock().unwrap().ticket.is_some() as i32
}
#[no_mangle]
pub extern "C" fn seamless_captured() {
    seamless_mouse_input(3, 0, 0);
}
#[no_mangle]
pub extern "C" fn seamless_drag_cancel() {
    drag::cancel_landing();
}
fn begin(along: i32, ticket: Option<Ticket>) -> bool {
    let Some(c) = CLIENT.get() else { return false };
    let (epoch, side) = {
        let mut s = STATE.lock().unwrap();
        if s.mode != Mode::Idle || s.side == 0 || drag::seamless_landing() != 0 {
            return false;
        }
        s.epoch += 1;
        s.mode = Mode::Connecting;
        s.ticket = ticket;
        s.active_edge = s.side;
        s.along = along.clamp(0, 65535);
        (s.epoch, s.side)
    };
    notify();
    thread::spawn(move || {
        let result = drive(c, epoch, side, along as u16, ticket);
        if ticket.is_some() && result.is_err() {
            drag::visual(drag::CANCEL, "", true);
        }
        let mut s = STATE.lock().unwrap();
        if s.epoch == epoch {
            idle(&mut s);
            drop(s);
            notify();
            match result {
                Ok(()) if drag::seamless_landing() != 0 => {}
                Ok(()) => status("Мышь на этом компьютере"),
                Err(e) => status(format!("Мышь · {e}")),
            }
        }
    });
    true
}
#[no_mangle]
pub extern "C" fn seamless_mouse_input(kind: i32, a: i32, b: i32) -> i32 {
    let mut s = STATE.lock().unwrap();
    if s.mode != Mode::Sending {
        return 0;
    }
    if s.tx
        .as_ref()
        .is_some_and(|tx| tx.try_send(Input { kind, a, b }).is_ok())
    {
        return 1;
    }
    // Losing an up event would leave a drag active. End the whole lease instead.
    idle(&mut s);
    drop(s);
    notify();
    0
}
fn boundary(side: i32, w: i32, h: i32, along: u16) -> (i32, i32) {
    let at = |length: i32| ((length - 1) as i64 * along as i64 / 65535) as i32;
    match side {
        1 => (w - 5, at(h)),
        2 => (4, at(h)),
        3 => (at(w), h - 5),
        _ => (at(w), 4),
    }
}
struct Pointer {
    x: i32,
    y: i32,
    w: i32,
    h: i32,
    buttons: u8,
}
impl Pointer {
    fn encode(&self, vertical: i32, horizontal: i32, out: &mut Vec<u8>) {
        out.extend((self.x as u16).to_be_bytes());
        out.extend((self.y as u16).to_be_bytes());
        out.push(self.buttons);
        out.extend((vertical.clamp(-32767, 32767) as i16).to_be_bytes());
        out.extend((horizontal.clamp(-32767, 32767) as i16).to_be_bytes());
    }
    fn move_by(&mut self, dx: i32, dy: i32, side: i32) -> Option<i32> {
        let x = self.x.saturating_add(dx);
        let y = self.y.saturating_add(dy);
        self.x = x.clamp(0, self.w - 1);
        self.y = y.clamp(0, self.h - 1);
        let crossed = match side {
            1 => x >= self.w,
            2 => x < 0,
            3 => y >= self.h,
            _ => y < 0,
        };
        (crossed && self.buttons == 0).then(|| {
            let (at, span) = if side <= 2 {
                (self.y, self.h)
            } else {
                (self.x, self.w)
            };
            (i64::from(at) * 65535 / i64::from(span - 1)) as i32
        })
    }
}
fn drive(c: &Client, epoch: u64, side: i32, along: u16, ticket: Option<Ticket>) -> Result<()> {
    let key = *c.key.read().unwrap();
    let mut link = c.connect_peer(&key)?;
    link.mouse_deadline()?;
    if STATE.lock().unwrap().epoch != epoch {
        return Ok(());
    }
    let [a, b] = along.to_be_bytes();
    let mut hello = vec![b'M', 2, side as u8, a, b];
    if let Some(id) = ticket {
        hello.extend(id)
    }
    link.write(&hello)?;
    let mut hello = [0; 5];
    let n = link.read(&mut hello)?;
    if n != 5 || hello[0] != b'Y' {
        return Err("включите мышь на втором компьютере и проверьте расположение экранов".into());
    }
    let w = u16::from_be_bytes([hello[1], hello[2]]) as i32;
    let h = u16::from_be_bytes([hello[3], hello[4]]) as i32;
    if w < 16 || h < 16 {
        return Err("неверный размер экрана".into());
    }
    if STATE.lock().unwrap().epoch != epoch {
        return Ok(());
    }
    let (x, y) = boundary(side, w, h, along);
    let mut p = Pointer {
        x,
        y,
        w,
        h,
        buttons: if ticket.is_some() { 1 } else { 0 },
    };
    let (tx, rx) = mpsc::sync_channel(1024);
    {
        let mut s = STATE.lock().unwrap();
        if s.epoch != epoch {
            return Ok(());
        }
        s.socket = Some(link.mouse_socket()?);
        s.tx = Some(tx);
        s.mode = Mode::Sending;
    }
    notify();
    // The local OS must own the physical pointer before the peer can move.
    let ready = rx
        .recv_timeout(Duration::from_millis(750))
        .map_err(|_| "не удалось захватить локальный указатель")?;
    if ready.kind != 3 || STATE.lock().unwrap().epoch != epoch {
        return Ok(());
    }
    if ticket.is_some() {
        drag::visual(drag::PULL, "", true);
    }
    link.write(b"G")?;
    let mut accepted = [0];
    if link.read(&mut accepted)? != 1 || accepted != *b"+" {
        return Err("второй компьютер отменил переход".into());
    }
    status("Мышь на соседнем экране · Esc для возврата");
    transmit(&mut link, epoch, side, &mut p, rx)
}
fn transmit(
    link: &mut Link,
    epoch: u64,
    side: i32,
    p: &mut Pointer,
    rx: Receiver<Input>,
) -> Result<()> {
    let mut frame = Vec::with_capacity(9 * 65);
    loop {
        if STATE.lock().unwrap().epoch != epoch {
            return Ok(());
        }
        frame.clear();
        let mut item = match rx.recv_timeout(Duration::from_millis(100)) {
            Ok(i) => Some(i),
            Err(mpsc::RecvTimeoutError::Disconnected) => return Ok(()),
            Err(_) => None,
        };
        let mut moved = false;
        for index in 0..64 {
            let Some(i) = item.take() else { break };
            match i.kind {
                0 => {
                    if let Some(along) = p.move_by(i.a, i.b, side) {
                        let mut s = STATE.lock().unwrap();
                        if s.epoch == epoch {
                            s.along = along
                        }
                        if s.epoch != epoch {
                            return Ok(());
                        }
                        drop(s);
                        p.encode(0, 0, &mut frame);
                        link.write(&frame)?;
                        let mut ack = [0];
                        link.read(&mut ack)?;
                        return Ok(());
                    }
                    moved = true;
                }
                1 if (0..3).contains(&i.a) => {
                    if moved {
                        p.encode(0, 0, &mut frame);
                        moved = false
                    }
                    if i.b != 0 {
                        p.buttons |= 1 << i.a
                    } else {
                        p.buttons &= !(1 << i.a)
                    }
                    p.encode(0, 0, &mut frame)
                }
                2 => {
                    p.encode(i.a, i.b, &mut frame);
                    moved = false
                }
                _ => {}
            }
            if index == 63 || frame.len() >= 9 * 62 {
                break;
            }
            item = match rx.try_recv() {
                Ok(i) => Some(i),
                Err(TryRecvError::Empty) => None,
                Err(_) => return Ok(()),
            }
        }
        if moved {
            p.encode(0, 0, &mut frame)
        }
        if STATE.lock().unwrap().epoch != epoch {
            return Ok(());
        }
        link.write(&frame)?; // An empty frame renews the lease while the mouse is still.
        let mut ack = [0; 17];
        let n = link.read(&mut ack)?;
        if n == 17 && ack[0] == b'D' && p.buttons == 1 {
            let at = if side <= 2 {
                (i64::from(p.y) * 65535 / i64::from(p.h - 1)) as i32
            } else {
                (i64::from(p.x) * 65535 / i64::from(p.w - 1)) as i32
            };
            link.write(b"T")?;
            let mut s = STATE.lock().unwrap();
            if s.epoch != epoch {
                return Ok(());
            }
            s.along = at;
            drag::land(ack[1..].try_into()?);
            drop(s);
            return Ok(());
        }
        if n != 1 || ack[0] != b'+' {
            return Ok(());
        }
    }
}
pub fn receive(
    client: &Client,
    authenticated: &[u8; 32],
    mut link: Link,
    hello: &[u8],
) -> Result<()> {
    link.mouse_deadline()?;
    if !(hello.len() == 5 && matches!(hello[1], 1 | 2) || hello.len() == 21 && hello[1] == 2)
        || !(1..=4).contains(&hello[2])
    {
        return Err("неизвестный режим мыши".into());
    }
    let side = hello[2] as i32;
    let opposite = if side % 2 == 0 { side - 1 } else { side + 1 };
    {
        let mut s = STATE.lock().unwrap();
        if s.mode != Mode::Idle
            || s.side != opposite
            || &*client.key.read().unwrap() != authenticated
        {
            drop(s);
            link.write(b"N")?;
            return Ok(());
        }
        s.socket = Some(link.mouse_socket()?);
        s.active_edge = side;
        s.mode = Mode::Receiving;
        s.epoch += 1;
    }
    let (mut w, mut h) = (0, 0);
    unsafe { mouse_dimensions(&mut w, &mut h) };
    let (mut x, mut y) = boundary(
        side,
        w.max(16),
        h.max(16),
        u16::from_be_bytes([hello[3], hello[4]]),
    );
    let mut pending_drop = if hello.len() == 21 {
        Some(<Ticket>::try_from(&hello[5..])?)
    } else {
        None
    };
    let mut buttons = if pending_drop.is_some() { 1 } else { 0 };
    let result = (|| -> Result<()> {
        if !(16..=65535).contains(&w) || !(16..=65535).contains(&h) {
            return Err("экран недоступен".into());
        }
        let mut reply = vec![b'Y'];
        reply.extend((w as u16).to_be_bytes());
        reply.extend((h as u16).to_be_bytes());
        link.write(&reply)?;
        if let Some(id) = pending_drop {
            drag::preview(id);
        }
        let mut go = [0];
        if link.read(&mut go)? != 1 || go != *b"G" || STATE.lock().unwrap().mode != Mode::Receiving
        {
            return Ok(());
        }
        if unsafe { mouse_inject(x, y, 0, 0, 0, 0) } == 0 {
            return Err("система запретила управление мышью".into());
        }
        link.write(b"+")?;
        notify();
        if pending_drop.is_some() {
            unsafe { drag_badge(x, y, 1) };
            status("Отпустите файл в папке или на рабочем столе");
        } else {
            status("Мышь соседнего компьютера · Esc для выхода");
        }
        let mut batch = [0; 9 * 65];
        loop {
            let n = link.read(&mut batch)?;
            if STATE.lock().unwrap().mode != Mode::Receiving {
                break;
            }
            if n % 9 != 0 {
                return Err("неверный пакет мыши".into());
            }
            for record in batch[..n].chunks_exact(9) {
                if STATE.lock().unwrap().mode != Mode::Receiving {
                    return Ok(());
                }
                x = u16::from_be_bytes([record[0], record[1]]) as i32;
                y = u16::from_be_bytes([record[2], record[3]]) as i32;
                let next = record[4] as i32;
                let v = i16::from_be_bytes([record[5], record[6]]) as i32;
                let hscroll = i16::from_be_bytes([record[7], record[8]]) as i32;
                if x >= w || y >= h || next > 7 {
                    return Err("неверные координаты мыши".into());
                }
                let old = buttons;
                buttons = next;
                let (os_old, os_next) = if pending_drop.is_some() {
                    (0, 0)
                } else {
                    (old, next)
                };
                if unsafe { mouse_inject(x, y, os_old, os_next, v, hscroll) } == 0 {
                    buttons |= old;
                    return Err("система запретила ввод".into());
                }
                if pending_drop.is_some() {
                    unsafe { drag_badge(x, y, (next & 1 != 0) as i32) }
                }
                if old & 1 != 0 && next & 1 == 0 {
                    if let Some(id) = pending_drop.take() {
                        drag::finish(id, x, y);
                    }
                }
            }
            let reverse = STATE.lock().unwrap().reverse.take();
            if let Some(id) =
                reverse.filter(|_| hello[1] == 2 && buttons == 1 && pending_drop.is_none())
            {
                let mut offer = vec![b'D'];
                offer.extend(id);
                link.write(&offer)?;
                let mut confirm = [0];
                if link.read(&mut confirm)? != 1 || confirm != *b"T" {
                    return Err("Переход отменён".into());
                }
                drag::visual(drag::PULL, "", true);
                break;
            }
            link.write(b"+")?;
        }
        Ok(())
    })();
    if pending_drop.is_some() {
        drag::cancel_preview();
    }
    unsafe { drag_badge(0, 0, 0) };
    if buttons != 0 && pending_drop.is_none() {
        unsafe {
            mouse_inject(
                x.clamp(0, w.max(1) - 1),
                y.clamp(0, h.max(1) - 1),
                buttons,
                0,
                0,
                0,
            );
        }
    }
    idle(&mut STATE.lock().unwrap());
    notify();
    match result {
        Err(e) if e.downcast_ref::<std::io::Error>().is_some() => {
            status("Управление возвращено");
            Ok(())
        }
        other => {
            status("Мышь на этом компьютере");
            other
        }
    }
}
