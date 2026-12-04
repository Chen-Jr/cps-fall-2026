#include "FlashStore.h"
#include <math.h>
#include <string.h>

#if defined(__MBED__)
    #include <FlashIAP.h>
    #define HAS_MBED_FLASH_IAP 1
#else
    #define HAS_MBED_FLASH_IAP 0
#endif

FlashStore g_flashStore;

FlashStore::FlashStore()
    : m_ready(false),
      m_hasValid(false),
      m_sectorAddr(0),
      m_sectorSize(4096),
      m_slotCount(64),
      m_nextSlot(0),
      m_record{} {
    m_record.magic             = RECORD_MAGIC;
    m_record.version           = RECORD_VERSION;
    m_record.flags             = 0;
    m_record.seq               = 0;
    m_record.panServoDeg       = Config::Servos::PARK_PAN_DEG;
    m_record.tiltServoDeg      = Config::Servos::PARK_TILT_DEG;
    m_record.tiltDirSign       = 1;
    m_record.tiltOffsetDeg     = 0.0f;
    m_record.yawServo0PanelDeg = Config::Kin::YAW_SERVO0_PANEL_DEG;
    m_record.yawGearRatio      = Config::Kin::YAW_GEAR_RATIO;
}

uint32_t FlashStore::computeCrc32(const uint8_t *data, size_t len) {
    uint32_t crc = 0xFFFFFFFFUL;
    for (size_t i = 0; i < len; i++) {
        crc ^= (uint32_t)data[i];
        for (uint8_t b = 0; b < 8; b++) {
            crc = (crc & 1UL) ? ((crc >> 1) ^ 0xEDB88320UL) : (crc >> 1);
        }
    }
    return ~crc;
}

bool FlashStore::isSlotErased(const uint8_t *buf, size_t len) {
    for (size_t i = 0; i < len; i++) {
        if (buf[i] != 0xFF) return false;
    }
    return true;
}

bool FlashStore::isRecordValid(const FlashRecord &rec) {
    if (rec.magic != RECORD_MAGIC || rec.version != RECORD_VERSION) {
        return false;
    }
    if (isnan(rec.panServoDeg) || isnan(rec.tiltServoDeg)) {
        return false;
    }
    if (rec.panServoDeg < 0.0f || rec.panServoDeg > 180.0f ||
        rec.tiltServoDeg < 0.0f || rec.tiltServoDeg > 180.0f) {
        return false;
    }
    const uint32_t expected = computeCrc32(reinterpret_cast<const uint8_t *>(&rec),
                                           sizeof(FlashRecord) - sizeof(uint32_t));
    return (rec.crc32 == expected);
}

bool FlashStore::begin() {
#if HAS_MBED_FLASH_IAP
    mbed::FlashIAP flash;
    if (flash.init() != 0) {
        m_ready = false;
        return false;
    }

    const uint32_t flashStart = flash.get_flash_start();
    const uint32_t flashSize  = flash.get_flash_size();
    const uint32_t lastAddr   = flashStart + flashSize - 1;
    m_sectorSize = flash.get_sector_size(lastAddr);
    if (m_sectorSize < SLOT_SIZE) {
        flash.deinit();
        m_ready = false;
        return false;
    }

    m_sectorAddr = flashStart + flashSize - m_sectorSize;
    m_slotCount  = (uint16_t)(m_sectorSize / SLOT_SIZE);
    m_nextSlot   = 0;
    m_hasValid   = false;

    uint32_t bestSeq  = 0;
    int32_t  lastUsed = -1;

    FlashRecord tmp;
    for (uint16_t slot = 0; slot < m_slotCount; slot++) {
        const uint32_t addr = m_sectorAddr + (uint32_t)slot * SLOT_SIZE;
        if (flash.read(&tmp, addr, SLOT_SIZE) != 0) {
            continue;
        }
        if (isSlotErased(reinterpret_cast<const uint8_t *>(&tmp), SLOT_SIZE)) {
            continue;
        }
        lastUsed = (int32_t)slot;
        if (isRecordValid(tmp) && (!m_hasValid || tmp.seq >= bestSeq)) {
            bestSeq    = tmp.seq;
            m_record   = tmp;
            m_hasValid = true;
        }
    }

    m_nextSlot = (lastUsed < 0) ? 0 : (uint16_t)(lastUsed + 1);
    flash.deinit();
    m_ready = true;
    return m_hasValid;
#else
    m_ready    = false;
    m_hasValid = false;
    return false;
#endif
}

bool FlashStore::writeRecord(FlashRecord &rec) {
#if HAS_MBED_FLASH_IAP
    if (!m_ready) return false;

    rec.magic   = RECORD_MAGIC;
    rec.version = RECORD_VERSION;
    rec.seq     = m_record.seq + 1;
    rec.crc32   = computeCrc32(reinterpret_cast<const uint8_t *>(&rec),
                               sizeof(FlashRecord) - sizeof(uint32_t));

    mbed::FlashIAP flash;
    if (flash.init() != 0) {
        return false;
    }

    // Rotate through all 64 slots; erase the 4 KB sector only when full
    if (m_nextSlot >= m_slotCount) {
        if (flash.erase(m_sectorAddr, m_sectorSize) != 0) {
            flash.deinit();
            return false;
        }
        m_nextSlot = 0;
    }

    const uint32_t addr = m_sectorAddr + (uint32_t)m_nextSlot * SLOT_SIZE;
    const int rc = flash.program(&rec, addr, SLOT_SIZE);
    flash.deinit();

    if (rc != 0) {
        return false;
    }

    m_record   = rec;
    m_nextSlot++;
    m_hasValid = true;
    return true;
#else
    (void)rec;
    return false;
#endif
}

bool FlashStore::savePose(float panServoDeg, float tiltServoDeg, bool force) {
    if (!m_ready) return false;

    if (!force && m_hasValid &&
        fabsf(panServoDeg  - m_record.panServoDeg)  < Config::Homing::FLASH_SAVE_MIN_DELTA_DEG &&
        fabsf(tiltServoDeg - m_record.tiltServoDeg) < Config::Homing::FLASH_SAVE_MIN_DELTA_DEG) {
        return true; // Unchanged: avoid unnecessary flash write
    }

    FlashRecord next = m_record;
    next.panServoDeg  = panServoDeg;
    next.tiltServoDeg = tiltServoDeg;
    return writeRecord(next);
}

bool FlashStore::saveCalibration(const FlashRecord &newRecord) {
    if (!m_ready) return false;
    FlashRecord copy = newRecord;
    return writeRecord(copy);
}

bool FlashStore::saveYawMode(bool yaw180, float yawServo0Deg, float yawGear) {
    if (!m_ready) return false;
    FlashRecord next = m_record;
    if (yaw180) next.flags |= FlashFlags::YAW_180_MODE;
    else        next.flags &= ~FlashFlags::YAW_180_MODE;
    next.flags &= ~FlashFlags::COMPASS_VALID; // New mechanical gear/zero mode requires fresh compass if desired
    next.yawServo0PanelDeg = yawServo0Deg;
    next.yawGearRatio      = yawGear;
    return writeRecord(next);
}

bool FlashStore::savePanInverted(bool panInverted, float logicalPanDeg) {
    if (!m_ready) return false;
    FlashRecord next = m_record;
    if (panInverted) next.flags |= FlashFlags::PAN_INVERTED;
    else             next.flags &= ~FlashFlags::PAN_INVERTED;
    next.panServoDeg = logicalPanDeg;
    return writeRecord(next);
}

bool FlashStore::eraseAll() {
#if HAS_MBED_FLASH_IAP
    if (!m_ready) return false;
    mbed::FlashIAP flash;
    if (flash.init() != 0) return false;
    const int rc = flash.erase(m_sectorAddr, m_sectorSize);
    flash.deinit();
    if (rc == 0) {
        m_nextSlot = 0;
        m_hasValid = false;
        m_record.seq = 0;
        m_record.flags = 0;
        return true;
    }
    return false;
#else
    return false;
#endif
}

