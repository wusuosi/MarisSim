use std::ffi::CString;
use std::io::{ErrorKind, Read, Write};
use std::os::unix::net::{UnixListener, UnixStream};
use std::path::PathBuf;
use std::ptr;
use std::sync::atomic::{fence, Ordering};

pub const SHM_MAGIC: &[u8; 8] = b"MRSSHM01";
pub const SHM_HEADER_BYTES: usize = 256;
pub const SHM_SLOT_META_BYTES: usize = 128;
pub const PROTO_VER: u16 = 1;

#[repr(C, packed)]
#[derive(Clone, Copy)]
pub struct CtrlHeader {
    pub payload_len: u32,
    pub msg_type: u16,
    pub proto_ver: u16,
    pub req_id: u64,
}

#[repr(C)]
#[derive(Clone, Copy)]
pub struct ShmHeader {
    pub magic: [u8; 8],
    pub version: u32,
    pub max_slots: u32,
    pub num_slots: u32,
    pub reserved0: u32,
    pub data_offset: u64,
    pub total_bytes: u64,
    pub session_state: u32,
    pub reserved1: u32,
    pub reserved: [u8; 208],
}

#[repr(C)]
#[derive(Clone, Copy)]
pub struct ShmSlotMeta {
    pub agent_id: [u8; 32],
    pub sensor_id: [u8; 32],
    pub dtype: u32,
    pub ndim: u32,
    pub shape: [u32; 4],
    pub offset: u64,
    pub byte_size: u64,
    pub seq_id: u64,
    pub sim_time_ns: u64,
    pub reserved: u64,
}

/// Transport abstraction so v1 UDS+SHM can be swapped with Zenoh later without touching plugins.
pub trait SimTransport {
    fn register_slot(
        &mut self,
        agent_id: &str,
        sensor_id: &str,
        dtype: u32,
        shape: [u32; 4],
        ndim: u32,
    ) -> Result<(usize, u64, u64), String>;

    fn slot_mut_ptr(&mut self, slot_idx: usize) -> Option<*mut u8>;
    fn commit_slot(&mut self, slot_idx: usize, seq_id: u64, sim_time_ns: u64) -> Result<(), String>;
    fn poll_command(&mut self, timeout_ms: i32) -> Result<Option<(u16, u64, String)>, String>;
    fn send_reply(&mut self, msg_type: u16, req_id: u64, json_payload: &str) -> Result<(), String>;
}

pub struct UdsShmServer {
    sock_path: PathBuf,
    shm_name: CString,
    shm_fd: i32,
    shm_ptr: *mut u8,
    shm_bytes: usize,
    max_slots: usize,
    num_slots: usize,
    next_data_offset: usize,
    listener: UnixListener,
    client: Option<UnixStream>,
}

unsafe impl Send for UdsShmServer {}

fn align_up(v: usize, align: usize) -> usize {
    (v + align - 1) & !(align - 1)
}

fn dtype_elem_bytes(dtype: u32) -> usize {
    match dtype {
        0 => 1, // u8
        1 => 4, // f32
        2 => 8, // f64
        3 => 4, // i32
        _ => 4,
    }
}

fn write_fixed_cstr(dst: &mut [u8; 32], s: &str) {
    dst.fill(0);
    let bytes = s.as_bytes();
    let n = bytes.len().min(31);
    dst[..n].copy_from_slice(&bytes[..n]);
}

impl UdsShmServer {
    pub fn create(session_id: &str, requested_shm_bytes: usize, max_slots: usize) -> Result<Self, String> {
        if std::mem::size_of::<ShmHeader>() != SHM_HEADER_BYTES {
            return Err("ShmHeader size mismatch".into());
        }
        if std::mem::size_of::<ShmSlotMeta>() != SHM_SLOT_META_BYTES {
            return Err("ShmSlotMeta size mismatch".into());
        }
        let max_slots = max_slots.clamp(8, 256);
        let min_data_offset = align_up(SHM_HEADER_BYTES + max_slots * SHM_SLOT_META_BYTES, 64);
        let shm_bytes = requested_shm_bytes.max(min_data_offset + 8 * 1024 * 1024);

        let shm_name_str = format!("/marissim_shm_{}", session_id);
        let shm_name = CString::new(shm_name_str.clone()).map_err(|e| e.to_string())?;
        let sock_path = PathBuf::from(format!("/tmp/marissim_ctrl_{}.sock", session_id));
        let _ = std::fs::remove_file(&sock_path);

        let (shm_fd, shm_ptr) = unsafe {
            libc::shm_unlink(shm_name.as_ptr());
            let fd = libc::shm_open(
                shm_name.as_ptr(),
                libc::O_CREAT | libc::O_RDWR | libc::O_TRUNC,
                0o660,
            );
            if fd < 0 {
                return Err(format!("shm_open failed for {}", shm_name_str));
            }
            if libc::ftruncate(fd, shm_bytes as libc::off_t) != 0 {
                libc::close(fd);
                libc::shm_unlink(shm_name.as_ptr());
                return Err("ftruncate failed".into());
            }
            let ptr = libc::mmap(
                ptr::null_mut(),
                shm_bytes,
                libc::PROT_READ | libc::PROT_WRITE,
                libc::MAP_SHARED,
                fd,
                0,
            );
            if ptr == libc::MAP_FAILED {
                libc::close(fd);
                libc::shm_unlink(shm_name.as_ptr());
                return Err("mmap failed".into());
            }
            ptr::write_bytes(ptr as *mut u8, 0, shm_bytes);
            let hdr = &mut *(ptr as *mut ShmHeader);
            hdr.magic = *SHM_MAGIC;
            hdr.version = 1;
            hdr.max_slots = max_slots as u32;
            hdr.num_slots = 0;
            hdr.data_offset = min_data_offset as u64;
            hdr.total_bytes = shm_bytes as u64;
            hdr.session_state = 1;
            (fd, ptr as *mut u8)
        };

        let listener = UnixListener::bind(&sock_path).map_err(|e| {
            unsafe {
                libc::munmap(shm_ptr as *mut libc::c_void, shm_bytes);
                libc::close(shm_fd);
                libc::shm_unlink(shm_name.as_ptr());
            }
            format!("UDS bind failed at {}: {}", sock_path.display(), e)
        })?;
        listener.set_nonblocking(true).map_err(|e| e.to_string())?;

        Ok(Self {
            sock_path,
            shm_name,
            shm_fd,
            shm_ptr,
            shm_bytes,
            max_slots,
            num_slots: 0,
            next_data_offset: min_data_offset,
            listener,
            client: None,
        })
    }

    fn slot_meta_mut(&mut self, idx: usize) -> &mut ShmSlotMeta {
        unsafe {
            let base = self.shm_ptr.add(SHM_HEADER_BYTES) as *mut ShmSlotMeta;
            &mut *base.add(idx)
        }
    }

    fn header_mut(&mut self) -> &mut ShmHeader {
        unsafe { &mut *(self.shm_ptr as *mut ShmHeader) }
    }

    fn accept_if_needed(&mut self) -> Result<bool, String> {
        if self.client.is_some() {
            return Ok(true);
        }
        match self.listener.accept() {
            Ok((stream, _)) => {
                stream.set_nonblocking(false).map_err(|e| e.to_string())?;
                self.client = Some(stream);
                Ok(true)
            }
            Err(e) if e.kind() == ErrorKind::WouldBlock => Ok(false),
            Err(e) => Err(format!("UDS accept failed: {}", e)),
        }
    }

    pub fn poll_command_with_timeout(&mut self, timeout_ms: i32) -> Result<Option<(u16, u64, String)>, String> {
        let deadline = std::time::Instant::now()
            + std::time::Duration::from_millis(timeout_ms.max(0) as u64);

        loop {
            if !self.accept_if_needed()? {
                if std::time::Instant::now() >= deadline {
                    return Ok(None);
                }
                std::thread::sleep(std::time::Duration::from_millis(1));
                continue;
            }
            break;
        }

        let stream = self.client.as_mut().unwrap();
        let rem = deadline.saturating_duration_since(std::time::Instant::now());
        let read_to = if timeout_ms <= 0 {
            Some(std::time::Duration::from_millis(1))
        } else {
            Some(rem.max(std::time::Duration::from_millis(1)))
        };
        stream.set_read_timeout(read_to).map_err(|e| e.to_string())?;

        let mut hdr_buf = [0u8; 16];
        match stream.read_exact(&mut hdr_buf) {
            Ok(()) => {}
            Err(e) if e.kind() == ErrorKind::WouldBlock || e.kind() == ErrorKind::TimedOut => {
                return Ok(None);
            }
            Err(e) if e.kind() == ErrorKind::UnexpectedEof => {
                self.client = None;
                return Err("client disconnected".into());
            }
            Err(e) => {
                self.client = None;
                return Err(format!("read_exact header failed: {}", e));
            }
        }

        let payload_len = u32::from_le_bytes(hdr_buf[0..4].try_into().unwrap()) as usize;
        let msg_type = u16::from_le_bytes(hdr_buf[4..6].try_into().unwrap());
        let proto_ver = u16::from_le_bytes(hdr_buf[6..8].try_into().unwrap());
        let req_id = u64::from_le_bytes(hdr_buf[8..16].try_into().unwrap());

        if proto_ver != PROTO_VER {
            return Err(format!("unsupported protocol version {}", proto_ver));
        }
        if payload_len > 16 * 1024 * 1024 {
            return Err(format!("payload_len {} exceeds 16 MiB cap", payload_len));
        }

        let mut payload = vec![0u8; payload_len];
        if payload_len > 0 {
            stream.set_read_timeout(Some(std::time::Duration::from_secs(5)))
                .map_err(|e| e.to_string())?;
            stream.read_exact(&mut payload).map_err(|e| format!("read payload failed: {}", e))?;
        }
        let json_str = String::from_utf8(payload).map_err(|e| format!("invalid utf8: {}", e))?;
        Ok(Some((msg_type, req_id, json_str)))
    }
}

impl SimTransport for UdsShmServer {
    fn register_slot(
        &mut self,
        agent_id: &str,
        sensor_id: &str,
        dtype: u32,
        shape: [u32; 4],
        ndim: u32,
    ) -> Result<(usize, u64, u64), String> {
        let ndim = ndim.clamp(1, 4);
        // Check if already registered (idempotent re-register on same shape)
        for idx in 0..self.num_slots {
            let meta = *self.slot_meta_mut(idx);
            let a_end = meta.agent_id.iter().position(|&b| b == 0).unwrap_or(32);
            let s_end = meta.sensor_id.iter().position(|&b| b == 0).unwrap_or(32);
            let cur_a = std::str::from_utf8(&meta.agent_id[..a_end]).unwrap_or("");
            let cur_s = std::str::from_utf8(&meta.sensor_id[..s_end]).unwrap_or("");
            if cur_a == agent_id && cur_s == sensor_id {
                // Clients may cache the slot header and retain zero-copy views.
                // A different layout requires a new sensor ID or session.
                let rank = ndim as usize;
                if meta.dtype != dtype || meta.ndim != ndim || meta.shape[..rank] != shape[..rank] {
                    return Err(format!("SHM layout changed for {agent_id}/{sensor_id}"));
                }
                return Ok((idx, meta.offset, meta.byte_size));
            }
        }

        if self.num_slots >= self.max_slots {
            return Err("SHM slot table full".into());
        }

        let mut elems: usize = 1;
        for i in 0..(ndim as usize) {
            elems = elems.saturating_mul(shape[i].max(1) as usize);
        }
        let byte_size = elems.saturating_mul(dtype_elem_bytes(dtype));
        let offset = align_up(self.next_data_offset, 64);
        if offset + byte_size > self.shm_bytes {
            return Err(format!(
                "SHM out of memory: need {} + {} > {}",
                offset, byte_size, self.shm_bytes
            ));
        }

        let idx = self.num_slots;
        let meta = self.slot_meta_mut(idx);
        write_fixed_cstr(&mut meta.agent_id, agent_id);
        write_fixed_cstr(&mut meta.sensor_id, sensor_id);
        meta.dtype = dtype;
        meta.ndim = ndim;
        meta.shape = shape;
        meta.offset = offset as u64;
        meta.byte_size = byte_size as u64;
        meta.seq_id = 0;
        meta.sim_time_ns = 0;

        self.num_slots += 1;
        self.next_data_offset = offset + byte_size;
        fence(Ordering::Release);
        self.header_mut().num_slots = self.num_slots as u32;

        Ok((idx, offset as u64, byte_size as u64))
    }

    fn slot_mut_ptr(&mut self, slot_idx: usize) -> Option<*mut u8> {
        if slot_idx >= self.num_slots {
            return None;
        }
        let off = self.slot_meta_mut(slot_idx).offset as usize;
        unsafe { Some(self.shm_ptr.add(off)) }
    }

    fn commit_slot(&mut self, slot_idx: usize, seq_id: u64, sim_time_ns: u64) -> Result<(), String> {
        if slot_idx >= self.num_slots {
            return Err("invalid slot_idx".into());
        }
        fence(Ordering::Release);
        let meta = self.slot_meta_mut(slot_idx);
        meta.sim_time_ns = sim_time_ns;
        meta.seq_id = seq_id;
        fence(Ordering::SeqCst);
        Ok(())
    }

    fn poll_command(&mut self, timeout_ms: i32) -> Result<Option<(u16, u64, String)>, String> {
        self.poll_command_with_timeout(timeout_ms)
    }

    fn send_reply(&mut self, msg_type: u16, req_id: u64, json_payload: &str) -> Result<(), String> {
        let stream = self.client.as_mut().ok_or_else(|| "no connected client".to_string())?;
        let bytes = json_payload.as_bytes();
        let mut hdr = [0u8; 16];
        hdr[0..4].copy_from_slice(&(bytes.len() as u32).to_le_bytes());
        hdr[4..6].copy_from_slice(&msg_type.to_le_bytes());
        hdr[6..8].copy_from_slice(&PROTO_VER.to_le_bytes());
        hdr[8..16].copy_from_slice(&req_id.to_le_bytes());
        stream.write_all(&hdr).map_err(|e| format!("write reply hdr failed: {}", e))?;
        if !bytes.is_empty() {
            stream.write_all(bytes).map_err(|e| format!("write reply body failed: {}", e))?;
        }
        stream.flush().map_err(|e| format!("flush reply failed: {}", e))?;
        Ok(())
    }
}

impl Drop for UdsShmServer {
    fn drop(&mut self) {
        unsafe {
            if !self.shm_ptr.is_null() {
                let hdr = &mut *(self.shm_ptr as *mut ShmHeader);
                hdr.session_state = 0;
                libc::munmap(self.shm_ptr as *mut libc::c_void, self.shm_bytes);
            }
            if self.shm_fd >= 0 {
                libc::close(self.shm_fd);
            }
            libc::shm_unlink(self.shm_name.as_ptr());
        }
        let _ = std::fs::remove_file(&self.sock_path);
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn sensor_slot_layout_is_stable_for_the_session() {
        let sid = format!("water_slot_{}", std::process::id());
        let mut server = UdsShmServer::create(&sid, 0, 8).unwrap();
        let layers = [9, 64, 128, 1];
        let bgra = [64, 128, 4, 1];
        let first = server.register_slot("rov0", "camera", 1, layers, 3).unwrap();
        server.commit_slot(first.0, 12, 1000).unwrap();
        // Replacing a diagnostic camera with a shorter display frame, equal
        // byte sizes but different layouts, or a different rank is unsafe.
        for (dtype, shape, rank) in [
            (0, bgra, 3),
            (3, layers, 3),
            (1, [9, 128, 64, 1], 3),
            (1, layers, 4),
        ] {
            assert!(server.register_slot("rov0", "camera", dtype, shape, rank).is_err());
        }
        assert_eq!(server.num_slots, 1);
        let again = server.register_slot("rov0", "camera", 1, layers, 3).unwrap();
        assert_eq!(again, first);
        assert_eq!(server.slot_meta_mut(first.0).seq_id, 12);
        let view = server.register_slot("rov0", "view", 0, bgra, 3).unwrap();
        assert_ne!(view.0, first.0);
        assert_eq!(view.2, 64 * 128 * 4);
        assert!(server.register_slot("rov0", "view", 0, [128, 64, 4, 1], 3).is_err());
    }
}
