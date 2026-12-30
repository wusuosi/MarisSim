use serde::Deserialize;

#[derive(Debug, Clone, Deserialize)]
pub struct ThrusterConfig {
    pub pos_m: [f64; 3],
    pub dir: [f64; 3],
    #[serde(default = "default_pos_thrust")]
    pub max_thrust_pos_n: f64,
    #[serde(default = "default_neg_thrust")]
    pub max_thrust_neg_n: f64,
    #[serde(default = "default_tau")]
    pub time_constant_s: f64,
    #[serde(default = "default_deadzone")]
    pub deadzone: f64,
}

fn default_pos_thrust() -> f64 { 40.0 }
fn default_neg_thrust() -> f64 { 31.0 }
fn default_tau() -> f64 { 0.04 }
fn default_deadzone() -> f64 { 0.02 }

#[derive(Debug, Clone, Deserialize)]
pub struct VehicleHydroConfig {
    pub mass_kg: f64,
    pub buoyancy_n: f64,
    pub inertia_diag_kgm2: [f64; 3],
    pub added_mass_diag: [f64; 6],
    pub linear_damping_diag: [f64; 6],
    pub quadratic_damping_diag: [f64; 6],
    #[serde(default)]
    pub cg_body_m: [f64; 3],
    #[serde(default = "default_cb")]
    pub cb_body_m: [f64; 3],
    #[serde(default = "default_half_h")]
    pub half_height_m: f64,
    #[serde(default)]
    pub water_surface_z_m: f64,
    pub thrusters: Vec<ThrusterConfig>,
}

fn default_cb() -> [f64; 3] { [0.0, 0.0, 0.02] }
fn default_half_h() -> f64 { 0.13 }

pub struct FossenHydroSolver {
    cfg: VehicleHydroConfig,
    thruster_states: Vec<f64>,
}

fn cross(a: [f64; 3], b: [f64; 3]) -> [f64; 3] {
    [
        a[1] * b[2] - a[2] * b[1],
        a[2] * b[0] - a[0] * b[2],
        a[0] * b[1] - a[1] * b[0],
    ]
}

fn normalize3(v: [f64; 3]) -> [f64; 3] {
    let n = (v[0] * v[0] + v[1] * v[1] + v[2] * v[2]).sqrt();
    if n > 1e-12 {
        [v[0] / n, v[1] / n, v[2] / n]
    } else {
        [1.0, 0.0, 0.0]
    }
}

/// Rotate vector by unit quaternion (xyzw) or its transpose.
fn rotate_quat(q: [f64; 4], v: [f64; 3], transpose: bool) -> [f64; 3] {
    let qn = (q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]).sqrt();
    let (x, y, z, w) = if qn > 1e-12 {
        let sign = if transpose { -1.0 } else { 1.0 };
        (sign * q[0] / qn, sign * q[1] / qn, sign * q[2] / qn, q[3] / qn)
    } else {
        (0.0, 0.0, 0.0, 1.0)
    };
    let u = [x, y, z];
    let t = [
        2.0 * (u[1] * v[2] - u[2] * v[1]),
        2.0 * (u[2] * v[0] - u[0] * v[2]),
        2.0 * (u[0] * v[1] - u[1] * v[0]),
    ];
    [
        v[0] + w * t[0] + (u[1] * t[2] - u[2] * t[1]),
        v[1] + w * t[1] + (u[2] * t[0] - u[0] * t[2]),
        v[2] + w * t[2] + (u[0] * t[1] - u[1] * t[0]),
    ]
}

impl FossenHydroSolver {
    pub fn from_json(json_str: &str) -> Result<Self, String> {
        let cfg: VehicleHydroConfig =
            serde_json::from_str(json_str).map_err(|e| format!("invalid vehicle hydro json: {}", e))?;
        let n = cfg.thrusters.len();
        Ok(Self {
            cfg,
            thruster_states: vec![0.0; n],
        })
    }

    pub fn reset(&mut self) {
        self.thruster_states.fill(0.0);
    }

    /// Computes net world-frame wrench excluding gravity (buoyancy + added-mass Coriolis + damping + restoring moments + thrusters).
    pub fn compute_wrench(&mut self, state16: &[f64; 16], cmds: &[f64], dt: f64) -> [f64; 6] {
        let pos = [state16[0], state16[1], state16[2]];
        let quat = [state16[3], state16[4], state16[5], state16[6]];
        let v_world = [state16[7], state16[8], state16[9]];
        let w_world = [state16[10], state16[11], state16[12]];
        let cur_world = [state16[13], state16[14], state16[15]];

        let v_rel_world = [
            v_world[0] - cur_world[0],
            v_world[1] - cur_world[1],
            v_world[2] - cur_world[2],
        ];
        let v_r = rotate_quat(quat, v_rel_world, true);
        let w_b = rotate_quat(quat, w_world, true);

        let hh = self.cfg.half_height_m.max(0.02);
        let submergence = ((self.cfg.water_surface_z_m - pos[2] + hh) / (2.0 * hh)).clamp(0.0, 1.0);

        // Added-mass Coriolis force & torque: C_A(nu_r) * nu_r = [w x (M_a1 v_r), v_r x (M_a1 v_r) + w x (M_a2 w)]
        let ma = &self.cfg.added_mass_diag;
        let p_a = [ma[0] * v_r[0], ma[1] * v_r[1], ma[2] * v_r[2]];
        let l_a = [ma[3] * w_b[0], ma[4] * w_b[1], ma[5] * w_b[2]];
        let ca_f = cross(w_b, p_a);
        let vxpa = cross(v_r, p_a);
        let wxla = cross(w_b, l_a);
        let ca_m = [vxpa[0] + wxla[0], vxpa[1] + wxla[1], vxpa[2] + wxla[2]];

        // Linear + quadratic hydrodynamic damping scaled by submergence
        let dl = &self.cfg.linear_damping_diag;
        let dq = &self.cfg.quadratic_damping_diag;
        let damp_f = [
            -(dl[0] + dq[0] * v_r[0].abs()) * v_r[0] * submergence,
            -(dl[1] + dq[1] * v_r[1].abs()) * v_r[1] * submergence,
            -(dl[2] + dq[2] * v_r[2].abs()) * v_r[2] * submergence,
        ];
        let damp_m = [
            -(dl[3] + dq[3] * w_b[0].abs()) * w_b[0] * submergence,
            -(dl[4] + dq[4] * w_b[1].abs()) * w_b[1] * submergence,
            -(dl[5] + dq[5] * w_b[2].abs()) * w_b[2] * submergence,
        ];

        // Buoyancy & restoring moment (body frame)
        let f_buoy_world = [0.0, 0.0, self.cfg.buoyancy_n * submergence];
        let f_buoy_body = rotate_quat(quat, f_buoy_world, true);
        let f_grav_body = rotate_quat(quat, [0.0, 0.0, -self.cfg.mass_kg * 9.80665], true);
        let mb = cross(self.cfg.cb_body_m, f_buoy_body);
        let mg = cross(self.cfg.cg_body_m, f_grav_body);
        let m_restore_body = [mb[0] + mg[0], mb[1] + mg[1], mb[2] + mg[2]];

        // Thrusters (1st-order actuator lag + deadzone + asymmetric force allocation)
        let mut f_thr_body = [0.0; 3];
        let mut m_thr_body = [0.0; 3];
        let dt_safe = dt.clamp(0.0, 0.25);

        for (i, tcfg) in self.cfg.thrusters.iter().enumerate() {
            let cmd = cmds.get(i).copied().unwrap_or(0.0).clamp(-1.0, 1.0);
            let alpha = if tcfg.time_constant_s > 1e-5 {
                (dt_safe / tcfg.time_constant_s).clamp(0.0, 1.0)
            } else {
                1.0
            };
            self.thruster_states[i] += alpha * (cmd - self.thruster_states[i]);
            let s = self.thruster_states[i];
            let effective = if s.abs() < tcfg.deadzone {
                0.0
            } else {
                let mag = (s.abs() - tcfg.deadzone) / (1.0 - tcfg.deadzone).max(1e-6);
                if s >= 0.0 {
                    mag * tcfg.max_thrust_pos_n
                } else {
                    -mag * tcfg.max_thrust_neg_n
                }
            } * submergence;

            let dir = normalize3(tcfg.dir);
            let fi = [effective * dir[0], effective * dir[1], effective * dir[2]];
            let mi = cross(tcfg.pos_m, fi);
            for k in 0..3 {
                f_thr_body[k] += fi[k];
                m_thr_body[k] += mi[k];
            }
        }

        // Net body wrench (excluding gravity force itself, including buoyancy force & full restoring torque)
        let f_body_no_grav = [
            f_thr_body[0] + damp_f[0] - ca_f[0] + f_buoy_body[0],
            f_thr_body[1] + damp_f[1] - ca_f[1] + f_buoy_body[1],
            f_thr_body[2] + damp_f[2] - ca_f[2] + f_buoy_body[2],
        ];
        let m_body_net = [
            m_thr_body[0] + damp_m[0] - ca_m[0] + m_restore_body[0],
            m_thr_body[1] + damp_m[1] - ca_m[1] + m_restore_body[1],
            m_thr_body[2] + damp_m[2] - ca_m[2] + m_restore_body[2],
        ];

        let f_world_out = rotate_quat(quat, f_body_no_grav, false);
        let m_world_out = rotate_quat(quat, m_body_net, false);

        [
            f_world_out[0],
            f_world_out[1],
            f_world_out[2],
            m_world_out[0],
            m_world_out[1],
            m_world_out[2],
        ]
    }
}
