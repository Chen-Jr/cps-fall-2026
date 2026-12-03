#pragma once

#include "Config.h"
#include "Types.h"
#include <Arduino.h>
#include <Wire.h>

// Onboard IMU driver selection (see NANO33BLE_SENSE_REV in Config.h). Rev2
// sensors sit on the internal Wire1 bus and the library handles that itself.
// Accelerometer / gyroscope axes of the Rev2 library are remapped to match the
// Rev1 convention; the magnetometer axes are NOT.
#if NANO33BLE_SENSE_REV == 2
#include <Arduino_BMI270_BMM150.h>
#define HAS_ARDUINO_IMU 1
#define IMU_CHIP_NAME "BMI270/BMM150 (Rev2)"
#else
#include <Arduino_LSM9DS1.h>
#define HAS_ARDUINO_IMU 1
#define IMU_CHIP_NAME "LSM9DS1 (Rev1)"
#endif
// Legacy name kept for any code that still tests it
#define HAS_ARDUINO_LSM9DS1 HAS_ARDUINO_IMU

/**
 * @brief Panel Attitude and Orientation Monitor (onboard IMU: LSM9DS1 on Rev1,
 * BMI270/BMM150 on Rev2) Reads Accelerometer, Gyroscope, and Magnetometer to
 * calculate actual physical Pitch (Elevation) and Roll angles of the solar
 * panel.
 */
class IMUModule {
public:
  IMUModule();

  /**
   * @brief Initialize IMU hardware and configure sample rates
   * @return true if initialized successfully
   */
  bool begin();

  /**
   * @brief Periodic non-blocking read and attitude estimation
   * @param outAttitude Structure to receive pitch, roll, and raw vectors
   * @return true if read was successful
   */
  bool update(IMUAttitude &outAttitude);

  /**
   * @brief Calibrate zero-offsets while the panel is known to be in a level
   * position
   */
  void calibrateZero();

  /** @brief Apply a learned pitch mounting offset (from FlashStore / Step 5 homing) */
  void setPitchOffset(float offsetDeg) { m_pitchOffsetDeg = offsetDeg; }

  /** @brief Power the IMU down before MCU sleep (Phase 9). update() reports
   * invalid meanwhile. */
  void sleep();

  /** @brief Re-initialize the IMU after sleep() */
  bool wake();

  /** @brief Name of the IMU driver that was compiled in (for logs) */
  static const char *chipName() { return IMU_CHIP_NAME; }

  /**
   * @brief Compute panel elevation (0=vertical Y-down, 90=flat skyward, 180=flipped vertical)
   *        and cross-axis roll from an accelerometer gravity vector (ax, ay, az)
   */
  static void computeAnglesFromAccel(float ax, float ay, float az,
                                     float &outPitchDeg, float &outRollDeg);

  /**
   * @brief Average N accelerometer samples at rest (used by Step 5 safe 2.5 deg tilt probe)
   * @return true if at least one valid sample was read
   */
  bool readAveragedAccel(float &ax, float &ay, float &az,
                         float &outElevDeg, uint8_t samples = 10);

  /**
   * @brief Average N magnetometer samples in uT (used by Step 5 compass yaw sweep)
   * @return true if at least one valid sample was read
   */
  bool readAveragedMag(float &mx, float &my, float &mz, uint8_t samples = 20);
  /**
   * @brief Optional filter hook: allows inserting custom filtering algorithm
   * (e.g. Kalman / Complementary)
   * @param pitch Filtered pitch output
   * @param roll Filtered roll output
   */
  typedef void (*FilterHook)(float rawPitch, float rawRoll,
                             float &filteredPitch, float &filteredRoll);
  void setFilterHook(FilterHook hook) { m_filterHook = hook; }

private:
  bool m_initialized;
  uint32_t m_lastUpdateMs;
  float m_pitchOffsetDeg;
  float m_rollOffsetDeg;
  FilterHook m_filterHook;

  // Internal complementary filter state
  float m_estPitchDeg;
  float m_estRollDeg;
  bool m_seedFromAccel; // Next accelerometer sample initializes the filter (no
                        // slow convergence)

  static double toDegrees(double rad) { return rad * (180.0 / M_PI); }
};

extern IMUModule g_imuModule;
