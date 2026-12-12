# 字母定位 · 技术方案与交接

> 本文给"新会话继续做"用。写于 2026-12-11，更新于 2026-12-12。
> **先读当前实现：[字母光标键位 · 实现与验收交接](LETTER-CURSOR-IMPLEMENTATION-2026-12-12.md)。** [官方 v1.0.6 源码与定位边界](NOVA-PLUGIN-BOUNDARY-2026-12-12.md) 是实现前调查；以下内容为历史记录，包含已被替代的原生策略和 Ctrl+Alt 方案，不是当前配置或待办。
> 仓库:`F:\DSH\WorkSpace\nova-upstream-locator`,分支 `feat/letter-jump-upstream`。

---

## 0. 一句话现状

2026-12-12 已将正式 v1.0.6 上游 `ebfff51` 合入当前分支，本地合并提交 `c87b973`；插件源码同步到 `ca466f3`，共享 Lua/引擎源码同步到 `834ce7d`。设置窗口恢复上游样式和选项，定位注册表读取保留，但插件设置尚未接通。复用官方 blocks/layout 及内部单元/导航动作，只补受控导航入口和系统接管；不是重新开发词块解析。详情与验证限制见上方新文档。本轮未出包或推送。

---

## 1. 功能目标(用户原话)

- 有候选框时,「修饰键 + 字母」在候选之间定位;优先级最高,不被任何应用影响,也不把快捷键传给应用。
- 修饰键边沿的所有权跟着**配置的修饰键**走(配 Ctrl 就吞 Ctrl)。
- 左右两侧的 Ctrl/Alt 行为必须一致,不能交叉配对。
- 候选集合外的字母(scope 0)→ **整条快捷键放行**,不能留下裸字母。
- 用户输错导致某段字母不能识别成音节时,该段应当能定位(「块」),落点按「定位方式」取块首或块尾。
- **2026-12-12 用户澄清**：定位单位是字母行显示的输入片段，不是候选词块。`nihcabc` 显示为 `ni hc abc`，应按 `[0,2)`、`[2,4)`、`[4,7)` 三段定位。官方 `nova-ui/src/model.cc` 的 `LetterBreaks` 已生成这种间隔；复用同源分段和坐标，不直接拿候选块或全部 tokenizer units 代替。详见最新复核报告补充节。

## 2. 分工（2026-12-11 用户纠正：插件优先，缺的底层能力再考虑主程序 PR）

用户原话：“能插件做的就插件，不行的再考虑在主程序pr”；“我知道这个功能是要同时改主程序和做插件”。

旧版交接把“定位全留主程序、插件化作废”误记为用户定案，现撤回。以下是已有实现与当时的技术顾虑，**不是用户指定的最终架构，也不证明插件无法承载定位策略**：

| 理由 | 说明 |
|---|---|
| 定位是输入法核心行为 | 上游 1.0.6 迁走的是日期/符号/表情这类"内容包",输入行为留在本体 |
| 已在 C++ 实机验证 | 42 次成功跳转、块定位、漏字修复是可复用资产；旧判断“搬到 Lua 就要重写辅助码与块边界”不成立：官方已有 `nova.tree.blocks(ctx)` / `nova.layout(ctx)`，应直接复用，精确 raw/code 映射是否需补再核对 |
| 插件不能带 exe | 提权助手无论如何都在主程序;插件化反而要**新增三条管道** |
| 本树 Lua 运行时还是 1.0.5 | 没有 `nova.settings` / `nova.layout` / `nova.tree`,插件化现在跑不起来 |

**当前实现不等于最终分工。** 应先把现有 API 能完成的定位策略与设置放到插件；缺失的通用导航、坐标映射和 Windows 按键接管能力再评估主程序 PR。已写的 Lua 插件骨架据旧交接在 `git stash@{0}`，需要时先核实，不能未经检查直接恢复。官方 1.0.6 文档提供 `nova.settings` / `nova.layout` / `nova.tree`；本工作树实际打包的 Lua 版本须按构建输入核实，不能沿用上表的旧判断。

### 2.0 本轮官方规范核对（2026-12-11，只读评估，尚未实现）

来源：`https://github.com/nova-ime/nova-plugins`，核对时 main 为 `63641dfc56c5e167f045fad44ac917f4f0a0a65c`。参考 `docs/plugin-guide.md` 与 `skills/nova-plugin-dev/SKILL.md`。

- 官方 `keymap` 已有 `letter` / `syllable` / `focus` / `home` / `end` 导航动作，说明导航不被一概禁止；但现有 21 个动作没有“按字母查找并跳转”。先评估复用/扩展键位动作，确需动态策略再考虑 hook 与受控 API，不能直接断定必须重写为 Lua。
- `on_key` 支持 Ctrl/Alt、字母与松开事件，但只是在引擎按键链中靠前；插件 `priority` 不是 Windows 全局钩子的优先级。
- 本地 fork 还有提前消费路径：`WeaselTSF/KeyEventSink.cpp` 的 `_RouteLetterJumpKey` 在 Test/Real 回调先路由（全字母模式无目标时甚至不送入 Rime）；`RimeWithWeasel/RimeWithWeasel.cpp:353–359` 在 `rime_api->process_key` 前先调用 `HandleLetterJump`，返回已处理就不再把原组合键送入引擎。若由插件拥有定位策略，需调整这条路由，避免原键被 C++ 抢先处理；不能仅添加 hook 就声称完成插件化。
- `ctx` 为只读，公开 hook API 没有写光标/任意 `set_property`；当前 C++ 使用的 `nova_qp_map` 也不在插件可读属性白名单。明确缺口是受控导航执行接口；精确 raw/code 映射能否用现有 API 满足须单独核对，不预先判定必须新增映射接口，更不能通过放开任意属性写入绕过沙盒。
- 插件禁止带 `.exe` / `.dll`，沙盒没有进程启动或系统钩子能力。Windows 接管与提权助手只能作为宿主侧候选能力，并仍需上游单独评审；随主程序发布不等于已获批准。
- 红线要求辅助码或 `aux` / `typo` 状态下增强插件原样返回。显式导航是否属于此限制范围需维护者澄清；在错键块也能定位是现有需求，不能自行宣称豁免。导航不应增加、删除、重排候选或改写输入。
- 官方 `settings` 保存到用户目录 `plugin_settings/<id>.tsv`，**不会自动写同名注册表**。旧注册表仅作为迁移来源；插件设置到宿主能力的衔接须明确实现。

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

### 2.2 设置项(注册表键;UI 位置见 6.1)

`NovaLetterJumpModifier`(4=Ctrl / 8=Alt / 12=Ctrl+Alt)、
`NovaLetterJumpMode`(1=音节前 / 2=音节后)、
`NovaLetterJumpScope`(0=只接管候选内字母 / 1=全部 A-Z)、
`NovaLetterJumpPriority`(旧,单开关) —— **将拆成两个**:`NovaLetterJumpHook`(抢先接管组合键)与
`NovaLetterJumpElevated`(管理员级接管),详见 6.2。

UI 位置:按 6.1 的决策,**不进内置「选项」页**,后面按插件指南写进插件页面。

### 2.3 最新分工澄清：复用官方已有 API，只补确实缺的能力

本节记录本轮讨论的建议分工，**不是已实现或已获上游接受的接口定案**。不要把引擎本来就负责的基础能力列成这次都要新增的工作。

#### 官方已经提供，插件直接读取

- `nova.tree.blocks(ctx)`：返回词块列表，可读 `from/to`（内部输入串的起止字节位置，to 不含）、`key/text`、`focused/overview/pinned`、`aux/typo/flags` 等。无需新增词块读取接口，更不应在插件里重写词块解析。
- `block.typo == true`：官方的“打错键尾块”，对应 `t` 标记。直接读取，不重新猜测；但不能假定所有位置的异常字母段都一定有该标记。
- `block.aux`：辅助码筛字块；`u` 标记表示模型/解码器不确定，**标橙不等于一定是 typo**。
- `nova.layout(ctx)`：已有打法类别、内部输入 `input`、用户实际按键 `raw`、焦点状态 `focused`、可见光标 `cursor`（内部输入坐标）。词块边界不等于完整音节边界或逐位置 raw/code 映射，后两者是否足够仍需核对。
- 这些是官方 1.0.6 的 API；本 fork 的实际打包脚本仍使用旧数据，须先对齐运行时（见 6.1），不能据旧运行时缺接口否定官方已有能力。

#### 插件负责：定位策略和配置

1. 插件中心设置：功能开关、Ctrl/Alt/Ctrl+Alt、落在音节/块前或后、只接管有目标的字母或全部 A–Z、普通/管理员级接管请求；不放入内置“选项”页。
2. 复用上面的官方 API，按字母筛选目标、选择下一落点及循环规则；对官方已有的 typo 块按边界制定定位策略，不另写输入解析器。
3. 决定哪些组合键属于本功能、无目标时请求放行还是吞键；实际系统接管与完整快捷键补注入由宿主执行。
4. 请求宿主执行受控导航；宿主能力不足、助手未接线或授权失败时提示不可用，不显示成已生效。具体用扩展 keymap 还是 hook/API，后续按最小方案确定。

#### 主程序负责：受控执行和系统能力

1. 导航执行：校验会话、目标范围，安全移动组字光标/焦点并刷新面板；复用现有引擎，不开放任意属性写入。仅补必要的导航接口和经核对确实缺失的坐标能力。
2. 调整现有提前消费路径，避免 C++ 抢先处理插件负责的原键，或本体与插件重复跳转。
3. Windows 普通级低层钩子、专用消息线程、修饰键边沿配对、左右键一致性、完整快捷键放行/补注入。
4. 管理员助手的构建安装、启动授权、通信及退出；插件不能携带/任意启动可执行文件，提权由宿主控制，仍须单独评审。
5. 校验前台窗口和输入会话；候选消失、失焦、插件禁用/异常时撤销接管并清理按键状态。钩子回调不临时运行 Lua 或等待复杂计算，接管信息应预先准备。
6. 对齐实际 Lua 数据包，处理旧注册表设置迁移和插件配置到宿主的受控衔接。不要在宿主继续写死修饰键、目标选择或前后落点等插件策略。

#### 已知与待确认必须分开

**能读取错键块是确定事实**（`block.typo`）；**它存在时是否允许增强插件执行主动导航才是规范疑点**。官方要求任一块 aux/typo 时增强回调原样返回，尚无明确导航豁免。不能删除“错键块也能定位”的需求，也不能仅把执行放宿主就宣称规避红线。具体接口和该规范边界留后续确认，本轮不展开实现。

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

### 5.2 历史：2026-12-11 的上游合并（最新合并见新文档）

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

### 5.3 历史待办（部分已完成；不要直接照此出包）

1. **提交这次合并**(现在工作区已 stage 但未 commit)。
2. **整包构建**验证(`nova/win-setup/setup.bat`)—— 单独编译过了,但整包 + 引擎集成 + 安装包冒烟还没跑。
3. **提权助手接入构建与安装包**:把 `NovaHookHost.exe` 加进 xmake/vcxproj + NSIS,随包发布。
4. **助手客户端接线**:`NovaKeyHookHost.cpp` 已写好但**还没和主程序接上**(谁在什么时候 `LaunchElevatedHost`、`Arm`、`Disarm`)。
5. **四套回归 harness 适配合并后的代码**(合并前它们都绿)。
6. **把字母定位的设置段从内置「选项」页移走**(见 9.1),并把「最高优先级」拆成两个开关(见 9.2):`NovaLetterJumpHook` / `NovaLetterJumpElevated`。
7. **CI 出包**(目标版本 1.0.5.17)。
8. `nova/hookhost/*.obj` 和 `NovaHookHost.exe` 是编译产物,**别提交**。

## 6. 追加决策(2026-12-11,合并之后)

### 6.1 定位的设置项不放内置「选项」页

用户拍板:**内置「选项」页保持与上游一致,不放字母定位的设置项**;后面按 1.0.6 插件指南
把 `settings:` 声明在插件 manifest 里、由插件中心(`NovaPlugins.exe`)渲染,写进**插件页面**。

后续要做:

1. **2026-12-12 已完成**：合并新版时设置窗口恢复完整上游页面，移除字母定位控件、回填与事件分支；插件设置入口尚未实现。
2. 旧 `include/NovaOptions.h` 注册表设置应作为兼容/迁移来源保留，不能丢失用户已有选择；
3. **纠正旧设想**：官方插件页面把 `settings:` 写入用户目录 `plugin_settings/<id>.tsv`，不是同名注册表。插件读取 `nova.settings` / `nova.get_setting`；宿主所需的接管参数应通过明确、受控的接口传递，不能假定页面已经接通现有 C++ 注册表读取；
4. 本轮已核实：`nova/win-setup/prepare-installer-data.ps1` 第 14–25 行固定下载并校验官方 v1.0.5.5 安装器，第 30–45 行从中提取 data（仅做 normalize、定位补丁及替换 help.html），没有同步 1.0.6 Lua。应先对齐脚本数据及迁移方案，再接插件设置链路；Windows 主程序合并到 1.0.6 不等于 Lua 数据包已升级。

### 6.2 「最高优先级」拆成两个独立开关

原来是一个 `NovaLetterJumpPriority`(0/1),拆成两个语义正交的开关:

| | 名称 | 注册表键 | 默认 | 说明(选项下方提示) |
|---|---|---|---|---|
| A | **抢先接管组合键** | `NovaLetterJumpHook` | 关 | 有候选框时临时安装全局键盘钩子,抢在别的全局热键程序(如 AutoHotkey)之前拿到「修饰键+字母」。只接管你配置的那一组,不影响其它按键。 |
| B | **管理员级接管**(需一次授权) | `NovaLetterJumpElevated` | 关 | 以管理员身份运行一个只负责键盘钩子的小助手,才能抢过**同样以管理员身份运行**的其它热键程序。会弹出一次系统授权提示;助手运行期间能看到所有按键。 |

关系与代价:

- **A** = 装钩子(进程内 `WH_KEYBOARD_LL`,跑在前台应用进程里,级别=应用):无提权、无 UAC,
  能压过**同级或更低级**的全局热键拥有者(AHK 的钩子热键 `$*!h/j/k/l`;连带也压得住
  AHK 的 `RegisterHotKey` 热键,因为吞键后键不入队、系统表没机会匹配);
- **B** = 提权(助手 `NovaHookHost.exe`,管理员级):**开启即包含 A 的效果**,并额外覆盖
  「AHK 以管理员运行、而输入法在普通权限应用里」这种跨完整性级别的情况;
- 两者都关 = 输入法完全不做全局接管,只靠 TSF 保留键管应用层(实测 42 次成功跳转);
- **B 的现状缺口**:助手 exe 源码在 `nova/hookhost/hook_host.cpp`(已提交,`--self-test` 通过),
  但**客户端**(`include/NovaKeyHookHost.h` + `WeaselTSF/NovaKeyHookHost.cpp`)只在 `git stash@{0}`,
  没取回、没接进 vcxproj/NSIS、没和主程序接线 —— 所以**现在勾 B 不会有任何效果**。
  要么本轮把助手接完,要么先把 B 标成未完成、不要让用户勾;
- 旧的 `NovaLetterJumpPriority`:**继续读**,当作「A+B 同时开」,免得老用户升级后设置失效。

## 7. 新会话的第一(建议顺序)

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

## 8. 协作注意(踩过的坑)

- **子代理在这个仓库容易跑空**:连续两次"实现钩子"任务零文件产出。所以:**任务要窄 + 明确要求先写文件**;主线程要验收实际落盘的文件,不能只看它的汇报。
- 提权类操作在本机需要 `sandbox_permissions: "danger-full-access"`,否则会被沙箱拒绝(不是权限不够,是沙箱策略)。
- 沙箱里跑的程序**装不了低层钩子**(回调不被派发)—— 涉及真实按键的验证必须让用户在普通控制台跑,程序把结果写文件,再由我们读文件。
- 编译 Windows 项目要带项目自己的宏,否则 `WeaselUtility.h` 会在 `TCHAR`/`UNICODE` 上炸一片。
- `cl` 需要 `/utf-8`,否则中文注释让源码被按 GBK 解析。

## 9. 相关文件速查

| 用途 | 路径 |
|---|---|
| 调查记录(根因、实测数据、误判纠正) | `INVESTIGATION-2026-12-09.md` |
| 宿主失败交接 | `HANDOFF-LOCATOR-HOST-FAILURE.md` |
| 探针与实验(钩子顺序、系统热键表、完整性级别) | `F:\DSH\WorkSpace\scratch\nova-locator-investigation\` |
| 真实引擎探针(可编译,能打印 `nihcabc` 的树与落点) | `scratch\...\block_engine_probe.cpp` |
| 用户 AHK 脚本 | `D:\Other\autohotkey\!)MyHotkey1 v2.0版本.ahk` |
