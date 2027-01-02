#include "../../WeaselTSF/CompartmentPolicy.h"

#include <cassert>

int main() {
  assert(!AsciiModeAfterKeyboardOpenClose(false, false));
  assert(!AsciiModeAfterKeyboardOpenClose(false, true));
  assert(AsciiModeAfterKeyboardOpenClose(true, false));
  assert(AsciiModeAfterKeyboardOpenClose(true, true));
}
