#include <NovaKeyCapture.h>
#include <WeaselIPCData.h>
#include <cassert>
#include <iostream>
#include <string>

int main() {
  using nova::ParseKeyCapture;
  const auto ctrl = ParseKeyCapture(L"v1,4,0,33554433,0,0");
  assert(ctrl.valid && ctrl.modifier == 4 && ctrl.tsfModifier() == 1);
  assert(ctrl.scope == 0 && !ctrl.hook);
  assert(ctrl.letters()[0] && ctrl.letters()[25] && !ctrl.letters()[1]);
  const auto alt = ParseKeyCapture(L"v1,8,1,67108863,1,1");
  assert(alt.valid && alt.tsfModifier() == 2 && alt.hook);
  const auto normalAlt = ParseKeyCapture(L"v1,8,1,67108863,1,0");
  assert(normalAlt.valid && normalAlt.modifier == alt.modifier &&
         normalAlt.scope == alt.scope && normalAlt.mask == alt.mask &&
         normalAlt.hook == alt.hook);
  const auto legacyHookOff = ParseKeyCapture(L"v1,8,1,0,0,1");
  assert(legacyHookOff.valid && !legacyHookOff.hook);
  for (bool letter : alt.letters())
    assert(letter);
  const auto empty = ParseKeyCapture(L"v1,8,1,0,0,0");
  assert(empty.valid && empty.mask == 0 && empty.scope == 1);
  const wchar_t* invalid[] = {
      L"",
      L"v2,4,0,1,0,0",
      L"v1,12,0,1,0,0",
      L"v1,0,0,1,0,0",
      L"v1,3,0,1,0,0",
      L"v1,4,2,1,0,0",
      L"v1,4,0,67108864,0,0",
      L"v1,4,0,4294967296,0,0",
      L"v1,4,0,999999999999999999999,0,0",
      L"v1,4,0,-1,0,0",
      L"v1,4,0,+1,0,0",
      L"v1,4,0, 1,0,0",
      L"v1,4,0,1,2,0",
      L"v1,4,0,1,0,2",
      L"v1,4,0,1,0",
      L"v1,4,0,1,0,0,",
      L"v1,4,,1,0,0",
      L"v1,4,0,1,0,0\n",
  };
  for (const auto text : invalid) {
    const auto capture = ParseKeyCapture(text);
    assert(!capture.valid && capture.modifier == 0 && capture.mask == 0);
    assert(!capture.hook);
    for (bool letter : capture.letters())
      assert(!letter);
  }
  std::wstring nul = L"v1,4,0,1,0,0";
  nul.push_back(0);
  assert(!ParseKeyCapture(nul).valid);
  weasel::NovaData a, b;
  a.key_capture = L"v1,4,0,1,0,0";
  assert(a == b);  // capture-only changes do not repaint the panel
  a.clear();
  assert(a == b && a.key_capture.empty());
  std::cout << "capture parser: Ctrl/Alt, mask boundaries, invalid/absent "
               "fail-open, IPC clear passed\n";
}
