#pragma once
//
// button.h — tiny tap-button handler (replaces the Button2 library).
//
// Button2 is not in the PlatformIO registry under its old name, and
// this firmware only needs one thing from it: tap detection on the
// io21 backlight button. This is a ~40-line debounce + tap detector
// with no external dependency. INPUT_PULLUP: pressed = LOW.
//

#include <Arduino.h>

namespace eink {

class SimpleButton {
 public:
  explicit SimpleButton(uint8_t pin) : pin_(pin) {}

  void begin() {
    pinMode(pin_, INPUT_PULLUP);
    lastState_ = digitalRead(pin_);
  }

  // Handler called once per tap (press + release within 1 s).
  void setTapHandler(void (*handler)()) { handler_ = handler; }

  // Call from loop() as often as possible.
  void loop() {
    bool state = digitalRead(pin_);
    uint32_t now = millis();
    if (state != lastState_) {
      lastDebounceMs_ = now;
      lastState_ = state;
    }
    if (now - lastDebounceMs_ < 50) return;  // debounce window
    if (state != stableState_) {
      stableState_ = state;
      if (!stableState_) {
        pressedAtMs_ = now;  // pressed (LOW)
      } else if (pressedAtMs_ != 0 && now - pressedAtMs_ < 1000) {
        if (handler_) handler_();  // released quickly = tap
        pressedAtMs_ = 0;
      }
    }
  }

 private:
  uint8_t pin_;
  void (*handler_)() = nullptr;
  bool lastState_ = true;
  bool stableState_ = true;
  uint32_t lastDebounceMs_ = 0;
  uint32_t pressedAtMs_ = 0;
};

}  // namespace eink
