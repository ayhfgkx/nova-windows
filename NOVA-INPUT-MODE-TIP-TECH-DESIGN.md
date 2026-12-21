# Nova Windows 输入法状态浮窗技术设计

## 1. 目标与范围

在 Windows Nova 输入框获得焦点时，显示当前输入状态 `中`、`英` 或 `A`。用户可以选择关闭、显示在输入框附近或显示在 caret 附近，并配置显示时长和基本样式。

本方案只覆盖 Windows。插件端负责声明式配置，Windows TSF 宿主负责焦点、caret、IME 状态和非激活窗口。macOS 不进入本期实现。

## 2. 设计约束

- Nova Lua 插件没有 Win32、TSF、UIA、MSAA 或窗口创建 API。纯插件无法捕获输入框焦点，也无法取得屏幕坐标。
- 插件包不能携带 DLL、EXE 或任意脚本进程。
- 宿主改动应集中在 `WeaselTSF`，避免修改 Rime/Lua IPC 和候选数据协议。
- 浮窗必须使用非激活窗口，不能抢焦点、拦截鼠标或改变输入行为。
- Nova 自己的中英状态以 TSF/Nova 状态为准；IMM32 只作为以后兼容外部 IME 的通用路径。

## 3. 三个参考项目的可迁移经验

| 项目 | 采用的经验 | 不直接搬用的部分 |
|---|---|---|
| FreeType | `ITfThreadMgrEventSink::OnSetFocus`、焦点防抖、`GetSelection` + `GetTextExt`、caret owner、非激活 popup、DPI/work area clamp、定时隐藏 | 自有 Frame/候选窗协议 |
| KBLAutoSwitch | `GetGUIThreadInfo` 取得真实 `hwndFocus`、原生 Edit/RichEdit/Scintilla 只读判断、UIA 可编辑判断、进程/窗口/控件规则、MSAA caret fallback | AHK 轮询、IMM32 作为 Nova 状态源、远程注入 |
| InputTip | GUI/UIA TextPattern2/MSAA/WPF/ACC/JAB 的 caret provider chain、可配置 provider 顺序、窗口/工作区/DPI 定位、no-activate overlay、透明度与隐藏延迟 | `HOOK_DLL` 跨进程注入、AHK GUI 运行时 |

## 4. 推荐架构

```mermaid
flowchart TD
    A[ITfThreadMgrEventSink OnSetFocus] --> B[120ms debounce + token check]
    B --> C[EditableFocusGate]
    C --> D[Nova TSF status + CapsLock]
    C --> E[CaretProviderChain]
    E --> E1[ITfContextView GetTextExt]
    E --> E2[GetGUIThreadInfo / GetCaretPos]
    E --> E3[UIA TextPattern2 / TextPattern]
    E --> E4[MSAA OBJID_CARET]
    E --> E5[Input control rectangle fallback]
    D --> F[TipViewModel 中 / 英 / A]
    E1 --> G[Anchor RECT]
    E2 --> G
    E3 --> G
    E4 --> G
    E5 --> G
    F --> H[WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TOPMOST]
    G --> H
    H --> I[TTL timer / focus loss cleanup]
```

### 4.1 生命周期

1. `OnSetFocus` 收到新的 `ITfDocumentMgr`。
2. 启动约 120 ms 的延迟确认，保存 document/context token。
3. 延迟结束后确认线程焦点仍属于同一个 document。
4. 通过 native class 和 UIA 判断当前控件是否可编辑。只读、按钮、列表和未知控件默认不显示。
5. 读取 Nova 当前中英状态和 CapsLock 状态，生成 `中`、`英` 或 `A`。
6. 按 provider chain 取得 caret 或输入框矩形。
7. 计算 DPI、显示器工作区和用户位置设置，调用 `SetWindowPos(SWP_NOACTIVATE | SWP_SHOWWINDOW)`。
8. 通过用户设置的时长启动隐藏 timer。失焦、commit、插件禁用或窗口销毁时清理。

### 4.2 caret provider chain

```text
ITfContextView::GetTextExt
  -> GetGUIThreadInfo(hwndCaret, rcCaret)
  -> GetCaretPos
  -> UIA TextPattern2::GetCaretRange
  -> UIA TextPattern::GetSelection
  -> MSAA AccessibleObjectFromWindow(OBJID_CARET)
  -> 输入框窗口矩形
```

`HOOK_DLL`、Java Access Bridge 和应用专用 provider 只在真实应用矩阵证明前面的路径仍不足时加入。它们不属于第一版核心。

## 5. 插件端设计

插件 ID：`input-mode-tip`。Lua 文件保持空 hook，功能由宿主桥消费插件设置。

设置包括：

- `position`: `off`、`input`、`caret`；
- `display`: `mode`、`mode_caps`、`caps`；
- `duration`: 100–5000 ms；
- `font_face`、`font_size`；
- `background`、`text_color`、`border_color`；
- `border_width`、`radius`、`padding`。

插件不直接读 HWND、不直接访问 TSF、不启动进程。Windows-only 包暂不写入没有平台过滤能力的全平台 registry。

## 6. 主程序与插件代码量估算

代码量按新增/修改行估算，文档和测试夹具单独计算。现有工作树里的 MVP 已经包含一个约 356 行的浮窗头文件和约 30 行 TSF 接线。

| 阶段 | 主程序增量 | 插件增量 | 交付内容 |
|---|---:|---:|---|
| 当前 MVP（已存在） | 约 380 行 | 约 40–50 行 | 基础焦点接线、非激活 popup、配置读取、位置/样式/TTL |
| P0 必做增强 | 约 280–420 行 | 约 20–50 行 | 120 ms 防抖、可编辑焦点门禁、TSF `GetTextExt`、UIA/MSAA fallback、失焦 token 清理 |
| P1 应用兼容 | 约 120–220 行 | 约 30–80 行 | 进程/窗口/控件规则、WPS/Chromium/JetBrains 例外配置 |
| P2 特殊兼容 | 约 80–180 行/后端 | 0–30 行 | WPF、JAB 或其他明确有实机需求的 provider |
| Hook DLL | 约 200–350 行以上 | 0 | 跨进程注入方案，暂不纳入第一版 |

因此建议的总量是：

- **P0 完成后**：主程序累计约 660–800 行，插件累计约 60–100 行；
- **P1 完成后**：主程序累计约 780–1020 行，插件累计约 90–180 行；
- **P2** 只按真实应用缺口追加，不预先承诺；
- 插件代码量会很小，因为焦点和窗口能力必须在宿主端实现。

这些数字包含当前 MVP 的基础 popup。若从干净上游重新计算，只统计下一阶段新增，使用表格中的 P0/P1 增量即可。

## 7. 文件影响范围

### P0

- `WeaselTSF/NovaInputModeTip.h`：浮窗、设置、provider chain；
- `WeaselTSF/ThreadMgrEventSink.cpp`：焦点防抖入口；
- `WeaselTSF/CandidateList.cpp` 或独立 provider 文件：caret 读取和 view 更新；
- `WeaselTSF/WeaselTSF.h/.cpp`：生命周期和失焦清理；
- `nova-plugins/plugins/input-mode-tip/manifest.yaml`：设置；
- `nova-plugins/plugins/input-mode-tip/README.md`：使用说明。

不改 Rime/Lua IPC、NovaData、ServerUiSnapshot 和 macOS 工程。

### P1

- 增加规则读取/匹配模块；
- 为 WPS、Chromium、JetBrains 等真实失败案例增加配置；
- 不把应用名单硬编码进通用 caret provider。

## 8. 验收矩阵

| 应用类型 | 必验项目 |
|---|---|
| 记事本 / RichEdit | TSF caret、只读控件、失焦隐藏 |
| Word / Excel / WPS | 公式栏、单元格网格、窗口切换 |
| Chrome / Edge | UIA TextPattern2、DPI、多标签页 |
| VS Code | Electron caret fallback |
| JetBrains | UIA 失败时的专用 fallback 评估 |
| WPF 应用 | WPF caret provider 是否必要 |
| 自绘控件 | MSAA 或输入框矩形兜底 |

每个应用需要确认：焦点进入显示、caret 位置、不可编辑控件不显示、CapsLock 状态、失焦隐藏和 TTL。

## 9. 实施顺序

1. 先做 P0，不引入 Hook DLL。
2. 在 Windows 实机矩阵中记录每个应用实际使用的 provider。
3. 只有前四级 provider 仍失败时，再做 P1 应用规则或 P2 专用 provider。
4. 根据实际失败案例决定是否需要 WPF/JAB。
5. 最后再整理宿主 diff 和插件包，确认 Windows-only 包不进入全平台 registry。

## 10. 当前结论

主程序代码量有明确下界，因为焦点、caret、UIA/MSAA 和窗口生命周期都不是 Lua 插件能完成的能力。插件端保持轻量是正确方向。第一版应把主程序控制在 P0 范围，预计新增约 280–420 行；应用规则和特殊 provider 以实机缺口为准，不为预想中的所有应用提前堆代码。

## 11. 三个参考项目逐项对照

本节把前期研究结论逐项落到实现合同，避免只保留概括性描述。

### 11.1 FreeType：焦点生命周期主合同

FreeType 的主流程全部纳入 P0：

- `ITfThreadMgrEventSink::OnSetFocus` 作为输入框切换入口；
- 约 120 ms 延迟后重新确认 document/context 没有变化；
- 用 selection collapse 和 `ITfContextView::GetTextExt` 取得真实 caret 矩形；
- 取得 owner HWND，使用 `WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TOPMOST`；
- 用 monitor work area、DPI 和边界 clamp 修正坐标；
- 用 timer 隐藏提示，重复显示时重置 timer；
- 只在可编辑、当前仍聚焦、没有失焦/销毁/取消状态时显示；
- 敏感字段、只读字段、已有组字或宿主忙状态应取消提示。

FreeType 的 Frame、候选窗协议和服务端状态机不搬入 Nova。显示时长在 Nova 中由插件设置控制，不沿用 FreeType 固定的 1000 ms。

### 11.2 KBLAutoSwitch：输入框门禁与通用 Windows 兼容

KBL 的优势拆成三部分：

1. **真实焦点**：`GetForegroundWindow` → `GetWindowThreadProcessId` → `GetGUIThreadInfo` → `hwndFocus`。
2. **可编辑门禁**：Edit/RichEdit/Scintilla 原生只读判断；未知控件使用 UIA 的 HasKeyboardFocus、KeyboardFocusable、IsReadOnly、ControlType 和 Text/Value Pattern。
3. **应用规则**：进程名、窗口类、控件类、父类链、控件 ID、文本约束和 `editable=0`，用于 WPS 等特殊控件。

KBL 的 IMM32 路径也保留为外部 IME 兼容知识：通过 `ImmGetDefaultIMEWnd` 和 `WM_IME_CONTROL(0x283)` 查询 open/conversion 状态；超时、非窗口或非数字结果都必须返回未知。Nova 自身中英状态仍使用 Nova TSF 状态，不能用 IMM32 反推。

KBL 本身是轮询/点击后延迟模型，没有 TSF focus sink；Nova 只采用它的焦点判定、可编辑门禁、应用规则和 MSAA fallback。

### 11.3 InputTip：caret provider 和显示兼容

InputTip 的 provider 细节全部进入兼容性设计：

- GUI provider：`GetGUIThreadInfo`、`hwndCaret` 和 `rcCaret`；
- UIA provider：TextPattern2 的 `GetCaretRange`，失败后用 TextPattern selection/collapse/bounding rectangles；
- MSAA provider：`AccessibleObjectFromWindow(OBJID_CARET)` 和 `IAccessible.accLocation`；
- WPF provider：按需识别 WPF caret 元素；
- ACC/JAB：只在实机确认普通 provider 不足时追加；
- provider 顺序和偏移可以按进程名/窗口类配置；
- provider 失败时回退输入框矩形或明确记录 anchor unavailable，不伪造 caret；
- 浮窗继续使用 no-activate、click-through、工作区/DPI clamp；透明度、fade/slide 和动画属于样式增强，不是 P0 的正确性依赖。

InputTip 的 `HOOK_DLL` 需要 OpenProcess、远程内存和远程线程注入，列为延后方案，不进入普通插件或 P0 宿主桥。

### 11.4 汇总后的实现优先级

- **P0**：FreeType 的 TSF 生命周期 + KBL 的可编辑门禁 + InputTip 的 UIA/MSAA caret fallback；
- **P1**：KBL 风格的 WPS/Chromium/JetBrains 应用规则和 provider 顺序；
- **P2**：WPF、JAB 或其他有真实失败证据的专用 provider；
- **不预先加入**：Hook DLL、跨平台抽象、macOS adapter、NovaData/IPC 重构。

## 12. P0 当前实现状态

当前工作树已经加入 P0 代码：

- 焦点提示使用独立 120 ms timer，并在回调和 edit session 完成时校验当前 TSF context；
- 使用只读 `ITfEditSession` 获取 selection caret 的 `GetTextExt` 矩形；
- 增加 Edit/RichEdit/Scintilla 原生门禁和 UIA 可编辑性检查；
- 增加 UIA TextPattern2 caret、MSAA `OBJID_CARET` 和原有 Win32 fallback；
- 处理浮窗 `WM_NCDESTROY`、停用销毁、pending context 和 timer 清理；
- 没有增加 Rime/Lua IPC，也没有在宿主源代码或注释中引入外部项目名称。

当前环境没有 `xmake` 或 `msbuild`，本轮完成了 `git diff --check` 和静态差异审阅，尚未进行 Windows 编译与实机应用矩阵验收。

## 13. P1 当前实现状态

当前工作树已加入 P1 基础兼容层：

- 插件设置新增 `provider`：`auto`、`win32`、`uia`、`msaa`；
- 宿主从 `%AppData%\Nova\plugin_settings\input-mode-tip-rules.tsv` 读取应用规则；
- 规则按进程名、顶层窗口类、焦点控件类匹配，支持 `*` 和 `?` 通配；
- 规则可以覆盖 `show/hide`、provider 顺序和 `input/caret/off` 位置；
- 第一条匹配规则生效，空字段匹配任意值；
- 规则文件不进入插件包哈希，便于用户按应用调整；
- 默认没有规则时，P0 的自动 provider 和显示位置保持不变。

P1 仍不引入跨进程注入 provider。规则先提供通用机制，具体应用条目以实机失败证据为准。

### P1 健壮性边界

- UIA 通过 `ElementFromHandle` 绑定当前焦点 HWND，不使用未校验的全局 focused element；
- `GetCaretPos` 只在目标窗口属于当前线程时使用，跨线程继续走 GUI/UIA/MSAA；
- 规则文件严格要求六列，跳过 BOM、空行、注释、超长行、非法 UTF-8、未知枚举和过宽全局规则；
- 规则查询失败不会被空字符串当作受约束字段命中；
- UIA、规则文件和 edit session 异常在窗口/COM 边界内捕获，不穿透 TSF 回调；
- P1 规则只控制提示浮窗显示，不承担输入、权限或敏感字段安全判定。
