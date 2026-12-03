/**
 * @file IMUModule.cpp
 * @brief LSM9DS1 9-DoF IMU Driver for Solar Panel Physical Orientation & Attitude Tracking
 * 
 * SENSOR MOUNTING & ATTITUDE ESTIMATION:
 * 1. Physical Attachment:
 *    - The LSM9DS1 (or Nano 33 BLE board) is rigidly attached to the back of the solar panel.
 *    - As the MG90S servos pivot the panel, the accelerometer and gyroscope measure the actual
 *      physical tilt angles in space.
 * 2. Accelerometer Gravity-Vector Trigonometry:
 *    - Under static/slow motion, the accelerometer measures the 1G gravity vector:
 *      * Pitch (Elevation): atan2(-ax, sqrt(ay*ay + az*az)) * (180 / PI)
 *      * Roll  (Cross-axis): atan2(ay, az) * (180 / PI)
 * 3. Complementary Filter (Sensor Fusion):
 *    - Gyroscope provides instantaneous angular rate (rad/s) with zero lag, but drifts over time.
 *    - Accelerometer provides absolute reference to Earth's gravity, but is noisy during movement.
 *    - We fuse them with a 95/5 complementary filter:
 *      angle = 0.95 * (angle + gyro * dt) + 0.05 * (accel_angle)
 *    - This rejects motor vibration while eliminating long-term gyro drift!
 * 4. Filter Hook:
 *    - Provides a plug-and-play hook (m_filterHook) so custom filters (e.g., Kalman filter,
 *      moving average, or Python-calibrated coefficients) can be dropped in seamlessly.
 */

#include "IMUModule.h"
#include <math.h>

// Global IMU singleton instance
IMUModule g_imuModule;

IMUModule::IMUModule()
    : m_initialized(false),
      m_lastUpdateMs(0),
      m_pitchOffsetDeg(0.0f),
      m_rollOffsetDeg(0.0f),
      m_filterHook(nullptr),
      m_estPitchDeg(0.0f),
      m_estRollDeg(0.0f),
      m_seedFromAccel(true) {
}

/**
 * @brief Initializes the onboard IMU: LSM9DS1 (Rev1, Arduino_LSM9DS1) or BMI270/BMM150
 * (Rev2, Arduino_BMI270_BMM150), selected at compile time by NANO33BLE_SENSE_REV (Config.h).
 * @return true if communication verified
 */
bool IMUModule::begin() {
    m_seedFromAccel = true;   // First accelerometer sample after (re)start seeds the filter
#if HAS_ARDUINO_IMU
    if (IMU.begin()) {
        m_initialized = true;
        m_lastUpdateMs = millis();
        return true;
    }
#if NANO33BLE_SENSE_REV == 2
    // Fallback: initialize BMI270 Accel + Gyro even if BMM150 magnetometer had a bus hiccup
    if (IMU.begin(BOSCH_ACCELEROMETER_ONLY)) {
        m_initialized = true;
        m_lastUpdateMs = millis();
        return true;
    }
#endif
    m_initialized = false;
    return false;
#elif NANO33BLE_SENSE_REV == 1
    // Fallback (library missing): Check if LSM9DS1 responds on I2C address 0x6B
    Wire.beginTransmission(Config::I2C::LSM9DS1_ACC_GYRO);
    if (Wire.endTransmission() == 0) {
        m_initialized = true;
        m_lastUpdateMs = millis();
        return true;
    }
    m_initialized = false;
    return false;
#else
    // Rev2 without the Arduino_BMI270_BMM150 library: no IMU available
    m_initialized = false;
    return false;
#endif
}

/**
 * @brief Calibrates zero offsets when panel is known to be in a level baseline position
 */
void IMUModule::calibrateZero() {
    m_pitchOffsetDeg = m_estPitchDeg;
    m_rollOffsetDeg  = m_estRollDeg;
}

/**
 * @brief Powers the IMU down for MCU sleep (Phase 9). Calibration offsets are kept.
 */
void IMUModule::sleep() {
#if HAS_ARDUINO_IMU && (NANO33BLE_SENSE_REV == 1)
    // Note: Official Arduino_BMI270_BMM150 (Rev2) declares BoschSensorClass::end() in its header
    // but omits its definition in BMI270.cpp, so only call IMU.end() on Rev1 LSM9DS1.
    if (m_initialized) {
        IMU.end();
    }
#endif
    m_initialized = false;
}

/**
 * @brief Re-initializes the IMU after sleep(). The complementary filter restarts from the
 * accelerometer on the first sample, so stale gyro integration is discarded and the attitude
 * is valid after one sample instead of converging for seconds.
 */
bool IMUModule::wake() {
    return begin();
}

/**
 * @brief Converts accelerometer gravity vector to panel elevation (Pitch) and Roll.
 * When Config::Homing::IMU_MOUNT_Y_DOWN_Z_FRONT is true (matching hardware mount):
 *   +Y points DOWN when panel is vertical (0 deg), +Z points OUTWARD from panel face,
 *   +X points LEFT along the tilt hinge axis:
 *     - Vertical (0 deg):   ay = -1g, az =  0g  -> atan2(0, +1)  =   0 deg
 *     - Flat/Zenith (90):   ay =  0g, az = +1g  -> atan2(+1, 0)  =  90 deg
 *     - Flipped (180 deg):  ay = +1g, az =  0g  -> atan2(0, -1)  = 180 deg
 */
void IMUModule::computeAnglesFromAccel(float ax, float ay, float az,
                                       float &outPitchDeg, float &outRollDeg) {
    if (Config::Homing::IMU_MOUNT_Y_DOWN_Z_FRONT) {
        outPitchDeg = (float)toDegrees(atan2((double)az, (double)(-ay)));
        outRollDeg  = (float)toDegrees(atan2((double)ax, sqrt((double)ay * ay + (double)az * az)));
    } else {
        outPitchDeg = (float)toDegrees(atan2((double)(-ax), sqrt((double)ay * ay + (double)az * az)));
        outRollDeg  = (float)toDegrees(atan2((double)ay, (double)az));
    }
}

bool IMUModule::readAveragedAccel(float &ax, float &ay, float &az,
                                  float &outElevDeg, uint8_t samples) {
    ax = ay = az = 0.0f;
    outElevDeg = 0.0f;
    if (!m_initialized && !begin()) {
        return false;
    }

#if HAS_ARDUINO_IMU
    float sx = 0.0f, sy = 0.0f, sz = 0.0f;
    uint8_t count = 0;
    const uint32_t startMs = millis();
    while (count < samples && (millis() - startMs) < 500) {
        float x = 0.0f, y = 0.0f, z = 0.0f;
        if (IMU.accelerationAvailable() || count == 0) {
            if (IMU.readAcceleration(x, y, z) && (x != 0.0f || y != 0.0f || z != 0.0f)) {
                sx += x;
                sy += y;
                sz += z;
                count++;
            }
        }
        delay(10);
    }
    if (count == 0) return false;
    ax = sx / (float)count;
    ay = sy / (float)count;
    az = sz / (float)count;
    float rollDummy = 0.0f;
    computeAnglesFromAccel(ax, ay, az, outElevDeg, rollDummy);
    return true;
#else
    (void)samples;
    return false;
#endif
}

bool IMUModule::readAveragedMag(float &mx, float &my, float &mz, uint8_t samples) {
    mx = my = mz = 0.0f;
    if (!m_initialized && !begin()) {
        return false;
    }

#if HAS_ARDUINO_IMU
    float sx = 0.0f, sy = 0.0f, sz = 0.0f;
    uint8_t count = 0;
    const uint32_t startMs = millis();
    while (count < samples && (millis() - startMs) < 1500) {
        float x = 0.0f, y = 0.0f, z = 0.0f;
        if (IMU.magneticFieldAvailable()) {
            if (IMU.readMagneticField(x, y, z) && (x != 0.0f || y != 0.0f || z != 0.0f)) {
                sx += x;
                sy += y;
                sz += z;
                count++;
            }
        }
        delay(15);
    }
    if (count == 0) return false;
    mx = sx / (float)count;
    my = sy / (float)count;
    mz = sz / (float)count;
    return true;
#else
    (void)samples;
    return false;
#endif
}

/**
 * @brief Main periodic read and complementary attitude update (Called at 20 Hz)
 * @param outAttitude Structure to populate with pitch, roll, and raw sensor readings
 * @return true if read succeeded
 */
bool IMUModule::update(IMUAttitude &outAttitude) {
    if (!m_initialized) {
        static uint32_t lastRetryMs = 0;
        if (millis() - lastRetryMs >= 2000) {
            lastRetryMs = millis();
            begin();
        }
        if (!m_initialized) {
            outAttitude.isValid = false;
            return false;
        }
    }

    float ax = 0.0f, ay = 0.0f, az = 0.0f;
    float gx = 0.0f, gy = 0.0f, gz = 0.0f;
    bool hasAccel = false;
    bool hasGyro  = false;

#if HAS_ARDUINO_IMU
    if (IMU.accelerationAvailable() || m_seedFromAccel) {
        if (IMU.readAcceleration(ax, ay, az)) {
            hasAccel = (ax != 0.0f || ay != 0.0f || az != 0.0f);
        }
    }
    if (IMU.gyroscopeAvailable()) {
        IMU.readGyroscope(gx, gy, gz);
        hasGyro = true;
    }
#endif

    // If new accelerometer sample is not yet ready, export previous estimated state.
    // Until the first real sample after a (re)start there is nothing valid to export.
    if (!hasAccel) {
        outAttitude.pitchDeg = m_estPitchDeg - m_pitchOffsetDeg;
        outAttitude.rollDeg  = m_estRollDeg  - m_rollOffsetDeg;
        outAttitude.isValid  = !m_seedFromAccel;
        return outAttitude.isValid;
    }

    // Calculate time delta dt (in seconds)
    uint32_t now = millis();
    float dt = (m_lastUpdateMs > 0) ? (float)(now - m_lastUpdateMs) / 1000.0f : 0.02f;
    m_lastUpdateMs = now;
    if (dt <= 0.0f || dt > 0.5f) dt = 0.02f;

    // 1. Calculate static tilt angles from gravity vector (Accelerometer)
    float accelPitch = 0.0f;
    float accelRoll  = 0.0f;
    computeAnglesFromAccel(ax, ay, az, accelPitch, accelRoll);

    // 2. Sensor Fusion: 95% Gyro rate integration + 5% Accelerometer gravity correction
    if (m_seedFromAccel) {
        // First sample after (re)start: take the gravity angle directly
        m_estPitchDeg   = accelPitch;
        m_estRollDeg    = accelRoll;
        m_seedFromAccel = false;
    } else if (hasGyro) {
        const float alpha = 0.95f;
        if (Config::Homing::IMU_MOUNT_Y_DOWN_Z_FRONT) {
            // Pitch rotation is around the X hinge axis; roll around Z
            m_estPitchDeg = alpha * (m_estPitchDeg + gx * dt) + (1.0f - alpha) * accelPitch;
            m_estRollDeg  = alpha * (m_estRollDeg  + gz * dt) + (1.0f - alpha) * accelRoll;
        } else {
            m_estPitchDeg = alpha * (m_estPitchDeg + gy * dt) + (1.0f - alpha) * accelPitch;
            m_estRollDeg  = alpha * (m_estRollDeg  + gx * dt) + (1.0f - alpha) * accelRoll;
        }
    } else {
        // Gyro not available: rely purely on accelerometer gravity vector
        m_estPitchDeg = accelPitch;
        m_estRollDeg  = accelRoll;
    }

    // 3. Apply baseline calibration offsets
    float finalPitch = m_estPitchDeg - m_pitchOffsetDeg;
    float finalRoll  = m_estRollDeg  - m_rollOffsetDeg;

    // 4. Pass through custom external filter hook if registered
    if (m_filterHook != nullptr) {
        m_filterHook(finalPitch, finalRoll, finalPitch, finalRoll);
    }

    // 5. Populate telemetry output container
    outAttitude.pitchDeg = finalPitch;
    outAttitude.rollDeg  = finalRoll;
    outAttitude.yawDeg   = 0.0f; // Relative yaw (compass heading can be integrated via magnetometer)
    outAttitude.accelX   = ax;
    outAttitude.accelY   = ay;
    outAttitude.accelZ   = az;
    outAttitude.gyroX    = gx;
    outAttitude.gyroY    = gy;
    outAttitude.gyroZ    = gz;
    outAttitude.isValid  = true;

    return true;
}
