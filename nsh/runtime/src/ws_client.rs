//! Lightweight RFC 6455 cleartext WebSocket client over EwokOS `libsocket`
//! (`/dev/net0`), exposed to NSH apps as `ewok.ws.{connect,send,poll,close}`.
//!
//! All reads after the HTTP/1.1 Upgrade handshake run non-blocking (`O_NONBLOCK`),
//! so polling never stalls the single-threaded NSH event loop.

use std::collections::HashMap;
use std::sync::{Mutex, OnceLock};

use crate::desk_ffi::{
    TcpRecv, tcp_close, tcp_connect, tcp_recv, tcp_send, tcp_set_nonblock, time_us,
};

const MAX_CONNECTIONS: usize = 8;
const MAX_RX_BUFFER: usize = 512 * 1024;

struct WsConn {
    fd: i32,
    closed: bool,
    rx_buf: Vec<u8>,
    frag_opcode: Option<u8>,
    frag_buf: Vec<u8>,
    rng: u64,
}

impl WsConn {
    fn next_mask(&mut self) -> [u8; 4] {
        // xorshift64* for per-frame RFC 6455 client masking key.
        let mut x = self.rng ^ time_us().rotate_left(13);
        if x == 0 {
            x = 0x9E37_79B9_7F4A_7C15;
        }
        x ^= x >> 12;
        x ^= x << 25;
        x ^= x >> 27;
        self.rng = x;
        let v = x.wrapping_mul(0x2545_F491_4F6C_DD1D);
        [(v >> 24) as u8, (v >> 16) as u8, (v >> 8) as u8, v as u8]
    }

    fn send_frame(&mut self, opcode: u8, payload: &[u8]) -> Result<(), String> {
        if self.closed {
            return Err("websocket is closed".to_string());
        }
        let mask = self.next_mask();
        let len = payload.len();
        let mut frame = Vec::with_capacity(14 + len);
        frame.push(0x80 | (opcode & 0x0F));
        if len < 126 {
            frame.push(0x80 | (len as u8));
        } else if len <= 0xFFFF {
            frame.push(0x80 | 126);
            frame.extend_from_slice(&(len as u16).to_be_bytes());
        } else {
            frame.push(0x80 | 127);
            frame.extend_from_slice(&(len as u64).to_be_bytes());
        }
        frame.extend_from_slice(&mask);
        for (i, &b) in payload.iter().enumerate() {
            frame.push(b ^ mask[i & 3]);
        }
        tcp_send(self.fd, &frame).map_err(|rc| {
            self.closed = true;
            format!("ws send failed (rc={rc})")
        })?;
        Ok(())
    }

    fn drain_socket(&mut self) {
        if self.closed {
            return;
        }
        let mut chunk = [0u8; 8192];
        for _ in 0..32 {
            if self.rx_buf.len() >= MAX_RX_BUFFER {
                break;
            }
            match tcp_recv(self.fd, &mut chunk) {
                TcpRecv::Data(n) => {
                    self.rx_buf.extend_from_slice(&chunk[..n]);
                }
                TcpRecv::WouldBlock => break,
                TcpRecv::Eof | TcpRecv::Err(_) => {
                    self.closed = true;
                    break;
                }
            }
        }
    }

    fn parse_frames(&mut self) -> Vec<String> {
        let mut out = Vec::new();
        loop {
            if self.rx_buf.len() < 2 {
                break;
            }
            let b0 = self.rx_buf[0];
            let b1 = self.rx_buf[1];
            let fin = (b0 & 0x80) != 0;
            let opcode = b0 & 0x0F;
            let masked = (b1 & 0x80) != 0;
            let len7 = (b1 & 0x7F) as usize;

            let mut offset = 2usize;
            let payload_len: usize = if len7 < 126 {
                len7
            } else if len7 == 126 {
                if self.rx_buf.len() < offset + 2 {
                    break;
                }
                let v = u16::from_be_bytes([self.rx_buf[offset], self.rx_buf[offset + 1]]) as usize;
                offset += 2;
                v
            } else {
                if self.rx_buf.len() < offset + 8 {
                    break;
                }
                let v = u64::from_be_bytes([
                    self.rx_buf[offset],
                    self.rx_buf[offset + 1],
                    self.rx_buf[offset + 2],
                    self.rx_buf[offset + 3],
                    self.rx_buf[offset + 4],
                    self.rx_buf[offset + 5],
                    self.rx_buf[offset + 6],
                    self.rx_buf[offset + 7],
                ]) as usize;
                offset += 8;
                v
            };

            let mask_key = if masked {
                if self.rx_buf.len() < offset + 4 {
                    break;
                }
                let k = [
                    self.rx_buf[offset],
                    self.rx_buf[offset + 1],
                    self.rx_buf[offset + 2],
                    self.rx_buf[offset + 3],
                ];
                offset += 4;
                Some(k)
            } else {
                None
            };

            let total_frame = match offset.checked_add(payload_len) {
                Some(n) => n,
                None => {
                    self.closed = true;
                    break;
                }
            };
            if self.rx_buf.len() < total_frame {
                break;
            }

            let mut payload = self.rx_buf[offset..total_frame].to_vec();
            self.rx_buf.drain(..total_frame);
            if let Some(k) = mask_key {
                for (i, b) in payload.iter_mut().enumerate() {
                    *b ^= k[i & 3];
                }
            }

            match opcode {
                0x1 => {
                    // Text frame
                    if fin {
                        out.push(String::from_utf8_lossy(&payload).into_owned());
                    } else {
                        self.frag_opcode = Some(0x1);
                        self.frag_buf.clear();
                        self.frag_buf.extend_from_slice(&payload);
                    }
                }
                0x2 => {
                    // Binary frame (ignored for text-only JSON protocol)
                    if !fin {
                        self.frag_opcode = Some(0x2);
                        self.frag_buf.clear();
                    }
                }
                0x0 => {
                    // Continuation frame
                    if self.frag_opcode == Some(0x1) {
                        self.frag_buf.extend_from_slice(&payload);
                        if fin {
                            let bytes = std::mem::take(&mut self.frag_buf);
                            self.frag_opcode = None;
                            out.push(String::from_utf8_lossy(&bytes).into_owned());
                        }
                    } else if fin {
                        self.frag_opcode = None;
                        self.frag_buf.clear();
                    }
                }
                0x8 => {
                    // Close frame
                    let _ = self.send_frame(0x8, &[]);
                    self.closed = true;
                    break;
                }
                0x9 => {
                    // Ping -> Pong
                    let _ = self.send_frame(0xA, &payload);
                }
                0xA => {
                    // Pong -> ignore
                }
                _ => {}
            }
        }
        out
    }

    fn close_now(&mut self) {
        if !self.closed {
            let _ = self.send_frame(0x8, &[]);
            self.closed = true;
        }
        if self.fd >= 0 {
            tcp_close(self.fd);
            self.fd = -1;
        }
    }
}

impl Drop for WsConn {
    fn drop(&mut self) {
        if self.fd >= 0 {
            tcp_close(self.fd);
            self.fd = -1;
        }
    }
}

struct WsRegistry {
    next_id: u32,
    conns: HashMap<u32, WsConn>,
}

fn registry() -> &'static Mutex<WsRegistry> {
    static REG: OnceLock<Mutex<WsRegistry>> = OnceLock::new();
    REG.get_or_init(|| {
        Mutex::new(WsRegistry {
            next_id: 1,
            conns: HashMap::new(),
        })
    })
}

fn parse_ws_url(url: &str) -> Option<(String, u16, String)> {
    let rest = url.trim().strip_prefix("ws://")?;
    let (host_port, path) = match rest.find('/') {
        Some(idx) => (&rest[..idx], &rest[idx..]),
        None => (rest, "/"),
    };
    let (host, port) = match host_port.rsplit_once(':') {
        Some((h, p)) => (h, p.parse::<u16>().ok()?),
        None => (host_port, 80u16),
    };
    if host.is_empty() || port == 0 {
        return None;
    }
    Some((host.to_string(), port, path.to_string()))
}

fn make_ws_key(seed: u64) -> String {
    const B64: &[u8; 64] = b"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    let mut bytes = [0u8; 16];
    let mut x = seed ^ 0xA5A5_5A5A_1234_5678;
    for b in &mut bytes {
        x ^= x >> 12;
        x ^= x << 25;
        x ^= x >> 27;
        *b = (x.wrapping_mul(0x2545_F491_4F6C_DD1D) >> 56) as u8;
    }
    let mut out = String::with_capacity(24);
    let mut i = 0;
    while i < 15 {
        let n = ((bytes[i] as u32) << 16)
            | ((bytes[i + 1] as u32) << 8)
            | (bytes[i + 2] as u32);
        out.push(B64[((n >> 18) & 63) as usize] as char);
        out.push(B64[((n >> 12) & 63) as usize] as char);
        out.push(B64[((n >> 6) & 63) as usize] as char);
        out.push(B64[(n & 63) as usize] as char);
        i += 3;
    }
    // Last byte (index 15) with `==` padding.
    let n = (bytes[15] as u32) << 16;
    out.push(B64[((n >> 18) & 63) as usize] as char);
    out.push(B64[((n >> 12) & 63) as usize] as char);
    out.push('=');
    out.push('=');
    out
}

fn find_header_end(buf: &[u8]) -> Option<usize> {
    buf.windows(4)
        .position(|w| w == b"\r\n\r\n")
        .map(|pos| pos + 4)
}

/// Opens a new WebSocket connection to `ws://host[:port][/path]`.
pub fn ws_connect(url: &str, timeout_ms: i32) -> Result<u32, String> {
    let (host, port, path) = parse_ws_url(url)
        .ok_or_else(|| "invalid ws url (only ws://host[:port][/path] supported)".to_string())?;
    let fd = tcp_connect(&host, port, timeout_ms)
        .map_err(|rc| format!("tcp connect failed (rc={rc})"))?;

    let seed = time_us();
    let key = make_ws_key(seed);
    let req = format!(
        "GET {path} HTTP/1.1\r\n\
         Host: {host}:{port}\r\n\
         Upgrade: websocket\r\n\
         Connection: Upgrade\r\n\
         Sec-WebSocket-Key: {key}\r\n\
         Sec-WebSocket-Version: 13\r\n\
         User-Agent: EwokOS-NSH/1.3\r\n\r\n"
    );
    if let Err(rc) = tcp_send(fd, req.as_bytes()) {
        tcp_close(fd);
        return Err(format!("ws handshake send failed (rc={rc})"));
    }

    let mut resp = Vec::with_capacity(1024);
    let mut tmp = [0u8; 1024];
    let header_end = loop {
        match tcp_recv(fd, &mut tmp) {
            TcpRecv::Data(n) => {
                resp.extend_from_slice(&tmp[..n]);
                if let Some(end) = find_header_end(&resp) {
                    break end;
                }
                if resp.len() > 16_384 {
                    tcp_close(fd);
                    return Err("ws handshake header too large".to_string());
                }
            }
            TcpRecv::WouldBlock => {
                crate::desk_ffi::sleep_ms(5);
            }
            TcpRecv::Eof | TcpRecv::Err(_) => {
                tcp_close(fd);
                return Err("ws handshake closed before 101".to_string());
            }
        }
    };

    let head = String::from_utf8_lossy(&resp[..header_end]);
    let status_line = head.lines().next().unwrap_or("");
    let status_ok = status_line
        .split_whitespace()
        .nth(1)
        .and_then(|s| s.parse::<u16>().ok())
        == Some(101);
    if !status_ok {
        tcp_close(fd);
        return Err(format!("ws upgrade rejected: {status_line}"));
    }

    let _ = tcp_set_nonblock(fd, true);
    let leftover = resp[header_end..].to_vec();

    let mut reg = registry().lock().map_err(|_| "ws lock poisoned".to_string())?;
    if reg.conns.len() >= MAX_CONNECTIONS {
        let stale: Vec<u32> = reg
            .conns
            .iter()
            .filter(|(_, c)| c.closed)
            .map(|(&id, _)| id)
            .collect();
        for id in stale {
            reg.conns.remove(&id);
        }
        if reg.conns.len() >= MAX_CONNECTIONS {
            tcp_close(fd);
            return Err("too many open websocket connections".to_string());
        }
    }
    let id = reg.next_id;
    reg.next_id = reg.next_id.wrapping_add(1).max(1);
    reg.conns.insert(
        id,
        WsConn {
            fd,
            closed: false,
            rx_buf: leftover,
            frag_opcode: None,
            frag_buf: Vec::new(),
            rng: seed ^ ((id as u64) << 32),
        },
    );
    Ok(id)
}

/// Sends a UTF-8 text message on WebSocket `id`.
pub fn ws_send(id: u32, text: &str) -> Result<(), String> {
    let mut reg = registry().lock().map_err(|_| "ws lock poisoned".to_string())?;
    let Some(conn) = reg.conns.get_mut(&id) else {
        return Err("unknown websocket id".to_string());
    };
    conn.send_frame(0x1, text.as_bytes())
}

/// Drains non-blocking incoming frames on WebSocket `id`.
pub fn ws_poll(id: u32) -> Result<(Vec<String>, bool), String> {
    let mut reg = registry().lock().map_err(|_| "ws lock poisoned".to_string())?;
    let Some(conn) = reg.conns.get_mut(&id) else {
        return Err("unknown websocket id".to_string());
    };
    conn.drain_socket();
    let messages = conn.parse_frames();
    let closed = conn.closed;
    Ok((messages, closed))
}

/// Closes and removes WebSocket `id`.
pub fn ws_close(id: u32) {
    if let Ok(mut reg) = registry().lock()
        && let Some(mut conn) = reg.conns.remove(&id)
    {
        conn.close_now();
    }
}
