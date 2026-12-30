#!/usr/bin/env python3
"""Live MarisSim UE 5.9 -> ROS 2 Jazzy 12-Topic Bridge (0% HoloOcean)."""

from __future__ import annotations

import argparse
import os
from pathlib import Path
import sys
import time

os.environ.setdefault("DISPLAY", ":1")

import numpy as np
import rclpy
from geometry_msgs.msg import PoseStamped, TwistWithCovarianceStamped
from rclpy.executors import SingleThreadedExecutor
from rclpy.node import Node
from sensor_msgs.msg import CameraInfo, Image, Imu
from std_msgs.msg import Float32

MARIS_ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(MARIS_ROOT / "python"))

from marissim import MarisEnv  # noqa: E402
from tools.export_calibration import compute_pinhole_intrinsics  # noqa: E402


class MarisRos2Bridge(Node):
    """Publishes synchronized stereo RGB, LF/HF FLS, semantic GT, IMU, DVL, Depth, USBL & Pose GT."""

    def __init__(self, args: argparse.Namespace) -> None:
        super().__init__("marissim_ros2_bridge")
        self.args = args
        ns = f"/marissim/{args.agent_id}"

        self.pub_cam_l = self.create_publisher(Image, f"{ns}/cam_left/image_raw", 10)
        self.pub_info_l = self.create_publisher(CameraInfo, f"{ns}/cam_left/camera_info", 10)
        self.pub_cam_r = self.create_publisher(Image, f"{ns}/cam_right/image_raw", 10)
        self.pub_info_r = self.create_publisher(CameraInfo, f"{ns}/cam_right/camera_info", 10)
        self.pub_fls_lf = self.create_publisher(Image, f"{ns}/fls_lf/polar", 10)
        self.pub_fls_sem = self.create_publisher(Image, f"{ns}/fls_lf/semantic", 10)
        self.pub_fls_hf = self.create_publisher(Image, f"{ns}/fls_hf/polar", 10)
        self.pub_imu = self.create_publisher(Imu, f"{ns}/imu/data", 10)
        self.pub_dvl = self.create_publisher(TwistWithCovarianceStamped, f"{ns}/dvl/twist", 10)
        self.pub_depth = self.create_publisher(Float32, f"{ns}/depth", 10)
        self.pub_usbl = self.create_publisher(PoseStamped, f"{ns}/usbl/pose", 10)
        self.pub_gt = self.create_publisher(PoseStamped, f"{ns}/gt/pose", 10)

        self.intr = compute_pinhole_intrinsics(512, 512, 90.0)
        self.env = MarisEnv(ue_map=args.ue_map)
        sensors = [
            {"type": "UnderwaterCamera", "id": "rgb_left", "offset_m": [0.24, 0.06, 0.04], "width": 512, "height": 512},
            {"type": "UnderwaterCamera", "id": "rgb_right", "offset_m": [0.24, -0.06, 0.04], "width": 512, "height": 512},
            {
                "type": "OptiXFLSSonar",
                "id": "fls_lf",
                "offset_m": [0.25, 0.0, -0.02],
                "mode": "LF",
                "backend": "ELEMENT_HQ",
                "range_bins": 512,
                "azimuth_bins": 512,
                "range_max_m": 15.0,
                "output_gt": True,
                "output_decomp": True,
                "output_range_normal": True,
            },
            {
                "type": "OptiXFLSSonar",
                "id": "fls_hf",
                "offset_m": [0.25, 0.0, -0.02],
                "mode": "HF",
                "backend": "ELEMENT_HQ",
                "range_bins": 512,
                "azimuth_bins": 512,
                "range_max_m": 10.0,
            },
        ]
        self.env.spawn_vehicle(
            agent_id=args.agent_id,
            vehicle_config=f"vehicles/bluerov2_{args.vehicle}.json",
            pose=[-4.2, 0.0, -2.5, 0.0, 0.0, 0.0],
            sensors=sensors,
        )
        self.env.set_water_clarity(args.clarity)
        for _ in range(6):
            self.env.step()

    def _make_cam_info(self, stamp, frame_id: str, tx: float = 0.0) -> CameraInfo:
        msg = CameraInfo()
        msg.header.stamp = stamp
        msg.header.frame_id = frame_id
        msg.width = 512
        msg.height = 512
        msg.distortion_model = "plumb_bob"
        msg.d = [0.0, 0.0, 0.0, 0.0, 0.0]
        msg.k = list(self.intr["K"])
        msg.r = list(self.intr["R"])
        p = list(self.intr["P"])
        p[3] = float(tx)
        msg.p = p
        return msg

    @staticmethod
    def _make_image(stamp, frame_id: str, encoding: str, arr: np.ndarray) -> Image:
        msg = Image()
        msg.header.stamp = stamp
        msg.header.frame_id = frame_id
        msg.height = int(arr.shape[0])
        msg.width = int(arr.shape[1])
        msg.encoding = encoding
        msg.is_bigendian = 0
        c_arr = np.ascontiguousarray(arr)
        msg.step = int(c_arr.strides[0])
        msg.data = c_arr.tobytes()
        return msg

    def step_and_publish(self, thrusters: list[float] | None = None) -> dict:
        aid = self.args.agent_id
        st = self.env.step(thrusters={aid: thrusters or [0.0] * (6 if self.args.vehicle == "standard_6t" else 8)})
        tel = st["agents"][aid]
        stamp = self.get_clock().now().to_msg()

        rgb_l = np.ascontiguousarray(tel["rgb_left"], dtype=np.uint8)
        rgb_r = np.ascontiguousarray(tel["rgb_right"], dtype=np.uint8)
        self.pub_cam_l.publish(self._make_image(stamp, "cam_left", "rgb8", rgb_l))
        self.pub_info_l.publish(self._make_cam_info(stamp, "cam_left", 0.0))
        self.pub_cam_r.publish(self._make_image(stamp, "cam_right", "rgb8", rgb_r))
        self.pub_info_r.publish(self._make_cam_info(stamp, "cam_right", -self.intr["intrinsics"][0] * 0.12))

        fls_lf = tel["fls_lf"]
        fls_hf = tel["fls_hf"]
        self.pub_fls_lf.publish(self._make_image(stamp, "fls_link", "32FC1", np.asarray(fls_lf[0], dtype=np.float32)))
        self.pub_fls_sem.publish(self._make_image(stamp, "fls_link", "mono8", np.clip(fls_lf[1], 0, 255).astype(np.uint8)))
        self.pub_fls_hf.publish(self._make_image(stamp, "fls_link", "32FC1", np.asarray(fls_hf[0], dtype=np.float32)))

        imu_msg = Imu()
        imu_msg.header.stamp = stamp
        imu_msg.header.frame_id = "imu_link"
        a = tel["imu"]["accel_mps2"]
        g = tel["imu"]["gyro_rps"]
        imu_msg.linear_acceleration.x, imu_msg.linear_acceleration.y, imu_msg.linear_acceleration.z = float(a[0]), float(a[1]), float(a[2])
        imu_msg.angular_velocity.x, imu_msg.angular_velocity.y, imu_msg.angular_velocity.z = float(g[0]), float(g[1]), float(g[2])
        self.pub_imu.publish(imu_msg)

        dvl_msg = TwistWithCovarianceStamped()
        dvl_msg.header.stamp = stamp
        dvl_msg.header.frame_id = "dvl_link"
        v = tel["dvl"]["vel_body_mps"]
        dvl_msg.twist.twist.linear.x, dvl_msg.twist.twist.linear.y, dvl_msg.twist.twist.linear.z = float(v[0]), float(v[1]), float(v[2])
        self.pub_dvl.publish(dvl_msg)

        d_msg = Float32()
        d_msg.data = float(tel["depth"]["depth_m"])
        self.pub_depth.publish(d_msg)

        gt_msg = PoseStamped()
        gt_msg.header.stamp = stamp
        gt_msg.header.frame_id = "map"
        p = tel["gt_pos_m"]
        q = tel["gt_quat_xyzw"]
        gt_msg.pose.position.x, gt_msg.pose.position.y, gt_msg.pose.position.z = float(p[0]), float(p[1]), float(p[2])
        gt_msg.pose.orientation.x, gt_msg.pose.orientation.y, gt_msg.pose.orientation.z, gt_msg.pose.orientation.w = (
            float(q[0]), float(q[1]), float(q[2]), float(q[3])
        )
        self.pub_gt.publish(gt_msg)

        if "usbl" in tel and tel["usbl"].get("valid", False):
            up = tel["usbl"]["pos_m"]
            usbl_msg = PoseStamped()
            usbl_msg.header.stamp = stamp
            usbl_msg.header.frame_id = "map"
            usbl_msg.pose.position.x, usbl_msg.pose.position.y, usbl_msg.pose.position.z = float(up[0]), float(up[1]), float(up[2])
            usbl_msg.pose.orientation.w = 1.0
            self.pub_usbl.publish(usbl_msg)

        return tel

    def close(self) -> None:
        self.env.close()
        self.destroy_node()


def run_self_test(args: argparse.Namespace) -> int:
    rclpy.init()
    bridge = MarisRos2Bridge(args)
    probe = rclpy.create_node("marissim_ros2_probe")
    received: dict[str, int] = {}
    ns = f"/marissim/{args.agent_id}"

    topics = [
        (f"{ns}/cam_left/image_raw", Image),
        (f"{ns}/cam_left/camera_info", CameraInfo),
        (f"{ns}/cam_right/image_raw", Image),
        (f"{ns}/cam_right/camera_info", CameraInfo),
        (f"{ns}/fls_lf/polar", Image),
        (f"{ns}/fls_lf/semantic", Image),
        (f"{ns}/fls_hf/polar", Image),
        (f"{ns}/imu/data", Imu),
        (f"{ns}/dvl/twist", TwistWithCovarianceStamped),
        (f"{ns}/depth", Float32),
        (f"{ns}/usbl/pose", PoseStamped),
        (f"{ns}/gt/pose", PoseStamped),
    ]
    subs = [
        probe.create_subscription(t_cls, t_name, lambda _m, n=t_name: received.__setitem__(n, received.get(n, 0) + 1), 10)
        for t_name, t_cls in topics
    ]
    executor = SingleThreadedExecutor()
    executor.add_node(bridge)
    executor.add_node(probe)
    try:
        last_tel = None
        for _ in range(10):
            last_tel = bridge.step_and_publish([0.5, 0.5, 0.5, 0.5, 0.0, 0.0, 0.0, 0.0])
            for _ in range(15):
                executor.spin_once(timeout_sec=0.002)
        t_drain = time.monotonic() + 0.5
        while time.monotonic() < t_drain and len(received) < len(topics):
            executor.spin_once(timeout_sec=0.02)
        for t_name, _ in topics:
            assert received.get(t_name, 0) >= 1, f"Missing ROS 2 topic {t_name}: {received}"
        assert last_tel is not None
        print(
            f"[MarisSim ROS 2 Jazzy Bridge Self-Test PASSED] {len(topics)}/{len(topics)} topics OK | "
            f"rgb_l={last_tel['rgb_left'].shape}, lf_max={float(last_tel['fls_lf'][0].max()):.2f}, "
            f"hf_max={float(last_tel['fls_hf'][0].max()):.2f}"
        )
        return 0
    finally:
        for s in subs:
            probe.destroy_subscription(s)
        executor.shutdown()
        probe.destroy_node()
        bridge.close()
        rclpy.shutdown()


def parse_args() -> argparse.Namespace:
    p = argparse.ArgumentParser(description="Live MarisSim UE 5.9 -> ROS 2 Jazzy Bridge")
    p.add_argument("--ue-map", default="/UEAcousticBridge/Maps/CalibrationPool")
    p.add_argument("--agent-id", default="rov0")
    p.add_argument("--vehicle", choices=["heavy_8t", "standard_6t"], default="heavy_8t")
    p.add_argument("--clarity", default="PoolClear")
    p.add_argument("--hz", type=float, default=20.0)
    p.add_argument("--self-test", action="store_true")
    return p.parse_args()


def main() -> int:
    args = parse_args()
    if args.self_test:
        return run_self_test(args)

    rclpy.init()
    bridge = MarisRos2Bridge(args)
    dt = 1.0 / max(1.0, args.hz)
    try:
        while rclpy.ok():
            t0 = time.monotonic()
            bridge.step_and_publish()
            rclpy.spin_once(bridge, timeout_sec=0.005)
            rem = dt - (time.monotonic() - t0)
            if rem > 0.0:
                time.sleep(rem)
    except KeyboardInterrupt:
        pass
    finally:
        bridge.close()
        rclpy.shutdown()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
