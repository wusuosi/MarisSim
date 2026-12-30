pub mod hydro;
pub mod ipc;
pub mod sensor_models;

use std::ffi::{c_char, c_void, CStr, CString};
use std::panic::{catch_unwind, AssertUnwindSafe};
use std::ptr;
use std::slice;

use crate::hydro::FossenHydroSolver;
use crate::ipc::{SimTransport, UdsShmServer};
use crate::sensor_models::SensorNoiseEngine;

pub struct MarisIpcServerOpaque {
    inner: UdsShmServer,
}

pub struct MarisHydroOpaque {
    inner: FossenHydroSolver,
}

pub struct MarisNoiseOpaque {
    inner: SensorNoiseEngine,
}

#[no_mangle]
pub extern "C" fn maris_runtime_api_version() -> u32 {
    1
}

#[no_mangle]
pub extern "C" fn maris_ipc_server_create(
    session_id: *const c_char,
    shm_bytes: u64,
    max_slots: u32,
) -> *mut MarisIpcServerOpaque {
    if session_id.is_null() {
        return ptr::null_mut();
    }
    let res = catch_unwind(|| {
        let sid = unsafe { CStr::from_ptr(session_id) }.to_str().ok()?;
        let srv = UdsShmServer::create(sid, shm_bytes as usize, max_slots as usize).ok()?;
        Some(Box::into_raw(Box::new(MarisIpcServerOpaque { inner: srv })))
    });
    res.ok().flatten().unwrap_or(ptr::null_mut())
}

#[no_mangle]
pub extern "C" fn maris_ipc_server_destroy(h: *mut MarisIpcServerOpaque) {
    if !h.is_null() {
        let _ = catch_unwind(AssertUnwindSafe(|| unsafe {
            drop(Box::from_raw(h));
        }));
    }
}

#[no_mangle]
pub extern "C" fn maris_ipc_server_register_slot(
    h: *mut MarisIpcServerOpaque,
    agent_id: *const c_char,
    sensor_id: *const c_char,
    dtype: u32,
    ndim: u32,
    shape4: *const u32,
    out_offset: *mut u64,
    out_byte_size: *mut u64,
) -> i32 {
    if h.is_null() || agent_id.is_null() || sensor_id.is_null() || shape4.is_null() {
        return -1;
    }
    let res = catch_unwind(AssertUnwindSafe(|| unsafe {
        let srv = &mut (*h).inner;
        let a = CStr::from_ptr(agent_id).to_str().ok()?;
        let s = CStr::from_ptr(sensor_id).to_str().ok()?;
        let sh = slice::from_raw_parts(shape4, 4);
        let shape = [sh[0], sh[1], sh[2], sh[3]];
        let (idx, off, bsz) = srv.register_slot(a, s, dtype, shape, ndim).ok()?;
        if !out_offset.is_null() {
            *out_offset = off;
        }
        if !out_byte_size.is_null() {
            *out_byte_size = bsz;
        }
        Some(idx as i32)
    }));
    res.ok().flatten().unwrap_or(-1)
}

#[no_mangle]
pub extern "C" fn maris_ipc_server_slot_ptr(
    h: *mut MarisIpcServerOpaque,
    slot_idx: i32,
) -> *mut c_void {
    if h.is_null() || slot_idx < 0 {
        return ptr::null_mut();
    }
    let res = catch_unwind(AssertUnwindSafe(|| unsafe {
        (*h).inner
            .slot_mut_ptr(slot_idx as usize)
            .map(|p| p as *mut c_void)
            .unwrap_or(ptr::null_mut())
    }));
    res.unwrap_or(ptr::null_mut())
}

#[no_mangle]
pub extern "C" fn maris_ipc_server_commit_slot(
    h: *mut MarisIpcServerOpaque,
    slot_idx: i32,
    seq_id: u64,
    sim_time_ns: u64,
) -> i32 {
    if h.is_null() || slot_idx < 0 {
        return -1;
    }
    let res = catch_unwind(AssertUnwindSafe(|| unsafe {
        match (*h).inner.commit_slot(slot_idx as usize, seq_id, sim_time_ns) {
            Ok(()) => 0,
            Err(_) => -1,
        }
    }));
    res.unwrap_or(-1)
}

#[no_mangle]
pub extern "C" fn maris_ipc_server_poll_command(
    h: *mut MarisIpcServerOpaque,
    timeout_ms: i32,
    out_msg_type: *mut u16,
    out_req_id: *mut u64,
    out_json_buf: *mut c_char,
    json_buf_cap: u32,
) -> i32 {
    if h.is_null() || out_msg_type.is_null() || out_req_id.is_null() || out_json_buf.is_null() || json_buf_cap == 0 {
        return -1;
    }
    let res = catch_unwind(AssertUnwindSafe(|| unsafe {
        match (*h).inner.poll_command(timeout_ms) {
            Ok(Some((msg_type, req_id, json))) => {
                *out_msg_type = msg_type;
                *out_req_id = req_id;
                let cstr = match CString::new(json) {
                    Ok(c) => c,
                    Err(_) => return -1,
                };
                let bytes = cstr.as_bytes_with_nul();
                if bytes.len() > json_buf_cap as usize {
                    return -1;
                }
                ptr::copy_nonoverlapping(bytes.as_ptr(), out_json_buf as *mut u8, bytes.len());
                1
            }
            Ok(None) => 0,
            Err(_) => -1,
        }
    }));
    res.unwrap_or(-1)
}

#[no_mangle]
pub extern "C" fn maris_ipc_server_send_reply(
    h: *mut MarisIpcServerOpaque,
    msg_type: u16,
    req_id: u64,
    json_payload: *const c_char,
) -> i32 {
    if h.is_null() || json_payload.is_null() {
        return -1;
    }
    let res = catch_unwind(AssertUnwindSafe(|| unsafe {
        let s = match CStr::from_ptr(json_payload).to_str() {
            Ok(v) => v,
            Err(_) => return -1,
        };
        match (*h).inner.send_reply(msg_type, req_id, s) {
            Ok(()) => 0,
            Err(_) => -1,
        }
    }));
    res.unwrap_or(-1)
}

#[no_mangle]
pub extern "C" fn maris_hydro_create_from_json(vehicle_json: *const c_char) -> *mut MarisHydroOpaque {
    if vehicle_json.is_null() {
        return ptr::null_mut();
    }
    let res = catch_unwind(|| unsafe {
        let s = CStr::from_ptr(vehicle_json).to_str().ok()?;
        let solver = FossenHydroSolver::from_json(s).ok()?;
        Some(Box::into_raw(Box::new(MarisHydroOpaque { inner: solver })))
    });
    res.ok().flatten().unwrap_or(ptr::null_mut())
}

#[no_mangle]
pub extern "C" fn maris_hydro_destroy(h: *mut MarisHydroOpaque) {
    if !h.is_null() {
        let _ = catch_unwind(AssertUnwindSafe(|| unsafe {
            drop(Box::from_raw(h));
        }));
    }
}

#[no_mangle]
pub extern "C" fn maris_hydro_reset(h: *mut MarisHydroOpaque) {
    if !h.is_null() {
        let _ = catch_unwind(AssertUnwindSafe(|| unsafe {
            (*h).inner.reset();
        }));
    }
}

#[no_mangle]
pub extern "C" fn maris_hydro_compute_wrench(
    h: *mut MarisHydroOpaque,
    state16: *const f64,
    thruster_cmds: *const f64,
    num_thrusters: u32,
    dt: f64,
    out_world_wrench6: *mut f64,
) -> i32 {
    if h.is_null() || state16.is_null() || out_world_wrench6.is_null() {
        return -1;
    }
    let res = catch_unwind(AssertUnwindSafe(|| unsafe {
        let st_slice = slice::from_raw_parts(state16, 16);
        let mut st = [0.0f64; 16];
        st.copy_from_slice(st_slice);
        let cmds = if thruster_cmds.is_null() || num_thrusters == 0 {
            &[]
        } else {
            slice::from_raw_parts(thruster_cmds, num_thrusters as usize)
        };
        let out = (*h).inner.compute_wrench(&st, cmds, dt);
        slice::from_raw_parts_mut(out_world_wrench6, 6).copy_from_slice(&out);
        0
    }));
    res.unwrap_or(-1)
}

#[no_mangle]
pub extern "C" fn maris_sensor_noise_create(seed: u64) -> *mut MarisNoiseOpaque {
    Box::into_raw(Box::new(MarisNoiseOpaque {
        inner: SensorNoiseEngine::new(seed),
    }))
}

#[no_mangle]
pub extern "C" fn maris_sensor_noise_destroy(h: *mut MarisNoiseOpaque) {
    if !h.is_null() {
        let _ = catch_unwind(AssertUnwindSafe(|| unsafe {
            drop(Box::from_raw(h));
        }));
    }
}

#[no_mangle]
pub extern "C" fn maris_sensor_noise_imu(
    h: *mut MarisNoiseOpaque,
    true_accel3: *const f64,
    true_gyro3: *const f64,
    dt: f64,
    accel_noise_std: f64,
    gyro_noise_std: f64,
    accel_bias_rw: f64,
    gyro_bias_rw: f64,
    out_accel3: *mut f64,
    out_gyro3: *mut f64,
) -> i32 {
    if h.is_null() || true_accel3.is_null() || true_gyro3.is_null() || out_accel3.is_null() || out_gyro3.is_null() {
        return -1;
    }
    unsafe {
        let ta = slice::from_raw_parts(true_accel3, 3);
        let tg = slice::from_raw_parts(true_gyro3, 3);
        let (oa, og) = (*h).inner.sample_imu(
            [ta[0], ta[1], ta[2]],
            [tg[0], tg[1], tg[2]],
            dt,
            accel_noise_std,
            gyro_noise_std,
            accel_bias_rw,
            gyro_bias_rw,
        );
        slice::from_raw_parts_mut(out_accel3, 3).copy_from_slice(&oa);
        slice::from_raw_parts_mut(out_gyro3, 3).copy_from_slice(&og);
    }
    0
}

#[no_mangle]
pub extern "C" fn maris_sensor_noise_dvl(
    h: *mut MarisNoiseOpaque,
    true_vel_body3: *const f64,
    true_alt_m: f64,
    roll_rad: f64,
    pitch_rad: f64,
    turbidity_backscatter: f64,
    max_range_m: f64,
    vel_noise_std: f64,
    out_vel_body3: *mut f64,
    out_alt_m: *mut f64,
    out_valid: *mut i32,
) -> i32 {
    if h.is_null() || true_vel_body3.is_null() || out_vel_body3.is_null() || out_alt_m.is_null() || out_valid.is_null() {
        return -1;
    }
    unsafe {
        let tv = slice::from_raw_parts(true_vel_body3, 3);
        let (ov, alt, valid) = (*h).inner.sample_dvl(
            [tv[0], tv[1], tv[2]],
            true_alt_m,
            roll_rad,
            pitch_rad,
            turbidity_backscatter,
            max_range_m,
            vel_noise_std,
        );
        slice::from_raw_parts_mut(out_vel_body3, 3).copy_from_slice(&ov);
        *out_alt_m = alt;
        *out_valid = if valid { 1 } else { 0 };
    }
    0
}

#[no_mangle]
pub extern "C" fn maris_sensor_noise_depth(
    h: *mut MarisNoiseOpaque,
    true_depth_m: f64,
    noise_std_m: f64,
    out_depth_m: *mut f64,
) -> i32 {
    if h.is_null() || out_depth_m.is_null() {
        return -1;
    }
    unsafe {
        *out_depth_m = (*h).inner.sample_depth(true_depth_m, noise_std_m);
    }
    0
}

#[no_mangle]
pub extern "C" fn maris_sensor_noise_usbl(
    h: *mut MarisNoiseOpaque,
    true_pos_world3: *const f64,
    noise_std_m: f64,
    dropout_prob: f64,
    outlier_prob: f64,
    outlier_scale_m: f64,
    out_pos_world3: *mut f64,
    out_valid: *mut i32,
) -> i32 {
    if h.is_null() || true_pos_world3.is_null() || out_pos_world3.is_null() || out_valid.is_null() {
        return -1;
    }
    unsafe {
        let tp = slice::from_raw_parts(true_pos_world3, 3);
        let (op, valid) = (*h).inner.sample_usbl(
            [tp[0], tp[1], tp[2]],
            noise_std_m,
            dropout_prob,
            outlier_prob,
            outlier_scale_m,
        );
        slice::from_raw_parts_mut(out_pos_world3, 3).copy_from_slice(&op);
        *out_valid = if valid { 1 } else { 0 };
    }
    0
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::ipc::{ShmHeader, ShmSlotMeta};
    use std::io::{Read, Write};
    use std::os::unix::net::UnixStream;

    #[test]
    fn test_fossen_bluerov2_heavy_and_standard() {
        let heavy_json = include_str!("../../configs/vehicles/bluerov2_heavy_8t.json");
        let std_json = include_str!("../../configs/vehicles/bluerov2_standard_6t.json");

        let mut heavy = FossenHydroSolver::from_json(heavy_json).expect("heavy json");
        let mut standard = FossenHydroSolver::from_json(std_json).expect("std json");

        // Submerged at z = -2.0 m, zero velocity, forward surge thrusters [1, 1, 1, 1, 0, 0, 0, 0]
        let state = [0.0, 0.0, -2.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0];
        let mut w_h = [0.0; 6];
        for _ in 0..20 {
            w_h = heavy.compute_wrench(&state, &[1.0, 1.0, 1.0, 1.0, 0.0, 0.0, 0.0, 0.0], 0.02);
        }
        // Vectored 45 deg horizontal thrusters produce > 80 N forward surge and positive net buoyancy (~114.8 N)
        assert!(w_h[0] > 80.0, "expected surge > 80 N, got {}", w_h[0]);
        assert!(w_h[1].abs() < 1e-6, "expected zero net sway, got {}", w_h[1]);
        assert!((w_h[2] - 114.8).abs() < 1.0, "expected buoyancy ~114.8 N, got {}", w_h[2]);

        let w_s = standard.compute_wrench(&state, &[1.0, 1.0, 1.0, 1.0, 0.0, 0.0], 0.05);
        assert!(w_s[0] > 40.0);
    }

    #[test]
    fn test_sensor_noise_models() {
        let mut eng = SensorNoiseEngine::new(12345);
        let (a, g) = eng.sample_imu([0.0, 0.0, 9.81], [0.0, 0.0, 0.0], 0.02, 0.02, 0.005, 1e-4, 1e-5);
        assert!((a[2] - 9.81).abs() < 0.5);
        assert!(g[0].abs() < 0.1);

        let (v_ok, alt_ok, ok) = eng.sample_dvl([0.5, 0.0, 0.0], 3.0, 0.0, 0.0, 0.001, 50.0, 0.01);
        assert!(ok && (v_ok[0] - 0.5).abs() < 0.2 && (alt_ok - 3.0).abs() < 0.2);

        let (_, _, lost) = eng.sample_dvl([0.5, 0.0, 0.0], 65.0, 0.0, 0.0, 0.001, 50.0, 0.01);
        assert!(!lost);

        let (p_usbl, u_ok) = eng.sample_usbl([1.0, -2.0, -3.0], 0.2, 0.0, 0.0, 0.0);
        assert!(u_ok && (p_usbl[0] - 1.0).abs() < 2.0);
    }

    #[test]
    fn test_uds_shm_loopback() {
        let sid = format!("unit_{}", std::process::id());
        let mut srv = UdsShmServer::create(&sid, 1024 * 1024, 16).expect("create srv");
        let (slot_idx, off, bsz) = srv.register_slot("rov0", "fls", 1, [2, 4, 1, 1], 2).expect("slot");
        assert_eq!(slot_idx, 0);
        assert_eq!(bsz, 32);

        let ptr = srv.slot_mut_ptr(slot_idx).unwrap() as *mut f32;
        unsafe {
            for i in 0..8 {
                *ptr.add(i) = (i as f32) * 1.5;
            }
        }
        srv.commit_slot(slot_idx, 7, 123456).unwrap();

        // Client UDS thread sends Step and reads Ack
        let sock_path = format!("/tmp/marissim_ctrl_{}.sock", sid);
        let handle = std::thread::spawn(move || {
            let mut cli = UnixStream::connect(sock_path).unwrap();
            let body = br#"{"cmd":"step","dt":0.02}"#;
            let mut hdr = [0u8; 16];
            hdr[0..4].copy_from_slice(&(body.len() as u32).to_le_bytes());
            hdr[4..6].copy_from_slice(&9u16.to_le_bytes());
            hdr[6..8].copy_from_slice(&1u16.to_le_bytes());
            hdr[8..16].copy_from_slice(&42u64.to_le_bytes());
            cli.write_all(&hdr).unwrap();
            cli.write_all(body).unwrap();

            let mut rhdr = [0u8; 16];
            cli.read_exact(&mut rhdr).unwrap();
            let rlen = u32::from_le_bytes(rhdr[0..4].try_into().unwrap()) as usize;
            let rtype = u16::from_le_bytes(rhdr[4..6].try_into().unwrap());
            let rreq = u64::from_le_bytes(rhdr[8..16].try_into().unwrap());
            let mut rbody = vec![0u8; rlen];
            cli.read_exact(&mut rbody).unwrap();
            (rtype, rreq, String::from_utf8(rbody).unwrap())
        });

        let cmd = srv.poll_command(1000).unwrap().expect("command");
        assert_eq!(cmd.0, 9);
        assert_eq!(cmd.1, 42);
        assert!(cmd.2.contains("step"));
        srv.send_reply(100, cmd.1, r#"{"status":"ok"}"#).unwrap();

        let (rtype, rreq, rjson) = handle.join().unwrap();
        assert_eq!(rtype, 100);
        assert_eq!(rreq, 42);
        assert!(rjson.contains("ok"));

        // Verify SHM mmap view from client side
        let shm_name = CString::new(format!("/marissim_shm_{}", sid)).unwrap();
        unsafe {
            let fd = libc::shm_open(shm_name.as_ptr(), libc::O_RDONLY, 0);
            assert!(fd >= 0);
            let m = libc::mmap(ptr::null_mut(), 1024 * 1024, libc::PROT_READ, libc::MAP_SHARED, fd, 0);
            assert_ne!(m, libc::MAP_FAILED);
            let hdr = &*(m as *const ShmHeader);
            assert_eq!(&hdr.magic, b"MRSSHM01");
            assert_eq!(hdr.num_slots, 1);
            let meta = &*((m as *const u8).add(256) as *const ShmSlotMeta);
            assert_eq!(meta.offset, off);
            assert_eq!(meta.seq_id, 7);
            let vals = slice::from_raw_parts((m as *const u8).add(off as usize) as *const f32, 8);
            assert!((vals[3] - 4.5).abs() < 1e-6);
            libc::munmap(m, 1024 * 1024);
            libc::close(fd);
        }
    }
}
