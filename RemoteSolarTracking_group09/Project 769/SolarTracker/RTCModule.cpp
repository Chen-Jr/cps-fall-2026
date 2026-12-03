#include "RTCModule.h"
#include "I2CManager.h"

// -----------------------------------------------------------------------------
// DS3231 Register Addresses
// -----------------------------------------------------------------------------
static constexpr uint8_t DS3231_REG_TIME        = 0x00;
static constexpr uint8_t DS3231_REG_CONTROL     = 0x0E;
static constexpr uint8_t DS3231_REG_STATUS      = 0x0F;
static constexpr uint8_t DS3231_REG_TEMP_MSB    = 0x11;
static constexpr uint8_t DS3231_REG_TEMP_LSB    = 0x12;

// -----------------------------------------------------------------------------
// DS1302 Command Bytes
// Command byte layout: bit7 = 1, bit6 = RAM(1)/Clock(0), bits5..1 = address, bit0 = RD(1)/WR(0)
// -----------------------------------------------------------------------------
static constexpr uint8_t DS1302_CMD_SECONDS_WR  = 0x80; // Seconds register (bit7 = Clock Halt)
static constexpr uint8_t DS1302_CMD_WP_WR       = 0x8E; // Write-protect register (bit7 = WP)
static constexpr uint8_t DS1302_CMD_RAM0_WR     = 0xC0; // First byte of battery-backed RAM (presence test)
static constexpr uint8_t DS1302_CMD_BURST_RD    = 0xBF; // Clock burst read  (8 bytes)
static constexpr uint8_t DS1302_CMD_BURST_WR    = 0xBE; // Clock burst write (8 bytes)
static constexpr uint8_t DS1302_BIT_READ        = 0x01; // OR into a write command to make it a read
static constexpr uint8_t DS1302_HALF_CLK_US     = 2;    // Half clock period (well within DS1302 limits at 3.3V)

RTCModule g_rtcModule;

RTCModule::RTCModule()
    : m_wire(&Wire), m_i2cAddress(Config::I2C::DS3231_RTC_ADDR), m_type(RTC_NONE) {
}

uint8_t RTCModule::bcdToDec(uint8_t val) {
    return ((val / 16 * 10) + (val % 16));
}

uint8_t RTCModule::decToBcd(uint8_t val) {
    return ((val / 10 * 16) + (val % 10));
}

/**
 * @brief Basic range check shared by both RTC backends
 */
bool RTCModule::isDateTimeSane(const SystemDateTime &dt) {
    return (dt.month >= 1 && dt.month <= 12 &&
            dt.day >= 1 && dt.day <= 31 &&
            dt.hour <= 23 &&
            dt.minute <= 59 &&
            dt.second <= 59);
}

const char* RTCModule::getTypeName() const {
    switch (m_type) {
        case RTC_DS3231: return "DS3231";
        case RTC_DS1302: return "DS1302";
        default:         return "NONE";
    }
}

// =============================================================================
// PUBLIC API (dispatches to the detected backend)
// =============================================================================

/**
 * @brief Auto-detect RTC: DS3231 on I2C first, then DS1302 on GPIO
 */
bool RTCModule::begin(TwoWire &wireInstance) {
    m_wire = &wireInstance;
    m_type = RTC_NONE;

    // 1) Try the DS3231 (I2C ACK at 0x68)
    if (ds3231Begin()) {
        m_type = RTC_DS3231;
        return true;
    }

    // 2) Fall back to the DS1302 (3-wire GPIO presence test)
    if (ds1302Begin()) {
        m_type = RTC_DS1302;
        return true;
    }

    return false;
}

bool RTCModule::readDateTime(SystemDateTime &outDateTime) {
    switch (m_type) {
        case RTC_DS3231: return ds3231Read(outDateTime);
        case RTC_DS1302: return ds1302Read(outDateTime);
        default:
            outDateTime.isValid = false;
            return false;
    }
}

bool RTCModule::setDateTime(const SystemDateTime &inDateTime) {
    // Reject obviously invalid timestamps before touching hardware
    if (inDateTime.year < 2000 || inDateTime.year > 2099 || !isDateTimeSane(inDateTime)) {
        return false;
    }

    switch (m_type) {
        case RTC_DS3231: return ds3231Write(inDateTime);
        case RTC_DS1302: return ds1302Write(inDateTime);
        default:         return false;
    }
}

bool RTCModule::hasLostPower() {
    switch (m_type) {
        case RTC_DS3231: return ds3231HasLostPower();
        case RTC_DS1302: return ds1302HasLostPower();
        default:         return true;
    }
}

float RTCModule::getBoardTemperature() {
    // Only the DS3231 has a temperature sensor
    if (m_type != RTC_DS3231) {
        return 0.0f;
    }

    m_wire->beginTransmission(m_i2cAddress);
    m_wire->write(DS3231_REG_TEMP_MSB);
    if (m_wire->endTransmission() != 0) {
        return 0.0f;
    }

    if (m_wire->requestFrom(m_i2cAddress, (uint8_t)2) != 2) {
        return 0.0f;
    }

    int8_t  msb = (int8_t)m_wire->read();
    uint8_t lsb = m_wire->read();

    // MSB has integer part with sign; upper 2 bits of LSB represent 0.25 C fractions
    float fraction = (lsb >> 6) * 0.25f;
    return (float)msb + (msb >= 0 ? fraction : -fraction);
}

// =============================================================================
// DS3231 BACKEND (I2C)
// =============================================================================

bool RTCModule::ds3231Begin() {
    // Test ping DS3231
    m_wire->beginTransmission(m_i2cAddress);
    if (m_wire->endTransmission() != 0) {
        return false; // No ACK from DS3231
    }

    // Ensure oscillator is running (Control register: EOSC bit 7 must be 0)
    m_wire->beginTransmission(m_i2cAddress);
    m_wire->write(DS3231_REG_CONTROL);
    m_wire->endTransmission();

    m_wire->requestFrom(m_i2cAddress, (uint8_t)1);
    if (m_wire->available()) {
        uint8_t ctrl = m_wire->read();
        if (ctrl & 0x80) { // If EOSC is set (oscillator disabled)
            ctrl &= ~0x80; // Clear EOSC to start oscillator
            m_wire->beginTransmission(m_i2cAddress);
            m_wire->write(DS3231_REG_CONTROL);
            m_wire->write(ctrl);
            m_wire->endTransmission();
        }
    }

    return true;
}

bool RTCModule::ds3231ReadReg(uint8_t reg, uint8_t &value) {
    m_wire->beginTransmission(m_i2cAddress);
    m_wire->write(reg);
    if (m_wire->endTransmission() != 0) return false;
    if (m_wire->requestFrom(m_i2cAddress, (uint8_t)1) != 1) return false;
    value = m_wire->read();
    return true;
}

bool RTCModule::ds3231WriteReg(uint8_t reg, uint8_t value) {
    m_wire->beginTransmission(m_i2cAddress);
    m_wire->write(reg);
    m_wire->write(value);
    return m_wire->endTransmission() == 0;
}

// -----------------------------------------------------------------------------
// DS3231 Alarm 1 (Phase 9 low-power wake source)
//   Registers 0x07..0x0A: seconds, minutes, hours, day/date. Bit 7 of each is the match
//   mask (A1M1..A1M4). Masks 0,0,0 + A1M4 = 1 -> fire when hour:min:sec match (daily).
//   Control 0x0E: bit2 INTCN (route alarm to INT/SQW), bit0 A1IE (alarm 1 interrupt).
//   Status  0x0F: bit0 A1F (alarm 1 fired flag, write 0 to clear).
// -----------------------------------------------------------------------------
static constexpr uint8_t DS3231_REG_ALARM1       = 0x07;
static constexpr uint8_t DS3231_CTRL_A1IE        = 0x01;
static constexpr uint8_t DS3231_CTRL_A2IE        = 0x02;
static constexpr uint8_t DS3231_CTRL_INTCN       = 0x04;
static constexpr uint8_t DS3231_STATUS_A1F       = 0x01;
static constexpr uint8_t DS3231_STATUS_A2F       = 0x02;

bool RTCModule::setAlarm(const SystemDateTime &when) {
    if (m_type != RTC_DS3231) return false;

    // Make sure no stale flag holds INT low, then program the time of day
    uint8_t status = 0;
    if (!ds3231ReadReg(DS3231_REG_STATUS, status)) return false;
    if (!ds3231WriteReg(DS3231_REG_STATUS, status & ~(DS3231_STATUS_A1F | DS3231_STATUS_A2F))) return false;

    m_wire->beginTransmission(m_i2cAddress);
    m_wire->write(DS3231_REG_ALARM1);
    m_wire->write(decToBcd(when.second) & 0x7F);  // A1M1 = 0
    m_wire->write(decToBcd(when.minute) & 0x7F);  // A1M2 = 0
    m_wire->write(decToBcd(when.hour)   & 0x3F);  // A1M3 = 0, 24-hour format
    m_wire->write(0x80);                          // A1M4 = 1 -> ignore date
    if (m_wire->endTransmission() != 0) return false;

    uint8_t ctrl = 0;
    if (!ds3231ReadReg(DS3231_REG_CONTROL, ctrl)) return false;
    ctrl |= (DS3231_CTRL_INTCN | DS3231_CTRL_A1IE);
    ctrl &= ~DS3231_CTRL_A2IE;
    return ds3231WriteReg(DS3231_REG_CONTROL, ctrl);
}

bool RTCModule::clearAlarm() {
    if (m_type != RTC_DS3231) return false;

    uint8_t ctrl = 0;
    if (!ds3231ReadReg(DS3231_REG_CONTROL, ctrl)) return false;
    ds3231WriteReg(DS3231_REG_CONTROL, ctrl & ~(DS3231_CTRL_A1IE | DS3231_CTRL_A2IE));

    uint8_t status = 0;
    if (!ds3231ReadReg(DS3231_REG_STATUS, status)) return false;
    return ds3231WriteReg(DS3231_REG_STATUS, status & ~(DS3231_STATUS_A1F | DS3231_STATUS_A2F));
}

bool RTCModule::ds3231HasLostPower() {
    m_wire->beginTransmission(m_i2cAddress);
    m_wire->write(DS3231_REG_STATUS);
    m_wire->endTransmission();

    m_wire->requestFrom(m_i2cAddress, (uint8_t)1);
    if (m_wire->available()) {
        uint8_t status = m_wire->read();
        return (status & 0x80) != 0; // OSF bit 7
    }
    return true;
}

bool RTCModule::ds3231Read(SystemDateTime &outDateTime) {
    m_wire->beginTransmission(m_i2cAddress);
    m_wire->write(DS3231_REG_TIME);
    uint8_t txStatus = m_wire->endTransmission();
    if (!g_i2cManager.logTransaction(m_i2cAddress, txStatus)) {
        outDateTime.isValid = false;
        return false;
    }

    // Request 7 timekeeper registers: sec, min, hour, dow, date, month, year
    const uint8_t bytesRequested = 7;
    if (m_wire->requestFrom(m_i2cAddress, bytesRequested) != bytesRequested) {
        g_i2cManager.logTransaction(m_i2cAddress, 1);
        outDateTime.isValid = false;
        return false;
    }

    uint8_t rawSec   = m_wire->read();
    uint8_t rawMin   = m_wire->read();
    uint8_t rawHour  = m_wire->read();
    m_wire->read(); // Skip day of week
    uint8_t rawDay   = m_wire->read();
    uint8_t rawMonth = m_wire->read();
    uint8_t rawYear  = m_wire->read();

    outDateTime.second = bcdToDec(rawSec & 0x7F);
    outDateTime.minute = bcdToDec(rawMin & 0x7F);

    // 24-hour mode conversion (DS3231 bit 6 is 12/24 flag)
    if (rawHour & 0x40) {
        // 12-hour format
        bool isPM = (rawHour & 0x20) != 0;
        uint8_t h = bcdToDec(rawHour & 0x1F);
        if (h == 12) h = 0;
        outDateTime.hour = isPM ? (h + 12) : h;
    } else {
        // 24-hour format
        outDateTime.hour = bcdToDec(rawHour & 0x3F);
    }

    outDateTime.day   = bcdToDec(rawDay & 0x3F);
    outDateTime.month = bcdToDec(rawMonth & 0x1F);
    outDateTime.year  = 2000 + bcdToDec(rawYear);

    // Basic sanity validation
    outDateTime.isValid = isDateTimeSane(outDateTime);

    return outDateTime.isValid;
}

bool RTCModule::ds3231Write(const SystemDateTime &inDateTime) {
    m_wire->beginTransmission(m_i2cAddress);
    m_wire->write(DS3231_REG_TIME);
    m_wire->write(decToBcd(inDateTime.second));
    m_wire->write(decToBcd(inDateTime.minute));
    m_wire->write(decToBcd(inDateTime.hour)); // 24-hr mode: bit 6 is 0
    m_wire->write(1); // Default day of week
    m_wire->write(decToBcd(inDateTime.day));
    m_wire->write(decToBcd(inDateTime.month));
    m_wire->write(decToBcd((uint8_t)(inDateTime.year % 100)));

    if (m_wire->endTransmission() != 0) {
        return false;
    }

    // Clear the Oscillator Stop Flag (OSF) in status register
    m_wire->beginTransmission(m_i2cAddress);
    m_wire->write(DS3231_REG_STATUS);
    m_wire->endTransmission();

    m_wire->requestFrom(m_i2cAddress, (uint8_t)1);
    if (m_wire->available()) {
        uint8_t status = m_wire->read();
        status &= ~0x80; // Clear OSF
        m_wire->beginTransmission(m_i2cAddress);
        m_wire->write(DS3231_REG_STATUS);
        m_wire->write(status);
        m_wire->endTransmission();
    }

    return true;
}

// =============================================================================
// DS1302 BACKEND (3-wire bit-banged: CE, IO, SCLK)
// =============================================================================

/**
 * @brief Begin a DS1302 transaction: raise CE with SCLK low
 */
void RTCModule::ds1302Start(bool read) {
    (void)read;
    digitalWrite(Config::Pins::DS1302_SCLK_PIN, LOW);
    digitalWrite(Config::Pins::DS1302_CE_PIN, HIGH);
    delayMicroseconds(DS1302_HALF_CLK_US * 2); // CE-to-clock setup time
}

/**
 * @brief End a DS1302 transaction: drop CE and release the data line
 */
void RTCModule::ds1302Stop() {
    digitalWrite(Config::Pins::DS1302_CE_PIN, LOW);
    pinMode(Config::Pins::DS1302_IO_PIN, INPUT);
    delayMicroseconds(DS1302_HALF_CLK_US * 2); // CE inactive time
}

/**
 * @brief Clock one byte out to the DS1302, LSB first (data latched on rising SCLK)
 */
void RTCModule::ds1302ShiftOut(uint8_t value) {
    pinMode(Config::Pins::DS1302_IO_PIN, OUTPUT);
    for (uint8_t i = 0; i < 8; i++) {
        digitalWrite(Config::Pins::DS1302_IO_PIN, (value >> i) & 0x01);
        delayMicroseconds(DS1302_HALF_CLK_US);
        digitalWrite(Config::Pins::DS1302_SCLK_PIN, HIGH);
        delayMicroseconds(DS1302_HALF_CLK_US);
        digitalWrite(Config::Pins::DS1302_SCLK_PIN, LOW);
    }
}

/**
 * @brief Clock one byte in from the DS1302, LSB first.
 * The chip drives the first data bit right after the falling edge of the last command bit,
 * so the first bit is sampled BEFORE the first pulse, and each later bit after its pulse.
 */
uint8_t RTCModule::ds1302ShiftIn() {
    uint8_t value = 0;
    pinMode(Config::Pins::DS1302_IO_PIN, INPUT);
    for (uint8_t i = 0; i < 8; i++) {
        delayMicroseconds(DS1302_HALF_CLK_US);
        if (digitalRead(Config::Pins::DS1302_IO_PIN)) {
            value |= (1 << i);
        }
        if (i < 7) { // No extra clock after the final bit
            digitalWrite(Config::Pins::DS1302_SCLK_PIN, HIGH);
            delayMicroseconds(DS1302_HALF_CLK_US);
            digitalWrite(Config::Pins::DS1302_SCLK_PIN, LOW);
        }
    }
    return value;
}

/**
 * @brief Read one DS1302 register
 * @param reg The register's WRITE command byte (e.g. 0x80 = seconds); the read bit is added here
 */
uint8_t RTCModule::ds1302ReadReg(uint8_t reg) {
    ds1302Start(true);
    // Send the read command. For a read, the chip takes over the data line after the
    // falling edge of the 8th command bit, so we release IO just before that edge.
    uint8_t cmd = reg | DS1302_BIT_READ;
    pinMode(Config::Pins::DS1302_IO_PIN, OUTPUT);
    for (uint8_t i = 0; i < 8; i++) {
        digitalWrite(Config::Pins::DS1302_IO_PIN, (cmd >> i) & 0x01);
        delayMicroseconds(DS1302_HALF_CLK_US);
        digitalWrite(Config::Pins::DS1302_SCLK_PIN, HIGH);
        delayMicroseconds(DS1302_HALF_CLK_US);
        if (i == 7) {
            pinMode(Config::Pins::DS1302_IO_PIN, INPUT); // Release before final falling edge
        }
        digitalWrite(Config::Pins::DS1302_SCLK_PIN, LOW);
    }
    uint8_t value = ds1302ShiftIn();
    ds1302Stop();
    return value;
}

/**
 * @brief Write one DS1302 register
 * @param reg The register's WRITE command byte
 */
void RTCModule::ds1302WriteReg(uint8_t reg, uint8_t value) {
    ds1302Start(false);
    ds1302ShiftOut(reg);
    ds1302ShiftOut(value);
    ds1302Stop();
}

/**
 * @brief Configure DS1302 pins and verify the chip is really present.
 * Presence test: write two different patterns into the chip's battery-backed RAM and read
 * them back. A missing chip (floating bus) will not echo both patterns.
 */
bool RTCModule::ds1302Begin() {
    pinMode(Config::Pins::DS1302_CE_PIN, OUTPUT);
    pinMode(Config::Pins::DS1302_SCLK_PIN, OUTPUT);
    pinMode(Config::Pins::DS1302_IO_PIN, INPUT);
    digitalWrite(Config::Pins::DS1302_CE_PIN, LOW);
    digitalWrite(Config::Pins::DS1302_SCLK_PIN, LOW);

    // Disable write protection so the RAM test (and later time writes) are accepted
    ds1302WriteReg(DS1302_CMD_WP_WR, 0x00);

    ds1302WriteReg(DS1302_CMD_RAM0_WR, 0xA5);
    if (ds1302ReadReg(DS1302_CMD_RAM0_WR) != 0xA5) return false;

    ds1302WriteReg(DS1302_CMD_RAM0_WR, 0x5A);
    if (ds1302ReadReg(DS1302_CMD_RAM0_WR) != 0x5A) return false;

    return true;
}

bool RTCModule::ds1302HasLostPower() {
    // Clock Halt (bit 7 of seconds) is set after first power-up or when the backup supply failed
    return (ds1302ReadReg(DS1302_CMD_SECONDS_WR) & 0x80) != 0;
}

bool RTCModule::ds1302Read(SystemDateTime &outDateTime) {
    // Burst read keeps all 7 time bytes consistent across a second rollover
    uint8_t raw[8];
    ds1302Start(true);
    {
        uint8_t cmd = DS1302_CMD_BURST_RD;
        pinMode(Config::Pins::DS1302_IO_PIN, OUTPUT);
        for (uint8_t i = 0; i < 8; i++) {
            digitalWrite(Config::Pins::DS1302_IO_PIN, (cmd >> i) & 0x01);
            delayMicroseconds(DS1302_HALF_CLK_US);
            digitalWrite(Config::Pins::DS1302_SCLK_PIN, HIGH);
            delayMicroseconds(DS1302_HALF_CLK_US);
            if (i == 7) {
                pinMode(Config::Pins::DS1302_IO_PIN, INPUT);
            }
            digitalWrite(Config::Pins::DS1302_SCLK_PIN, LOW);
        }
    }
    for (uint8_t b = 0; b < 8; b++) {
        raw[b] = ds1302ShiftIn();
        if (b < 7) { // Clock edge that advances to the next burst byte
            delayMicroseconds(DS1302_HALF_CLK_US);
            digitalWrite(Config::Pins::DS1302_SCLK_PIN, HIGH);
            delayMicroseconds(DS1302_HALF_CLK_US);
            digitalWrite(Config::Pins::DS1302_SCLK_PIN, LOW);
        }
    }
    ds1302Stop();

    // Burst order: seconds, minutes, hours, date, month, day-of-week, year, control
    outDateTime.second = bcdToDec(raw[0] & 0x7F); // bit7 = Clock Halt flag, masked off
    outDateTime.minute = bcdToDec(raw[1] & 0x7F);

    if (raw[2] & 0x80) {
        // 12-hour format: bit5 = PM, bit4 = tens digit
        bool isPM = (raw[2] & 0x20) != 0;
        uint8_t h = bcdToDec(raw[2] & 0x1F);
        if (h == 12) h = 0;
        outDateTime.hour = isPM ? (h + 12) : h;
    } else {
        // 24-hour format: bits 5..4 = tens digit
        outDateTime.hour = bcdToDec(raw[2] & 0x3F);
    }

    outDateTime.day   = bcdToDec(raw[3] & 0x3F);
    outDateTime.month = bcdToDec(raw[4] & 0x1F);
    outDateTime.year  = 2000 + bcdToDec(raw[6]);

    outDateTime.isValid = isDateTimeSane(outDateTime) && ((raw[0] & 0x80) == 0);
    return outDateTime.isValid;
}

bool RTCModule::ds1302Write(const SystemDateTime &in) {
    // Allow writes
    ds1302WriteReg(DS1302_CMD_WP_WR, 0x00);

    // Burst write all 8 bytes. Seconds bit7 (Clock Halt) = 0 starts the oscillator.
    ds1302Start(false);
    ds1302ShiftOut(DS1302_CMD_BURST_WR);
    ds1302ShiftOut(decToBcd(in.second) & 0x7F);
    ds1302ShiftOut(decToBcd(in.minute));
    ds1302ShiftOut(decToBcd(in.hour));          // bit7 = 0 -> 24-hour mode
    ds1302ShiftOut(decToBcd(in.day));
    ds1302ShiftOut(decToBcd(in.month));
    ds1302ShiftOut(1);                           // Day of week (unused)
    ds1302ShiftOut(decToBcd((uint8_t)(in.year % 100)));
    ds1302ShiftOut(0x00);                        // Control/WP byte (stay writable)
    ds1302Stop();

    // Read back and confirm the clock is running and holds a sane time
    SystemDateTime check;
    return ds1302Read(check);
}
