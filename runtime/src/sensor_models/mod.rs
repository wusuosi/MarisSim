/// Deterministic PRNG + sensor physical error models (IMU, DVL, Bar30 Depth, USBL).
pub struct SensorNoiseEngine {
    rng_state: u64,
    imu_accel_bias: [f64; 3],
    imu_gyro_bias: [f64; 3],
}

impl SensorNoiseEngine {
    pub fn new(seed: u64) -> Self {
        Self {
            rng_state: if seed == 0 { 0x9E37_79B9_7F4A_7C15 } else { seed },
            imu_accel_bias: [0.0; 3],
            imu_gyro_bias: [0.0; 3],
        }
    }

    fn next_u64(&mut self) -> u64 {
        self.rng_state = self.rng_state.wrapping_add(0x9E37_79B9_7F4A_7C15);
        let mut z = self.rng_state;
        z = (z ^ (z >> 30)).wrapping_mul(0xBF58_476D_1CE4_E5B9);
        z = (z ^ (z >> 27)).wrapping_mul(0x94D0_49BB_1331_11EB);
        z ^ (z >> 31)
    }

    fn next_uniform(&mut self) -> f64 {
        let bits = self.next_u64() >> 11;
        (bits as f64) * (1.0 / ((1u64 << 53) as f64))
    }

    fn next_normal(&mut self) -> f64 {
        let u1 = self.next_uniform().max(1e-12);
        let u2 = self.next_uniform();
        (-2.0 * u1.ln()).sqrt() * (2.0 * std::f64::consts::PI * u2).cos()
    }

    #[allow(clippy::too_many_arguments)]
    pub fn sample_imu(
        &mut self,
        true_accel: [f64; 3],
        true_gyro: [f64; 3],
        dt: f64,
        accel_noise_std: f64,
        gyro_noise_std: f64,
        accel_bias_rw: f64,
        gyro_bias_rw: f64,
    ) -> ([f64; 3], [f64; 3]) {
        let sqrt_dt = dt.max(1e-5).sqrt();
        let mut out_a = [0.0; 3];
        let mut out_g = [0.0; 3];
        for i in 0..3 {
            self.imu_accel_bias[i] += self.next_normal() * accel_bias_rw * sqrt_dt;
            self.imu_gyro_bias[i] += self.next_normal() * gyro_bias_rw * sqrt_dt;
            out_a[i] = true_accel[i] + self.imu_accel_bias[i] + self.next_normal() * accel_noise_std;
            out_g[i] = true_gyro[i] + self.imu_gyro_bias[i] + self.next_normal() * gyro_noise_std;
        }
        (out_a, out_g)
    }

    #[allow(clippy::too_many_arguments)]
    pub fn sample_dvl(
        &mut self,
        true_vel_body: [f64; 3],
        true_alt_m: f64,
        roll_rad: f64,
        pitch_rad: f64,
        turbidity_backscatter: f64,
        max_range_m: f64,
        vel_noise_std: f64,
    ) -> ([f64; 3], f64, bool) {
        let tilt_deg = roll_rad.abs().max(pitch_rad.abs()).to_degrees();
        let turbidity_drop_prob = (turbidity_backscatter * 8.0).clamp(0.0, 0.35);
        let valid = true_alt_m >= 0.25
            && true_alt_m <= max_range_m
            && tilt_deg <= 32.0
            && self.next_uniform() >= turbidity_drop_prob;

        if !valid {
            return ([0.0, 0.0, 0.0], -1.0, false);
        }
        let scale = vel_noise_std * (1.0 + (true_alt_m / max_range_m.max(1.0)) * 0.5);
        let out_v = [
            true_vel_body[0] + self.next_normal() * scale,
            true_vel_body[1] + self.next_normal() * scale,
            true_vel_body[2] + self.next_normal() * scale * 1.2,
        ];
        let out_alt = (true_alt_m + self.next_normal() * 0.015).max(0.05);
        (out_v, out_alt, true)
    }

    pub fn sample_depth(&mut self, true_depth_m: f64, noise_std_m: f64) -> f64 {
        true_depth_m + self.next_normal() * noise_std_m
    }

    pub fn sample_usbl(
        &mut self,
        true_pos_world: [f64; 3],
        noise_std_m: f64,
        dropout_prob: f64,
        outlier_prob: f64,
        outlier_scale_m: f64,
    ) -> ([f64; 3], bool) {
        if self.next_uniform() < dropout_prob.clamp(0.0, 1.0) {
            return ([0.0, 0.0, 0.0], false);
        }
        let is_outlier = self.next_uniform() < outlier_prob.clamp(0.0, 1.0);
        let sigma = if is_outlier {
            noise_std_m + outlier_scale_m
        } else {
            noise_std_m
        };
        let out_p = [
            true_pos_world[0] + self.next_normal() * sigma,
            true_pos_world[1] + self.next_normal() * sigma,
            true_pos_world[2] + self.next_normal() * (sigma * 1.3),
        ];
        (out_p, true)
    }
}
