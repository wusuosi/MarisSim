"""Zero-copy UDS + POSIX Shared Memory client for MarisSim."""

from __future__ import annotations

import json
import mmap
import os
import socket
import struct
import time
from dataclasses import dataclass
from typing import Any

import numpy as np

CTRL_HEADER_STRUCT = struct.Struct("<IHHQ")
SHM_HEADER_STRUCT = struct.Struct("<8sIIIIQQII")
SHM_SLOT_STRUCT = struct.Struct("<32s32sII4IQQQQQ")

SHM_MAGIC = b"MRSSHM01"
SHM_HEADER_BYTES = 256
SHM_SLOT_BYTES = 128
PROTO_VER = 1

MSG_HELLO = 1
MSG_SPAWN_VEHICLE = 2
MSG_SET_WATER_CLARITY = 3
MSG_SET_POSE = 4
MSG_SET_THRUSTERS = 5
MSG_SET_LIGHTS = 6
MSG_CONFIGURE_SENSOR = 7
MSG_INJECT_FAULT = 8
MSG_STEP = 9
MSG_RESET = 10
MSG_SHUTDOWN = 11
MSG_SET_OCEAN_CURRENT = 12
MSG_LIST_LEVELS = 13
MSG_LOAD_LEVEL = 14
MSG_ACK_OK = 100
MSG_ACK_ERROR = 101

DTYPE_MAP = {
    0: np.dtype(np.uint8),
    1: np.dtype(np.float32),
    2: np.dtype(np.float64),
    3: np.dtype(np.int32),
}


@dataclass
class ShmSlotInfo:
    index: int
    agent_id: str
    sensor_id: str
    dtype: np.dtype
    shape: tuple[int, ...]
    offset: int
    byte_size: int
    seq_id: int
    sim_time_ns: int


class MarisIpcClient:
    """Connects to Rust maris_runtime UDS + POSIX /dev/shm server."""

    def __init__(self, session_id: str, timeout_s: float = 30.0) -> None:
        self.session_id = session_id
        self.sock_path = f"/tmp/marissim_ctrl_{session_id}.sock"
        self.shm_path = f"/dev/shm/marissim_shm_{session_id}"
        self._req_id = 0
        self._sock: socket.socket | None = None
        self._shm_fd: int | None = None
        self._shm_mm: mmap.mmap | None = None
        self._shm_bytes = 0
        self._slots: dict[tuple[str, str], ShmSlotInfo] = {}
        self.connect(timeout_s=timeout_s)

    def connect(self, timeout_s: float = 30.0) -> None:
        deadline = time.monotonic() + timeout_s
        while time.monotonic() < deadline:
            if os.path.exists(self.sock_path) and os.path.exists(self.shm_path):
                try:
                    sock = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
                    sock.settimeout(15.0)
                    sock.connect(self.sock_path)
                    fd = os.open(self.shm_path, os.O_RDONLY)
                    hdr_raw = os.pread(fd, SHM_HEADER_BYTES, 0)
                    if len(hdr_raw) < SHM_HEADER_BYTES:
                        os.close(fd)
                        sock.close()
                        time.sleep(0.05)
                        continue
                    magic, ver, max_slots, num_slots, _, data_off, total_bytes, state, _ = (
                        SHM_HEADER_STRUCT.unpack_from(hdr_raw, 0)
                    )
                    if magic != SHM_MAGIC or state == 0 or total_bytes < SHM_HEADER_BYTES:
                        os.close(fd)
                        sock.close()
                        time.sleep(0.05)
                        continue
                    mm = mmap.mmap(fd, total_bytes, mmap.MAP_SHARED, mmap.PROT_READ)
                    self._sock = sock
                    self._shm_fd = fd
                    self._shm_mm = mm
                    self._shm_bytes = total_bytes
                    self.refresh_slots()
                    return
                except OSError:
                    time.sleep(0.05)
            else:
                time.sleep(0.05)
        raise TimeoutError(f"Timed out waiting for MarisSim IPC server ({self.sock_path})")

    def refresh_slots(self) -> None:
        if self._shm_mm is None:
            return
        magic, _, max_slots, num_slots, _, _, _, _, _ = SHM_HEADER_STRUCT.unpack_from(self._shm_mm, 0)
        if magic != SHM_MAGIC:
            raise RuntimeError(f"Invalid SHM magic: {magic!r}")
        slots: dict[tuple[str, str], ShmSlotInfo] = {}
        for idx in range(min(num_slots, max_slots)):
            raw = SHM_SLOT_STRUCT.unpack_from(self._shm_mm, SHM_HEADER_BYTES + idx * SHM_SLOT_BYTES)
            agent = raw[0].split(b"\x00", 1)[0].decode("utf-8", errors="ignore")
            sensor = raw[1].split(b"\x00", 1)[0].decode("utf-8", errors="ignore")
            dtype = DTYPE_MAP.get(raw[2], np.dtype(np.float32))
            ndim = max(1, min(4, int(raw[3])))
            shape = tuple(int(raw[4 + i]) for i in range(ndim))
            slots[(agent, sensor)] = ShmSlotInfo(
                index=idx,
                agent_id=agent,
                sensor_id=sensor,
                dtype=dtype,
                shape=shape,
                offset=int(raw[8]),
                byte_size=int(raw[9]),
                seq_id=int(raw[10]),
                sim_time_ns=int(raw[11]),
            )
        self._slots = slots

    def _recv_exact(self, n: int) -> bytes:
        assert self._sock is not None
        chunks = []
        rem = n
        while rem > 0:
            chunk = self._sock.recv(rem)
            if not chunk:
                raise ConnectionError("MarisSim UDS server closed connection")
            chunks.append(chunk)
            rem -= len(chunk)
        return b"".join(chunks)

    def rpc(self, msg_type: int, payload: dict[str, Any] | None = None) -> dict[str, Any]:
        if self._sock is None:
            raise RuntimeError("IPC client is closed")
        self._req_id += 1
        req_id = self._req_id
        body = json.dumps(payload or {}, separators=(",", ":")).encode("utf-8")
        hdr = CTRL_HEADER_STRUCT.pack(len(body), msg_type, PROTO_VER, req_id)
        self._sock.sendall(hdr + body)

        rhdr = self._recv_exact(16)
        rlen, rtype, rver, rreq = CTRL_HEADER_STRUCT.unpack(rhdr)
        if rver != PROTO_VER or rreq != req_id:
            raise RuntimeError(f"Mismatched RPC reply: ver={rver}, req={rreq} vs {req_id}")
        rbody = self._recv_exact(rlen) if rlen > 0 else b"{}"
        data = json.loads(rbody.decode("utf-8"))
        if rtype == MSG_ACK_ERROR:
            raise RuntimeError(f"MarisSim RPC error (msg={msg_type}): {data.get('error', data)}")
        return data

    def read_slot_view(self, agent_id: str, sensor_id: str, copy: bool = False) -> tuple[np.ndarray, int]:
        """Returns (numpy view directly backed by POSIX SHM, seq_id)."""
        if self._shm_mm is None:
            raise RuntimeError("SHM not mapped")
        key = (agent_id, sensor_id)
        if key not in self._slots:
            self.refresh_slots()
        info = self._slots.get(key)
        if info is None:
            raise KeyError(f"SHM slot not found: {key}")
        meta = SHM_SLOT_STRUCT.unpack_from(self._shm_mm, SHM_HEADER_BYTES + info.index * SHM_SLOT_BYTES)
        seq_id = int(meta[10])
        arr = np.ndarray(info.shape, dtype=info.dtype, buffer=self._shm_mm, offset=info.offset)
        return (arr.copy() if copy else arr), seq_id

    def read_all_agent_slots(self, agent_id: str, copy: bool = False) -> dict[str, np.ndarray]:
        self.refresh_slots()
        out: dict[str, np.ndarray] = {}
        for (a_id, s_id), _ in self._slots.items():
            if a_id == agent_id:
                arr, _ = self.read_slot_view(a_id, s_id, copy=copy)
                out[s_id] = arr
        return out

    def close(self) -> None:
        if self._sock is not None:
            try:
                self._sock.close()
            except OSError:
                pass
            self._sock = None
        if self._shm_mm is not None:
            try:
                self._shm_mm.close()
            except OSError:
                pass
            self._shm_mm = None
        if self._shm_fd is not None:
            try:
                os.close(self._shm_fd)
            except OSError:
                pass
            self._shm_fd = None
