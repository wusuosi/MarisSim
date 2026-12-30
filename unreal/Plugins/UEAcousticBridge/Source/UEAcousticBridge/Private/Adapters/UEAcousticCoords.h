#pragma once

#include "CoreMinimal.h"

/**
 * @brief Exact coordinate conversions between Unreal Engine (Left-handed Z-up, centimeters: +X fwd, +Y right, +Z up)
 * and AcousticCore (Right-handed Z-up, meters: +X fwd, +Y left, +Z up).
 *
 * Parity reflection S = diag(1, -1, 1):
 * - Point: (x, y, z)_ue_cm -> (0.01 * x, -0.01 * y, 0.01 * z)_ac_m
 * - Triangle winding: swap (i1, i2) to preserve outward normals under det(S) = -1
 * - Rotation matrix: R_ac = S * R_ue_col * S  (where UE FMatrix stores row-vectors M[row][col], so R_ue_col[r][c] = M[c][r])
 * - Linear velocity: (0.01 * vx, -0.01 * vy, 0.01 * vz)
 * - Angular velocity (pseudovector under reflection): (-wx, +wy, -wz)
 */
namespace UEAcousticCoords
{
	constexpr float kCmToM = 0.01f;

	inline void PositionCmToAcousticM(const FVector3f& InCm, float OutM[3])
	{
		OutM[0] =  InCm.X * kCmToM;
		OutM[1] = -InCm.Y * kCmToM;
		OutM[2] =  InCm.Z * kCmToM;
	}

	inline void PositionCmToAcousticM(const FVector& InCm, float OutM[3])
	{
		OutM[0] = static_cast<float>( InCm.X * kCmToM);
		OutM[1] = static_cast<float>(-InCm.Y * kCmToM);
		OutM[2] = static_cast<float>( InCm.Z * kCmToM);
	}

	inline void TransformToAcousticRowMajor4x4(const FTransform& InTransform, float OutRowMajor[16])
	{
		const FMatrix M = InTransform.ToMatrixWithScale();
		// M is row-vector convention: world_row = local_row * M
		// Column-vector UE matrix R_ue[r][c] = M.M[c][r]
		// S * R_ue * S flips signs on (r==1) XOR (c==1)
		OutRowMajor[0]  =  static_cast<float>(M.M[0][0]);
		OutRowMajor[1]  = -static_cast<float>(M.M[1][0]);
		OutRowMajor[2]  =  static_cast<float>(M.M[2][0]);
		OutRowMajor[3]  =  static_cast<float>(M.M[3][0] * kCmToM);

		OutRowMajor[4]  = -static_cast<float>(M.M[0][1]);
		OutRowMajor[5]  =  static_cast<float>(M.M[1][1]);
		OutRowMajor[6]  = -static_cast<float>(M.M[2][1]);
		OutRowMajor[7]  = -static_cast<float>(M.M[3][1] * kCmToM);

		OutRowMajor[8]  =  static_cast<float>(M.M[0][2]);
		OutRowMajor[9]  = -static_cast<float>(M.M[1][2]);
		OutRowMajor[10] =  static_cast<float>(M.M[2][2]);
		OutRowMajor[11] =  static_cast<float>(M.M[3][2] * kCmToM);

		OutRowMajor[12] = 0.0f;
		OutRowMajor[13] = 0.0f;
		OutRowMajor[14] = 0.0f;
		OutRowMajor[15] = 1.0f;
	}

	inline void LinearVelCmToAcousticM(const FVector& InVelCm, float OutM[3])
	{
		OutM[0] = static_cast<float>( InVelCm.X * kCmToM);
		OutM[1] = static_cast<float>(-InVelCm.Y * kCmToM);
		OutM[2] = static_cast<float>( InVelCm.Z * kCmToM);
	}

	inline void AngularVelWorldToSensorLocalAcoustic(const FTransform& SensorWorldTransform, const FVector& WorldAngVelRad, float OutLocal[3])
	{
		const FVector LocalAngUe = SensorWorldTransform.InverseTransformVectorNoScale(WorldAngVelRad);
		// Pseudovector parity flip under S = diag(1, -1, 1) (det = -1)
		OutLocal[0] = static_cast<float>(-LocalAngUe.X);
		OutLocal[1] = static_cast<float>( LocalAngUe.Y);
		OutLocal[2] = static_cast<float>(-LocalAngUe.Z);
	}
}
