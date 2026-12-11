# 字母定位 · 技术方案与交接

> 本文给"新会话继续做"用。写于 2026-12-11。
> 仓库:`F:\DSH\WorkSpace\nova-upstream-locator`,分支 `feat/letter-jump-upstream`。

---

## 0. 一句话现状

**字母定位功能本身已经做完并真机验证过**;当前处在"与官方 upstream/nova(1.0.6)合并"的收尾阶段,合并的 9 个冲突已全部解决、TSF 侧全部编译通过,**尚未提交合并**。

---

## 1. 功能目标(用户原话)

- 有候选框时,「修饰键 + 字母」在候选之间定位;优先级最高,不被任何应用影响,也不把快捷键传给应用。
- 修饰键边沿的所有权跟着**配置的修饰键**走(配 Ctrl 就吞 Ctrl)。
- 左右两侧的 Ctrl/Alt 行为必须一致,不能交叉配对。
- 候选集合外的字母(scope 0)→ **整条快捷键放行**,不能留下裸字母。
- 用户输错导致某段字母不能识别成音节时,该段应当能定位(「块」),落点按「定位方式」取块首或块尾。

## 2. 分工(最终定案:定位留在主程序)

用户问过"能不能做成插件",结论是**留在主程序**,理由已记录在 `INVESTIGATION-2026-12-09.md`:

| 理由 | 说明 |
|---|---|
| 定位是输入法核心行为 | 上游 1.0.6 迁走的是日期/符号/表情这类"内容包",输入行为留在本体 |
| 已在 C++ 实机验证 | 42 次成功跳转、块定位、漏字修复都跑通了;搬到 Lua 要重写 raw/code 映射、辅助码、块边界 |
| 插件不能带 exe | 提权助手无论如何都在主程序;插件化反而要**新增三条管道** |
| 本树 Lua 运行时还是 1.0.5 | 没有 `nova.settings` / `nova.layout` / `nova.tree`,插件化现在跑不起来 |

**因此:主程序 = 定位 + 设置项 + 钩子;插件化这条线作废**(已写的 Lua 插件骨架在 `git stash@{0}` 里,需要时可取回参考)。

### 2.1 主程序侧文件

| 文件 | 作用 |
|---|---|
| `include/NovaLetterJumpTSF.h` | 候选集合推导(按**输入结构**:两键音节 / 一键未完成音节)、块(未被候选覆盖的连续段)的边界、`LetterJumpDispatch` 状态机 |
| `include/NovaLetterJump.h` | 引擎侧 `HandleLetterJump()`:算落点并移动组字光标(`nova_qp_click` / `nova_cursor` + `0xFFD1`) |
| `include/NovaLetterJumpReinject.h` | scope 0 未命中时**补注入整条快捷键**,应用不会收到裸字母 |
| `include/NovaLetterJumpTrace.h` | 匿名诊断 trace(默认关,`HKCU\Software\Nova\NovaLetterJumpTrace=1`),只记类别/掩码/计数,不记字母 |
| `include/NovaKeyHook.h` + `WeaselTSF/NovaKeyHook.cpp` | **进程内低层键盘钩子**(专用线程、吞修饰键边沿、同步换手) |
| `include/NovaKeyHookHost.h` + `WeaselTSF/NovaKeyHookHost.cpp` | 与提权助手通信的客户端(命名管道) |
| `nova/hookhost/hook_host.cpp` | **提权助手** `NovaHookHost.exe`(管理员,只装钩子) |
| `WeaselTSF/KeyEventSink.cpp` | 定位路由(`_RouteLetterJumpKey`)、修饰键边沿归属、块/候选判定 |
| `include/NovaOptions.h` | 四个设置项的读写 |
| `WeaselDeployer/NovaSettingsWindow.cpp` | 选项页里的定位设置 UI |

### 2.2 设置项(在内置「选项」页)

`NovaLetterJumpModifier`(4=Ctrl / 8=Alt / 12=Ctrl+Alt)、
`NovaLetterJumpMode`(1=音节前 / 2=音节后)、
`NovaLetterJumpScope`(0=只接管候选内字母 / 1=全部 A-Z)、
`NovaLetterJumpPriority`(0/1,最高优先级模式)。

## 3. 低层键盘钩子的完整逻辑(这是最难的部分)

### 3.1 按键路径

```
物理键盘 → 内核驱动 → win32k 系统热键表(RegisterHotKey 在这里被消费)
           → 低层钩子链 WH_KEYBOARD_LL(后装的先执行;回调吞掉则不进队列)
           → 输入队列 → TSF(OnTestKeyDown,IME 可保留按键)→ 应用
```

### 3.2 钩子生命周期(用户定的规则)

| 时机 | 动作 |
|---|---|
| **候选框出现** | 装上钩子。只有提前在场,才能在修饰键被按下时**先吞掉那条边沿** |
| **每次按下修饰键** | 重装一次(先 Unhook 再 SetWindowsHookEx)—— 抢回链首 |
| **候选框消失** | 卸载钩子,系统上不留 Nova 的全局钩子 |

不做周期重装(用户明确不要)。已实机验证:提权后 **Alt+W / Alt+J 都被吞掉**(音量不变、窗口不动)。

### 3.3 三个关键机制(全部实测过)

1. **链序 = 后注册优先**;对**同一个 hook proc** 重复 `SetWindowsHookEx` **不会**改变链位,必须先卸再装。
2. **吞键能压住系统热键**:实测吞掉 `Alt+Q` 后 `WM_HOTKEY` 不再到达 → AHK 的 `!w !s !f !r !a !d` 用户态能拦。
3. **跨完整性级别,高权限钩子先被调用**:我们的钩子(普通)vs AHK(管理员)→ AHK 赢;同级别(都管理员)→ 后装的我们赢。→ 需要**提权助手**。

### 3.4 为什么要吞修饰键边沿(关键设计)

AHK 的 `$*!h/j/k/l` 是**条件热键**(`#HotIf g_AltNav.Active && g_AltNav.IsPhysicalAltDown()`)。
AHK v1 源码(`source/hotkey.cpp`)写明:条件变化时它会**重新注册热键**,连带**重装自己的键盘钩子** → 又排到链首。

于是死循环:按 Alt → AHK 看到 Alt → 条件成立 → AHK 重装钩子 → AHK 在链首 → 字母先到 AHK。

**解法:钩子吞掉修饰键的按下与抬起** → AHK 永远看不到 Alt 被按下 → 条件不变 → 不重注册 → 我们保持链首。

### 3.5 提权助手(管理员)

```
插件/输入法 → 管道 \\.\pipe\NovaKbHook → 助手("ARM <修饰键掩码> <字母位掩码>")
助手吞掉组合键 → 回传("CHORD <字母下标>") → 输入法执行定位
```

助手只做一件事:装钩子、吞边沿+字母、报字母。**它能看到所有按键** —— 这是它需要管理员权限的代价,也是它必须保持极小的原因。

## 4. 已验证的结论(别再重复走弯路)

| 结论 | 证据 |
|---|---|
| 漏字根因 | 被吞按下的"债务"只在收到匹配抬起时清;抬起丢了 → 下一次同一个字母的普通按键被静默吞掉。修法:债务只在同一修饰键组合仍按住时成立 |
| "后注册优先" | 成立(A/B 两个独立实验) |
| "64 位收不到别的进程的键" | **错**;是权限级别(UIPI)问题 |
| "32 位才有希望" | **错**;32/64 位在同级别下行为一致 |
| "RegisterHotKey 用户态抢不到" | **错**;吞键能阻断 WM_HOTKEY |
| 早期"AHK 总是赢" | 是**测试程序普通权限**造成的假象;提权后我们赢 |
| 内核驱动路线 | **作废**(需代码签名,用户做不到) |

## 5. 进度

### 5.1 已完成并推送(远端 `feat/letter-jump-upstream`)

| 提交 | 内容 |
|---|---|
| `ec6b1fb` | 定位按输入结构判定(与引擎同规则),与接管范围无关 |
| `94b160a` | 漏字修复(债务越界) |
| `b2a5e8e` | 钩子路径 trace(装/卸/接管/放行原因) |
| `c578c7a` | 钩子在候选框期常驻 |
| `3f9e97e` | 每次修饰键按下都换手 |
| `b34f61f` | 专用钩子线程 + 吞修饰键边沿 + 同步重装 |
| `02f4d95` | 版本 1.0.5.16 |

**CI 已成功产出 1.0.5.16**(`48464235518`,SHA256 `848C30E1E311432A82605A7BA1CC4E865E325D4E77EC58DC2CFD0A6690B9F07F`),但用户选择**等插件化/合并完成一起出包**,所以暂不交付。

### 5.2 当前正在做:与官方 upstream/nova 合并

用户要求"fork 的仓库先同步官方源码"。已 `git fetch upstream` → `upstream/nova` 比我们**多 23 个提交**(1.0.6 插件系统、插件中心、精简本体设置页、TSF/IPC/D2D 加固)。

`git merge upstream/nova` 已执行,9 个冲突**全部解决**:

| 文件 | 处理 |
|---|---|
| `RimeWithWeasel/RimeWithWeasel.cpp` | 两个 include 都留 |
| `WeaselTSF/ThreadMgrEventSink.cpp` | 上游焦点重置 + 我们的定位复位,两边都留 |
| `WeaselTSF/Composition.cpp` | 上游 Sync 事务函数 + 我们的 trace/钩子复位 |
| `WeaselTSF/EditSession.cpp` | 上游同步事务 + 我们的候选集合刷新 |
| `WeaselTSF/KeyEventSink.cpp` | 取我们(已含上游新版回调体)+ 我们的守卫;手工补了 3 处丢失的闭合花括号;删掉上游重复的 `_UpdateComposition(com_ptr<ITfContext>)` 重载(与我们的带默认参数版二义),6 处调用改为 `(pContext, true)` |
| `WeaselTSF/WeaselTSF.cpp` / `.h` | 上游结构 + 我们的钩子停启/消息窗口 |
| `WeaselUI/d2d.cpp` | 上游 loader-lock 保护 + 我们的释放顺序(子先于父)与 `D2D1_DEBUG_LEVEL_NONE` |
| `WeaselDeployer/NovaSettingsWindow.cpp` | 上游精简后的页面 + 我们的定位设置 UI |

**编译状态**:`KeyEventSink.cpp` / `WeaselTSF.cpp` / `Composition.cpp` / `EditSession.cpp` / `ThreadMgrEventSink.cpp` / `NovaKeyHook.cpp` **全部单独编译通过**(`/W4`,项目宏 `/DWIN32 /D_DEBUG /D_WINDOWS /D_USRDLL /DWEASELTSF_EXPORTS /D_UNICODE /DUNICODE`)。

### 5.3 还没做

1. **提交这次合并**(现在工作区已 stage 但未 commit)。
2. **整包构建**验证(`nova/win-setup/setup.bat`)—— 单独编译过了,但整包 + 引擎集成 + 安装包冒烟还没跑。
3. **提权助手接入构建与安装包**:把 `NovaHookHost.exe` 加进 xmake/vcxproj + NSIS,随包发布。
4. **助手客户端接线**:`NovaKeyHookHost.cpp` 已写好但**还没和主程序接上**(谁在什么时候 `LaunchElevatedHost`、`Arm`、`Disarm`)。
5. **四套回归 harness 适配合并后的代码**(合并前它们都绿)。
6. **CI 出包**(目标版本 1.0.5.17)。
7. `nova/hookhost/*.obj` 和 `NovaHookHost.exe` 是编译产物,**别提交**。

## 6. 新会话的第一(建议顺序)

```powershell
cd F:\DSH\WorkSpace\nova-upstream-locator
git status                      # 看合并是否还干净
git commit -m "Merge upstream/nova (1.0.6) into feat/letter-jump-upstream"
# 然后整包构建:
cmd /c nova\win-setup\setup.bat
# 回归:
cmd /c F:\DSH\WorkSpace\scratch\nova-locator-investigation\run_all_tests.bat x64
cmd /c F:\DSH\WorkSpace\scratch\nova-locator-investigation\run_all_tests.bat x86
```

回归说明:`run_letter_jump_tsf_test.py` 以前**没有入口点**(定义了 `main()` 却直接结束),CI 里一直空跑;已修,现在会真的编译运行基线 + 11 个逻辑变体。harness 的假类里要补 `_RefreshLetterJumpKeyHook` / `_NovaNoteHookOwnedEdge` 等桩。

## 7. 协作注意(踩过的坑)

- **子代理在这个仓库容易跑空**:连续两次"实现钩子"任务零文件产出。所以:**任务要窄 + 明确要求先写文件**;主线程要验收实际落盘的文件,不能只看它的汇报。
- 提权类操作在本机需要 `sandbox_permissions: "danger-full-access"`,否则会被沙箱拒绝(不是权限不够,是沙箱策略)。
- 沙箱里跑的程序**装不了低层钩子**(回调不被派发)—— 涉及真实按键的验证必须让用户在普通控制台跑,程序把结果写文件,再由我们读文件。
- 编译 Windows 项目要带项目自己的宏,否则 `WeaselUtility.h` 会在 `TCHAR`/`UNICODE` 上炸一片。
- `cl` 需要 `/utf-8`,否则中文注释让源码被按 GBK 解析。

## 8. 相关文件速查

| 用途 | 路径 |
|---|---|
| 调查记录(根因、实测数据、误判纠正) | `INVESTIGATION-2026-12-09.md` |
| 宿主失败交接 | `HANDOFF-LOCATOR-HOST-FAILURE.md` |
| 探针与实验(钩子顺序、系统热键表、完整性级别) | `F:\DSH\WorkSpace\scratch\nova-locator-investigation\` |
| 真实引擎探针(可编译,能打印 `nihcabc` 的树与落点) | `scratch\...\block_engine_probe.cpp` |
| 用户 AHK 脚本 | `D:\Other\autohotkey\!)MyHotkey1 v2.0版本.ahk` |
