#pragma once

#include <Arduino.h>
#include "Config.h"

/**
 * @brief Persisted servo pose and Step 5 homing calibration stored in nRF52840 internal flash.
 * Fixed 64-byte record (4-byte aligned for nRF52840 FlashIAP word programming).
 * One 4096-byte erase sector holds 64 rotating wear-leveled slots.
 */
struct __attribute__((packed)) FlashRecord {
    uint32_t magic;              // 0x53543736 ("ST76")
    uint16_t version;            // Struct format version (1)
    uint16_t flags;              // Bit 0: commissioned, Bit 1: compassValid, Bit 2: tiltInverted
    uint32_t seq;                // Monotonically increasing write counter
    float    panServoDeg;        // Last commanded/settled Servo 1 (Pan) angle (0..180)
    float    tiltServoDeg;       // Last commanded/settled Servo 2 (Tilt) angle (0..180)
    int8_t   tiltDirSign;        // +1 or -1 (learned from safe 2.5 deg tilt probe)
    uint8_t  reserved[3];
    float    tiltOffsetDeg;      // Learned IMU-to-servo tilt offset (deg)
    float    yawServo0PanelDeg;  // Calibrated panel azimuth when Pan servo = 0 deg
    float    yawGearRatio;       // Calibrated yaw gear ratio (default 2.0)
    float    magHardIronX;       // Hard-iron offset X (uT, horizontal plane when vertical)
    float    magHardIronZ;       // Hard-iron offset Z (uT, horizontal plane when vertical)
    float    homeMagX;           // Reference magnetometer X at East/vertical home (uT)
    float    homeMagY;           // Reference magnetometer Y at East/vertical home (uT)
    float    homeMagZ;           // Reference magnetometer Z at East/vertical home (uT)
    uint32_t pad;                // Reserved padding so sizeof(FlashRecord) == 64 bytes
    uint32_t crc32;              // IEEE 802.3 CRC-32 over all preceding bytes
};

static_assert(sizeof(FlashRecord) == 64, "FlashRecord must be exactly 64 bytes");

namespace FlashFlags {
    constexpr uint16_t COMMISSIONED  = (1 << 0);
    constexpr uint16_t COMPASS_VALID = (1 << 1);
    constexpr uint16_t TILT_INVERTED = (1 << 2);
    constexpr uint16_t YAW_180_MODE  = (1 << 3);
    constexpr uint16_t PAN_INVERTED  = (1 << 4);
}

/**
 * @brief Wear-leveled rotating-slot internal flash storage (Phase 9b Step 4)
 *
 * Uses the last 4 KB sector of the nRF52840 1 MB internal flash via mbed::FlashIAP.
 * Writes sequentially across 64 x 64-byte slots and only erases the sector when full,
 * extending flash endurance to ~640,000 position updates.
 */
class FlashStore {
public:
    FlashStore();

    /**
     * @brief Initialize FlashIAP and scan all 64 slots for the newest valid record
     * @return true if a valid previously saved record was loaded
     */
    bool begin();

    /** @brief True if a valid record was loaded from flash or written since boot */
    bool hasValidRecord() const { return m_hasValid; }

    /** @brief Return the latest in-memory copy of the persisted flash record */
    const FlashRecord &record() const { return m_record; }

    /**
     * @brief Persist updated servo angles after a completed move (skips if delta < FLASH_SAVE_MIN_DELTA_DEG)
     * @param panServoDeg  Settled Servo 1 (Pan) angle
     * @param tiltServoDeg Settled Servo 2 (Tilt) angle
     * @param force        If true, writes even if delta is small
     * @return true if written successfully (or skipped as unchanged)
     */
    bool savePose(float panServoDeg, float tiltServoDeg, bool force = false);

    /**
     * @brief Persist full commissioning calibration + home pose (Step 5)
     */
    bool saveCalibration(const FlashRecord &newRecord);

    /** @brief Persist 180-deg vs 360-deg yaw mode selection across reboots */
    bool saveYawMode(bool yaw180, float yawServo0Deg, float yawGear);

    /** @brief Persist Pan CW/CCW servo direction inversion across reboots */
    bool savePanInverted(bool panInverted, float logicalPanDeg);

    /** @brief Clear / erase the flash sector (factory reset) */
    bool eraseAll();

    uint32_t getWriteCount() const { return m_record.seq; }
    uint16_t getCurrentSlot() const { return m_nextSlot; }

    static uint32_t computeCrc32(const uint8_t *data, size_t len);

private:
    static constexpr uint32_t RECORD_MAGIC   = 0x53543736UL; // "ST76"
    static constexpr uint16_t RECORD_VERSION = 1;
    static constexpr uint16_t SLOT_SIZE      = sizeof(FlashRecord); // 64 bytes

    bool        m_ready;
    bool        m_hasValid;
    uint32_t    m_sectorAddr;
    uint32_t    m_sectorSize;
    uint16_t    m_slotCount;
    uint16_t    m_nextSlot;
    FlashRecord m_record;

    bool writeRecord(FlashRecord &rec);
    static bool isSlotErased(const uint8_t *buf, size_t len);
    static bool isRecordValid(const FlashRecord &rec);
};

extern FlashStore g_flashStore;

