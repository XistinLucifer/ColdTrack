
// ColdTrack slim: STM32F103C6, STM32duino core
// Sensor: GY-21 / SHT21 at I2C 0x40
// OLED: SSD1306 at I2C 0x3C

#define USE_OLED 1

#include <Wire.h>
#include <SPI.h>
#include <SD.h>

#if USE_OLED
#include <U8x8lib.h>
U8X8_SSD1306_128X64_NONAME_HW_I2C oled(U8X8_PIN_NONE);
#endif

#define PIN_GAS   PA0
#define PIN_SD_CS PA4
#define PIN_BUZZ  PB0
#define PIN_GREEN PB12
#define PIN_RED   PB13

// Temperatures are whole hundredths of a degree: 800 = 8.00 C
const int32_t  TEMP_LIMIT   = 800;
const uint32_t SAMPLE_S     = 5;
const uint32_t WARN_TOTAL_S = 30UL * 60;
const uint32_t CRIT_TOTAL_S = 2UL * 60 * 60;
const uint32_t GAS_SETTLE_S = 10UL * 60;
const uint8_t  GAS_BASE_N   = 12;
const uint8_t  SLOPE_N      = 120;

volatile bool tick = false;

bool sdOk = false;
bool gasBaseReady = false;

char logName[] = "TRIP000.CSV";

uint8_t level = 0;

uint32_t elapsedS = 0;
uint32_t warmS = 0;
uint32_t gasSum = 0;
uint32_t gasBase = 0;

uint8_t gasCount = 0;
uint8_t histHead = 0;
uint8_t histCount = 0;

int16_t hist[SLOPE_N];

const char* levelName() {
  return level == 0 ? "SAFE" :
         level == 1 ? "WARNING" : "CRITICAL";
}

void onTick() {
  tick = true;
}

// =====================================================
// SHT21 / GY-21 SENSOR DRIVER
// I2C address: 0x40
// =====================================================

// SHT21 CRC-8, polynomial 0x31
uint8_t sht21CRC(uint8_t data[], uint8_t len) {
  uint8_t crc = 0;

  for (uint8_t i = 0; i < len; i++) {
    crc ^= data[i];

    for (uint8_t b = 0; b < 8; b++) {
      if (crc & 0x80)
        crc = (crc << 1) ^ 0x31;
      else
        crc <<= 1;
    }
  }

  return crc;
}

// Read one SHT21 measurement.
// command: 0xF3 temperature, 0xF5 humidity.
bool readSHT21Value(uint8_t command,
                    uint16_t waitMs,
                    uint16_t &raw) {

  Wire.beginTransmission(0x40);
  Wire.write(command);

  if (Wire.endTransmission() != 0)
    return false;

  delay(waitMs);

  if (Wire.requestFrom((uint8_t)0x40, (uint8_t)3) != 3)
    return false;

  uint8_t data[3];

  for (uint8_t i = 0; i < 3; i++)
    data[i] = Wire.read();

  // Check CRC
  if (sht21CRC(data, 2) != data[2])
    return false;

  // Remove status bits
  raw = (((uint16_t)data[0] << 8) | data[1]) & 0xFFFC;

  return true;
}

// Output:
// t = temperature in hundredths of degree C
// h = relative humidity in whole percent
bool readSHT21(int32_t &t, int32_t &h) {

  uint16_t rawTemp;
  uint16_t rawHumidity;

  // Temperature, no-hold master mode
  if (!readSHT21Value(0xF3, 90, rawTemp))
    return false;

  // Relative humidity, no-hold master mode
  if (!readSHT21Value(0xF5, 30, rawHumidity))
    return false;

  // Temperature:
  // T = -46.85 + 175.72 * raw / 65536
  t = -4685L +
      ((17572L * rawTemp + 32768L) / 65536L);

  // Humidity:
  // RH = -6 + 125 * raw / 65536
  h = -6L +
      ((125L * rawHumidity + 32768L) / 65536L);

  if (h < 0) h = 0;
  if (h > 100) h = 100;

  return true;
}

// =====================================================
// DISPLAY AND TIME HELPERS
// =====================================================

void printTemp(Print &p, int32_t c) {
  if (c < 0) {
    p.print('-');
    c = -c;
  }

  p.print(c / 100);
  p.print('.');
  p.print((c % 100) / 10);
}

// -1 = no estimate, -2 = over 3 hours
void printLeft(Print &p, int32_t m) {
  if (m == -1)
    p.print("none");
  else if (m == -2)
    p.print(">3h");
  else {
    p.print(m);
    p.print(" min");
  }
}

int32_t minutesLeft(int32_t t, bool fault, bool above) {

  if (above)
    return warmS >= CRIT_TOTAL_S ?
           0 : (CRIT_TOTAL_S - warmS) / 60;

  if (fault || histCount < SLOPE_N)
    return -1;

  int32_t sxy = 0;

  for (int32_t i = 0; i < SLOPE_N; i++) {
    sxy += (2 * i - (SLOPE_N - 1)) *
           hist[(histHead + i) % SLOPE_N];
  }

  int32_t rate = sxy / 240;

  if (rate < 100)
    return -1;

  int32_t m = (TEMP_LIMIT - t) * 100 / rate;

  if (m > 180)
    return -2;

  return (m + 2) / 5 * 5;
}

// =====================================================
// SD CARD LOGGING
// =====================================================

void openNewLog() {

  for (int i = 1; i <= 999; i++) {

    logName[4] = '0' + i / 100;
    logName[5] = '0' + i / 10 % 10;
    logName[6] = '0' + i % 10;

    if (!SD.exists(logName))
      break;
  }

  File f = SD.open(logName, FILE_WRITE);

  if (!f) {
    sdOk = false;
    return;
  }

  f.println(
    "seconds,temp_c,humidity_pct,gas_raw,above8_s,level,minutes_left"
  );

  f.close();
}

void logRow(int32_t t,
            int32_t h,
            uint16_t gas,
            int32_t left,
            bool fault) {

  if (!sdOk)
    return;

  File f = SD.open(logName, FILE_WRITE);

  if (!f) {
    sdOk = false;
    return;
  }

  f.print(elapsedS);
  f.print(',');

  if (!fault)
    printTemp(f, t);

  f.print(',');

  if (!fault)
    f.print(h);

  f.print(',');
  f.print(gas);

  f.print(',');
  f.print(warmS);

  f.print(',');
  f.print(levelName());

  f.print(',');
  printLeft(f, left);

  f.println();
  f.close();
}

// =====================================================
// OLED DISPLAY
// =====================================================

#if USE_OLED

void row(uint8_t r) {
  oled.clearLine(r);
  oled.setCursor(0, r);
}

void showScreen(int32_t t,
                int32_t h,
                uint16_t gas,
                int32_t left,
                bool fault,
                bool above) {

  row(0);

  if (fault) {
    oled.print("SENSOR ERROR");
  }
  else {
    oled.print("T ");
    printTemp(oled, t);
    oled.print("C H ");
    oled.print(h);
    oled.print('%');
  }

  row(2);
  oled.print("Gas ");

  if (!gasBaseReady) {
    oled.print("warming up");
  }
  else {
    int32_t pct = (int32_t)gas * 100 / (int32_t)gasBase - 100;

    if (pct >= 0) oled.print('+');

    oled.print(pct);
    oled.print('%');
  }

  row(3);

  if (!sdOk)
    oled.print("NO SD LOG");

  row(4);
  oled.print("Above 8C: ");
  oled.print(warmS / 60);
  oled.print('m');

  row(5);
  oled.print(levelName());

  row(6);

  oled.print(above ? "To crit: " : "To 8C: ");
  printLeft(oled, left);
}

#endif

// =====================================================
// SETUP
// =====================================================

void setup() {

  pinMode(PIN_BUZZ, OUTPUT);
  pinMode(PIN_GREEN, OUTPUT);
  pinMode(PIN_RED, OUTPUT);

  digitalWrite(PIN_GREEN, HIGH);

  Serial1.begin(9600);

  analogReadResolution(12);

#if USE_OLED
  oled.begin();
  oled.setFont(u8x8_font_chroma48medium8_r);
#endif

  // Initialize I2C
  Wire.begin();
  delay(40);

  // SHT21 requires no initialization command.

  // Initialize SD card
  sdOk = SD.begin(PIN_SD_CS);

  if (sdOk)
    openNewLog();

  Serial1.println(
    sdOk ? "ColdTrack started, SD ok"
         : "ColdTrack started, NO SD"
  );

  // 5-second timer
  HardwareTimer *timer = new HardwareTimer(TIM2);

  timer->setOverflow(
    SAMPLE_S * 1000000UL,
    MICROSEC_FORMAT
  );

  timer->attachInterrupt(onTick);
  timer->resume();
}

// =====================================================
// MAIN LOOP
// =====================================================

void loop() {

  if (!tick)
    return;

  tick = false;

  elapsedS += SAMPLE_S;

  // Read SHT21
  int32_t t = 0;
  int32_t h = 0;

  bool fault = !readSHT21(t, h);

  // Read MQ-135 gas sensor
  uint32_t s = 0;

  for (uint8_t i = 0; i < 16; i++) {
    s += analogRead(PIN_GAS);
    delay(2);
  }

  uint16_t gas = s / 16;

  // Temperature monitoring
  bool above = !fault && t > TEMP_LIMIT;

  if (above)
    warmS += SAMPLE_S;

  // Temperature history
  if (!fault) {

    hist[histHead] = t;

    histHead = (histHead + 1) % SLOPE_N;

    if (histCount < SLOPE_N)
      histCount++;
  }

  // Gas baseline
  if (!gasBaseReady && elapsedS >= GAS_SETTLE_S) {

    gasSum += gas;

    if (++gasCount >= GAS_BASE_N) {

      gasBase = gasSum / GAS_BASE_N;
      gasBaseReady = true;
    }
  }

  bool gasHigh =
    gasBaseReady &&
    (uint32_t)gas * 100 > gasBase * 125;

  // Alarm logic
  uint8_t newLevel = 0;

  if (fault ||
      above ||
      warmS >= WARN_TOTAL_S ||
      gasHigh) {
    newLevel = 1;
  }

  if (warmS >= CRIT_TOTAL_S)
    newLevel = 2;

  bool rose = newLevel > level;

  level = newLevel;

  // Check for a status request from the phone
  bool ask = false;

  while (Serial1.available()) {
    char c = Serial1.read();

    if (c == 's' || c == 'S') ask = true;
  }

  // Send alerts and status over Bluetooth
  if (rose || ask) {

    Serial1.print("ColdTrack ");
    Serial1.print(levelName());

    if (fault) {
      Serial1.print(": sensor error");
    }
    else {

      Serial1.print(": ");
      printTemp(Serial1, t);

      Serial1.print(" C, above 8 C for ");
      Serial1.print(warmS / 60);
      Serial1.print(" min");
    }

    Serial1.print(", humidity ");
    Serial1.print(h);
    Serial1.print("%, gas ");
    Serial1.print(gas);

    Serial1.println();
  }

  // Status LEDs
  digitalWrite(PIN_GREEN, level == 0);
  digitalWrite(PIN_RED, level != 0);

  // Remaining-time estimate
  int32_t left = minutesLeft(t, fault, above);

#if USE_OLED
  showScreen(t, h, gas, left, fault, above);
#endif

  // Save CSV data
  logRow(t, h, gas, left, fault);

  // Critical alarm
  if (level == 2) {
    digitalWrite(PIN_BUZZ, HIGH);
    delay(500);
    digitalWrite(PIN_BUZZ, LOW);
  }
}
