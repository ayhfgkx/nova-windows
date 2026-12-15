#pragma once
// Nova 最高优先级模式:把定位组合键在别的全局热键之前抢过来。
//
// 三个必须同时成立的条件(缺一个就会被 AHK 之类的全局热键抢走):
//
//   1. 钩子装在**专用线程**上。低层键盘钩子的回调在安装它的线程上执行,只有那个
//      线程抽消息时才会被派发。TSF 的候选集更新跑在不抽消息的工作线程上,把钩子
//      装在那里等于装了个不会回调的钩子。
//   2. **修饰键边沿也由钩子吞掉**。AutoHotkey 之类的程序在条件热键的条件变化时
//      会重新注册热键并重装自己的键盘钩子,于是它又排到链首。如果我们的钩子也
//      吞掉修饰键的按下,对方就永远看不到这个修饰键,条件不会变,也就不会重装 ——
//      我们就永久保持链首。
//   3. 每次修饰键按下时**同步重装**一次(Unhook + SetWindowsHookEx)。低层钩子按
//      安装顺序的逆序调用,重装一次才能抢回链首;对同一个 hook proc 重复
//      SetWindowsHookEx 不会改变链位置,所以必须先卸再装。
//
// 所有权划分:
//   * 修饰键边沿:钩子吞(应用看不到 Alt,不会弹菜单栏)。TSF 层不再处理这条边沿。
//   * 字母:钩子吞,并用自定义消息请 UI 线程执行跳转(TSF 上下文只能在 UI
//   线程操作)。
//   * 字母不是目标(接管范围=0 且不在候选集合里):钩子放行,交给 TSF 层按原有逻辑
//     补注入整条快捷键,应用不会收到裸字母。
//
// 仅由插件会话 capture 的 hook opt-in 启用(缺省关闭)。
//
// 隐私:钩子只处理 A-Z 与修饰键,不记录按键内容。
#ifndef NOVA_KEY_HOOK_H
#define NOVA_KEY_HOOK_H

#include <windows.h>

#include <atomic>

namespace nova {
namespace keyhook {

// 修饰键掩码(与 include/NovaLetterJumpTSF.h 的 LetterJumpModifier 一致)
enum : unsigned {
  kNone = 0,
  kCtrl = 1,
  kAlt = 2,
  kShift = 4,
  kWin = 8,
  kAltGr = 16,
};

// 钩子线程向跳转窗口发的消息(带字母下标)。
constexpr UINT kJumpMessage = WM_APP + 0x51;

// 32/64 位共用的非零标记，防止定位快捷键的补注入再次进入钩子。
constexpr ULONG_PTR kChordReplayTag = 0x4e4a5250u;  // NJRP

inline bool ShouldBypass(const KBDLLHOOKSTRUCT& key) {
  if (key.flags & LLKHF_LOWER_IL_INJECTED)
    return true;
  // 远程键盘也会带 INJECTED。只接收带扫描码、无额外标记的模拟按键。
  return (key.flags & LLKHF_INJECTED) &&
         (!key.scanCode || key.dwExtraInfo != 0 || key.vkCode == VK_PACKET);
}

// 钩子吞掉了修饰键边沿时通知 TSF 层:这样"字母没命中"时 TSF 层知道要把整条
// 快捷键补注入给应用,而不是让裸字母漏下去。
std::atomic<unsigned>& OwnedEdgeMask();
// 钩子吞掉的那条修饰键边沿的 vk / extended(供 TSF 层补注入用)。
unsigned OwnedEdgeVk();
bool OwnedEdgeExtended();

struct Snapshot {
  // version is a seqlock: readers in the low-level hook never wait for the
  // UI writer, and only accept a complete state/owner pair.
  std::atomic<unsigned> version{0};
  std::atomic<bool> armed{false};
  std::atomic<unsigned> configured{0};
  std::atomic<unsigned> scope{0};
  std::atomic<unsigned> candidateMask{0};
  std::atomic<HWND> window{nullptr};
};

// 启动/停止钩子线程。幂等;Start 必须在 UI 线程调用。
bool Start();
void Stop();

// Publish the armed state and its jump-window owner as one snapshot.
bool UpdateArmed(HWND window,
                 bool armed,
                 unsigned configuredModifier,
                 unsigned scope,
                 unsigned candidateMask,
                 bool enabled);

// 武装状态下用户按下了配置的那个修饰键:装上/换手钩子,并把该修饰键记进钩子
// 自己的按键状态机(装钩子时异步键状态可能还没更新)。
void OnModifierPressed(unsigned modifierGroup);

// 纯判定(单元测试直接编译本实现来验证)。
struct Event {
  unsigned vk = 0;
  bool extended = false;
  bool keyUp = false;
  unsigned physical = 0;
};
struct Decision {
  bool swallow = false;
  bool letter = false;
  bool release = false;
  bool chord = false;
  bool edge = false;  // 修饰键边沿(吞掉它,对方就看不到这个修饰键)
  int index = -1;
  unsigned modifier = 0;
};
Decision Decide(const Event& event, const Snapshot& state, unsigned heldMask);

}  // namespace keyhook
}  // namespace nova

#endif  // NOVA_KEY_HOOK_H
