#pragma once

// TSF keyboard open/close requests describe IME availability, not input language.
constexpr bool AsciiModeAfterKeyboardOpenClose(bool asciiMode, bool) {
  return asciiMode;
}
