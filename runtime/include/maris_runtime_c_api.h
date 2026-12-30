#ifndef MARIS_RUNTIME_C_API_H
#define MARIS_RUNTIME_C_API_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MARIS_RUNTIME_API_VERSION 1u
#define MARIS_SHM_MAGIC "MRSSHM01"
#define MARIS_SHM_HEADER_BYTES 256u
#define MARIS_SHM_SLOT_META_BYTES 128u

enum MarisDType {
    MARIS_DTYPE_U8  = 0,
    MARIS_DTYPE_F32 = 1,
    MARIS_DTYPE_F64 = 2,
    MARIS_DTYPE_I32 = 3
};

enum MarisMsgType {
    MARIS_MSG_HELLO             = 1,
    MARIS_MSG_SPAWN_VEHICLE     = 2,
    MARIS_MSG_SET_WATER_CLARITY = 3,
    MARIS_MSG_SET_POSE          = 4,
    MARIS_MSG_SET_THRUSTERS     = 5,
    MARIS_MSG_SET_LIGHTS        = 6,
    MARIS_MSG_CONFIGURE_SENSOR  = 7,
    MARIS_MSG_INJECT_FAULT      = 8,
    MARIS_MSG_STEP              = 9,
    MARIS_MSG_RESET             = 10,
    MARIS_MSG_SHUTDOWN          = 11,
    MARIS_MSG_SET_OCEAN_CURRENT = 12,
    MARIS_MSG_LIST_LEVELS       = 13,
    MARIS_MSG_LOAD_LEVEL        = 14,
    MARIS_MSG_ACK_OK            = 100,
    MARIS_MSG_ACK_ERROR         = 101
};

#pragma pack(push, 1)
typedef struct MarisCtrlHeader {
    uint32_t payload_len;
    uint16_t msg_type;
    uint16_t proto_ver;
    uint64_t req_id;
} MarisCtrlHeader;

typedef struct MarisShmHeader {
    uint8_t  magic[8];
    uint32_t version;
    uint32_t max_slots;
    uint32_t num_slots;
    uint32_t reserved0;
    uint64_t data_offset;
    uint64_t total_bytes;
    uint32_t session_state;
    uint32_t reserved1;
    uint8_t  reserved[208];
} MarisShmHeader;

typedef struct MarisShmSlotMeta {
    char     agent_id[32];
    char     sensor_id[32];
    uint32_t dtype;
    uint32_t ndim;
    uint32_t shape[4];
    uint64_t offset;
    uint64_t byte_size;
    uint64_t seq_id;
    uint64_t sim_time_ns;
    uint64_t reserved;
} MarisShmSlotMeta;
#pragma pack(pop)

typedef struct MarisIpcServerOpaque* MarisIpcServerHandle;
typedef struct MarisHydroOpaque*     MarisHydroHandle;
typedef struct MarisNoiseOpaque*     MarisNoiseHandle;

uint32_t maris_runtime_api_version(void);

MarisIpcServerHandle maris_ipc_server_create(
    const char* session_id,
    uint64_t shm_bytes,
    uint32_t max_slots);

void maris_ipc_server_destroy(MarisIpcServerHandle h);

int32_t maris_ipc_server_register_slot(
    MarisIpcServerHandle h,
    const char* agent_id,
    const char* sensor_id,
    uint32_t dtype,
    uint32_t ndim,
    const uint32_t* shape4,
    uint64_t* out_offset,
    uint64_t* out_byte_size);

void* maris_ipc_server_slot_ptr(MarisIpcServerHandle h, int32_t slot_idx);

int32_t maris_ipc_server_commit_slot(
    MarisIpcServerHandle h,
    int32_t slot_idx,
    uint64_t seq_id,
    uint64_t sim_time_ns);

/* Returns 1 if command received, 0 on timeout, -1 on error/EOF. */
int32_t maris_ipc_server_poll_command(
    MarisIpcServerHandle h,
    int32_t timeout_ms,
    uint16_t* out_msg_type,
    uint64_t* out_req_id,
    char* out_json_buf,
    uint32_t json_buf_cap);

int32_t maris_ipc_server_send_reply(
    MarisIpcServerHandle h,
    uint16_t msg_type,
    uint64_t req_id,
    const char* json_payload);

/* Fossen 6-DoF hydrodynamics in RHS Z-up meters: +X forward, +Y left, +Z up. */
MarisHydroHandle maris_hydro_create_from_json(const char* vehicle_json);
void maris_hydro_destroy(MarisHydroHandle h);
void maris_hydro_reset(MarisHydroHandle h);

/*
 * Computes net world-frame hydrodynamic, buoyancy, added-mass Coriolis, damping,
 * and thruster wrench EXCLUDING Earth gravity (since UE rigid body applies m*g).
 * state16 = [pos_xyz(3), quat_xyzw(4), vel_world_mps(3), angvel_world_rps(3), current_world_mps(3)]
 * out_world_wrench6 = [Fx, Fy, Fz (N), Mx, My, Mz (N*m)] in RHS Z-up world frame.
 */
int32_t maris_hydro_compute_wrench(
    MarisHydroHandle h,
    const double* state16,
    const double* thruster_cmds,
    uint32_t num_thrusters,
    double dt,
    double* out_world_wrench6);

/* Deterministic sensor error models */
MarisNoiseHandle maris_sensor_noise_create(uint64_t seed);
void maris_sensor_noise_destroy(MarisNoiseHandle h);

int32_t maris_sensor_noise_imu(
    MarisNoiseHandle h,
    const double* true_accel3,
    const double* true_gyro3,
    double dt,
    double accel_noise_std,
    double gyro_noise_std,
    double accel_bias_rw,
    double gyro_bias_rw,
    double* out_accel3,
    double* out_gyro3);

int32_t maris_sensor_noise_dvl(
    MarisNoiseHandle h,
    const double* true_vel_body3,
    double true_alt_m,
    double roll_rad,
    double pitch_rad,
    double turbidity_backscatter,
    double max_range_m,
    double vel_noise_std,
    double* out_vel_body3,
    double* out_alt_m,
    int32_t* out_valid);

int32_t maris_sensor_noise_depth(
    MarisNoiseHandle h,
    double true_depth_m,
    double noise_std_m,
    double* out_depth_m);

int32_t maris_sensor_noise_usbl(
    MarisNoiseHandle h,
    const double* true_pos_world3,
    double noise_std_m,
    double dropout_prob,
    double outlier_prob,
    double outlier_scale_m,
    double* out_pos_world3,
    int32_t* out_valid);

#ifdef __cplusplus
}
#endif

#endif /* MARIS_RUNTIME_C_API_H */
