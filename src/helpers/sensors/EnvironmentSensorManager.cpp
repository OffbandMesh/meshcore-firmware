#include "EnvironmentSensorManager.h"
#include <MeshLog.h>  // #411: route GPS status through the serial-capture sink
#include <helpers/ClockSanity.h>  // #607: plausibility bounds on GPS clock sets
#include <helpers/sensors/SensorProbe.h>  // #1671: which table entries begin() starts

#include <Wire.h>

#if ENV_INCLUDE_GPS && defined(ESP32) && !defined(PIN_GPS_RX)
#include <driver/gpio.h>        // GPIO_IS_VALID_OUTPUT_GPIO
#include <soc/gpio_reg.h>       // #2358: the input-only GPS port's TX readback
#include <soc/gpio_sig_map.h>
#include <soc/soc_caps.h>
#endif

#if ENV_PIN_SDA && ENV_PIN_SCL
#define TELEM_WIRE &Wire1  // Use Wire1 as the I2C bus for Environment Sensors
#else
#define TELEM_WIRE &Wire  // Use default I2C bus for Environment Sensors
#endif

#ifndef ENV_SKIP_I2C_SENSOR_SCAN
#define ENV_SKIP_I2C_SENSOR_SCAN 0
#endif

// ============================================================
// Sensor library includes and static driver instances
// ============================================================

#if ENV_INCLUDE_BME680_BSEC
#ifndef TELEM_BME680_ADDRESS
#define TELEM_BME680_ADDRESS 0x76
#endif
#define TELEM_BME680_SEALEVELPRESSURE_HPA (1013.25)
#include <bsec.h>
#include <Adafruit_LittleFS.h>
#include <InternalFileSystem.h>
static const uint8_t bsec_config_iaq[] = {
#include "config/generic_33v_3s_28d/bsec_iaq.txt" // 3.3v, LP, 28 day background calibration window
};
static Bsec     bsec_iaq;
static float    bsec_temperature     = 0;
static float    bsec_humidity        = 0;
static float    bsec_pressure_hpa    = 0;
static float    bsec_iaq_val         = 0;
static uint8_t  bsec_accuracy        = 0;
static bool     bsec_active          = false;
static bool     bsec_data_ready      = false;
static bool     bsec_first_save_done = false;
static uint32_t bsec_last_save_ms    = 0;
#define BSEC_STATE_FILE "/bsec_state.bin"
#define BSEC_SAVE_INTERVAL_MS (8UL * 60 * 60 * 1000) // 8 hour state-save interval
#endif

#ifdef ENV_INCLUDE_BME680
#ifndef TELEM_BME680_ADDRESS
#define TELEM_BME680_ADDRESS 0x76
#endif
#define TELEM_BME680_SEALEVELPRESSURE_HPA (1013.25)
#include <Adafruit_BME680.h>
static Adafruit_BME680 BME680(TELEM_WIRE);
#endif

#ifdef ENV_INCLUDE_BMP085
#define TELEM_BMP085_SEALEVELPRESSURE_HPA (1013.25)
#include <Adafruit_BMP085.h>
static Adafruit_BMP085 BMP085;
#endif

#if ENV_INCLUDE_AHTX0
#ifndef TELEM_AHTX_ADDRESS
#define TELEM_AHTX_ADDRESS      0x38      // AHT10, AHT20 temperature and humidity sensor I2C address
#endif
#include <Adafruit_AHTX0.h>
static Adafruit_AHTX0 AHTX0;
#endif

#if ENV_INCLUDE_BME280
#ifndef TELEM_BME280_ADDRESS
#define TELEM_BME280_ADDRESS    0x76      // BME280 environmental sensor I2C address
#endif
#define TELEM_BME280_SEALEVELPRESSURE_HPA (1013.25)    // Atmospheric pressure at sea level
#include <Adafruit_BME280.h>
static Adafruit_BME280 BME280;
#endif

#if ENV_INCLUDE_BMP280
#ifndef TELEM_BMP280_ADDRESS
#define TELEM_BMP280_ADDRESS    0x76      // BMP280 environmental sensor I2C address
#endif
#define TELEM_BMP280_SEALEVELPRESSURE_HPA (1013.25)    // Atmospheric pressure at sea level
#include <Adafruit_BMP280.h>
static Adafruit_BMP280 BMP280(TELEM_WIRE);
#endif

#if ENV_INCLUDE_SHTC3
#include <Adafruit_SHTC3.h>
static Adafruit_SHTC3 SHTC3;
#endif

#if ENV_INCLUDE_SHT4X
#ifndef TELEM_SHT4X_ADDRESS
#define TELEM_SHT4X_ADDRESS 0x44
#endif
#include <SensirionI2cSht4x.h>
static SensirionI2cSht4x SHT4X;
#endif

#if ENV_INCLUDE_LPS22HB
#include <Arduino_LPS22HB.h>
LPS22HBClass LPS22HB(*TELEM_WIRE);
#endif

#if ENV_INCLUDE_INA3221
#ifndef TELEM_INA3221_ADDRESS
#define TELEM_INA3221_ADDRESS     0x42    // INA3221 3 channel current sensor I2C address
#endif
#ifndef TELEM_INA3221_SHUNT_VALUE
#define TELEM_INA3221_SHUNT_VALUE 0.100 // most variants will have a 0.1 ohm shunts
#endif
#ifndef TELEM_INA3221_NUM_CHANNELS
#define TELEM_INA3221_NUM_CHANNELS 3
#endif
#include <Adafruit_INA3221.h>
static Adafruit_INA3221 INA3221;
#endif

#if ENV_INCLUDE_INA219
#ifndef TELEM_INA219_ADDRESS
#define TELEM_INA219_ADDRESS    0x40      // INA219 single channel current sensor I2C address
#endif
#include <Adafruit_INA219.h>
static Adafruit_INA219 INA219(TELEM_INA219_ADDRESS);
#endif

#if ENV_INCLUDE_INA260
#ifndef TELEM_INA260_ADDRESS
#define TELEM_INA260_ADDRESS    0x41      // INA260 single channel current sensor I2C address
#endif
#include <Adafruit_INA260.h>
static Adafruit_INA260 INA260;
#endif

#if ENV_INCLUDE_INA226
#ifndef TELEM_INA226_ADDRESS
#define TELEM_INA226_ADDRESS     0x44
#endif
#define TELEM_INA226_SHUNT_VALUE 0.100
#define TELEM_INA226_MAX_AMP     0.8
#include <INA226.h>
static INA226 INA226(TELEM_INA226_ADDRESS, TELEM_WIRE);
#endif

#if ENV_INCLUDE_MLX90614
#ifndef TELEM_MLX90614_ADDRESS
#define TELEM_MLX90614_ADDRESS 0x5A      // MLX90614 IR temperature sensor I2C address
#endif
#include <Adafruit_MLX90614.h>
static Adafruit_MLX90614 MLX90614;
#endif

#if ENV_INCLUDE_VL53L0X
#ifndef TELEM_VL53L0X_ADDRESS
#define TELEM_VL53L0X_ADDRESS 0x29      // VL53L0X time-of-flight distance sensor I2C address
#endif
#include <Adafruit_VL53L0X.h>
static Adafruit_VL53L0X VL53L0X;
#endif

#if ENV_INCLUDE_RAK12035
#ifndef TELEM_RAK12035_ADDRESS
#define TELEM_RAK12035_ADDRESS 0x20      // RAK12035 Soil Moisture sensor I2C address
#endif
#include "RAK12035_SoilMoisture.h"
static RAK12035_SoilMoisture RAK12035;
#endif

// RAK3401 companion opts out of GPS via -D RAK3401_NO_GPS: on this board the GPS probe
// (gpsIsAwake) toggles WB_IO2 = PIN_3V3_EN = the radio power-enable, and a failed probe
// leaves it floating -> SX1262 TCXO can't start (-707). Repeater (has GPS) keeps the path.
#if ENV_INCLUDE_GPS && defined(RAK_BOARD) && !defined(RAK_WISMESH_TAG) && !defined(RAK3401_NO_GPS)
#define RAK_WISBLOCK_GPS
#endif

#ifdef RAK_WISBLOCK_GPS
static uint32_t gpsResetPin = 0;
static bool i2cGPSFlag = false;
static bool serialGPSFlag = false;
#ifndef TELEM_RAK12500_ADDRESS
#define TELEM_RAK12500_ADDRESS   0x42     //RAK12500 Ublox GPS via i2c
#endif
#include <SparkFun_u-blox_GNSS_Arduino_Library.h>
static SFE_UBLOX_GNSS ublox_GNSS;

class RAK12500LocationProvider : public LocationProvider {
  long _lat = 0;
  long _lng = 0;
  long _alt = 0;
  int _sats = 0;
  long _epoch = 0;
  bool _fix = false;
  mesh::RTCClock* _clock = nullptr;                          // #152: inherited from the UART provider; the manager syncs the clock from getTimestamp()
public:
  void setClock(mesh::RTCClock* clock) { _clock = clock; }   // #152
  mesh::RTCClock* getClock() override { return _clock; }     // #152: idempotent re-init hand-off
  long getLatitude() override { return _lat; }
  long getLongitude() override { return _lng; }
  long getAltitude() override { return _alt; }
  long satellitesCount() override { return _sats; }
  bool isValid() override { return _fix; }
  long getTimestamp() override { return _epoch; }
  void sendSentence(const char * sentence) override { }
  void reset() override { }
  void begin() override { }
  void stop() override { }
  void loop() override {
    if (ublox_GNSS.getGnssFixOk(8)) {
      _fix = true;
      _lat = ublox_GNSS.getLatitude(2) / 10;
      _lng = ublox_GNSS.getLongitude(2) / 10;
      _alt = ublox_GNSS.getAltitude(2);
      _sats = ublox_GNSS.getSIV(2);
    } else {
      _fix = false;
    }
    _epoch = ublox_GNSS.getUnixEpoch(2);   // #152: GPS time; the manager syncs the clock from getTimestamp()
  }
  bool isEnabled() override { return true; }
};

static RAK12500LocationProvider RAK12500_provider;
#endif

// ============================================================
// I2C bus scanner
// Probes every valid address and records which ones ACK.
// This runs before any sensor library is touched, so a missing
// or misbehaving device cannot stall or crash the boot sequence.
// ============================================================

static void scanI2CBus(TwoWire* wire, bool found[128]) {
  for (uint8_t addr = 0x08; addr < 0x78; addr++) {
    wire->beginTransmission(addr);
    found[addr] = (wire->endTransmission() == 0);
  }
}

// ============================================================
// Per-sensor init and query functions
//
// init(wire, address) — called only when the address was seen
//   on the bus. Returns 0 on failure, or the number of
//   telemetry channels the sensor will consume (1 for all
//   single-output sensors; INA3221 returns one per enabled
//   hardware channel; MLX90614 and RAK12035+calibration
//   return 2).
//
// query(channel, sub_channel, lpp) — called once per active
//   sensor entry during querySensors(). sub_channel is always
//   0 for single-output sensors.
// ============================================================

#if ENV_INCLUDE_AHTX0
static uint8_t init_ahtx0(TwoWire* wire, uint8_t addr) {
  return AHTX0.begin(wire, 0, addr) ? 1 : 0;
}
static void query_ahtx0(uint8_t ch, uint8_t, CayenneLPP& lpp) {
  sensors_event_t humidity, temp;
  AHTX0.getEvent(&humidity, &temp);
  lpp.addTemperature(ch, temp.temperature);
  lpp.addRelativeHumidity(ch, humidity.relative_humidity);
}
#endif

#ifdef ENV_INCLUDE_BME680
static uint8_t init_bme680(TwoWire*, uint8_t addr) {
  // Wire was set in the static constructor; begin() takes address only.
  return BME680.begin(addr) ? 1 : 0;
}
static void query_bme680(uint8_t ch, uint8_t, CayenneLPP& lpp) {
  if (BME680.performReading()) {
    lpp.addTemperature(ch, BME680.temperature);
    lpp.addRelativeHumidity(ch, BME680.humidity);
    const float pressure_hpa = BME680.pressure / 100.0f;
    lpp.addBarometricPressure(ch, pressure_hpa);
    lpp.addAltitude(ch, 44330.0f * (1.0f - powf(pressure_hpa / (float)TELEM_BME680_SEALEVELPRESSURE_HPA, 0.1903f)));
    lpp.addGenericSensor(ch, BME680.gas_resistance);
  }
}
#endif

#if ENV_INCLUDE_BME280
static uint8_t init_bme280(TwoWire* wire, uint8_t addr) {
  if (!BME280.begin(addr, wire)) return 0;
  BME280.setSampling(Adafruit_BME280::MODE_FORCED,
                     Adafruit_BME280::SAMPLING_X1,
                     Adafruit_BME280::SAMPLING_X1,
                     Adafruit_BME280::SAMPLING_X1,
                     Adafruit_BME280::FILTER_OFF,
                     Adafruit_BME280::STANDBY_MS_1000);
  return 1;
}
static void query_bme280(uint8_t ch, uint8_t, CayenneLPP& lpp) {
  if (BME280.takeForcedMeasurement()) {
    lpp.addTemperature(ch, BME280.readTemperature());
    lpp.addRelativeHumidity(ch, BME280.readHumidity());
    lpp.addBarometricPressure(ch, BME280.readPressure() / 100);
    lpp.addAltitude(ch, BME280.readAltitude(TELEM_BME280_SEALEVELPRESSURE_HPA));
  }
}
#endif

#if ENV_INCLUDE_BMP280
static uint8_t init_bmp280(TwoWire*, uint8_t addr) {
  // BMP280 static instance was constructed with TELEM_WIRE; begin() uses it.
  return BMP280.begin(addr) ? 1 : 0;
}
static void query_bmp280(uint8_t ch, uint8_t, CayenneLPP& lpp) {
  lpp.addTemperature(ch, BMP280.readTemperature());
  lpp.addBarometricPressure(ch, BMP280.readPressure() / 100);
  lpp.addAltitude(ch, BMP280.readAltitude(TELEM_BMP280_SEALEVELPRESSURE_HPA));
}
#endif

#if ENV_INCLUDE_SHTC3
static uint8_t init_shtc3(TwoWire* wire, uint8_t) {
  // Adafruit_SHTC3::begin() does not accept an address (fixed at 0x70).
  return SHTC3.begin(wire) ? 1 : 0;
}
static void query_shtc3(uint8_t ch, uint8_t, CayenneLPP& lpp) {
  sensors_event_t humidity, temp;
  SHTC3.getEvent(&humidity, &temp);
  lpp.addTemperature(ch, temp.temperature);
  lpp.addRelativeHumidity(ch, humidity.relative_humidity);
}
#endif

#if ENV_INCLUDE_SHT4X
static uint8_t init_sht4x(TwoWire* wire, uint8_t addr) {
  // SensirionI2cSht4x::begin() does not probe the hardware; use serialNumber()
  // as the actual presence check since it performs a real I2C transaction.
  SHT4X.begin(*wire, addr);
  uint32_t serial = 0;
  return (SHT4X.serialNumber(serial) == 0) ? 1 : 0;
}
static void query_sht4x(uint8_t ch, uint8_t, CayenneLPP& lpp) {
  float temperature, humidity;
  if (SHT4X.measureLowestPrecision(temperature, humidity) == 0) {
    lpp.addTemperature(ch, temperature);
    lpp.addRelativeHumidity(ch, humidity);
  }
}
#endif

#if ENV_INCLUDE_LPS22HB
static uint8_t init_lps22hb(TwoWire*, uint8_t) {
  // LPS22HBClass is constructed with the wire reference; begin() uses it.
  return LPS22HB.begin() ? 1 : 0;
}
static void query_lps22hb(uint8_t ch, uint8_t, CayenneLPP& lpp) {
  lpp.addTemperature(ch, LPS22HB.readTemperature());
  lpp.addBarometricPressure(ch, LPS22HB.readPressure() * 10); // convert kPa to hPa
}
#endif

#if ENV_INCLUDE_INA3221
static uint8_t init_ina3221(TwoWire* wire, uint8_t addr) {
  if (!INA3221.begin(addr, wire)) return 0;
  for (int i = 0; i < TELEM_INA3221_NUM_CHANNELS; i++) {
    INA3221.setShuntResistance(i, TELEM_INA3221_SHUNT_VALUE);
  }
  // Each enabled hardware channel becomes its own telemetry channel.
  uint8_t enabled = 0;
  for (int i = 0; i < TELEM_INA3221_NUM_CHANNELS; i++) {
    if (INA3221.isChannelEnabled(i)) enabled++;
  }
  return enabled > 0 ? enabled : 1;
}
static void query_ina3221(uint8_t ch, uint8_t sub_ch, CayenneLPP& lpp) {
  // sub_ch is the index of the nth enabled hardware channel.
  uint8_t seen = 0;
  for (int i = 0; i < TELEM_INA3221_NUM_CHANNELS; i++) {
    if (INA3221.isChannelEnabled(i)) {
      if (seen == sub_ch) {
        float v = INA3221.getBusVoltage(i);
        float c = INA3221.getCurrentAmps(i);
        lpp.addVoltage(ch, v);
        lpp.addCurrent(ch, c);
        lpp.addPower(ch, v * c);
        return;
      }
      seen++;
    }
  }
}
#endif

#if ENV_INCLUDE_INA219
static uint8_t init_ina219(TwoWire* wire, uint8_t) {
  // INA219 static instance was constructed with the address; begin() uses it.
  return INA219.begin(wire) ? 1 : 0;
}
static void query_ina219(uint8_t ch, uint8_t, CayenneLPP& lpp) {
  lpp.addVoltage(ch, INA219.getBusVoltage_V());
  lpp.addCurrent(ch, INA219.getCurrent_mA() / 1000.0f);
  lpp.addPower(ch, INA219.getPower_mW() / 1000.0f);
}
#endif

#if ENV_INCLUDE_INA260
static uint8_t init_ina260(TwoWire* wire, uint8_t addr) {
  return INA260.begin(addr, wire) ? 1 : 0;
}
static void query_ina260(uint8_t ch, uint8_t, CayenneLPP& lpp) {
  lpp.addVoltage(ch, INA260.readBusVoltage() / 1000.0f);
  lpp.addCurrent(ch, INA260.readCurrent() / 1000.0f);
  lpp.addPower(ch, INA260.readPower() / 1000.0f);
}
#endif

#if ENV_INCLUDE_INA226
static uint8_t init_ina226(TwoWire*, uint8_t) {
  // INA226 static instance was constructed with address and wire.
  if (!INA226.begin()) return 0;
  INA226.setMaxCurrentShunt(TELEM_INA226_MAX_AMP, TELEM_INA226_SHUNT_VALUE);
  return 1;
}
static void query_ina226(uint8_t ch, uint8_t, CayenneLPP& lpp) {
  lpp.addVoltage(ch, INA226.getBusVoltage());
  lpp.addCurrent(ch, INA226.getCurrent_mA() / 1000.0f);
  lpp.addPower(ch, INA226.getPower_mW() / 1000.0f);
}
#endif

#if ENV_INCLUDE_MLX90614
static uint8_t init_mlx90614(TwoWire* wire, uint8_t addr) {
  return MLX90614.begin(addr, wire) ? 2 : 0;  // 2 channels: object temp, ambient temp
}
static void query_mlx90614(uint8_t ch, uint8_t sub_ch, CayenneLPP& lpp) {
  if (sub_ch == 0)
    lpp.addTemperature(ch, MLX90614.readObjectTempC());
  else
    lpp.addTemperature(ch, MLX90614.readAmbientTempC());
}
#endif

#if ENV_INCLUDE_VL53L0X
static uint8_t init_vl53l0x(TwoWire* wire, uint8_t addr) {
  return VL53L0X.begin(addr, false, wire) ? 1 : 0;
}
static void query_vl53l0x(uint8_t ch, uint8_t, CayenneLPP& lpp) {
  VL53L0X_RangingMeasurementData_t measure;
  VL53L0X.rangingTest(&measure, false);
  lpp.addDistance(ch, measure.RangeStatus != 4 ? measure.RangeMilliMeter / 1000.0f : 0.0f);
}
#endif

#ifdef ENV_INCLUDE_BMP085
static uint8_t init_bmp085(TwoWire* wire, uint8_t) {
  return BMP085.begin(0, wire) ? 1 : 0;  // mode 0 = ULTRALOWPOWER
}
static void query_bmp085(uint8_t ch, uint8_t, CayenneLPP& lpp) {
  lpp.addTemperature(ch, BMP085.readTemperature());
  lpp.addBarometricPressure(ch, BMP085.readPressure() / 100);
  lpp.addAltitude(ch, BMP085.readAltitude(TELEM_BMP085_SEALEVELPRESSURE_HPA * 100));
}
#endif

#if ENV_INCLUDE_RAK12035
static uint8_t init_rak12035(TwoWire* wire, uint8_t addr) {
  // RAK12035 requires setup() before begin().
  RAK12035.setup(*wire);
  if (!RAK12035.begin(addr)) return 0;
#ifdef ENABLE_RAK12035_CALIBRATION
  return 2;  // moisture channel + calibration channel
#else
  return 1;
#endif
}
static void query_rak12035(uint8_t ch, uint8_t sub_ch, CayenneLPP& lpp) {
  if (sub_ch == 0) {
    lpp.addTemperature(ch, RAK12035.get_sensor_temperature());
    lpp.addPercentage(ch, RAK12035.get_sensor_moisture());
  } else {
#ifdef ENABLE_RAK12035_CALIBRATION
    float cap = RAK12035.get_sensor_capacitance();
    float wet = RAK12035.get_humidity_full();
    float dry = RAK12035.get_humidity_zero();
    lpp.addFrequency(ch, cap);
    lpp.addTemperature(ch, wet);
    lpp.addPower(ch, dry);
    if (cap > dry) RAK12035.set_humidity_zero(cap);
    if (cap < wet) RAK12035.set_humidity_full(cap);
#endif
  }
}
#endif

#if ENV_INCLUDE_BME680_BSEC
static void bsec_load_state() {
  using namespace Adafruit_LittleFS_Namespace;
  File f = InternalFS.open(BSEC_STATE_FILE, FILE_O_READ);
  if (!f) return;
  uint8_t state[BSEC_MAX_STATE_BLOB_SIZE];
  f.read(state, BSEC_MAX_STATE_BLOB_SIZE);
  f.close();
  bsec_iaq.setState(state);
}

static void bsec_save_state() {
  using namespace Adafruit_LittleFS_Namespace;
  uint8_t state[BSEC_MAX_STATE_BLOB_SIZE];
  bsec_iaq.getState(state);
  InternalFS.remove(BSEC_STATE_FILE);
  File f = InternalFS.open(BSEC_STATE_FILE, FILE_O_WRITE);
  if (!f) return;
  f.write(state, BSEC_MAX_STATE_BLOB_SIZE);
  f.close();
}

static uint8_t init_bme680_bsec(TwoWire* wire, uint8_t addr) {
  bsec_iaq.begin(addr, *wire);
  if (bsec_iaq.bsecStatus != BSEC_OK) return 0;

  bsec_iaq.setConfig(bsec_config_iaq);
  if (bsec_iaq.bsecStatus != BSEC_OK) return 0;

  bsec_virtual_sensor_t outputs[] = {
    BSEC_OUTPUT_IAQ,
    BSEC_OUTPUT_SENSOR_HEAT_COMPENSATED_TEMPERATURE,
    BSEC_OUTPUT_SENSOR_HEAT_COMPENSATED_HUMIDITY,
    BSEC_OUTPUT_RAW_PRESSURE,
    BSEC_OUTPUT_STABILIZATION_STATUS,
    BSEC_OUTPUT_RUN_IN_STATUS,
  };
  bsec_iaq.updateSubscription(outputs, 6, BSEC_SAMPLE_RATE_LP);
  if (bsec_iaq.bsecStatus != BSEC_OK) return 0;

  bsec_load_state();
  bsec_active = true;
  return 1;
}

static void query_bme680_bsec(uint8_t ch, uint8_t, CayenneLPP& lpp) {
  if (!bsec_data_ready) return;
  lpp.addTemperature(ch, bsec_temperature);
  lpp.addRelativeHumidity(ch, bsec_humidity);
  lpp.addBarometricPressure(ch, bsec_pressure_hpa);
  lpp.addAltitude(ch, 44330.0f * (1.0f - powf(bsec_pressure_hpa / (float)TELEM_BME680_SEALEVELPRESSURE_HPA, 0.1903f)));
  lpp.addGenericSensor(ch, (uint16_t)bsec_iaq_val);
  lpp.addAnalogInput(ch, (float)bsec_accuracy);
}
#endif

// ============================================================
// Sensor descriptor table
//
// Each entry maps an I2C address to a sensor's init and query
// functions. Only entries whose ENV_INCLUDE_* guard is defined
// are compiled in. The sentinel at the end keeps the array
// non-empty regardless of which sensors are enabled.
//
// Ordering here determines channel assignment at runtime:
// the first detected+initialized sensor gets channel 2, the
// next gets channel 3, and so on.
// ============================================================

struct SensorDef {
  uint8_t     address;
  const char* name;
  uint8_t   (*init)(TwoWire* wire, uint8_t address);
  void      (*query)(uint8_t channel, uint8_t sub_channel, CayenneLPP& telemetry);
};

static const SensorDef SENSOR_TABLE[] = {
#if ENV_INCLUDE_AHTX0
  { TELEM_AHTX_ADDRESS,    "AHT10/AHT20", init_ahtx0,    query_ahtx0    },
#endif
#ifdef ENV_INCLUDE_BME680
  { TELEM_BME680_ADDRESS,  "BME680",       init_bme680,   query_bme680   },
#endif
#if ENV_INCLUDE_BME680_BSEC
  { TELEM_BME680_ADDRESS,  "BME680+BSEC",   init_bme680_bsec, query_bme680_bsec },
#endif
#if ENV_INCLUDE_BME280
  { TELEM_BME280_ADDRESS,  "BME280",       init_bme280,   query_bme280   },
#endif
#if ENV_INCLUDE_BMP280
  { TELEM_BMP280_ADDRESS,  "BMP280",       init_bmp280,   query_bmp280   },
#endif
#if ENV_INCLUDE_SHTC3
  { 0x70,                  "SHTC3",        init_shtc3,    query_shtc3    },
#endif
#if ENV_INCLUDE_SHT4X
  { TELEM_SHT4X_ADDRESS,   "SHT4X",        init_sht4x,    query_sht4x    },
#endif
#if ENV_INCLUDE_LPS22HB
  { 0x5C,                  "LPS22HB",      init_lps22hb,  query_lps22hb  },
#endif
#if ENV_INCLUDE_INA3221
  { TELEM_INA3221_ADDRESS, "INA3221",      init_ina3221,  query_ina3221  },
#endif
#if ENV_INCLUDE_INA219
  { TELEM_INA219_ADDRESS,  "INA219",       init_ina219,   query_ina219   },
#endif
#if ENV_INCLUDE_INA260
  { TELEM_INA260_ADDRESS,  "INA260",       init_ina260,   query_ina260   },
#endif
#if ENV_INCLUDE_INA226
  { TELEM_INA226_ADDRESS,  "INA226",       init_ina226,   query_ina226   },
#endif
#if ENV_INCLUDE_MLX90614
  { TELEM_MLX90614_ADDRESS,"MLX90614",     init_mlx90614, query_mlx90614 },
#endif
#if ENV_INCLUDE_VL53L0X
  { TELEM_VL53L0X_ADDRESS, "VL53L0X",      init_vl53l0x,  query_vl53l0x  },
#endif
#ifdef ENV_INCLUDE_BMP085
  { 0x77,                  "BMP085",       init_bmp085,   query_bmp085   },
#endif
#if ENV_INCLUDE_RAK12035
  { TELEM_RAK12035_ADDRESS,"RAK12035",     init_rak12035, query_rak12035 },
#endif
  { 0, nullptr, nullptr, nullptr }  // sentinel — keeps the array non-empty
};

static const size_t SENSOR_TABLE_SIZE = (sizeof(SENSOR_TABLE) / sizeof(SENSOR_TABLE[0])) - 1;

// #1661, #1671: the Bosch parts also answer at 0x77 (an address pin; many
// breakouts ship there). These are fallbacks: runProbe tries them only after
// every entry above, so an existing node's channels don't move and a part
// already started at 0x77 (BMP085) is never probed by a Bosch driver.
static const SensorDef SENSOR_FALLBACK_TABLE[] = {
#ifdef ENV_INCLUDE_BME680
  { 0x77,                  "BME680",       init_bme680,   query_bme680   },
#endif
#if ENV_INCLUDE_BME280
  { 0x77,                  "BME280",       init_bme280,   query_bme280   },
#endif
#if ENV_INCLUDE_BMP280
  { 0x77,                  "BMP280",       init_bmp280,   query_bmp280   },
#endif
  { 0, nullptr, nullptr, nullptr }  // sentinel — keeps the array non-empty
};

static const size_t SENSOR_FALLBACK_SIZE = (sizeof(SENSOR_FALLBACK_TABLE) / sizeof(SENSOR_FALLBACK_TABLE[0])) - 1;
static const size_t SENSOR_PROBE_SIZE = SENSOR_TABLE_SIZE + SENSOR_FALLBACK_SIZE;

// The probe's index space: the table, then the fallbacks.
static const SensorDef& probeDef(size_t i) {
  return i < SENSOR_TABLE_SIZE ? SENSOR_TABLE[i] : SENSOR_FALLBACK_TABLE[i - SENSOR_TABLE_SIZE];
}

// ============================================================
// begin() — scan the I2C bus, then initialize only what was
// found. A sensor whose address does not ACK during the scan
// is never touched by a library call, preventing hangs or
// crashes caused by absent or misbehaving hardware.
// ============================================================

bool EnvironmentSensorManager::begin() {
  #if ENV_INCLUDE_GPS
  #ifdef RAK_WISBLOCK_GPS
  rakGPSInit();
  #else
  initBasicGPS();
  #endif
  #endif

  #if ENV_PIN_SDA && ENV_PIN_SCL
    #ifdef NRF52_PLATFORM
  Wire1.setPins(ENV_PIN_SDA, ENV_PIN_SCL);
  Wire1.setClock(100000);
  Wire1.begin();
    #else
  Wire1.begin(ENV_PIN_SDA, ENV_PIN_SCL, 100000);
    #endif
  MESH_DEBUG_PRINTLN("Second I2C initialized on pins SDA: %d SCL: %d", ENV_PIN_SDA, ENV_PIN_SCL);
  #endif

#if ENV_SKIP_I2C_SENSOR_SCAN
  // #294: boards that declare their I2C bus must not be blind-scanned. On the
  // MeshSmith Photon-1W ESP32-C6 the scan wedges the C6 I2C peripheral (hangs at
  // addr 0x0d) and never returns, so setup() never reaches loop() and the node is
  // dead on the mesh. Guard + the ENV_SKIP_I2C_SENSOR_SCAN flag are vendored from
  // MeshSmith's fork (their variant defines the flag; our tree was missing the guard).
  MESH_DEBUG_PRINTLN("I2C sensor scan disabled for this board");
  return true;
#endif

  // Scan the I2C bus before touching any sensor library.
  bool detected[128] = {};
  scanI2CBus(TELEM_WIRE, detected);

  // Start only what answered, by the rules in SensorProbe.h (#1661, #1671):
  // a claimed address isn't probed by another driver, one sensor per
  // driver, table order kept.
  offband::sensors::ProbeEntry entries[SENSOR_PROBE_SIZE ? SENSOR_PROBE_SIZE : 1];
  for (size_t i = 0; i < SENSOR_PROBE_SIZE; i++) {
    const SensorDef& def = probeDef(i);
    entries[i] = {def.address, reinterpret_cast<uintptr_t>(def.query), i >= SENSOR_TABLE_SIZE};
  }
  offband::sensors::ProbeHit hits[MAX_ACTIVE_SENSORS];
  const size_t n = offband::sensors::runProbe(
      entries, SENSOR_PROBE_SIZE, detected,
      [](size_t i) -> uint8_t {
        const SensorDef& def = probeDef(i);
        const uint8_t subs = def.init(TELEM_WIRE, def.address);
        if (subs) MESH_DEBUG_PRINTLN("Found %s at address: %02X", def.name, def.address);
        else MESH_DEBUG_PRINTLN("%s at %02X is not that part, or failed to start", def.name, def.address);
        return subs;
      },
      hits, MAX_ACTIVE_SENSORS);
  _active_sensor_count = 0;
  for (size_t h = 0; h < n; h++) {
    const SensorDef& def = probeDef(hits[h].entry);
    _active_sensors[_active_sensor_count++] = {def.query, hits[h].sub, def.name};
  }

  return true;
}

// ============================================================
// querySensors() — GPS stays on channel 1; each active sensor
// gets the next available channel in the order it was
// initialized.
// ============================================================

bool EnvironmentSensorManager::querySensors(uint8_t requester_permissions, CayenneLPP& telemetry) {
  next_available_channel = TELEM_CHANNEL_SELF + 1;

  if (requester_permissions & TELEM_PERM_LOCATION && gps_active) {
    telemetry.addGPS(TELEM_CHANNEL_SELF, node_lat, node_lon, node_altitude);
  }

  if (requester_permissions & TELEM_PERM_ENVIRONMENT) {
    for (int i = 0; i < _active_sensor_count; i++) {
      _active_sensors[i].query(next_available_channel, _active_sensors[i].sub_channel, telemetry);
      next_available_channel++;
    }
  }

  return true;
}


int EnvironmentSensorManager::getNumSettings() const {
  int settings = 0;
  #if ENV_INCLUDE_GPS
    settings++;  // #149: board has a GPS interface -> always expose the toggle. Runtime
                 // presence is reported via gps_detected / the 0xC1 query, NOT this gate
                 // (gating on a one-shot detect created the chicken-egg that blocked enable).
  #endif
  return settings;
}

const char* EnvironmentSensorManager::getSettingName(int i) const {
  int settings = 0;
  #if ENV_INCLUDE_GPS
    if (i == settings++) {
      return "gps";
    }
  #endif
  return NULL;
}

const char* EnvironmentSensorManager::getSettingValue(int i) const {
  int settings = 0;
  #if ENV_INCLUDE_GPS
    if (i == settings++) {
      return gps_active ? "1" : "0";
    }
  #endif
  return NULL;
}

bool EnvironmentSensorManager::setSettingValue(const char* name, const char* value) {
  #if ENV_INCLUDE_GPS
  if (strcmp(name, "gps") == 0) {
    if (strcmp(value, "0") == 0) {
      stop_gps();
    } else {
      start_gps();
    }
    return true;
  }
  if (strcmp(name, "gps_interval") == 0) {
    uint32_t interval_seconds = atoi(value);
    gps_update_interval_sec = interval_seconds > 0 ? interval_seconds : 1;
    return true;
  }
  #endif
  return false;  // not supported
}

#if ENV_INCLUDE_GPS
// Offband (#149): the live GPS state as ASCII. The rendering itself is in
// GpsStatusLine.h, free of Arduino so its text can be unit-tested; this reads the
// state off the manager and hands it over.
offband::GpsSnapshot EnvironmentSensorManager::gpsSnapshot() const {
  offband::GpsSnapshot g;
  g.detected = gps_detected;
  g.active   = gps_active;
  g.fix      = (_location != nullptr) && gps_active && _location->isValid();
  g.baud     = (uint32_t)_gps_baud;
  // 1e-6 deg, matching SELF_INFO. Checked in double space before the cast: a NaN or an
  // out-of-range value converts to nothing believable, and 0,0 renders `pos=invalid`.
  offband::toSanePosition(node_lat, node_lon, g.lat_ud, g.lon_ud);
  g.alt_cm   = offband::isNonFiniteDouble(node_altitude) ? 0 : (long)(node_altitude * 100.0);
  g.sats     = (_location != nullptr && gps_active) ? _location->satellitesCount() : 0;
  g.epoch    = (_location != nullptr) ? _location->getTimestamp() : 0;
  return g;
}

// The companion's CMD_OFFBAND_GPS query: a person asking their own device, over their
// own paired link, where it is. It gets the coordinates.
size_t EnvironmentSensorManager::getGpsStatusText(char* out, size_t cap) {
  return offband::formatGpsStatus(gpsSnapshot(), true, out, cap);
}

#if defined(ESP32)
// #149: hex-nibble value, -1 if not a hex digit (for the NMEA checksum check).
static int gps_hexval(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  return -1;
}
#endif  // ESP32 (gps_hexval)

#if defined(ESP32)
// #149: incremental NMEA checksum scanner -- fed one byte at a time across loop()
// steps (state in members), returns true on a checksum-valid "$..*HH" sentence
// (>=5 body chars). How auto-baud tells a correct rate from framing garbage.
bool EnvironmentSensorManager::nmeaScanByte(char c) {
  switch (_nmea_st) {            // 0=SEEK '$', 1=BODY, 2=CK1, 3=CK2
    case 0: if (c == '$') { _nmea_sum = 0; _nmea_blen = 0; _nmea_st = 1; } break;
    case 1:
      if (c == '*') _nmea_st = 2;
      else if (c == '$') { _nmea_sum = 0; _nmea_blen = 0; }
      else if (c == '\r' || c == '\n') _nmea_st = 0;
      else { _nmea_sum ^= (uint8_t)c; _nmea_blen++; }
      break;
    case 2: { int h = gps_hexval(c); if (h < 0) _nmea_st = 0; else { _nmea_ck = (uint8_t)(h << 4); _nmea_st = 3; } } break;
    case 3: { int h = gps_hexval(c);
              bool ok = (h >= 0 && _nmea_blen >= 5 && (uint8_t)(_nmea_ck | h) == _nmea_sum);
              _nmea_st = 0; return ok; }
    default: _nmea_st = 0; break;
  }
  return false;
}

// #149: ONE non-blocking step of the auto-baud state machine (Meshtastic-style).
// Called from loop() while gps_active && !_gps_baud_locked. Reads only already-buffered
// bytes (no blocking wait), scans for a valid sentence, advances to the next candidate
// when a candidate's ~1.5s window elapses, and LOCKS (detected=true) the instant a
// candidate yields a valid sentence. #233: if none answer in a pass it wraps and keeps
// re-probing (a modem may be slow to start) -- non-blocking, never spins/wedges.
void EnvironmentSensorManager::autoBaudStep() {
  static const uint32_t cand[] = {
    #ifdef GPS_BAUD_RATE
    GPS_BAUD_RATE,
    #endif
    115200, 9600
  };
  const uint8_t NCAND = sizeof(cand) / sizeof(cand[0]);

  if (_baud_window_ms == 0) {                     // open a fresh candidate window
    Serial1.updateBaudRate(cand[_baud_idx]);
    while (Serial1.available()) Serial1.read();   // drop stale bytes from the old rate (bounded by RX buffer)
    _nmea_st = 0; _nmea_blen = 0;                 // reset the scanner
    _baud_window_ms = millis();
    return;                                       // let bytes arrive before the next step reads
  }

  while (Serial1.available()) {                   // scan only what's buffered -- returns instantly
    if (nmeaScanByte((char)Serial1.read())) {     // this rate yields real sentences -> lock
      _gps_baud = cand[_baud_idx];
      _gps_baud_locked = true;
      gps_detected = true;
      _baud_window_ms = 0;
      return;
    }
  }

  if (millis() - _baud_window_ms >= 1500) {       // candidate timed out -> next candidate
    _baud_window_ms = 0;
    if (++_baud_idx >= NCAND) {
      // #233: wrap and KEEP probing -- never give up / lock a fallback. A modem can be
      // slow to start at boot (cold start), so exhausting one pass does NOT mean "no GPS".
      // We re-probe the candidates indefinitely; the next pass locks (detected=true) the
      // instant a candidate yields a valid sentence. The wrap leaves _baud_window_ms==0,
      // so the next step re-opens cand[0]'s window (updateBaudRate + RX flush) cleanly.
      // Harmless if truly no GPS is present: non-blocking, just cycles the baud on an idle
      // UART and stays detected=false (was: lock cand[0] with detected=false and stop).
      _baud_idx = 0;
    }
  }
}
#endif  // ESP32

#if defined(ESP32) && !defined(PIN_GPS_RX)
// #2358: the pad, if any, that the GPIO matrix routes UART1's TX signal to.
// -1 means none, which is what an input-only GPS port must show.
static int uart1TxPad() {
  for (int pin = 0; pin < SOC_GPIO_PIN_COUNT; pin++) {
    if (!GPIO_IS_VALID_OUTPUT_GPIO(pin)) continue;
    const uint32_t sel = REG_GET_FIELD(GPIO_FUNC0_OUT_SEL_CFG_REG + 4 * pin, GPIO_FUNC0_OUT_SEL);
    if (sel == U1TXD_OUT_IDX) return pin;
  }
  return -1;
}
#endif

void EnvironmentSensorManager::initBasicGPS() {

  #ifdef GPS_BAUD_RATE
  const uint32_t baud = GPS_BAUD_RATE;
  #else
  const uint32_t baud = 9600;
  #endif

#if defined(ESP32) && !defined(PIN_GPS_RX)
  // #2358: input only. A board that defines no module RX pin (PIN_GPS_RX, the
  // ESP32's TX to the module) must never drive one. On the T-Deck Pro that line
  // is GPIO43, the side-port log, and the module disables its own RX under the
  // frame errors the log causes (plan row 6), so nothing is ever sent to it.
  // TX is passed as -1 explicitly: with no pins at all, the core routes UART1
  // to its default RX1/TX1, and TX1 on the S3 is GPIO16 (the e-paper's reset).
  // The test is preprocessor-visible PIN_GPS_RX: a -D flag or a variant.h pin
  // (both reach this file). A board that defines it only in its target.h would
  // land here silently; the log line below says "input only" so a capture shows it.
  Serial1.begin(baud, SERIAL_8N1, PIN_GPS_TX, -1);
  MESH_DEBUG_PRINTLN("GPS: UART1 input only, RX GPIO%d at %lu; UART1 TX on pad %d (-1 = none)",
                     (int)PIN_GPS_TX, (unsigned long)baud, uart1TxPad());
#else
  Serial1.setPins(PIN_GPS_TX, PIN_GPS_RX);
  Serial1.begin(baud);
#endif
  _gps_baud = baud;

  // Try to detect if GPS is physically connected to determine if we should expose the setting
  _location->begin();
  _location->reset();

  #ifndef PIN_GPS_EN
    MESH_DEBUG_PRINTLN("No GPS wake/reset pin found for this board. Continuing on...");
  #endif

  // Give GPS a moment to power up and send data
  delay(1000);

  // #149: GPS presence + baud are resolved at RUNTIME by the non-blocking auto-baud
  // state machine in loop() (ESP32) -- no blocking probe here. The "gps" toggle is
  // exposed regardless of detection (board has a GPS interface), so the client can
  // always enable it; gps_detected then reflects whether a candidate yielded valid
  // NMEA, reported via the 0xC1 query.
#if defined(ESP32)
  gps_detected = false;
  _gps_baud_locked = false;
  _baud_idx = 0;
  _baud_window_ms = 0;
#elif defined(ENV_SKIP_GPS_DETECT)
  gps_detected = true;
#else
  // Non-ESP32 (e.g. Adafruit nRF52): no updateBaudRate(), so no auto-baud -- keep the
  // bounded byte-presence detect at the build-configured rate.
  gps_detected = false;
  uint32_t _detect_t0 = millis();
  while (millis() - _detect_t0 < 1500) {
    if (Serial1.available() > 0) { gps_detected = true; break; }
    delay(10);
  }
#endif

#ifdef PERSISTANT_GPS
  // #149: always-on GPS. On ESP32 detection is async (auto-baud runs in loop), so
  // gps_detected is false here -- don't gate on it; stay active and let the state
  // machine lock the rate. (Was gated on gps_detected, which broke this on ESP32.)
  gps_active = true;
  return;
#endif
  _location->stop();
  gps_active = false;   // off until the client enables it (auto-baud then runs in loop)
}

// gps code for rak might be moved to MicroNMEALoactionProvider
// or make a new location provider ...
#ifdef RAK_WISBLOCK_GPS
void EnvironmentSensorManager::rakGPSInit(){

  Serial1.setPins(PIN_GPS_TX, PIN_GPS_RX);

  #ifdef GPS_BAUD_RATE
  Serial1.begin(GPS_BAUD_RATE);
  #else
  Serial1.begin(9600);
  #endif

  //search for the correct IO standby pin depending on socket used
  if(gpsIsAwake(WB_IO2)){
  }
  else if(gpsIsAwake(WB_IO4)){
  }
  else if(gpsIsAwake(WB_IO5)){
  }
  else{
    MESH_DEBUG_PRINTLN("No GPS found");
    gps_active = false;
    gps_detected = false;
    Serial1.end();
    return;
  }

  #ifndef FORCE_GPS_ALIVE // for use with repeaters, until GPS toggle is implimented
  //Now that GPS is found and set up, set to sleep for initial state
  stop_gps();
  #endif
}

bool EnvironmentSensorManager::gpsIsAwake(uint8_t ioPin){

  #if defined(ETHERNET_ENABLED) && defined(RAK_BOARD)
    if (ioPin == WB_IO2) {
      // WB_IO2 powers the Ethernet module on RAK baseboards.
      return false;
    }
  #endif

  //set initial waking state
  pinMode(ioPin,OUTPUT);
  digitalWrite(ioPin,LOW);
  delay(500);
  digitalWrite(ioPin,HIGH);
  delay(500);

  //Try to init RAK12500 on I2C
  if (ublox_GNSS.begin(Wire) == true){
    MESH_DEBUG_PRINTLN("RAK12500 GPS init correctly with pin %i",ioPin);
    ublox_GNSS.setI2COutput(COM_TYPE_UBX);
    ublox_GNSS.enableGNSS(true, SFE_UBLOX_GNSS_ID_GPS);
    ublox_GNSS.enableGNSS(true, SFE_UBLOX_GNSS_ID_GALILEO);
    ublox_GNSS.enableGNSS(true, SFE_UBLOX_GNSS_ID_GLONASS);
    ublox_GNSS.enableGNSS(true, SFE_UBLOX_GNSS_ID_SBAS);
    ublox_GNSS.enableGNSS(true, SFE_UBLOX_GNSS_ID_BEIDOU);
    ublox_GNSS.enableGNSS(true, SFE_UBLOX_GNSS_ID_IMES);
    ublox_GNSS.enableGNSS(true, SFE_UBLOX_GNSS_ID_QZSS);
    ublox_GNSS.setMeasurementRate(1000);
    ublox_GNSS.saveConfigSelective(VAL_CFG_SUBSEC_IOPORT);
    gpsResetPin = ioPin;
    i2cGPSFlag = true;
    gps_active = true;
    gps_detected = true;

    // #152: hand the I2C GPS provider the same RTC clock the UART provider holds,
    // so it can sync the device clock from GPS time.
    RAK12500_provider.setClock(_location != nullptr ? _location->getClock() : nullptr);
    _location = &RAK12500_provider;
    return true;
  } else if (Serial1.available()) {
    MESH_DEBUG_PRINTLN("Serial GPS init correctly and is turned on");
#ifdef PIN_GPS_EN
    if(PIN_GPS_EN){
      gpsResetPin = PIN_GPS_EN;
    }
#endif
    serialGPSFlag = true;
    gps_active = true;
    gps_detected = true;
    return true;
  }

  pinMode(ioPin, INPUT);
  MESH_DEBUG_PRINTLN("GPS did not init with this IO pin... try the next");
  return false;
}
#endif

void EnvironmentSensorManager::start_gps() {
  gps_active = true;
  #if defined(ESP32)
  // #149: re-run auto-baud each time GPS is enabled (handles a module swap w/o reboot).
  _gps_baud_locked = false;
  _baud_idx = 0;
  _baud_window_ms = 0;
  #endif
  #ifdef RAK_WISBLOCK_GPS
    pinMode(gpsResetPin, OUTPUT);
    digitalWrite(gpsResetPin, HIGH);
    return;
  #endif

  _location->begin();
  _location->reset();

#ifndef PIN_GPS_EN
  MESH_DEBUG_PRINTLN("Start GPS is N/A on this board. Actual GPS state unchanged");
#endif
}

void EnvironmentSensorManager::stop_gps() {
  gps_active = false;
  #ifdef RAK_WISBLOCK_GPS
    pinMode(gpsResetPin, OUTPUT);
    digitalWrite(gpsResetPin, LOW);
    return;
  #endif

  _location->stop();

  #ifndef PIN_GPS_EN
  MESH_DEBUG_PRINTLN("Stop GPS is N/A on this board. Actual GPS state unchanged");
  #endif
}
#endif // ENV_INCLUDE_GPS

#if ENV_INCLUDE_GPS || defined(ENV_INCLUDE_BME680_BSEC)
void EnvironmentSensorManager::loop() {

  #if ENV_INCLUDE_GPS
  static unsigned long next_gps_update = 0;
  if (gps_active) {
    #if defined(ESP32)
    if (!_gps_baud_locked) {
      autoBaudStep();   // #149: non-blocking baud detection owns the UART until locked
    } else
    #endif
    {
    _location->loop();
    // #152: provider-agnostic GPS clock-sync. Any active provider reporting a
    // plausible GPS epoch (>= GPS_CLOCK_SANE_MIN, i.e. after 2025) sets the device
    // clock -- on the first valid reading, then every GPS_CLOCK_SYNC_INTERVAL. No
    // position-fix or chip-specific-flag gate, so time syncs before a fix and the
    // logic holds across GPS modules / slots / architectures. (UART providers also
    // self-sync; this writes the same value, harmless.)
    mesh::RTCClock* gps_clk = _location->getClock();
    long gps_epoch = _location->getTimestamp();
    // #607: GPS is an AUTOMATED clock source. The old check only bounded the
    // LOW side; a week-rollover mis-decode (~+19.6y per rollover) sailed
    // through and poisoned the RTC decades into the future (the car-node
    // case: ~+59y = 3 rollovers). plausibleEpoch bounds BOTH directions.
    if (gps_clk != nullptr && gps_epoch >= (long)GPS_CLOCK_SANE_MIN &&
        !offband::plausibleEpoch((uint32_t)gps_epoch)) {
      // Rejection is visible but boot-capped (logClockReject); the sync
      // timestamp is NOT updated, so a recovered GPS syncs next pass.
      offband::logClockReject("gps", gps_clk->getCurrentTime(), (uint32_t)gps_epoch);
    } else if (gps_clk != nullptr && gps_epoch >= (long)GPS_CLOCK_SANE_MIN &&
        offband::plausibleEpoch((uint32_t)gps_epoch)) {
      if (_last_gps_clock_sync == 0 ||
          (millis() - _last_gps_clock_sync) > GPS_CLOCK_SYNC_INTERVAL) {
        uint32_t old_t = gps_clk->getCurrentTime();
        gps_clk->setCurrentTime((uint32_t)gps_epoch);
        offband::logClockSet("gps", old_t, (uint32_t)gps_epoch);
        _last_gps_clock_sync = millis();
      }
    }
    }
  }
  if ((long)(millis() - next_gps_update) > 0) {

    if (gps_active
        #if defined(ESP32)
        && _gps_baud_locked
        #endif
       ) {
    // #1247: taking a fix is worth a line, and where the fix is is not -- this reaches
    // the same capture log and the same UART mirror the periodic [GPS] line does, which
    // is the one place the coordinates were told to stop. The two lines each branch used
    // to print were the same line twice, once before the altitude and once after, and on
    // nRF52 both rendered garbage: newlib-nano omits %f.
    #ifdef RAK_WISBLOCK_GPS
    if ((i2cGPSFlag || serialGPSFlag) && _location->isValid()) {
      node_lat = ((double)_location->getLatitude())/1000000.;
      node_lon = ((double)_location->getLongitude())/1000000.;
      node_altitude = ((double)_location->getAltitude()) / 1000.0;
      MESH_DEBUG_PRINTLN("GPS: fix taken, alt_cm=%ld sats=%d",
                         (long)(node_altitude * 100.0), (int)_location->satellitesCount());
    }
    #else
    if (_location->isValid()) {
      node_lat = ((double)_location->getLatitude())/1000000.;
      node_lon = ((double)_location->getLongitude())/1000000.;
      node_altitude = ((double)_location->getAltitude()) / 1000.0;
      MESH_DEBUG_PRINTLN("GPS: fix taken, alt_cm=%ld sats=%d",
                         (long)(node_altitude * 100.0), (int)_location->satellitesCount());
    }
    #endif
    }
    next_gps_update = millis() + (gps_update_interval_sec * 1000);
  }

  // Offband (#149/#411): periodic GPS-state line (enabled->detected->fix->coords).
  // Routed through the serial-capture sink so it is captured for download AND
  // mirrored to the live console where serial is free -- all gated by the
  // client-settable caplog enable+level, never raw on a USB-serial companion line.
  //
  // #1247, the owner: this line carries no coordinates. It goes to the caplog and, on a
  // diag build, out of the UART mirror -- a running diagnostic nobody asked for in the
  // moment, unlike the client's query. `pos=valid` says the stored position is one worth
  // believing, which is all this line ever needed to know.
  static uint32_t _gps_log_ms = 0;
  if (millis() - _gps_log_ms >= 5000) {
    _gps_log_ms = millis();
    char _gps_b[160];
    offband::formatGpsStatus(gpsSnapshot(), false, _gps_b, sizeof(_gps_b));
    mesh_log_line(MLOG_DEBUG, "[GPS] %s\n", _gps_b);
  }
  #endif
  #if ENV_INCLUDE_BME680_BSEC
  if (bsec_active && bsec_iaq.run()) {
    uint8_t prev_accuracy = bsec_accuracy;
    bsec_temperature  = bsec_iaq.temperature;
    bsec_humidity     = bsec_iaq.humidity;
    bsec_pressure_hpa = bsec_iaq.pressure / 100.0f;
    bsec_iaq_val      = bsec_iaq.iaq;
    bsec_accuracy     = bsec_iaq.iaqAccuracy;
    bsec_data_ready   = true;

    if (bsec_accuracy == 3) {
      if (!bsec_first_save_done) {
        bsec_save_state();
        bsec_last_save_ms = millis();
        bsec_first_save_done = true;
      } else if ((millis() - bsec_last_save_ms) >= BSEC_SAVE_INTERVAL_MS) {
        bsec_save_state();
        bsec_last_save_ms = millis();
      }
    }
  }
  #endif  // ENV_INCLUDE_BME680_BSEC
}
#endif // ENV_INCLUDE_GPS || ENV_INCLUDE_BME680_BSEC
