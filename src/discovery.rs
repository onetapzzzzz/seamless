use crate::link::Result;
use hmac::{Hmac, KeyInit, Mac};
use sha2::Sha256;
use std::sync::RwLock;

fn mac(key: &[u8; 32], message: &[u8]) -> Hmac<Sha256> {
    let mut tag = Hmac::<Sha256>::new_from_slice(key).expect("fixed length key");
    tag.update(message);
    tag
}
use std::net::{Ipv4Addr, SocketAddr, UdpSocket};
use std::time::{Duration, Instant};

pub(crate) fn broadcasts() -> Vec<Ipv4Addr> {
    let mut addresses = vec![];
    for iface in if_addrs::get_if_addrs().unwrap_or_default() {
        if let if_addrs::IfAddr::V4(v4) = iface.addr {
            if !v4.ip.is_loopback() {
                if let Some(b) = v4.broadcast {
                    if !addresses.contains(&b) {
                        addresses.push(b);
                    }
                }
            }
        }
    }
    addresses.push(Ipv4Addr::BROADCAST);
    addresses
}

pub(crate) fn announce(socket: &UdpSocket, destinations: &[Ipv4Addr], query: &[u8]) -> Result<()> {
    let mut sent = false;
    for ip in destinations {
        sent |= socket.send_to(query, (*ip, PORT)).is_ok();
    }
    if !sent {
        return Err("Нет доступа к локальной сети".into());
    }
    Ok(())
}
pub const PORT: u16 = 42761;
const QUERY: &[u8; 8] = b"SEAM-1-Q";
const REPLY: &[u8; 8] = b"SEAM-1-R";

pub fn listen(id: [u8; 16], key: &RwLock<[u8; 32]>, pair: &crate::pairing::Pairing) -> Result<()> {
    let socket = UdpSocket::bind((Ipv4Addr::UNSPECIFIED, PORT))?;
    let mut packet = [0; 256];
    loop {
        let (n, from) = match socket.recv_from(&mut packet) {
            Ok(datagram) => datagram,
            Err(e)
                if e.kind() == std::io::ErrorKind::Interrupted
                    || e.kind() == std::io::ErrorKind::ConnectionReset
                    || e.raw_os_error() == Some(10040) =>
            {
                continue
            }
            Err(e) => return Err(e.into()),
        };
        if let Some(reply) = pair.reply(&packet[..n], from) {
            let _ = socket.send_to(&reply, from);
            continue;
        }
        let key = *key.read().unwrap();
        if n == 72
            && &packet[..8] == QUERY
            && packet[8..24] != id
            && mac(&key, &packet[..40])
                .verify_slice(&packet[40..72])
                .is_ok()
        {
            packet[..8].copy_from_slice(REPLY);
            let tag = mac(&key, &packet[..40]).finalize().into_bytes();
            packet[40..72].copy_from_slice(&tag);
            let _ = socket.send_to(&packet[..72], from);
        }
    }
}

pub fn peer(id: &[u8; 16], key: &[u8; 32]) -> Result<SocketAddr> {
    let socket = UdpSocket::bind((Ipv4Addr::UNSPECIFIED, 0))?;
    socket.set_broadcast(true)?;
    let mut query = [0; 72];
    query[..8].copy_from_slice(QUERY);
    query[8..24].copy_from_slice(id);
    query[24..40].copy_from_slice(&crate::random::<16>()?);
    let tag = mac(key, &query[..40]).finalize().into_bytes();
    query[40..].copy_from_slice(&tag);
    let mut buf = [0; 80];
    let destinations = if let Ok(ip) = std::env::var("SEAMLESS_PEER") {
        vec![ip.parse()?]
    } else {
        broadcasts()
    };
    for _ in 0..3 {
        announce(&socket, &destinations, &query)?;
        let deadline = Instant::now() + Duration::from_millis(650);
        while let Some(left) = deadline.checked_duration_since(Instant::now()) {
            socket.set_read_timeout(Some(left.max(Duration::from_millis(1))))?;
            match socket.recv_from(&mut buf) {
                Ok((72, from))
                    if from.port() == PORT
                        && &buf[..8] == REPLY
                        && buf[8..40] == query[8..40]
                        && mac(key, &buf[..40]).verify_slice(&buf[40..72]).is_ok() =>
                {
                    return Ok(from)
                }
                Ok(_) => continue,
                Err(e)
                    if e.kind() == std::io::ErrorKind::ConnectionReset
                        || e.raw_os_error() == Some(10040) =>
                {
                    continue
                }
                Err(e)
                    if matches!(
                        e.kind(),
                        std::io::ErrorKind::TimedOut | std::io::ErrorKind::WouldBlock
                    ) =>
                {
                    break
                }
                Err(e) => return Err(e.into()),
            }
        }
    }
    Err("second client not found on LAN".into())
}
