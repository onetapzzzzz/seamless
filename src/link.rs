use crate::progress::Transfer;
use snow::{Builder, TransportState};
use std::{
    fs::File,
    io::{self, Read, Write},
    net::{SocketAddr, TcpStream},
    path::{Path, PathBuf},
    time::Duration,
};

pub type Result<T> = std::result::Result<T, Box<dyn std::error::Error + Send + Sync>>;
const BLOCK: usize = 32768;

fn put(stream: &mut TcpStream, data: &[u8]) -> io::Result<()> {
    stream.write_all(&(data.len() as u16).to_be_bytes())?;
    stream.write_all(data)
}

fn get<'a>(stream: &mut TcpStream, buf: &'a mut [u8]) -> Result<&'a [u8]> {
    let mut prefix = [0; 2];
    stream.read_exact(&mut prefix)?;
    let len = u16::from_be_bytes(prefix) as usize;
    let packet = buf.get_mut(..len).ok_or("oversized packet")?;
    stream.read_exact(packet)?;
    Ok(packet)
}

pub struct Link {
    stream: TcpStream,
    crypto: TransportState,
    wire: Vec<u8>,
}
impl Link {
    pub fn mouse_socket(&self) -> std::io::Result<TcpStream> {
        self.stream.try_clone()
    }
    pub fn mouse_deadline(&self) -> Result<()> {
        self.stream
            .set_read_timeout(Some(Duration::from_millis(1000)))?;
        self.stream
            .set_write_timeout(Some(Duration::from_millis(1000)))?;
        Ok(())
    }

    pub fn open(mut stream: TcpStream, key: &[u8; 32], initiator: bool) -> Result<Self> {
        stream.set_read_timeout(Some(Duration::from_secs(8)))?;
        stream.set_write_timeout(Some(Duration::from_secs(8)))?;
        stream.set_nodelay(true)?;
        let builder = Builder::new("Noise_NNpsk0_25519_ChaChaPoly_SHA256".parse()?)
            .prologue(b"Seamless v1")?
            .psk(0, key)?;
        let mut state = if initiator {
            builder.build_initiator()?
        } else {
            builder.build_responder()?
        };
        let mut hello = [0; 128];
        let mut empty = [0u8; 0];
        if !initiator {
            state.read_message(get(&mut stream, &mut hello)?, &mut empty)?;
        }
        let count = state.write_message(&[], &mut hello)?;
        put(&mut stream, &hello[..count])?;
        if initiator {
            state.read_message(get(&mut stream, &mut hello)?, &mut empty)?;
        }
        Ok(Self {
            stream,
            crypto: state.into_transport_mode()?,
            wire: vec![0; 2 + BLOCK + 16],
        })
    }
    // A receiver may spend longer than a network read timeout flushing a large
    // file. Keep normal packet deadlines everywhere except the publication ACK.
    fn wait_saved(&mut self) -> Result<()> {
        let previous = self.stream.read_timeout()?;
        self.stream
            .set_read_timeout(Some(Duration::from_secs(180)))?;
        let mut ack = [0; 5];
        let result = self.read(&mut ack);
        self.stream.set_read_timeout(previous)?;
        if result? != 5 || ack != *b"saved" {
            return Err("Получатель не подтвердил сохранение".into());
        }
        Ok(())
    }

    pub fn write(&mut self, data: &[u8]) -> Result<()> {
        let n = self.crypto.write_message(data, &mut self.wire[2..])?;
        self.wire[..2].copy_from_slice(&(n as u16).to_be_bytes());
        self.stream.write_all(&self.wire[..2 + n])?;
        Ok(())
    }
    pub fn read(&mut self, data: &mut [u8]) -> Result<usize> {
        let packet = get(&mut self.stream, &mut self.wire)?;
        Ok(self.crypto.read_message(packet, data)?)
    }
}

pub fn filename(name: &str) -> Result<&str> {
    let stem = name
        .split('.')
        .next()
        .unwrap_or("")
        .trim_end()
        .to_uppercase();
    let reserved = ["CON", "PRN", "AUX", "NUL", "CONIN$", "CONOUT$"].contains(&stem.as_str())
        || ["COM", "LPT"].iter().any(|p| {
            stem.strip_prefix(p)
                .is_some_and(|s| s.chars().count() == 1 && "0123456789¹²³".contains(s))
        });
    if reserved
        || name.is_empty()
        || name.len() > 255
        || matches!(name, "." | "..")
        || name.ends_with([' ', '.'])
        || name
            .chars()
            .any(|c| c.is_control() || r#"<>:"/\|?*"#.contains(c))
    {
        return Err("unsupported file name".into());
    }
    Ok(name)
}

pub fn connect(addr: SocketAddr, key: &[u8; 32]) -> Result<Link> {
    Link::open(
        TcpStream::connect_timeout(&addr, Duration::from_secs(2))?,
        key,
        true,
    )
}
pub fn send(mut link: Link, path: &Path) -> Result<()> {
    Item::open(path)?.send(&mut link)
}

pub enum Item {
    File(String, File),
    Folder(String, PathBuf),
}
fn transferable(meta: &std::fs::Metadata) -> bool {
    #[cfg(windows)]
    {
        use std::os::windows::fs::MetadataExt;
        if meta.file_attributes() & 0x400 != 0 {
            return false;
        }
    }
    meta.is_file() || meta.is_dir()
}
impl Item {
    pub fn open(path: &Path) -> Result<Self> {
        let name = filename(
            path.file_name()
                .and_then(|v| v.to_str())
                .ok_or("Недопустимое имя")?,
        )?
        .to_owned();
        let meta = path.symlink_metadata()?;
        if !transferable(&meta) {
            return Err("Выберите файл или папку".into());
        }
        if meta.is_dir() {
            Ok(Self::Folder(name, path.canonicalize()?))
        } else {
            Ok(Self::File(name, File::open(path)?))
        }
    }
    pub fn name(&self) -> &str {
        match self {
            Self::File(n, _) | Self::Folder(n, _) => n,
        }
    }
    pub fn send(self, link: &mut Link) -> Result<()> {
        match self {
            Self::File(name, file) => {
                let progress = Transfer::new(&name, true, Some(file.metadata()?.len()));
                send_open(link, &name, file, &progress)
            }
            Self::Folder(name, path) => {
                let progress = Transfer::new(&name, true, None);
                let mut header = vec![b'T'];
                header.extend(name.bytes());
                link.write(&header)?;
                send_children(link, &path, &path, 0, &progress)?;
                link.wait_saved()
            }
        }
    }
}
fn send_children(
    link: &mut Link,
    root: &Path,
    path: &Path,
    depth: usize,
    progress: &Transfer,
) -> Result<()> {
    if depth >= 128
        || !path.canonicalize()?.starts_with(root)
        || !transferable(&path.symlink_metadata()?)
    {
        return Err("Недоступная папка".into());
    }
    for entry in path.read_dir()? {
        let entry = entry?;
        let child = entry.path();
        let meta = child.symlink_metadata()?;
        if !transferable(&meta) {
            continue;
        }
        let name = entry.file_name();
        let name = filename(name.to_str().ok_or("Недопустимое имя")?)?;
        if !child.canonicalize()?.starts_with(root) {
            return Err("Путь изменился во время передачи".into());
        }
        if meta.is_dir() {
            let mut header = vec![b'T'];
            header.extend(name.bytes());
            link.write(&header)?;
            send_children(link, root, &child, depth + 1, progress)?;
        } else {
            send_open(link, name, File::open(child)?, progress)?;
        }
    }
    link.write(b"E")
}
fn send_open(link: &mut Link, name: &str, mut file: File, progress: &Transfer) -> Result<()> {
    let mut left = file.metadata()?.len();
    let mut header = vec![b'F'];
    header.extend(left.to_be_bytes());
    header.extend(name.as_bytes());
    link.write(&header)?;
    let mut block = vec![0; BLOCK];
    while left > 0 {
        let size = left.min(BLOCK as u64) as usize;
        file.read_exact(&mut block[..size])?;
        link.write(&block[..size])?;
        left -= size as u64;
        progress.advance(size);
    }
    link.wait_saved()
}

fn numbered_name(name: &str, number: u32) -> String {
    let (stem, extension) = name.rfind('.').map_or((name, ""), |dot| name.split_at(dot));
    let suffix = format!(" ({number})");
    // Extremely long extensions may leave no room for even the first character.
    let (stem, extension) =
        if extension.len() + suffix.len() + stem.chars().next().unwrap().len_utf8() > 255 {
            (name, "")
        } else {
            (stem, extension)
        };
    let mut end = stem.len().min(255 - extension.len() - suffix.len());
    while !stem.is_char_boundary(end) {
        end -= 1;
    }
    format!("{}{suffix}{extension}", &stem[..end])
}

fn publish_received(
    mut temp: tempfile::NamedTempFile,
    inbox: &Path,
    name: &str,
) -> Result<PathBuf> {
    let mut target = inbox.join(name);
    let mut number = 0u32;
    loop {
        // The publish itself reserves the name, including for simultaneous transfers.
        match temp.persist_noclobber(&target) {
            Ok(_) => return Ok(target),
            Err(err)
                if err.error.kind() == io::ErrorKind::AlreadyExists
                    || (err.error.kind() == io::ErrorKind::PermissionDenied
                        && target.symlink_metadata().is_ok()) =>
            {
                temp = err.file;
                number = number
                    .checked_add(1)
                    .ok_or("слишком много одноимённых файлов")?;
                target = inbox.join(numbered_name(name, number));
            }
            Err(err) => return Err(err.error.into()),
        }
    }
}

pub fn receive_file(link: &mut Link, header: &[u8], inbox: &Path) -> Result<PathBuf> {
    if let [b'T', rest @ ..] = header {
        let name = filename(std::str::from_utf8(rest)?)?;
        let progress = Transfer::new(name, false, None);
        return receive_folder(link, name, inbox, &progress);
    }
    let (name, size) = file_header(header)?;
    let progress = Transfer::new(name, false, Some(size));
    receive_contents(link, name, size, inbox, &progress)
}

fn file_header(header: &[u8]) -> Result<(&str, u64)> {
    if header.len() < 10 || header[0] != b'F' {
        return Err("invalid transfer".into());
    }
    Ok((
        filename(std::str::from_utf8(&header[9..])?)?,
        u64::from_be_bytes(header[1..9].try_into()?),
    ))
}

fn receive_contents(
    link: &mut Link,
    name: &str,
    mut left: u64,
    inbox: &Path,
    progress: &Transfer,
) -> Result<PathBuf> {
    let mut temp = tempfile::NamedTempFile::new_in(inbox)?;
    let mut block = vec![0; BLOCK];
    while left > 0 {
        let n = link.read(&mut block)?;
        if n == 0 || n as u64 > left {
            return Err("invalid file length".into());
        }
        temp.write_all(&block[..n])?;
        left -= n as u64;
        progress.advance(n);
    }
    temp.as_file().sync_all()?;
    let target = publish_received(temp, inbox, name)?;
    link.write(b"saved")?;
    Ok(target)
}

#[cfg(target_os = "macos")]
fn publish_dir(src: &Path, dst: &Path) -> io::Result<()> {
    use std::{ffi::CString, os::unix::ffi::OsStrExt};
    extern "C" {
        fn renamex_np(src: *const i8, dst: *const i8, flags: u32) -> i32;
    }
    let src = CString::new(src.as_os_str().as_bytes())?;
    let dst = CString::new(dst.as_os_str().as_bytes())?;
    if unsafe { renamex_np(src.as_ptr(), dst.as_ptr(), 4) } == 0 {
        Ok(())
    } else {
        Err(io::Error::last_os_error())
    }
}
#[cfg(windows)]
fn publish_dir(src: &Path, dst: &Path) -> io::Result<()> {
    use std::os::windows::ffi::OsStrExt;
    extern "system" {
        fn MoveFileW(src: *const u16, dst: *const u16) -> i32;
    }
    let wide = |p: &Path| {
        p.as_os_str()
            .encode_wide()
            .chain(Some(0))
            .collect::<Vec<_>>()
    };
    if unsafe { MoveFileW(wide(src).as_ptr(), wide(dst).as_ptr()) } != 0 {
        Ok(())
    } else {
        Err(io::Error::last_os_error())
    }
}
fn receive_folder(
    link: &mut Link,
    name: &str,
    inbox: &Path,
    progress: &Transfer,
) -> Result<PathBuf> {
    let stage = tempfile::tempdir_in(inbox)?;
    let mut current = stage.path().to_owned();
    let mut depth = 0;
    let mut buf = [0; 512];
    loop {
        let n = link.read(&mut buf)?;
        match &buf[..n] {
            b"E" if depth == 0 => break,
            b"E" => {
                current.pop();
                depth -= 1;
            }
            [b'T', rest @ ..] if depth < 127 => {
                current.push(filename(std::str::from_utf8(rest)?)?);
                std::fs::create_dir(&current)?;
                depth += 1;
            }
            [b'F', ..] => {
                let (name, size) = file_header(&buf[..n])?;
                receive_contents(link, name, size, &current, progress)?;
            }
            _ => return Err("Некорректная структура папки".into()),
        }
    }
    for index in 0u32.. {
        let target = if index == 0 {
            inbox.join(name)
        } else {
            let suffix = format!(" ({index})");
            let mut end = name.len().min(255 - suffix.len());
            while !name.is_char_boundary(end) {
                end -= 1
            }
            inbox.join(format!("{}{suffix}", &name[..end]))
        };
        match publish_dir(stage.path(), &target) {
            Ok(()) => {
                let _ = stage.keep();
                link.write(b"saved")?;
                return Ok(target);
            }
            Err(_) if target.symlink_metadata().is_ok() => continue,
            Err(e) => return Err(e.into()),
        }
    }
    Err("Нет свободного имени папки".into())
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::{fs, net::TcpListener, thread};

    #[test]
    fn folders_publish_complete_without_merging() -> Result<()> {
        let home = tempfile::tempdir()?;
        let src = home.path().join("Проект.v2");
        fs::create_dir_all(src.join("assets/empty"))?;
        fs::write(src.join("assets/.sample"), vec![77; BLOCK * 3 + 9])?;
        let dst = home.path().join("inbox");
        fs::create_dir_all(dst.join("Проект.v2"))?;
        fs::write(dst.join("Проект.v2/original"), b"keep")?;
        for interrupt in [true, false] {
            let listener = TcpListener::bind(("127.0.0.1", 0))?;
            let addr = listener.local_addr()?;
            thread::scope(|scope| -> Result<()> {
                let receiver = scope.spawn(|| -> Result<PathBuf> {
                    let mut link = Link::open(listener.accept()?.0, &[39; 32], false)?;
                    let mut header = [0; 512];
                    let n = link.read(&mut header)?;
                    receive_file(&mut link, &header[..n], &dst)
                });
                let mut link = connect(addr, &[39; 32])?;
                if interrupt {
                    link.write("TПроект.v2".as_bytes())?;
                    link.write(b"Tpartial")?;
                    drop(link);
                    assert!(receiver.join().unwrap().is_err());
                } else {
                    Item::open(&src)?.send(&mut link)?;
                    assert_eq!(receiver.join().unwrap()?, dst.join("Проект.v2 (1)"));
                }
                Ok(())
            })?;
            if interrupt {
                assert_eq!(dst.read_dir()?.count(), 1);
            }
        }
        let copied = dst.join("Проект.v2 (1)/assets");
        assert!(copied.join("empty").is_dir());
        assert_eq!(fs::read(copied.join(".sample"))?, vec![77; BLOCK * 3 + 9]);
        assert_eq!(fs::read(dst.join("Проект.v2/original"))?, b"keep");
        Ok(())
    }
}
