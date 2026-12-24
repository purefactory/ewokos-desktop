//! Non-blocking HTTP/1.1 Server-Sent Events (`text/event-stream`) client over
//! EwokOS `libsocket` (`/dev/net0`), exposed as `ewok.sse.{open,poll,close}`.
//!
//! Handles both `Transfer-Encoding: chunked` and unchunked streams cleanly across
//! arbitrary TCP segment boundaries without ever stalling the NSH event loop.

use std::collections::HashMap;
use std::sync::{Mutex, OnceLock};

use crate::desk_ffi::{
    TcpRecv, tcp_close, tcp_connect, tcp_recv, tcp_send, tcp_set_nonblock,
};

const MAX_STREAMS: usize = 8;
const MAX_RAW_BUFFER: usize = 512 * 1024;

/// One decoded Server-Sent Event frame.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct SseEvent {
    /// Event type (`event:` field, defaults to `"message"`).
    pub event: String,
    /// Optional event identifier (`id:` field).
    pub id: String,
    /// Event payload (`data:` lines joined by `'\n'`).
    pub data: String,
}

#[derive(Debug, Default)]
struct ChunkedDecoder {
    pending: Vec<u8>,
    state: ChunkState,
    eof: bool,
}

#[derive(Debug, Default)]
enum ChunkState {
    #[default]
    ReadingSize,
    ReadingData { remaining: usize },
    ReadingDataCrlf,
    ReadingTrailers,
    Done,
}

impl ChunkedDecoder {
    fn feed(&mut self, input: &[u8], out: &mut Vec<u8>) -> Result<(), String> {
        self.pending.extend_from_slice(input);
        loop {
            match self.state {
                ChunkState::ReadingSize => {
                    let Some(pos) = find_crlf(&self.pending) else {
                        break;
                    };
                    let line = String::from_utf8_lossy(&self.pending[..pos]).into_owned();
                    self.pending.drain(..pos + 2);
                    let size_hex = line.split(';').next().unwrap_or("").trim();
                    let size = usize::from_str_radix(size_hex, 16)
                        .map_err(|_| format!("invalid chunk size: {size_hex}"))?;
                    if size == 0 {
                        self.state = ChunkState::ReadingTrailers;
                    } else {
                        self.state = ChunkState::ReadingData { remaining: size };
                    }
                }
                ChunkState::ReadingData { remaining } => {
                    if self.pending.is_empty() {
                        break;
                    }
                    let take = remaining.min(self.pending.len());
                    out.extend_from_slice(&self.pending[..take]);
                    self.pending.drain(..take);
                    let left = remaining - take;
                    if left == 0 {
                        self.state = ChunkState::ReadingDataCrlf;
                    } else {
                        self.state = ChunkState::ReadingData { remaining: left };
                    }
                }
                ChunkState::ReadingDataCrlf => {
                    if self.pending.len() < 2 {
                        break;
                    }
                    if &self.pending[..2] == b"\r\n" {
                        self.pending.drain(..2);
                    } else if self.pending[0] == b'\n' {
                        self.pending.drain(..1);
                    }
                    self.state = ChunkState::ReadingSize;
                }
                ChunkState::ReadingTrailers => {
                    if self.pending.starts_with(b"\r\n") {
                        self.pending.drain(..2);
                        self.state = ChunkState::Done;
                        self.eof = true;
                        break;
                    }
                    if self.pending.starts_with(b"\n") {
                        self.pending.drain(..1);
                        self.state = ChunkState::Done;
                        self.eof = true;
                        break;
                    }
                    let Some(pos) = find_crlf(&self.pending) else {
                        break;
                    };
                    self.pending.drain(..pos + 2);
                }
                ChunkState::Done => {
                    self.eof = true;
                    break;
                }
            }
        }
        Ok(())
    }
}

#[derive(Debug, Default)]
struct SseParser {
    line_buf: Vec<u8>,
    cur_event: String,
    cur_id: String,
    cur_data: Vec<String>,
}

impl SseParser {
    fn feed(&mut self, bytes: &[u8]) -> Vec<SseEvent> {
        let mut events = Vec::new();
        self.line_buf.extend_from_slice(bytes);
        while let Some(nl) = self.line_buf.iter().position(|&b| b == b'\n') {
            let mut end = nl;
            if end > 0 && self.line_buf[end - 1] == b'\r' {
                end -= 1;
            }
            let line = String::from_utf8_lossy(&self.line_buf[..end]).into_owned();
            self.line_buf.drain(..nl + 1);
            self.process_line(&line, &mut events);
        }
        events
    }

    fn flush(&mut self) -> Vec<SseEvent> {
        let mut events = Vec::new();
        if !self.line_buf.is_empty() {
            let line = String::from_utf8_lossy(&self.line_buf)
                .trim_end_matches('\r')
                .to_string();
            self.line_buf.clear();
            self.process_line(&line, &mut events);
        }
        self.emit_pending(&mut events);
        events
    }

    fn process_line(&mut self, line: &str, out: &mut Vec<SseEvent>) {
        if line.is_empty() {
            self.emit_pending(out);
            return;
        }
        if line.starts_with(':') {
            return; // SSE comment / heartbeat
        }
        let (field, raw_val) = match line.split_once(':') {
            Some((f, v)) => (f, v.strip_prefix(' ').unwrap_or(v)),
            None => (line, ""),
        };
        match field {
            "event" => {
                self.cur_event.clear();
                self.cur_event.push_str(raw_val);
            }
            "data" => {
                self.cur_data.push(raw_val.to_string());
            }
            "id" => {
                if !raw_val.contains('\0') {
                    self.cur_id.clear();
                    self.cur_id.push_str(raw_val);
                }
            }
            _ => {}
        }
    }

    fn emit_pending(&mut self, out: &mut Vec<SseEvent>) {
        if self.cur_data.is_empty() {
            self.cur_event.clear();
            return;
        }
        let event = if self.cur_event.is_empty() {
            "message".to_string()
        } else {
            std::mem::take(&mut self.cur_event)
        };
        let data = self.cur_data.join("\n");
        self.cur_data.clear();
        out.push(SseEvent {
            event,
            id: self.cur_id.clone(),
            data,
        });
    }
}

struct SseStream {
    fd: i32,
    closed: bool,
    chunked: Option<ChunkedDecoder>,
    parser: SseParser,
    decoded_buf: Vec<u8>,
}

impl SseStream {
    fn ingest_raw(&mut self, raw: &[u8]) {
        if raw.is_empty() {
            return;
        }
        if let Some(dec) = self.chunked.as_mut() {
            if dec.feed(raw, &mut self.decoded_buf).is_err() {
                self.closed = true;
            } else if dec.eof {
                self.closed = true;
            }
        } else {
            self.decoded_buf.extend_from_slice(raw);
        }
    }

    fn poll(&mut self) -> Vec<SseEvent> {
        if !self.closed && self.fd >= 0 {
            let mut chunk = [0u8; 8192];
            for _ in 0..32 {
                if self.decoded_buf.len() >= MAX_RAW_BUFFER {
                    break;
                }
                match tcp_recv(self.fd, &mut chunk) {
                    TcpRecv::Data(n) => {
                        self.ingest_raw(&chunk[..n]);
                        if self.closed {
                            break;
                        }
                    }
                    TcpRecv::WouldBlock => break,
                    TcpRecv::Eof | TcpRecv::Err(_) => {
                        self.closed = true;
                        break;
                    }
                }
            }
        }

        let mut events = if self.decoded_buf.is_empty() {
            Vec::new()
        } else {
            let bytes = std::mem::take(&mut self.decoded_buf);
            self.parser.feed(&bytes)
        };
        if self.closed {
            events.extend(self.parser.flush());
            if self.fd >= 0 {
                tcp_close(self.fd);
                self.fd = -1;
            }
        }
        events
    }

    fn close_now(&mut self) {
        self.closed = true;
        if self.fd >= 0 {
            tcp_close(self.fd);
            self.fd = -1;
        }
    }
}

impl Drop for SseStream {
    fn drop(&mut self) {
        if self.fd >= 0 {
            tcp_close(self.fd);
            self.fd = -1;
        }
    }
}

struct SseRegistry {
    next_id: u32,
    streams: HashMap<u32, SseStream>,
}

fn registry() -> &'static Mutex<SseRegistry> {
    static REG: OnceLock<Mutex<SseRegistry>> = OnceLock::new();
    REG.get_or_init(|| {
        Mutex::new(SseRegistry {
            next_id: 1,
            streams: HashMap::new(),
        })
    })
}

fn find_crlf(buf: &[u8]) -> Option<usize> {
    buf.windows(2).position(|w| w == b"\r\n")
}

fn find_header_end(buf: &[u8]) -> Option<usize> {
    buf.windows(4)
        .position(|w| w == b"\r\n\r\n")
        .map(|pos| pos + 4)
}

fn parse_http_url(url: &str) -> Option<(String, u16, String)> {
    let rest = url.trim().strip_prefix("http://")?;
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

/// Opens a new non-blocking SSE stream to `http://host[:port][/path]`.
pub fn sse_open(url: &str, last_event_id: Option<&str>, timeout_ms: i32) -> Result<u32, String> {
    let (host, port, path) = parse_http_url(url)
        .ok_or_else(|| "invalid sse url (only http://host[:port][/path] supported)".to_string())?;
    let fd = tcp_connect(&host, port, timeout_ms)
        .map_err(|rc| format!("sse tcp connect failed (rc={rc})"))?;

    let mut req = format!(
        "GET {path} HTTP/1.1\r\n\
         Host: {host}:{port}\r\n\
         Accept: text/event-stream\r\n\
         Cache-Control: no-cache\r\n\
         Connection: keep-alive\r\n\
         User-Agent: EwokOS-NSH/1.3\r\n"
    );
    if let Some(id) = last_event_id.map(str::trim).filter(|s| !s.is_empty()) {
        req.push_str(&format!("Last-Event-ID: {id}\r\n"));
    }
    req.push_str("\r\n");

    if let Err(rc) = tcp_send(fd, req.as_bytes()) {
        tcp_close(fd);
        return Err(format!("sse request send failed (rc={rc})"));
    }

    let mut resp = Vec::with_capacity(1024);
    let mut tmp = [0u8; 2048];
    let header_end = loop {
        match tcp_recv(fd, &mut tmp) {
            TcpRecv::Data(n) => {
                resp.extend_from_slice(&tmp[..n]);
                if let Some(end) = find_header_end(&resp) {
                    break end;
                }
                if resp.len() > 16_384 {
                    tcp_close(fd);
                    return Err("sse response header too large".to_string());
                }
            }
            TcpRecv::WouldBlock => {
                crate::desk_ffi::sleep_ms(5);
            }
            TcpRecv::Eof | TcpRecv::Err(_) => {
                tcp_close(fd);
                return Err("sse stream closed before headers".to_string());
            }
        }
    };

    let head = String::from_utf8_lossy(&resp[..header_end]);
    let mut lines = head.lines();
    let status_line = lines.next().unwrap_or("");
    let status = status_line
        .split_whitespace()
        .nth(1)
        .and_then(|s| s.parse::<u16>().ok())
        .unwrap_or(0);
    if !(200..300).contains(&status) {
        tcp_close(fd);
        return Err(format!("sse rejected: {status_line}"));
    }

    let mut is_chunked = false;
    for line in lines {
        if let Some((k, v)) = line.split_once(':')
            && k.trim().eq_ignore_ascii_case("transfer-encoding")
            && v.to_ascii_lowercase().contains("chunked")
        {
            is_chunked = true;
        }
    }

    let _ = tcp_set_nonblock(fd, true);
    let leftover = &resp[header_end..];

    let mut stream = SseStream {
        fd,
        closed: false,
        chunked: is_chunked.then(ChunkedDecoder::default),
        parser: SseParser::default(),
        decoded_buf: Vec::new(),
    };
    stream.ingest_raw(leftover);

    let mut reg = registry()
        .lock()
        .map_err(|_| "sse lock poisoned".to_string())?;
    if reg.streams.len() >= MAX_STREAMS {
        let stale: Vec<u32> = reg
            .streams
            .iter()
            .filter(|(_, s)| s.closed)
            .map(|(&id, _)| id)
            .collect();
        for id in stale {
            reg.streams.remove(&id);
        }
        if reg.streams.len() >= MAX_STREAMS {
            stream.close_now();
            return Err("too many open sse streams".to_string());
        }
    }
    let id = reg.next_id;
    reg.next_id = reg.next_id.wrapping_add(1).max(1);
    reg.streams.insert(id, stream);
    Ok(id)
}

/// Drains non-blocking incoming SSE events from stream `id`.
pub fn sse_poll(id: u32) -> Result<(Vec<SseEvent>, bool), String> {
    let mut reg = registry()
        .lock()
        .map_err(|_| "sse lock poisoned".to_string())?;
    let Some(stream) = reg.streams.get_mut(&id) else {
        return Err("unknown sse stream id".to_string());
    };
    let events = stream.poll();
    let closed = stream.closed;
    Ok((events, closed))
}

/// Closes and removes SSE stream `id`.
pub fn sse_close(id: u32) {
    if let Ok(mut reg) = registry().lock()
        && let Some(mut stream) = reg.streams.remove(&id)
    {
        stream.close_now();
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn decodes_chunked_sse_deltas_and_done_across_splits() {
        let payload = concat!(
            ": open\n\n",
            "event: delta\n",
            "id: 1\n",
            "data: {\"seq\":1,\"delta\":{\"type\":\"text-delta\",\"text\":\"你好\"}}\n\n",
            ": ping 123\n\n",
            "event: delta\n",
            "id: 2\n",
            "data: {\"seq\":2,\"delta\":{\"type\":\"text-delta\",\"text\":\"，世界\"}}\n\n",
            "event: done\n",
            "data: {\"runId\":\"r1\",\"status\":\"finished\"}\n\n",
        );
        let chunk1 = format!("{:x}\r\n{}\r\n", 40, &payload[..40]);
        let chunk2 = format!("{:x}\r\n{}\r\n0\r\n\r\n", payload.len() - 40, &payload[40..]);
        let wire = format!("{chunk1}{chunk2}");

        let mut dec = ChunkedDecoder::default();
        let mut parser = SseParser::default();
        let mut out = Vec::new();
        let mut events = Vec::new();
        // Feed 7 bytes at a time to stress chunked & line boundary splitting.
        for slice in wire.as_bytes().chunks(7) {
            dec.feed(slice, &mut out).expect("chunk decode");
            if !out.is_empty() {
                events.extend(parser.feed(&std::mem::take(&mut out)));
            }
        }
        assert!(dec.eof);
        events.extend(parser.flush());
        assert_eq!(events.len(), 3);
        assert_eq!(events[0].event, "delta");
        assert_eq!(events[0].id, "1");
        assert!(events[0].data.contains("你好"));
        assert_eq!(events[1].event, "delta");
        assert_eq!(events[1].id, "2");
        assert!(events[1].data.contains("，世界"));
        assert_eq!(events[2].event, "done");
        assert!(events[2].data.contains("\"finished\""));
    }
}
