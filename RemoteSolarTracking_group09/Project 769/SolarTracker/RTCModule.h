#pragma once

#include <Arduino.h>
#include <Wire.h>
#include "Config.h"
#include "Types.h"

/**
 * @brief Dual-backend Real-Time Clock driver (Rev 2)
 *
 * Supports either of two RTC chips behind ONE interface, so the rest of the
 * firmware (scheduler, sun tracker, BLE time-sync) does not care which is fitted:
 *   - DS3231: high-precision TCXO RTC on I2C (0x68). Has alarm output + temperature sensor.
 *   - DS1302: low-cost RTC on a 3-wire GPIO bus (CE / IO / SCLK). No I2C, no alarm,
 *             no temperature sensor, and less accurate -> sync it regularly over BLE.
 *
 * begin() auto-detects the chip: it first probes I2C 0x68 (DS3231); if nothing answers,
 * it tries the DS1302 on its GPIO pins.
 * Communicates directly over Wire / bit-banged GPIO without external library bloat.
 */
class RTCModule {
public:
    /** @brief Which RTC chip was detected at boot */
    enum RTCType : uint8_t {
        RTC_NONE = 0,
        RTC_DS3231,
        RTC_DS1302
    };

    RTCModule();

    /**
     * @brief Auto-detect and initialize the RTC (DS3231 first, then DS1302)
     * @param wireInstance Reference to TwoWire bus used for the DS3231 (default: Wire)
     * @return true if either RTC chip responded
     */
    bool begin(TwoWire &wireInstance = Wire);

    /**
     * @brief Reads the current date and time from the active RTC
     * @param outDateTime Reference to populate with timestamp
     * @return true if read was successful
     */
    bool readDateTime(SystemDateTime &outDateTime);

    /**
     * @brief Sets the date and time on the active RTC (e.g. during time-sync from Pi/BLE)
     * @param inDateTime DateTime to write
     * @return true if successfully written
     */
    bool setDateTime(const SystemDateTime &inDateTime);

    /**
     * @brief Checks if the oscillator has stopped (e.g. backup battery ran out)
     * DS3231: Oscillator Stop Flag. DS1302: Clock Halt bit.
     * @return true if time may be invalid and requires synchronization
     */
    bool hasLostPower();

    /**
     * @brief Reads the DS3231 built-in TCXO temperature sensor
     * @return Temperature in degrees Celsius (0.0 if unavailable, e.g. on a DS1302)
     */
    float getBoardTemperature();

    /** @brief Returns which RTC chip is in use */
    RTCType getType() const { return m_type; }

    /** @brief Human-readable chip name for logs */
    const char* getTypeName() const;

    /**
     * @brief True if the chip has a hardware alarm output usable for low-power wake-up
     * Only the DS3231 has one; with a DS1302 the MCU's own low-power timer must be used.
     */
    bool hasAlarm() const { return m_type == RTC_DS3231; }

    /** @brief True if the chip has a temperature sensor (DS3231 only) */
    bool hasTemperatureSensor() const { return m_type == RTC_DS3231; }

    /**
     * @brief Arm DS3231 Alarm 1 to fire when the time of day matches (hour:minute:second)
     * Date is ignored (daily match), so it works for any wake-up within the next 24 h.
     * The INT/SQW pin is switched to alarm mode and pulled LOW when the alarm fires.
     * Clears any stale alarm flag first.
     * @return false on a DS1302 (no alarm) or I2C error
     */
    bool setAlarm(const SystemDateTime &when);

    /** @brief Clear the alarm flag (releases INT/SQW HIGH) and disable the alarm interrupt */
    bool clearAlarm();

private:
    TwoWire* m_wire;
    uint8_t  m_i2cAddress;
    RTCType  m_type;

    // ---- Shared helpers ----
    static uint8_t bcdToDec(uint8_t val);
    static uint8_t decToBcd(uint8_t val);
    static bool    isDateTimeSane(const SystemDateTime &dt);

    // ---- DS3231 backend (I2C) ----
    bool ds3231Begin();
    bool ds3231Read(SystemDateTime &out);
    bool ds3231Write(const SystemDateTime &in);
    bool ds3231HasLostPower();
    bool ds3231ReadReg(uint8_t reg, uint8_t &value);
    bool ds3231WriteReg(uint8_t reg, uint8_t value);

    // ---- DS1302 backend (3-wire bit-bang) ----
    bool    ds1302Begin();
    bool    ds1302Read(SystemDateTime &out);
    bool    ds1302Write(const SystemDateTime &in);
    bool    ds1302HasLostPower();
    uint8_t ds1302ReadReg(uint8_t reg);
    void    ds1302WriteReg(uint8_t reg, uint8_t value);
    void    ds1302ShiftOut(uint8_t value);
    uint8_t ds1302ShiftIn();
    void    ds1302Start(bool read);
    void    ds1302Stop();
};

extern RTCModule g_rtcModule;
