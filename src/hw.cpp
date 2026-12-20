//
// hw.cpp — see hw.h. Pin sources: T5S3-4.7-e-paper-PRO
// docs/pin_define.md + docs/pinmap.md (branch H752-01), which the
// Lite shares (same schematic, LoRa/GPS not fitted).
//

#include "hw.h"
#include "config.h"

#include <SD.h>
#include <SPI.h>
#include <Wire.h>

#if EINK_USE_EPDIY
extern "C" {
#include <epdiy.h>
}
// epd_board_v7 installs the ESP-IDF I2C driver on I2C_NUM_0
// (SDA39/SCL40, 100kHz) in epd_init and never deletes it.
// Arduino Wire also wants I2C_NUM_0: Wire.begin() after epd_init
// fails ("i2c driver install error") and Wire transactions then
// hang forever (verified on real Lite 2026-12-20). So with epdiy
// we share epdiy's IDF driver directly, with a hard timeout on
// every transaction so nothing can block boot/loop.
#include <driver/i2c.h>
#endif

namespace eink {
namespace Hw {
namespace {

bool g_displayReady = false;
uint8_t g_partialsSinceFull = 0;

// ---------------------------------------------------------------- I2C
#if EINK_USE_EPDIY
static const i2c_port_t kI2cPort = I2C_NUM_0;  // epdiy's port
static const TickType_t kI2cTimeout = pdMS_TO_TICKS(100);

bool i2cWrite(uint8_t addr, const uint8_t *data, size_t len) {
  return i2c_master_write_to_device(kI2cPort, addr, data, len,
                                    kI2cTimeout) == ESP_OK;
}

bool i2cReadReg(uint8_t addr, uint16_t reg, bool reg16, uint8_t *out,
                size_t len) {
  uint8_t regBuf[2];
  size_t regLen = 0;
  if (reg16) regBuf[regLen++] = (uint8_t)(reg >> 8);
  regBuf[regLen++] = (uint8_t)(reg & 0xFF);
  return i2c_master_write_read_device(kI2cPort, addr, regBuf, regLen,
                                      out, len, kI2cTimeout) == ESP_OK;
}

bool i2cProbe(uint8_t addr) {
  i2c_cmd_handle_t cmd = i2c_cmd_link_create();
  i2c_master_start(cmd);
  i2c_master_write_byte(cmd, (addr << 1) | I2C_MASTER_WRITE, true);
  i2c_master_stop(cmd);
  esp_err_t err = i2c_master_cmd_begin(kI2cPort, cmd, kI2cTimeout);
  i2c_cmd_link_delete(cmd);
  return err == ESP_OK;
}
#else
bool i2cWrite(uint8_t addr, const uint8_t *data, size_t len) {
  Wire.beginTransmission(addr);
  Wire.write(data, len);
  return Wire.endTransmission() == 0;
}

bool i2cReadReg(uint8_t addr, uint16_t reg, bool reg16, uint8_t *out,
                size_t len) {
  Wire.beginTransmission(addr);
  if (reg16) Wire.write((uint8_t)(reg >> 8));
  Wire.write((uint8_t)(reg & 0xFF));
  if (Wire.endTransmission(false) != 0) return false;
  if (Wire.requestFrom((int)addr, (int)len) != (int)len) return false;
  for (size_t i = 0; i < len; i++) out[i] = Wire.read();
  return true;
}

bool i2cProbe(uint8_t addr) {
  Wire.beginTransmission(addr);
  return Wire.endTransmission() == 0;
}
#endif

bool i2cReadReg8(uint8_t addr, uint8_t reg, uint8_t *out, size_t len) {
  return i2cReadReg(addr, reg, false, out, len);
}

// ---------------------------------------------------------------- GT911
// Register map (GT911 datasheet): 0x814E status (bit7 = buffer ready,
// low nibble = touch count), points at 0x814F, 8 bytes each:
// track id, x lo/hi, y lo/hi, size lo/hi, reserved. Write 0 to
// 0x814E to clear. Address 0x5D when INT is low during reset.
bool gt911ReadPoint(int16_t &rawX, int16_t &rawY, bool &down,
                    bool &homeKey) {
  down = false;
  homeKey = false;
  uint8_t status = 0;
  if (!i2cReadReg(PIN_TOUCH_ADDR, 0x814E, true, &status, 1)) return false;
  if (!(status & 0x80)) return true;  // no new data
  // Home circle = GT911 capacitive key, NOT a coordinate: status
  // bit4 HaveKey with 0 touch points (status 0x90). Verified on
  // T5 S3 Pro/Lite by ESPHome port; not GPIO/PCA9535.
  homeKey = (status & 0x10) != 0;
  uint8_t count = status & 0x0F;
  if (homeKey || count > 0) {
    Serial.printf("[hw] gt911 status=0x%02X count=%d homeKey=%d\n",
                  status, count, homeKey ? 1 : 0);
  }
  if (count > 0 && count <= 5) {
    uint8_t p[8];
    if (i2cReadReg(PIN_TOUCH_ADDR, 0x814F, true, p, sizeof(p))) {
      rawX = (int16_t)(p[1] | (p[2] << 8));
      rawY = (int16_t)(p[3] | (p[4] << 8));
      down = true;
    }
  }
  uint8_t zero = 0;
  uint8_t buf[3] = {0x81, 0x4E, zero};
  i2cWrite(PIN_TOUCH_ADDR, buf, sizeof(buf));
  return true;
}

void gt911Reset() {
  // Latch I2C address 0x5D: INT low while RST is released.
  pinMode(PIN_TOUCH_INT, OUTPUT);
  pinMode(PIN_TOUCH_RST, OUTPUT);
  digitalWrite(PIN_TOUCH_INT, LOW);
  digitalWrite(PIN_TOUCH_RST, LOW);
  delay(10);
  digitalWrite(PIN_TOUCH_RST, HIGH);
  delay(10);
  pinMode(PIN_TOUCH_INT, INPUT);
  delay(50);
}

// Map a raw GT911 point to portrait UI coordinates. The overlay is
// portrait (540 wide, 960+home zone tall) on this device; if the
// panel rotation define is flipped, touch flips with it so taps stay
// under the finger. Raw points are logged for first-boot checking.
void mapTouch(int16_t rawX, int16_t rawY, int16_t &x, int16_t &y) {
#if EINK_ROTATION == 1
  x = rawX;
  y = rawY;
#else
  x = (int16_t)(DISPLAY_WIDTH - 1 - rawX);
  y = (int16_t)(DISPLAY_HEIGHT - 1 - rawY);
#endif
}

bool inHomeZone(int16_t x, int16_t y) {
  if (y >= (int16_t)DISPLAY_HEIGHT) return true;  // below the panel
  int32_t dx = x - HOME_CIRCLE_CENTER_X;
  int32_t dy = y - HOME_CIRCLE_CENTER_Y;
  return dx * dx + dy * dy <=
         (int32_t)HOME_CIRCLE_RADIUS * HOME_CIRCLE_RADIUS;
}

}  // namespace

// Function button S3 ("IO48" silkscreen) = PCA9535 IO1_2, active low.
// epd_board_v7 init sets port-1 config to only PWRGOOD|INT inputs,
// making IO1_2 an OUTPUT — button presses then never read (verified
// Dec 20, 2026: side button did nothing). Read-modify-write config
// reg 0x07 to make IO1_2 an input, preserving epdiy's other bits.
void ensureButtonInput() {
  uint8_t cfg = 0;
  if (!i2cReadReg8(0x20, 0x07, &cfg, 1)) {
    Serial.println("[hw] PCA9535 config read failed");
    return;
  }
  if (!(cfg & 0x04)) {
    uint8_t buf[2] = {0x07, (uint8_t)(cfg | 0x04)};
    bool ok = i2cWrite(0x20, buf, sizeof(buf));
    Serial.printf("[hw] PCA9535 IO1_2 -> input (cfg 0x%02X -> 0x%02X) %s\n",
                  cfg, cfg | 0x04, ok ? "ok" : "FAILED");
  }
}

// ---------------------------------------------------------------- begin
bool begin() {
#if EINK_USE_EPDIY
  // epdiy owns the TPS65185/PCA9535 sequencing and creates the I2C
  // bus; initialise it before Arduino Wire touches the same pins.
  Serial.println("[hw] epd_init(epd_board_v7) ..."); Serial.flush();
  epd_init(&epd_board_v7, &ED047TC1, EPD_LUT_64K);
  Serial.println("[hw] epd_init returned"); Serial.flush();
  g_displayReady = true;
  Serial.println("[hw] epdiy display init (epd_board_v7 / ED047TC1)");
#else
  Serial.println("[hw] display driver NOT built in (EINK_USE_EPDIY=0): "
                 "frames render to framebuffer only");
#endif

#if EINK_USE_EPDIY
  // Do NOT Wire.begin(): epdiy already owns I2C_NUM_0 (see top).
  Serial.println("[hw] I2C via epdiy IDF driver (no Wire.begin) + scan...");
  Serial.flush();
#else
  Serial.println("[hw] Wire.begin + I2C scan..."); Serial.flush();
  Wire.begin(PIN_I2C_SDA, PIN_I2C_SCL);
  Wire.setClock(400000);
  Wire.setTimeOut(100);
#endif
  i2cScanLog();
  Serial.println("[hw] I2C scan done"); Serial.flush();
  ensureButtonInput();

  Serial.println("[hw] GT911 reset..."); Serial.flush();
  gt911Reset();
  uint8_t id[4] = {0};
  if (i2cReadReg(PIN_TOUCH_ADDR, 0x8140, true, id, sizeof(id))) {
    Serial.printf("[hw] GT911 id %.4s at 0x%02X\n", (const char *)id,
                  PIN_TOUCH_ADDR);
  } else {
    Serial.println("[hw] GT911 did not answer — touch unavailable");
  }

  // Backlight PWM on BL_EN, <= 1 kHz (pinmap.md: PT4103B23F EN).
#if ESP_ARDUINO_VERSION >= ESP_ARDUINO_VERSION_VAL(3, 0, 0)
  ledcAttach(PIN_BACKLIGHT_EN, 1000, 8);
  ledcWrite(PIN_BACKLIGHT_EN, 0);
#else
  ledcSetup(0, 1000, 8);
  ledcAttachPin(PIN_BACKLIGHT_EN, 0);
  ledcWrite(0, 0);
#endif

  Serial.printf("[hw] battery %d%%\n", batteryPercent());
  return g_displayReady;
}

bool displayReady() { return g_displayReady; }

// ---------------------------------------------------------------- frame
void pushFrame(const uint8_t *portraitFb, bool full) {
  if (!full && ++g_partialsSinceFull >= FULL_REFRESH_EVERY_N_TURNS) {
    full = true;
  }
  if (full) g_partialsSinceFull = 0;

#if EINK_USE_EPDIY
  static EpdiyHighlevelState hl;
  static bool hlInit = false;
  if (!hlInit) {
    hl = epd_hl_init(EPD_BUILTIN_WAVEFORM);
    hlInit = true;
  }
  uint8_t *fb = epd_hl_get_framebuffer(&hl);
  // Rotate portrait 540x960 into panel-native 960x540, 4bpp both.
  // EINK_ROTATION=1 = epdiy EPD_ROT_INVERTED_PORTRAIT, which puts
  // USB-C at the bottom / Home circle down on the T5 S3 Pro/Lite
  // (verified against epdiy _rotate(): swap, y = height-1-y).
  // The previous mapping was EPD_ROT_PORTRAIT: text came out
  // reversed on the real Lite 2026-12-20.
  for (int16_t y = 0; y < (int16_t)DISPLAY_HEIGHT; y++) {
    for (int16_t x = 0; x < (int16_t)DISPLAY_WIDTH; x++) {
      uint8_t byteIn = portraitFb[(y * DISPLAY_WIDTH + x) / 2];
      uint8_t grey = (x & 1) ? (byteIn & 0x0F) : (byteIn >> 4);
#if EINK_ROTATION == 1
      int32_t px = y;                                // 0..959
      int32_t py = (int32_t)DISPLAY_WIDTH - 1 - x;   // 539..0
#else
      int32_t px = (int32_t)DISPLAY_HEIGHT - 1 - y;  // 959..0
      int32_t py = x;                                // 0..539
#endif
      uint32_t idx = (uint32_t)(py * DISPLAY_HEIGHT + px);
      if (idx & 1) {
        fb[idx / 2] = (fb[idx / 2] & 0xF0) | grey;
      } else {
        fb[idx / 2] = (fb[idx / 2] & 0x0F) | (grey << 4);
      }
    }
  }
  Serial.printf("[hw] pushFrame %s: poweron...\n", full ? "full" : "partial");
  Serial.flush();
  epd_poweron();
  static bool firstFrame = true;
  if (firstFrame) {
    // Panel still shows the factory image, but hl back_fb starts
    // all-white, so a diff update only drives changed lines and
    // leaves factory text/stripes. Clear the whole panel first.
    firstFrame = false;
    Serial.println("[hw] pushFrame: first frame, epd_clear..."); Serial.flush();
    epd_clear();
    Serial.println("[hw] pushFrame: clear done"); Serial.flush();
  }
  Serial.println("[hw] pushFrame: update_screen..."); Serial.flush();
  enum EpdDrawError err =
      epd_hl_update_screen(&hl, full ? MODE_GC16 : MODE_DU, 25);
  Serial.printf("[hw] pushFrame: update done err=%d, poweroff\n", (int)err);
  Serial.flush();
  // NOT epd_powerdown(): that is the basic Lilygo T5 4.7 workaround
  // (epd_powerdown_lilygo_t5_47) and calls fast_gpio_set_*, which
  // assert(false)s on ESP32-S3 — the 2026-12-20 reboot loop.
  // epd_poweroff() dispatches to epd_board_v7's poweroff.
  epd_poweroff();
  Serial.println("[hw] pushFrame: poweroff done"); Serial.flush();
#else
  Serial.printf("[hw] pushFrame %s (no display driver in this build)\n",
                full ? "full" : "partial");
  (void)portraitFb;
#endif
}

// ---------------------------------------------------------------- SD
bool sdBegin() {
  SPI.begin(PIN_SD_SCLK, PIN_SD_MISO, PIN_SD_MOSI, PIN_SD_CS);
  bool ok = SD.begin(PIN_SD_CS, SPI, 10000000);
  Serial.printf("[hw] SD %s (CS=%d SCK=%d MOSI=%d MISO=%d)\n",
                ok ? "ok" : "not available", PIN_SD_CS, PIN_SD_SCLK,
                PIN_SD_MOSI, PIN_SD_MISO);
  return ok;
}

// ---------------------------------------------------------------- misc
void setBacklight(bool on, uint8_t brightness) {
  uint8_t duty = on ? brightness : 0;
#if ESP_ARDUINO_VERSION >= ESP_ARDUINO_VERSION_VAL(3, 0, 0)
  ledcWrite(PIN_BACKLIGHT_EN, duty);
#else
  ledcWrite(0, duty);
#endif
  Serial.printf("[hw] backlight %s (duty %d)\n", on ? "on" : "off", duty);
}

int batteryPercent() {
  uint8_t b[2];
  // BQ27220 StateOfCharge() = 0x2C, percent, little-endian.
  if (!i2cReadReg8(0x55, 0x2C, b, sizeof(b))) return -1;
  int soc = b[0] | (b[1] << 8);
  if (soc > 100) soc = 100;
  return soc;
}

bool readRtc(String &timeStr, String &dateKey) {
  uint8_t r[7];
  // PCF8563: 0x02 seconds(+VL), 0x03 min, 0x04 hour, 0x05 day,
  // 0x06 weekday, 0x07 month(+century), 0x08 year. BCD.
  if (!i2cReadReg8(0x51, 0x02, r, sizeof(r))) return false;
  if (r[0] & 0x80) return false;  // voltage-low: clock not set
  auto bcd = [](uint8_t v, uint8_t mask) {
    v &= mask;
    return (v >> 4) * 10 + (v & 0x0F);
  };
  int sec = bcd(r[0], 0x7F), min = bcd(r[1], 0x7F), hour = bcd(r[2], 0x3F);
  int day = bcd(r[3], 0x3F), month = bcd(r[5], 0x1F), year = bcd(r[6], 0xFF);
  (void)sec;
  if (month < 1 || month > 12 || day < 1 || day > 31 || hour > 23) {
    return false;
  }
  int hour12 = hour % 12;
  if (hour12 == 0) hour12 = 12;
  char buf[32];
  snprintf(buf, sizeof(buf), "%d:%02d %s", hour12, min,
           hour < 12 ? "AM" : "PM");
  timeStr = buf;
  snprintf(buf, sizeof(buf), "20%02d-%02d-%02d", year, month, day);
  dateKey = buf;
  return true;
}

TouchEvent pollTouch() {
  static bool wasDown = false;
  static int16_t startX = 0, startY = 0, lastX = 0, lastY = 0;
  static uint32_t downAtMs = 0;
  TouchEvent ev;

  int16_t rawX = 0, rawY = 0;
  bool down = false, homeKey = false;
  if (!gt911ReadPoint(rawX, rawY, down, homeKey)) return ev;

  // Home key: emit once per press (edge), ignore repeats while held.
  static bool homeWasDown = false;
  static uint32_t homeLastMs = 0;
  if (homeKey && !homeWasDown && millis() - homeLastMs > 300) {
    homeLastMs = millis();
    Serial.println("[hw] HOME key press");
    ev.type = TouchEvent::HOME;
    ev.x = HOME_CIRCLE_CENTER_X;
    ev.y = HOME_CIRCLE_CENTER_Y;
  }
  homeWasDown = homeKey;
  if (ev.type == TouchEvent::HOME) return ev;

  if (down) {
    int16_t x, y;
    mapTouch(rawX, rawY, x, y);
    if (!wasDown) {
      startX = lastX = x;
      startY = lastY = y;
      downAtMs = millis();
      Serial.printf("[hw] touch down raw=(%d,%d) ui=(%d,%d)\n", rawX, rawY,
                    x, y);
    } else {
      lastX = x;
      lastY = y;
    }
    wasDown = true;
    return ev;
  }

  if (!wasDown) return ev;
  wasDown = false;
  Serial.printf("[hw] touch up ui=(%d,%d) homeZone=%d\n", lastX, lastY,
                inHomeZone(lastX, lastY) ? 1 : 0);
  int16_t dx = lastX - startX, dy = lastY - startY;
  int32_t dist2 = (int32_t)dx * dx + (int32_t)dy * dy;
  if (inHomeZone(startX, startY) || inHomeZone(lastX, lastY)) {
    ev.type = TouchEvent::HOME;
    ev.x = lastX;
    ev.y = lastY;
  } else if (dist2 > 60 * 60) {
    ev.type = TouchEvent::SWIPE;
    ev.x = startX;
    ev.y = startY;
    ev.x2 = lastX;
    ev.y2 = lastY;
  } else if (millis() - downAtMs < 1000) {
    ev.type = TouchEvent::TAP;
    ev.x = lastX;
    ev.y = lastY;
  }
  return ev;
}

bool pollUserButtonTap() {
  // PCA9535 input port 1 (reg 0x01), IO1_2 = function button S3
  // ("IO48" silkscreen), active low. epdiy owns the other port-1
  // bits; we only RMW the IO1_2 config bit (ensureButtonInput).
  // PWR button: wired to BQ25896 QON/ship-mode, NOT readable via
  // PCA9535/BQ25896 registers — firmware cannot detect it (long/
  // double press = PMIC shutdown on battery). RST = hardware EN
  // reset, BOOT = GPIO0 download/test only (logged below).
  static bool wasPressed = false;
  static uint32_t pressedAtMs = 0;
  static uint32_t lastPollMs = 0;
  static uint32_t lastCfgCheckMs = 0;
  static bool bootWasPressed = false;
  if (millis() - lastPollMs < 40) return false;
  lastPollMs = millis();

  // BOOT (GPIO0): log only, no action in normal run.
  pinMode(PIN_BUTTON_BOOT, INPUT_PULLUP);
  bool bootPressed = digitalRead(PIN_BUTTON_BOOT) == LOW;
  if (bootPressed && !bootWasPressed)
    Serial.println("[hw] BOOT button press (GPIO0, download/test only)");
  if (!bootPressed && bootWasPressed)
    Serial.println("[hw] BOOT button release");
  bootWasPressed = bootPressed;

  if (millis() - lastCfgCheckMs >= 2000) {
    lastCfgCheckMs = millis();
    ensureButtonInput();  // in case epdiy reconfigured port 1
  }
  uint8_t port1 = 0xFF;
  if (!i2cReadReg8(0x20, 0x01, &port1, 1)) return false;
  bool pressed = !(port1 & 0x04);
  bool tap = false;
  if (pressed && !wasPressed) {
    pressedAtMs = millis();
    Serial.printf("[hw] function button press (port1=0x%02X)\n", port1);
  }
  if (!pressed && wasPressed) {
    uint32_t held = millis() - pressedAtMs;
    Serial.printf("[hw] function button release held=%lums\n",
                  (unsigned long)held);
    if (held < 1000) tap = true;
  }
  wasPressed = pressed;
  return tap;
}

void i2cScanLog() {
  Serial.print("[hw] I2C scan:");
  for (uint8_t addr = 0x08; addr < 0x78; addr++) {
    if (i2cProbe(addr)) Serial.printf(" 0x%02X", addr);
  }
  Serial.println();
}

}  // namespace Hw
}  // namespace eink
