#include "stdafx.h"
#include "WeaselIPC.h"
#include "WeaselTSF.h"
#include <KeyEvent.h>
#include "CandidateList.h"
#include "ResponseParser.h"
#include <NovaOptions.h>
#include <NovaLetterJumpTrace.h>
#include <NovaKeyHook.h>
#include <NovaLetterJumpReinject.h>
#include <resource.h>
#include <shellapi.h>

static weasel::KeyEvent prevKeyEvent;
static BOOL prevfEaten = FALSE;
static int keyCountToSimulate = 0;

// Nova (nova-macos#27): with Caps Lock on, a single tap of Shift turns Caps
// Lock off and switches back to Chinese. The decision is nova::CapsShiftTap
// (include/NovaCapsShift.h, same rules as macOS: any other key, another
// modifier, both Shifts or holding >= 500 ms cancels). Off by default
// (registry NovaCapsShiftToChinese); does nothing while Caps Lock is off.
// On a tap: the Shift release is eaten (so ascii_composer does not toggle),
// a synthetic Caps Lock press is injected with SendInput from this (the app's)
// thread, that Caps Lock goes to Rime as usual, and after its release we set
// ascii_mode off. The synthetic keys are recognised so they neither cancel nor
// start a tap.
static bool IsShiftKey(WPARAM vk) {
  return vk == VK_SHIFT || vk == VK_LSHIFT || vk == VK_RSHIFT;
}

static bool IsOtherModifier(WPARAM vk) {
  return vk == VK_CONTROL || vk == VK_LCONTROL || vk == VK_RCONTROL ||
         vk == VK_MENU || vk == VK_LMENU || vk == VK_RMENU || vk == VK_LWIN ||
         vk == VK_RWIN || vk == VK_CAPITAL;
}

bool WeaselTSF::_NovaCapsShift(WPARAM wParam, LPARAM lParam, BOOL* pfEaten) {
  const ULONGLONG now = GetTickCount64();
  const bool up = (lParam & 0x80000000) != 0;
  if (_novaSynthDown || _novaSynthUp) {
    if (now - _novaSynthTime > 1000)
      _novaSynthDown = _novaSynthUp = false;  // never arrived (focus moved)
    else if (wParam == VK_CAPITAL)
      return false;  // our own Caps Lock: see _NovaCapsShiftAfterKey
  }
  // Same event delivered twice (test + real), or auto-repeat of a held key.
  if (wParam == _novaLastW && lParam == _novaLastL)
    return false;
  _novaLastW = wParam;
  _novaLastL = lParam;
  if (!up && (lParam & 0x40000000))
    return false;

  const bool caps_on = (_lpbKeyState[VK_CAPITAL] & 0x01) != 0;
  if (!caps_on && !_novaCapsTap.pending())
    return false;
  const bool other = ((_lpbKeyState[VK_CONTROL] | _lpbKeyState[VK_MENU] |
                       _lpbKeyState[VK_LWIN] | _lpbKeyState[VK_RWIN]) &
                      0x80) != 0;
  if (IsShiftKey(wParam)) {
    const UINT scan = (lParam >> 16) & 0xFF;
    const bool right = wParam == VK_RSHIFT || scan == 0x36;
    const auto key = right ? nova::CapsShiftTap::kRightShift
                           : nova::CapsShiftTap::kLeftShift;
    // Is any Shift still down after this event?
    const bool other_shift =
        (_lpbKeyState[right ? VK_LSHIFT : VK_RSHIFT] & 0x80) != 0;
    const bool shift_down = !up || other_shift;
    const bool enabled = nova::caps_shift_to_chinese();
    if (_novaCapsTap.modifier(key, shift_down, other, caps_on, enabled, now) !=
        nova::CapsShiftTap::kCapsOffToChinese)
      return false;
    INPUT inputs[2] = {};
    inputs[0].type = INPUT_KEYBOARD;
    inputs[0].ki.wVk = VK_CAPITAL;
    inputs[1] = inputs[0];
    inputs[1].ki.dwFlags = KEYEVENTF_KEYUP;
    _novaSynthDown = _novaSynthUp = true;
    _novaSynthTime = now;
    if (::SendInput(2, inputs, sizeof(INPUT)) != 2) {
      // Blocked (e.g. UIPI): leave the Shift release to the normal path.
      _novaSynthDown = _novaSynthUp = false;
      return false;
    }
    *pfEaten = TRUE;
    return true;
  }
  if (IsOtherModifier(wParam)) {
    _novaCapsTap.modifier(nova::CapsShiftTap::kOther, false, other, caps_on,
                          false, now);
    return false;
  }
  if (!up)
    _novaCapsTap.key_down();
  return false;
}

// After the synthetic Caps Lock went through Rime: back to Chinese.
void WeaselTSF::_NovaCapsShiftAfterKey(WPARAM wParam, LPARAM lParam) {
  if (wParam != VK_CAPITAL || !(_novaSynthDown || _novaSynthUp))
    return;
  if (!(lParam & 0x80000000)) {
    _novaSynthDown = false;
    return;
  }
  _novaSynthDown = _novaSynthUp = false;
  m_client.TrayCommand(ID_WEASELTRAY_DISABLE_ASCII);
  // Refresh the language bar with the new status.
  if (m_client.Echo()) {
    m_client.ProcessKeyEvent(0);
    weasel::ResponseParser parser(NULL, NULL, &_status, NULL, &_cand->style());
    if (m_client.GetResponseData(std::ref(parser)))
      _UpdateLanguageBar(_status);
  }
}

void WeaselTSF::_ProcessKeyEvent(WPARAM wParam, LPARAM lParam, BOOL* pfEaten) {
  // when _IsKeyboardDisabled don't eat the key,
  // when keyboard closable and keyboard closed, don't eat the key
  if ((_isToOpenClose && !_IsKeyboardOpen()) || _IsKeyboardDisabled()) {
    *pfEaten = FALSE;
    return;
  }

  // if server connection is Not OK, don't eat it.
  if (!_EnsureServerConnected()) {
    *pfEaten = FALSE;
    return;
  }
  weasel::KeyEvent ke;
  GetKeyboardState(_lpbKeyState);

  // Detect mouse clicks while Shift is held (Shift+Click range select, #1970):
  // clear prior mouse button transition flags on Shift press, and suppress BOTH
  // OnTestKeyUp and OnKeyUp of Shift release if any mouse button was clicked.
  if (IsShiftKey(wParam)) {
    const bool isUp = (lParam & 0x80000000) != 0;
    const ULONGLONG now = ::GetTickCount64();
    if (!isUp) {
      if (!_shiftHeld) {
        const SHORT lb = ::GetAsyncKeyState(VK_LBUTTON);
        const SHORT rb = ::GetAsyncKeyState(VK_RBUTTON);
        const SHORT mb = ::GetAsyncKeyState(VK_MBUTTON);
        _shiftHeld = true;
        _shiftMouseClicked = ((lb | rb | mb) & 0x8000) != 0;
      }
    } else {
      if (_shiftSuppressW == wParam && _shiftSuppressL == lParam &&
          (now - _shiftSuppressTick) < 100) {
        *pfEaten = FALSE;
        return;
      }
      if (_shiftHeld) {
        const SHORT lb = ::GetAsyncKeyState(VK_LBUTTON);
        const SHORT rb = ::GetAsyncKeyState(VK_RBUTTON);
        const SHORT mb = ::GetAsyncKeyState(VK_MBUTTON);
        const bool mouseUsed =
            _shiftMouseClicked || (((lb | rb | mb) & 0x8001) != 0);
        _shiftHeld = false;
        _shiftMouseClicked = false;
        if (mouseUsed) {
          _shiftSuppressW = wParam;
          _shiftSuppressL = lParam;
          _shiftSuppressTick = now;
          _novaCapsTap.key_down();
          *pfEaten = FALSE;
          return;
        }
      }
    }
  }

  if (_NovaCapsShift(wParam, lParam, pfEaten))
    return;
  // 即时造短语快捷键：仅在预编辑态生效，经 IPC 由服务端（脱离宿主沙箱）启动
  // WeaselDeployer.exe /addphrase。
  if ((_status.composing || _IsComposing()) && (lParam & 0x80000000) == 0) {
    const auto hk = nova::add_phrase_hotkey();
    if (hk.enabled() && static_cast<UINT>(wParam) == hk.vk) {
      UINT cur_mod = 0;
      if (_lpbKeyState[VK_CONTROL] & 0x80)
        cur_mod |= MOD_CONTROL;
      if (_lpbKeyState[VK_MENU] & 0x80)
        cur_mod |= MOD_ALT;
      if (_lpbKeyState[VK_SHIFT] & 0x80)
        cur_mod |= MOD_SHIFT;
      if (cur_mod == (hk.mod & (MOD_CONTROL | MOD_ALT | MOD_SHIFT))) {
        ::AllowSetForegroundWindow(ASFW_ANY);
        if (m_client.NovaAction(weasel::NOVA_ACT_ADD_PHRASE, 0)) {
          *pfEaten = TRUE;
          return;
        }
      }
    }
  }
  if (!ConvertKeyEvent(static_cast<UINT>(wParam), lParam, _lpbKeyState, ke)) {
    /* Unknown key event */
    *pfEaten = FALSE;
  } else {
    // cheet key code when vertical auto reverse happened, swap up and down
    if (_cand->GetIsReposition()) {
      if (ke.keycode == ibus::Up)
        ke.keycode = ibus::Down;
      else if (ke.keycode == ibus::Down)
        ke.keycode = ibus::Up;
    }
    if (!keyCountToSimulate) {
      // 真 UI-less 模式（宿主在 UpdateUIElement 中实际自绘 1..9
      // 普通候选列表，看不到 Nova 词块树）：
      // 纯数字键直接按当前页列表选词，避免被 nova_tree_keys
      // 吞掉（nova-windows#13）。
      if (_cand->IsUILess() && _status.composing &&
          ke.mask == ibus::NULL_MASK && ke.keycode >= '1' &&
          ke.keycode <= '9') {
        const size_t cand_count = _cand->CandidateCount();
        const size_t idx = static_cast<size_t>(ke.keycode - '1');
        if (idx < cand_count) {
          m_client.NovaAction(weasel::NOVA_ACT_SELECT, static_cast<int>(idx));
          *pfEaten = TRUE;
        } else {
          *pfEaten = (BOOL)m_client.ProcessKeyEvent(ke);
        }
      } else {
        *pfEaten = (BOOL)m_client.ProcessKeyEvent(ke);
        // 高负载或低帧率窗口会将连续长按退格合并进 lParam 低 16 位
        // repeatCount（nova-windows#7）： 编码态下按合并次数补发退格（上限 8
        // 次防卡顿），让长按 Backspace 顺畅连续删码。
        if (*pfEaten && _status.composing && wParam == VK_BACK &&
            !(ke.mask & ibus::RELEASE_MASK)) {
          const int repeatCount = static_cast<int>(lParam & 0xFFFF);
          if (repeatCount > 1) {
            const int extra = (repeatCount < 8 ? repeatCount : 8) - 1;
            for (int i = 0; i < extra; ++i) {
              if (!m_client.ProcessKeyEvent(ke))
                break;
            }
          }
        }
      }
    }

    if (ke.keycode == ibus::Caps_Lock) {
      if (prevKeyEvent.keycode == ibus::Caps_Lock && prevfEaten == TRUE &&
          (ke.mask & ibus::RELEASE_MASK) && (!keyCountToSimulate)) {
        if ((GetKeyState(VK_CAPITAL) & 0x01)) {
          if (_committed || (!*pfEaten && _status.composing)) {
            keyCountToSimulate = 2;
            INPUT inputs[2];
            inputs[0].type = INPUT_KEYBOARD;
            inputs[0].ki = {VK_CAPITAL, 0, 0, 0, 0};
            inputs[1].type = INPUT_KEYBOARD;
            inputs[1].ki = {VK_CAPITAL, 0, KEYEVENTF_KEYUP, 0, 0};
            ::SendInput(sizeof(inputs) / sizeof(INPUT), inputs, sizeof(INPUT));
          }
        }
        *pfEaten = TRUE;
      }
      if (keyCountToSimulate)
        keyCountToSimulate--;
    }

    prevfEaten = *pfEaten;
    prevKeyEvent = ke;
  }
  _NovaCapsShiftAfterKey(wParam, lParam);
}

namespace {
// Ctrl、Alt 的通用键和左右键分别配对，扩展位由调用方处理。
int LetterJumpModifierSlot(WPARAM key) {
  constexpr WPARAM keys[] = {VK_CONTROL, VK_LCONTROL, VK_RCONTROL,
                             VK_MENU, VK_LMENU, VK_RMENU};
  for (std::size_t i = 0; i < std::size(keys); ++i) {
    if (key == keys[i])
      return static_cast<int>(i);
  }
  return -1;
}

GUID LetterJumpGuid(unsigned group, unsigned letter) {
  GUID guid = {
      0xc9215a60, 0x47d3, 0x4e72, {0x8c, 0x6e, 0xb5, 0x91, 0xb2, 0x60, 0, 0}};
  guid.Data4[6] = static_cast<BYTE>(group);
  guid.Data4[7] = static_cast<BYTE>(letter);
  return guid;
}

UINT LetterJumpNativeModifiers(unsigned modifier) {
  return ((modifier & nova::tsf::kControl) ? TF_MOD_CONTROL : 0u) |
         ((modifier & nova::tsf::kAlt) ? TF_MOD_ALT : 0u);
}
}  // namespace

unsigned WeaselTSF::_LetterJumpPhysicalModifiers() {
  BYTE state[256] = {};
  if (!GetKeyboardState(state))
    return nova::tsf::kWindows;
  unsigned modifiers = 0;
  if ((state[VK_CONTROL] | state[VK_LCONTROL] | state[VK_RCONTROL]) & 0x80)
    modifiers |= nova::tsf::kControl;
  if ((state[VK_MENU] | state[VK_LMENU] | state[VK_RMENU]) & 0x80)
    modifiers |= nova::tsf::kAlt;
  if ((state[VK_SHIFT] | state[VK_LSHIFT] | state[VK_RSHIFT]) & 0x80)
    modifiers |= nova::tsf::kShift;
  if ((state[VK_LWIN] | state[VK_RWIN]) & 0x80)
    modifiers |= nova::tsf::kWindows;
  // Right Alt with Ctrl is conservatively left to AltGr text input.
  if ((state[VK_RMENU] & 0x80) && (modifiers & nova::tsf::kControl))
    modifiers |= nova::tsf::kAltGr;
  return modifiers;
}

bool WeaselTSF::_LetterJumpAuthorized(ITfContext* pContext) {
  if (!_novaKeyCapture.valid || !_novaLetterJumpHasFocus ||
      _novaLetterJumpAborted || _pThreadMgr == nullptr || pContext == nullptr ||
      pContext != _novaLetterJumpContext || !_status.composing ||
      _status.ascii_mode || _IsKeyboardDisabled() ||
      (_isToOpenClose && !_IsKeyboardOpen()))
    return false;
  com_ptr<ITfDocumentMgr> document;
  com_ptr<ITfContext> top;
  return _pThreadMgr->GetFocus(&document) == S_OK && document != nullptr &&
         document->GetTop(&top) == S_OK && top == pContext;
}

void WeaselTSF::_ResetLetterJumpContext() {
  // 保留已吞下按键的配对状态，直到收到对应的抬起。
  _novaLetterJumpAborted = TRUE;
  _novaLetterJumpContext = nullptr;
  _novaKeyCapture = {};
  _RefreshLetterJumpKeyHook();
  _RefreshLetterJumpPreservedKeys();
}

void WeaselTSF::_RefreshLetterJumpKeyHook() {
  const unsigned mask = _novaKeyCapture.letters.to_ulong();
  LetterJumpHookState state;
  state.armed = _LetterJumpArmed();
  // 没有跳转窗口就没人接钩子消息:武装只会白吞按键。
  state.enabled = _novaKeyCapture.valid && _novaKeyCapture.hook &&
                  _novaLetterJumpWindow != nullptr;
  state.configured = _novaKeyCapture.tsfModifier();
  state.scope = _novaKeyCapture.scope;
  state.candidateMask = mask;
  if (state == _novaLetterJumpHookState)
    return;
  if (state.armed && state.enabled) {
    nova::trace::Composition("hook_arm", state.configured,
                             _novaKeyCapture.letterCount());
  } else if (_novaLetterJumpHookState.armed && _novaLetterJumpHookState.enabled)
    nova::trace::Composition("hook_disarm", state.configured,
                             _novaKeyCapture.letterCount());
  if (!(state.armed && state.enabled)) {
    // 未武装时把每个前置条件的满足情况写成位掩码，缺哪一位就是被它挡住。
    unsigned satisfied = 0;
    if (_novaKeyCapture.valid) satisfied |= 1u << 0;
    if (_novaKeyCapture.scope == 1 || mask != 0) satisfied |= 1u << 1;
    if (_novaLetterJumpHasFocus) satisfied |= 1u << 2;
    if (!_novaLetterJumpAborted) satisfied |= 1u << 3;
    if (_status.composing) satisfied |= 1u << 4;
    if (!_status.ascii_mode) satisfied |= 1u << 5;
    if (!_IsKeyboardDisabled()) satisfied |= 1u << 6;
    if (!(_isToOpenClose && !_IsKeyboardOpen())) satisfied |= 1u << 7;
    if (_novaKeyCapture.hook) satisfied |= 1u << 8;
    if (_novaLetterJumpWindow != nullptr) satisfied |= 1u << 9;
    nova::trace::ArmBlock(satisfied, state.configured,
                          _novaKeyCapture.letterCount());
  }
  if (!_novaKeyCapture.valid && _novaLetterJumpHookState.configured != 0)
    nova::trace::Composition("capture_cleared", 0, 0);
  if (!nova::keyhook::UpdateArmed(_novaLetterJumpWindow, state.armed,
                                  state.configured, state.scope,
                                  state.candidateMask, state.enabled))
    return;
  _novaLetterJumpHookState = state;
  // 预热钩子线程：等到第一次按下修饰键才建线程，会让首个组合键明显变慢。
  if (state.enabled)
    nova::keyhook::Start();

}

// 最高优先级模式:钩子吞掉了修饰键边沿时,把这条边沿登记给补注入状态机,
// 这样"字母没命中"的路径会补一条完整的快捷键给应用。
void WeaselTSF::_NovaNoteHookOwnedEdge() {
  const unsigned owned =
      nova::keyhook::OwnedEdgeMask().load(std::memory_order_relaxed);
  // 仅回收从钩子导入的边沿，TSF 拦下的按键仍需配对。
  for (std::size_t slot = 0; slot < nova::tsf::LetterJumpReinject::kEdgeSlots;
       ++slot) {
    const unsigned bit = 1u << slot;
    const unsigned group = slot < 6 ? nova::keyhook::kCtrl : nova::keyhook::kAlt;
    if ((_novaHookOwnedSlots & bit) != 0 && (owned & group) == 0) {
      _novaReinject.ClearOwnedEdge(slot);
      _novaHookOwnedSlots &= ~bit;
    }
  }
  if (!owned || _novaReinject.OwnsAnyEdge())
    return;
  const unsigned vk = nova::keyhook::OwnedEdgeVk();
  const bool extended = nova::keyhook::OwnedEdgeExtended();
  const int slot = LetterJumpModifierSlot(vk);
  if (slot < 0)
    return;
  const std::size_t index =
      static_cast<std::size_t>(slot) * 2 + (extended ? 1 : 0);
  _novaReinject.NoteOwnedEdge(index, vk, extended);
  _novaHookOwnedSlots |= 1u << index;
}

// 最高优先级模式:钩子的跳转请求经消息窗口回到 UI 线程。
LRESULT CALLBACK WeaselTSF::_NovaLetterJumpWindowProc(HWND hwnd,
                                                      UINT message,
                                                      WPARAM wParam,
                                                      LPARAM lParam) {
  WeaselTSF* self =
      reinterpret_cast<WeaselTSF*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
  if (message == nova::keyhook::kJumpMessage) {
    if (self != NULL)
      self->_NovaLetterJumpChord(static_cast<int>(wParam));
    return 0;
  }
  return DefWindowProcW(hwnd, message, wParam, lParam);
}

// 保留键和钩子回调都可能先于 Test 到达。只补发有修饰键的完整组合。
bool WeaselTSF::_NovaReplayLetter(unsigned key) {
  _NovaNoteHookOwnedEdge();
  if (!_novaReinject.OwnsAnyEdge())
    return false;
  const auto events = _novaReinject.BuildChord(key, false);
  _novaReinject.ExpectSent(events, GetTickCount64());
  _NovaSendChord(events);
  return true;
}

// 最高优先级模式:钩子吞掉了字母之后,由 UI 线程执行跳转(与普通按键路径
// 同一线程)。
void WeaselTSF::_NovaLetterJumpChord(int letterIndex) {
  if (letterIndex < 0 || letterIndex > 25)
    return;
  const unsigned key = static_cast<unsigned>('A' + letterIndex);
  com_ptr<ITfContext> context = _novaLetterJumpContext;
  const bool hasContext = context != nullptr;
  const bool authorized = hasContext && _LetterJumpAuthorized(context);
  const bool inSet = _novaKeyCapture.captures(letterIndex);
  if (!hasContext || !authorized || !inSet) {
    unsigned satisfied = 0;
    if (hasContext) satisfied |= 1u << 0;
    if (authorized) satisfied |= 1u << 1;
    if (inSet) satisfied |= 1u << 2;
    nova::trace::JumpBlock(satisfied, _novaKeyCapture.tsfModifier(),
                           _novaKeyCapture.letterCount());
    _NovaReplayLetter(key);
    return;
  }
  if (!_DispatchLetterJump(context, key, "Hook"))
    _NovaReplayLetter(key);
}

// 修饰键可能投递到另一个上下文。只检查组字状态，派发字母时再核对焦点。
bool WeaselTSF::_LetterJumpArmed() {
  return _novaKeyCapture.valid &&
         (_novaKeyCapture.scope == 1 || _novaKeyCapture.letters.any()) &&
         _novaLetterJumpHasFocus && !_novaLetterJumpAborted &&
         _status.composing && !_status.ascii_mode && !_IsKeyboardDisabled() &&
         !(_isToOpenClose && !_IsKeyboardOpen());
}

bool WeaselTSF::_DispatchLetterJump(ITfContext* pContext,
                                    WPARAM key,
                                    const char* tracePhase) {
  if (!_LetterJumpAuthorized(pContext))
    return false;
  // Nova trace: 派发归属和候选集合大小，没有字母内容。
  if (nova::trace::Enabled())
    nova::trace::Dispatch(tracePhase,
                          _novaKeyCapture.letterCount());
  _fTestKeyDownPending = FALSE;
  _fTestKeyUpPending = FALSE;
  nova::trace::Composition("key_route_dispatch", _novaKeyCapture.tsfModifier(),
                           _novaKeyCapture.letterCount());
  // Preserve the original chord even when the hook owned its modifier edges.
  const bool accepted = m_client.ProcessKeyEvent(
      weasel::KeyEvent(static_cast<UINT>('a' + key - 'A'),
                       _novaKeyCapture.modifier));
  if (accepted)
    _UpdateComposition(pContext, true);
  return accepted;
}

bool WeaselTSF::_RouteLetterJumpKey(ITfContext* pContext,
                                    WPARAM wParam,
                                    LPARAM lParam,
                                    BOOL* pfEaten,
                                    bool realEvent) {
  // Nova 最高优先级模式:状态变化时装/拆低层钩子(状态没变时这里是纯比较)。
  _RefreshLetterJumpKeyHook();
  const unsigned configured = _novaKeyCapture.tsfModifier();
  // 钩子吞掉修饰键按下后，这个修饰键没有进输入队列，本线程的键盘状态里也就
  // 看不到它。把钩子自维护的边沿并进来，这类字母才照常判定：未命中时走整条
  // 补注入，而不是把裸字母漏给应用（约定见 NovaKeyHook.h 的 OwnedEdgeMask）。
  const unsigned physical =
      _LetterJumpPhysicalModifiers() | nova::keyhook::OwnedEdgeMask().load(
                                           std::memory_order_relaxed);
  // Nova trace: 按键入口只记类别和修饰键掩码（没有字母、扫描码或输入内容）。
  if (nova::trace::Enabled())
    nova::trace::KeyEntry(
        realEvent ? "Real" : "Test", nova::trace::KeyClass(wParam), configured,
        physical, (static_cast<ULONG_PTR>(lParam) & 0x80000000u) != 0);
  // Registrations follow the latest plugin snapshot.
  _RefreshLetterJumpPreservedKeys();
  const bool keyUp = (static_cast<ULONG_PTR>(lParam) & 0x80000000u) != 0;
  // Nova 定位修饰键边沿归属：六个 vk 全部覆盖（Ctrl/Alt 各左右两侧）。
  // 槽位按 (vk, extended) 组合编号，每组独立配对：左 Ctrl 的 down 不会被
  // 右 Ctrl 的 up 吃掉，反之亦然。
  const bool modifierRepeat =
      (static_cast<ULONG_PTR>(lParam) & 0x40000000u) != 0;
  const bool modifierExtended =
      (static_cast<ULONG_PTR>(lParam) & 0x01000000u) != 0;
  const ULONGLONG now = GetTickCount64();
  // Nova 合成事件护栏：补注入的按键会回到本进程的回调。它们不能再参与定位判定，
  // 也不能再触发一次补注入（否则就是「注入 → 被吞 → 再注入」的循环）。
  // 1 = 合成事件的 Test 阶段：原样交给应用；2 = 合成事件的 Real 阶段：Test 阶段
  // 已经交付，吞掉以免重复投递；0 = 不是合成事件。
  const int synthetic = _novaReinject.MatchSynthetic(
      static_cast<unsigned>(wParam), modifierExtended, keyUp, realEvent, now);
  if (synthetic == 1) {
    // 应用必须收到注入的那一份；Rime 收不到（return true 短路普通路径）。
    *pfEaten = FALSE;
    nova::trace::Decision("synthetic_passthrough", false, false, false);
    return true;
  }
  if (synthetic == 2) {
    *pfEaten = TRUE;
    nova::trace::Decision("synthetic_passthrough", false, false, true);
    return true;
  }
  const int modifierSlot = LetterJumpModifierSlot(wParam);
  if (modifierSlot >= 0) {
    const unsigned modifierGroup =
        modifierSlot < 3 ? nova::tsf::kControl : nova::tsf::kAlt;
    const int slot = modifierSlot * 2 + (modifierExtended ? 1 : 0);
    bool& bypass = _novaModifierEdgeBypass[slot];
    if (!keyUp && !modifierRepeat && (configured & modifierGroup) != 0 &&
        _LetterJumpArmed())
      nova::keyhook::OnModifierPressed(modifierGroup);
    bool& judged = _novaModifierEdgeJudged[slot];
    const char* bypassDecision =
        modifierGroup == nova::tsf::kAlt ? "alt_bypass" : "ctrl_bypass";
    // 抬起、重复按下和 Real 阶段沿用首次判定，避免应用只收到半个组合键。
    if (keyUp || (judged && (modifierRepeat || bypass || realEvent))) {
      if (bypass) {
        *pfEaten = TRUE;
        if (keyUp) {
          judged = false;
          if (realEvent) {
            bypass = false;
            _novaReinject.ClearOwnedEdge(static_cast<std::size_t>(slot));
          }
        }
        nova::trace::Decision(bypassDecision, false, false, true);
        return true;
      }
      nova::trace::Decision("other", false, false, false);
      return false;
    }
    const bool rightAlt =
        wParam == VK_RMENU || (wParam == VK_MENU && modifierExtended);
    const bool altGrChord = rightAlt && (physical & nova::tsf::kControl) != 0;
    const unsigned physicalWithKey = physical | modifierGroup;
    // 钩子已经接管输入时，这条修饰键边沿归钩子所有。两层都吞会让后续字母
    // 读到 physical=0 而漏成裸字母，所以备用捕获只在钩子未启用时生效。
    const bool owned = !altGrChord && (configured & modifierGroup) != 0 &&
                       (physicalWithKey & ~configured) == 0 &&
                       _LetterJumpArmed() &&
                       !_novaLetterJumpHookState.enabled;
    judged = true;
    bypass = owned;
    if (owned) {
      // 记住这次被吞掉的修饰键按下（vk + extended）：补注入时原样复现同一侧。
      _novaReinject.NoteOwnedEdge(static_cast<std::size_t>(slot),
                                  static_cast<unsigned>(wParam),
                                  modifierExtended);
      *pfEaten = TRUE;
      // Nova trace: the modifier edge was eaten by the IME (pfEaten=1).
      nova::trace::Decision(bypassDecision, true, false, true);
      return true;
    }
    _novaReinject.ClearOwnedEdge(static_cast<std::size_t>(slot));
    nova::trace::Decision("other", false, false, false);
    return false;
  }
  _NovaNoteHookOwnedEdge();
  // Nova 补注入：输入法占住了修饰键边沿（应用没看到它的 down/up），而当前键
  // 不构成定位命中 —— 应用绝不能收到裸键，必须补一条完整的快捷键。
  const auto reinjectChord = [&](WPARAM key) -> bool {
    if (!_novaReinject.OwnsAnyEdge())
      return false;  // 没有被吞掉的修饰键：应用本来就拿到了完整组合
    if (_novaReinject.HoldsKey(static_cast<unsigned>(key), modifierExtended,
                               now)) {
      // 同一个物理按下的第二个阶段（Test → Real）：只吞掉，不再注入一次。
      return true;
    }
    const std::vector<nova::tsf::LetterJumpChordEvent> events =
        _novaReinject.BuildChord(static_cast<unsigned>(key), modifierExtended);
    if (events.empty())
      return false;
    _novaReinject.HoldKey(static_cast<unsigned>(key), modifierExtended, now);
    _novaReinject.ExpectSent(events, now);
    _NovaSendChord(events);
    return true;
  };
  // 已补发完整组合，物理抬起不能再传给应用。
  if (keyUp && _novaReinject.HoldsKey(static_cast<unsigned>(wParam),
                                      modifierExtended, now)) {
    *pfEaten = TRUE;
    if (realEvent)
      _novaReinject.ReleaseHeldKey(static_cast<unsigned>(wParam),
                                   modifierExtended);
    nova::trace::Decision("miss_reinject", false, false, true);
    return true;
  }
  if (wParam < 'A' || wParam > 'Z') {
    const bool foreignModifier = wParam == VK_SHIFT || wParam == VK_LSHIFT ||
                                 wParam == VK_RSHIFT || wParam == VK_LWIN ||
                                 wParam == VK_RWIN || wParam == VK_CAPITAL;
    if (!keyUp && !foreignModifier && reinjectChord(wParam)) {
      // 武装状态下被吞掉修饰键 + 非字母键：整条快捷键成对放行给应用。
      *pfEaten = TRUE;
      nova::trace::Decision("miss_reinject", false, false, true);
      return true;
    }
    nova::trace::Decision("not_a_letter", false, false, false);
    return false;
  }
  const unsigned letter = static_cast<unsigned>(wParam - 'A');
  const std::uint32_t keyInfo = static_cast<std::uint32_t>(lParam);
  if (keyUp) {
    if (_novaLetterJumpDispatch.held(letter)) {
      *pfEaten = TRUE;
      if (realEvent)
        _novaLetterJumpDispatch.release(letter, keyInfo);
      nova::trace::Decision("letter_held_branch", false, false, true);
      return true;
    }
    // 定位不持有这次抬起：不吞、不派发，键继续走普通路径。
    nova::trace::Decision("letter_passthrough_nomodifier", false, false, false);
    return false;
  }
  const auto phase = realEvent ? nova::tsf::LetterJumpDispatch::Phase::Real
                               : nova::tsf::LetterJumpDispatch::Phase::Test;
  const auto rejectJump = [&]() {
    _novaLetterJumpDispatch.release(letter, keyInfo);
    *pfEaten = reinjectChord(wParam);
    nova::trace::Decision("letter_dispatch_rejected", true, true,
                          *pfEaten != FALSE);
  };
  if (_novaLetterJumpDispatch.held(letter)) {
    // 丢失抬起后，松开修饰键再按同一字母应当作为普通按键处理。
    const bool repeatEdge = (keyInfo & 0x40000000u) != 0;
    const bool continuation =
        _novaLetterJumpDispatch.sameKey(letter, keyInfo) &&
        (repeatEdge || nova::tsf::ExactLetterJumpModifier(
                           _novaLetterJumpDispatch.modifier(letter), physical));
    if (!continuation) {
      _novaLetterJumpDispatch.release(letter);
      nova::trace::Decision("held_stale_reclaim", false, false, false);
      // 落到下面的「全新按下」判定。
    } else {
      if (!nova::tsf::ExactLetterJumpModifier(
              _novaLetterJumpDispatch.modifier(letter), physical) &&
          !_novaLetterJumpDispatch.paired(letter, phase, keyInfo)) {
        *pfEaten = FALSE;
        nova::trace::Decision("letter_held_branch", false, false, false);
        return true;
      }
      const bool fresh = _novaLetterJumpDispatch.claim(
          letter, phase, keyInfo, _novaLetterJumpDispatch.modifier(letter));
      *pfEaten = TRUE;
      const bool stillAuthorized =
          _LetterJumpAuthorized(pContext) &&
          _novaLetterJumpDispatch.modifier(letter) == configured &&
          nova::tsf::ExactLetterJumpModifier(configured, physical) &&
          _novaKeyCapture.captures(letter);
      if (fresh && stillAuthorized &&
          !_DispatchLetterJump(pContext, wParam, realEvent ? "Real" : "Test")) {
        rejectJump();
        return true;
      }
      nova::trace::Decision("letter_held_branch", stillAuthorized,
                            stillAuthorized, true);
      return true;  // Previously eaten down cannot leak its Real/repeat edge.
    }
  }
  if (!nova::tsf::ExactLetterJumpModifier(configured, physical)) {
    if (physical & (nova::tsf::kControl | nova::tsf::kAlt)) {
      // 修饰键被输入法吞掉了，但这个键的组合对不上（多一个 Shift/Win/AltGr）：
      // 也不能把裸键放给应用 —— 补一条完整的快捷键。
      if (reinjectChord(wParam)) {
        *pfEaten = TRUE;
        nova::trace::Decision("miss_reinject", false, false, true);
        return true;
      }
      *pfEaten = FALSE;  // Preserve extra Shift/Win/AltGr in the official path.
      nova::trace::Decision("letter_passthrough_nomodifier", false, false,
                            false);
      return true;
    }
    nova::trace::Decision("letter_passthrough_nomodifier", false, false, false);
    return false;
  }
  // ITfKeyEventSink Test/Real is authoritative for consumption; PreserveKey is
  // an optional early callback route and may fail for host-reserved Alt chords.
  const bool authorized = _LetterJumpAuthorized(pContext);
  const bool allowed = _novaKeyCapture.captures(letter);
  *pfEaten = authorized && allowed;
  nova::trace::Composition(*pfEaten ? "key_route_hit" : "key_route_miss",
                           configured,
                           _novaKeyCapture.letterCount());
  if (!*pfEaten) {
    // 这个键本来要进应用，而输入法吞掉了修饰键 —— 绝不能让裸字母进应用：
    // 补一条完整的快捷键回去（scope 1 授权时字母已被吞掉，不会走到这里）。
    if (reinjectChord(wParam)) {
      *pfEaten = TRUE;
      nova::trace::Decision("miss_reinject", authorized, allowed, true);
      return true;
    }
    nova::trace::Decision("letter_eaten_not_authorized", authorized, allowed,
                          false);
    return true;
  }
  if (_novaLetterJumpDispatch.claim(letter, phase, keyInfo, configured) &&
      !_DispatchLetterJump(pContext, wParam, realEvent ? "Real" : "Test")) {
    rejectJump();
    return true;
  }
  nova::trace::Decision("letter_eaten_authorized", authorized, allowed,
                        *pfEaten != FALSE);
  return true;
}

// Nova 补注入：把一整条快捷键送回应用。修饰键的 vk 与 extended 位和被输入法
// 吞掉的那次按下完全一致（右 Alt = VK_RMENU + extended，左 Ctrl = VK_LCONTROL
// 无 extended）。一批之内完成「修饰键 down → 键 down → 键 up → 修饰键 up」，
// 绝不给应用留下按住的修饰键。
void WeaselTSF::_NovaSendChord(
    const std::vector<nova::tsf::LetterJumpChordEvent>& events) {
  if (events.empty())
    return;
  nova::trace::Composition("key_route_replay", _novaKeyCapture.tsfModifier(),
                           _novaKeyCapture.letterCount());
  std::vector<INPUT> inputs;
  inputs.reserve(events.size());
  for (const auto& event : events) {
    INPUT input = {};
    input.type = INPUT_KEYBOARD;
    input.ki.wVk = static_cast<WORD>(event.vk);
    input.ki.wScan =
        static_cast<WORD>(MapVirtualKeyW(event.vk, MAPVK_VK_TO_VSC));
    input.ki.dwExtraInfo = nova::keyhook::kChordReplayTag;
    input.ki.dwFlags = event.extended ? KEYEVENTF_EXTENDEDKEY : 0u;
    if (event.up)
      input.ki.dwFlags |= KEYEVENTF_KEYUP;
    inputs.push_back(input);
  }
  const UINT sent = ::SendInput(static_cast<UINT>(inputs.size()), inputs.data(),
                                sizeof(INPUT));
  if (sent == inputs.size())
    return;
  // 部分投递（例如 UIPI 拦截）：把抬起补发出去，绝不让应用卡住修饰键。
  std::vector<INPUT> release;
  for (const auto& input : inputs) {
    if (input.ki.dwFlags & KEYEVENTF_KEYUP)
      release.push_back(input);
  }
  if (!release.empty())
    ::SendInput(static_cast<UINT>(release.size()), release.data(),
                sizeof(INPUT));
}

void WeaselTSF::_RefreshLetterJumpPreservedKeys() {
  if (_novaLetterJumpMgr == nullptr)
    return;
  const unsigned wanted = _LetterJumpAuthorized(_novaLetterJumpContext)
                              ? _novaKeyCapture.tsfModifier()
                              : 0;
  const DWORD scope = _novaKeyCapture.scope;
  const auto& letters = _novaKeyCapture.letters;
  if (wanted == _novaLetterJumpAppliedModifier &&
      scope == _novaLetterJumpAppliedScope &&
      letters == _novaLetterJumpAppliedLetters &&
      !_novaLetterJumpRegistrationRetry)
    return;
  _novaLetterJumpAppliedModifier = wanted;
  _novaLetterJumpAppliedScope = scope;
  _novaLetterJumpAppliedLetters = letters;
  _novaLetterJumpRegistrationRetry = FALSE;
  // Nova trace: 只记 Preserve/Unpreserve
  // 的计数，不逐字母逐条（不暴露字母集合）。
  unsigned preserve_attempt = 0, preserve_ok = 0, preserve_fail = 0;
  unsigned unpreserve_attempt = 0, unpreserve_ok = 0, unpreserve_fail = 0;
  for (unsigned group = 0; group < 3; ++group) {
    const unsigned modifier = group + 1;
    for (unsigned letter = 0; letter < 26; ++letter) {
      TF_PRESERVEDKEY key = {static_cast<UINT>('A' + letter),
                             LetterJumpNativeModifiers(modifier)};
      const GUID guid = LetterJumpGuid(group, letter);
      bool& owned = _novaLetterJumpOwned[group][letter];
      const bool wantedKey =
          wanted == modifier && (scope == 1 || letters[letter]);
      if (owned && !wantedKey) {
        ++unpreserve_attempt;
        if (SUCCEEDED(_novaLetterJumpMgr->UnpreserveKey(guid, &key))) {
          owned = false;
          ++unpreserve_ok;
        } else {
          _novaLetterJumpRegistrationRetry = TRUE;
          ++unpreserve_fail;
        }
      } else if (!owned && wantedKey) {
        ++preserve_attempt;
        if (SUCCEEDED(_novaLetterJumpMgr->PreserveKey(
                _tfClientId, guid, &key, L"Nova letter locator", 19))) {
          owned = true;
          ++preserve_ok;
        } else {
          _novaLetterJumpRegistrationRetry = TRUE;
          ++preserve_fail;
        }
      }
    }
  }
  if (nova::trace::Enabled())
    nova::trace::PreserveCounts(preserve_attempt, preserve_ok, preserve_fail,
                                unpreserve_attempt, unpreserve_ok,
                                unpreserve_fail);
}

STDMETHODIMP WeaselTSF::OnSetFocus(BOOL fForeground) {
  _novaLetterJumpHasFocus = fForeground;
  if (!fForeground)
    _novaKeyCapture = {};
  _RefreshLetterJumpKeyHook();
  // Nova trace: 焦点迁移（只有布尔状态和计数）。
  if (nova::trace::Enabled())
    nova::trace::Focus(fForeground != FALSE, _novaKeyCapture.tsfModifier(),
                       _novaKeyCapture.letterCount());
  try {
    _needSurroundingSync = true;
    _hadExternalEdit = false;
    _focusResetPending = true;
    if (fForeground) {
      m_client.FocusIn();
      if (m_client.Echo()) {
        m_client.ProcessKeyEvent(0);
        weasel::ResponseParser parser(NULL, NULL, &_status, NULL,
                                      &_cand->style());
        if (m_client.GetResponseData(std::ref(parser)))
          _UpdateLanguageBar(_status);
      }
    } else {
      _shiftHeld = false;
      _shiftMouseClicked = false;
      m_client.FocusOut();
      _LeaveComposition();
    }
  } catch (...) {
  }

  _RefreshLetterJumpPreservedKeys();
  return S_OK;
}

/* Some apps sends strange OnTestKeyDown/OnKeyDown combinations:
 *  Some sends OnKeyDown() only. (QQ2012)
 *  Some sends multiple OnTestKeyDown() for a single key event. (MS WORD 2010
 * x64)
 *
 * We assume every key event will eventually cause a OnKeyDown() call.
 * We use _fTestKeyDownPending to omit multiple OnTestKeyDown() calls,
 *  and for OnKeyDown() to check if the key has already been sent to the server.
 */

STDMETHODIMP WeaselTSF::OnTestKeyDown(ITfContext* pContext,
                                      WPARAM wParam,
                                      LPARAM lParam,
                                      BOOL* pfEaten) {
  if (_RouteLetterJumpKey(pContext, wParam, lParam, pfEaten, false))
    return S_OK;
  try {
    _fTestKeyUpPending = FALSE;
    const ULONGLONG now = ::GetTickCount64();
    // 仅当同一虚拟键在短时间窗口内重复探测（如 Word x64 连续发两次
    // OnTestKeyDown）才复用结果； 防止魔兽世界、Qt、Java 等宿主发了
    // OnTestKeyDown 却不调 OnKeyDown 时吞掉下一颗真实按键（rime/weasel#983）。
    if (_fTestKeyDownPending && wParam == _testKeyDownWParam &&
        (now - _testKeyDownTick) < 200) {
      *pfEaten = TRUE;
      return S_OK;
    }
    _fTestKeyDownPending = FALSE;
    const bool wasComposing = _status.composing || _IsComposing();
    if (!wasComposing && _needSurroundingSync && wParam >= 'A' &&
        wParam <= 'Z' &&
        ((::GetKeyState(VK_CONTROL) | ::GetKeyState(VK_MENU) |
          ::GetKeyState(VK_LWIN) | ::GetKeyState(VK_RWIN)) &
         0x8000) == 0 &&
        !_status.ascii_mode) {
      _SyncSurroundingContext(pContext);
    }
    _ProcessKeyEvent(wParam, lParam, pfEaten);
    if (!wasComposing && !*pfEaten && !IsShiftKey(wParam) &&
        !IsOtherModifier(wParam)) {
      _needSurroundingSync = true;
      _hadExternalEdit = true;
    }
    // Skip TF_ES_READWRITE edit session on pure English pass-through keys
    // (improves game FPS #1500 & avoids Win11 24H2 copy-underline bug #1529).
    const bool isModeKey = IsShiftKey(wParam) || wParam == VK_CAPITAL;
    if (*pfEaten || _status.composing || _IsComposing() || isModeKey)
      _UpdateComposition(pContext, true);
    if (*pfEaten) {
      _fTestKeyDownPending = TRUE;
      _testKeyDownWParam = wParam;
      _testKeyDownTick = now;
    }
  } catch (...) {
    if (pfEaten)
      *pfEaten = FALSE;
  }
  return S_OK;
}

STDMETHODIMP WeaselTSF::OnKeyDown(ITfContext* pContext,
                                  WPARAM wParam,
                                  LPARAM lParam,
                                  BOOL* pfEaten) {
  if (_RouteLetterJumpKey(pContext, wParam, lParam, pfEaten, true))
    return S_OK;
  try {
    _fTestKeyUpPending = FALSE;
    const ULONGLONG now = ::GetTickCount64();
    const bool matchedPending = _fTestKeyDownPending &&
                                wParam == _testKeyDownWParam &&
                                (now - _testKeyDownTick) < 250;
    _fTestKeyDownPending = FALSE;
    if (matchedPending) {
      *pfEaten = TRUE;
    } else {
      const bool wasComposing = _status.composing || _IsComposing();
      if (!wasComposing && _needSurroundingSync && wParam >= 'A' &&
          wParam <= 'Z' &&
          ((::GetKeyState(VK_CONTROL) | ::GetKeyState(VK_MENU) |
            ::GetKeyState(VK_LWIN) | ::GetKeyState(VK_RWIN)) &
           0x8000) == 0 &&
          !_status.ascii_mode) {
        _SyncSurroundingContext(pContext);
      }
      _ProcessKeyEvent(wParam, lParam, pfEaten);
      if (!wasComposing && !*pfEaten && !IsShiftKey(wParam) &&
          !IsOtherModifier(wParam)) {
        _needSurroundingSync = true;
        _hadExternalEdit = true;
      }
      const bool isModeKey = IsShiftKey(wParam) || wParam == VK_CAPITAL;
      if (*pfEaten || _status.composing || _IsComposing() || isModeKey)
        _UpdateComposition(pContext, true);
    }
  } catch (...) {
    if (pfEaten)
      *pfEaten = FALSE;
  }
  return S_OK;
}

STDMETHODIMP WeaselTSF::OnTestKeyUp(ITfContext* pContext,
                                    WPARAM wParam,
                                    LPARAM lParam,
                                    BOOL* pfEaten) {
  if (_RouteLetterJumpKey(pContext, wParam, lParam, pfEaten, false))
    return S_OK;
  try {
    _fTestKeyDownPending = FALSE;
    const ULONGLONG now = ::GetTickCount64();
    if (_fTestKeyUpPending && wParam == _testKeyUpWParam &&
        (now - _testKeyUpTick) < 200) {
      *pfEaten = TRUE;
      return S_OK;
    }
    _fTestKeyUpPending = FALSE;
    _ProcessKeyEvent(wParam, lParam, pfEaten);
    const bool isModeKey = IsShiftKey(wParam) || wParam == VK_CAPITAL;
    if (*pfEaten || _status.composing || _IsComposing() || isModeKey)
      _UpdateComposition(pContext, true);
    if (*pfEaten) {
      _fTestKeyUpPending = TRUE;
      _testKeyUpWParam = wParam;
      _testKeyUpTick = now;
    }
  } catch (...) {
    if (pfEaten)
      *pfEaten = FALSE;
  }
  return S_OK;
}

STDMETHODIMP WeaselTSF::OnKeyUp(ITfContext* pContext,
                                WPARAM wParam,
                                LPARAM lParam,
                                BOOL* pfEaten) {
  if (_RouteLetterJumpKey(pContext, wParam, lParam, pfEaten, true))
    return S_OK;
  try {
    _fTestKeyDownPending = FALSE;
    const ULONGLONG now = ::GetTickCount64();
    const bool matchedPending = _fTestKeyUpPending &&
                                wParam == _testKeyUpWParam &&
                                (now - _testKeyUpTick) < 250;
    _fTestKeyUpPending = FALSE;
    if (matchedPending) {
      *pfEaten = TRUE;
    } else {
      _ProcessKeyEvent(wParam, lParam, pfEaten);
      const bool isModeKey = IsShiftKey(wParam) || wParam == VK_CAPITAL;
      if (!_async_edit &&
          (*pfEaten || _status.composing || _IsComposing() || isModeKey))
        _UpdateComposition(pContext, true);
    }
  } catch (...) {
    if (pfEaten)
      *pfEaten = FALSE;
  }
  return S_OK;
}

STDMETHODIMP WeaselTSF::OnPreservedKey(ITfContext* pContext,
                                       REFGUID rguid,
                                       BOOL* pfEaten) {
  _RefreshLetterJumpPreservedKeys();
  *pfEaten = FALSE;
  for (unsigned group = 0; group < 3; ++group) {
    for (unsigned letter = 0; letter < 26; ++letter) {
      if (!IsEqualGUID(rguid, LetterJumpGuid(group, letter)))
        continue;
      const unsigned modifier = group + 1;
      const unsigned physical = _LetterJumpPhysicalModifiers();
      const bool continuation =
          _novaLetterJumpDispatch.held(letter) &&
          _novaLetterJumpDispatch.modifier(letter) == modifier &&
          nova::tsf::ExactLetterJumpModifier(modifier, physical);
      const bool authorized = nova::tsf::CanDispatchPreservedLetterJump(
          _novaLetterJumpOwned[group][letter],
          _LetterJumpAuthorized(pContext) &&
              modifier == _novaKeyCapture.tsfModifier() &&
              _novaKeyCapture.captures(letter),
          modifier, physical);
      if (!continuation && !authorized) {
        // Nova trace: 只记组号，不记字母下标。
        nova::trace::Preserved(static_cast<int>(group), false, false, false);
        return S_OK;
      }
      *pfEaten = TRUE;
      const bool claimed = _novaLetterJumpDispatch.claim(
          letter, nova::tsf::LetterJumpDispatch::Phase::Preserved, 0, modifier);
      const bool dispatched = claimed && authorized;
      if (dispatched &&
          !_DispatchLetterJump(pContext, 'A' + letter, "Preserved")) {
        *pfEaten = _NovaReplayLetter('A' + letter);
        // 补发后保留这次按下，后续 Test/Real 不能再次派发。
        if (!*pfEaten)
          _novaLetterJumpDispatch.release(letter);
      }
      nova::trace::Preserved(static_cast<int>(group), authorized,
                             *pfEaten != FALSE, dispatched);
      return S_OK;
    }
  }
  // 未知 GUID：只记一次「没有匹配」，不记 GUID 内容。
  nova::trace::Preserved(-1, false, false, false);
  return S_OK;
}

BOOL WeaselTSF::_InitKeyEventSink() {
  com_ptr<ITfKeystrokeMgr> pKeystrokeMgr;
  HRESULT hr;

  if (_pThreadMgr->QueryInterface(&pKeystrokeMgr) != S_OK)
    return FALSE;

  hr = pKeystrokeMgr->AdviseKeyEventSink(_tfClientId, (ITfKeyEventSink*)this,
                                         TRUE);

  return (hr == S_OK);
}

void WeaselTSF::_UninitKeyEventSink() {
  com_ptr<ITfKeystrokeMgr> pKeystrokeMgr;

  if (_pThreadMgr->QueryInterface(&pKeystrokeMgr) != S_OK)
    return;

  pKeystrokeMgr->UnadviseKeyEventSink(_tfClientId);
}

BOOL WeaselTSF::_InitPreservedKey() {
  // A failed cleanup still belongs to the old manager; never reuse that ledger
  // with another manager or silently abandon successful registrations.
  _UninitPreservedKey();
  if (_novaLetterJumpMgr != nullptr)
    return FALSE;
  const bool initialized =
      _pThreadMgr->QueryInterface(&_novaLetterJumpMgr) == S_OK;
  _novaLetterJumpAppliedModifier = static_cast<DWORD>(-1);
  _novaLetterJumpRegistrationRetry = TRUE;
  return initialized;
}

void WeaselTSF::_UninitPreservedKey() {
  _novaLetterJumpHasFocus = FALSE;
  _novaLetterJumpAborted = TRUE;
  _novaKeyCapture = {};
  _RefreshLetterJumpKeyHook();
  _novaLetterJumpDispatch.clear();
  _novaLetterJumpAppliedScope = static_cast<DWORD>(-1);
  _novaLetterJumpAppliedLetters = {};
  for (int slot = 0; slot < 12; ++slot) {
    _novaModifierEdgeBypass[slot] = false;
    _novaModifierEdgeJudged[slot] = false;
  }
  _novaReinject.Clear();
  _novaHookOwnedSlots = 0;
  _RefreshLetterJumpPreservedKeys();
  for (const auto& group : _novaLetterJumpOwned)
    for (bool owned : group)
      if (owned)
        return;
  _novaLetterJumpMgr = nullptr;
  _novaLetterJumpAppliedModifier = static_cast<DWORD>(-1);
  _novaLetterJumpRegistrationRetry = TRUE;
}
