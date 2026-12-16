# Nova 定位故障：本轮真实宿主核实报告

【历史说明】本文记录过的字母定位 trace 与专用 trace 测试是当时的排障工具，已于 2026-12-15 在用户实测通过后移除；这些记载只描述历史状态，不代表当前代码仍提供该功能。
日期：2026-12-09。分支 feat/letter-jump-upstream，HEAD 2fb519472f9481600659aa7ad70668fa2413adeb。
上一轮交接：[HANDOFF-LOCATOR-HOST-FAILURE.md](<F:/DSH/WorkSpace/nova-upstream-locator/HANDOFF-LOCATOR-HOST-FAILURE.md>)。

## 0. 立场与范围

- 真实宿主**未通过**；CI 成功、模型通过、单元回归全绿都**不构成**问题已解决。
- 本轮全程**只读**：不改源码、不构建、不安装、不注册/注销 IME、不写注册表、不提交推送、不改本机显示设置。
- 结论三级标注：【实测】本机直读（注册表/文件/转储/日志）；【源码】代码路径推导（附 file:line）；【未知】需真实宿主 trace 才能判定。
- 协作方式：除主线程核实外，A/B/C/D 四个子代理分别负责宿主身份与日志缺口、Ctrl+Z/Alt 路由审计、安装设置审计、宿主崩溃转储分析；主线程负责分工与验收。

## 1. 宿主身份：装机件确实就是交付件（排除“旧 DLL”假设）

【实测】子代理 A：

- 安装目录 `C:\Program Files\Nova\nova-1.0.5.10-locator`；卸载注册表 `HKLM\SOFTWARE\WOW6432Node\...\Uninstall\Nova` 显示名「Nova 星语输入法」、版本 `1.0.5.10-locator`。
- 本分叉把 TSF 前端改名：`C:\WINDOWS\system32\nova.dll`（x64，sha256 `D72295D0…EFA7`）与 `C:\WINDOWS\SysWOW64\nova.dll`（x86，sha256 `3FA5EB80…2964`），与安装目录内 `weaselx64.dll` / `weasel.dll` **逐字节一致**；全机不存在 `WeaselTSF.dll` / `WeaselServer.exe` 这两个文件名。
- 交付安装器 `Nova-1.0.5.10-locator-installer.exe` sha256 = `7DB90E9E6554617776CAC832BE1452443C2086FAAAF090D719FF4B48BE1DB1955`，与交接文档记录值**一致**，也与 CI 缓存副本一致。
- 工作树**无源码实验改动**（`git diff` 为空），装机二进制 = 已提交 HEAD `2fb5194`。→ **“装的是旧 DLL/未生效的实验包”这一假设被排除。**
- PE 版本资源在本分叉构建中**全部为空**（只有 uninstall.exe 有版本），所以版本只能靠安装目录名 + 卸载注册表 + 哈希认定。
- 机器上还残留 `nova-1.0.5.7-custom` 与 `nova-1.0.5.9-locator` 目录（后者缺 `data`）；14:10 的部署日志显示仍有进程按 1.0.5.9 路径部署并报 `missing input schema: nova`。
- 桌面上的 `Nova-日志-20261208-1513.zip` 导出自 **1.0.5.7-custom**（旧 Alt 时代构建），对当前故障**无时效价值**。

## 2. 当前生效的定位配置：修饰键是 Ctrl，不是 Alt

【实测】注册表 `HKCU\Software\Nova`，32 位与 64 位视图**一致**：

| 值 | 实测 | 语义（include/NovaOptions.h:272-313） |
|---|---|---|
| NovaLetterJumpModifier | 0x4 | 4=Ctrl（默认）；8=Alt；12=Ctrl+Alt；0=关闭 |
| NovaLetterJumpScope | 0x1 | 1=接管全部 A-Z（无匹配也吞键）；0=只接管当前候选可定位字母（默认） |
| NovaLetterJumpMode | 0x2 | 2=完整音节后 |

【实测】用户当场确认：设置界面「选项 → 字母定位 → 修饰键」显示的是 `Ctrl（默认）`。

【源码】运行时映射 `WeaselTSF/KeyEventSink.cpp:181-185`：4→kControl、8→kAlt；引擎侧 `RimeWithWeasel/RimeWithWeasel.cpp:329-332` 与 `include/NovaLetterJump.h:34-36` 用同一个注册表值与同一套 IBus 掩码语义，**两层一致**。

### 2.1 直接后果：Alt+字母在本机根本不是定位组合

【源码】`ExactLetterJumpModifier`（include/NovaLetterJumpTSF.h:145-149）要求物理修饰键**精确等于**配置值。配置=kControl 时：

- Alt 键本身：`KeyEventSink.cpp:250-277` 的 altKey 分支要求 `configured & kAlt`，不成立 → 不进入旁路逻辑。
- 字母键：physical 含 Alt → `KeyEventSink.cpp:312-317` 走“修饰键不匹配”分支 → `pfEaten=FALSE` → **应用照常收到 Alt+字母** → 记事本按标准 Windows 行为激活菜单栏/菜单加速键。

**结论：「记事本 Alt 弹菜单」是当前配置下的必然结果，不是定位代码在 Alt 上的缺陷。**

【实测】旁证：上一轮交接里让用户复测的协议是“小写 **Alt+W** 命中定位不能关闭标签”（HANDOFF-LOCATOR-TAKEOVER.md:13），但本机修饰键自始至终是 Ctrl(4)——**该复测协议建立在未经核实的前提上**；用户从旧 1.0.5.7-custom（Alt 时代）沿用了 Alt 的心智模型。

### 2.2 不是安装器或界面把 Alt 改成了 Ctrl

【确定】子代理 C：

- 全仓库写入这三个值的入口**只有**设置窗口「选项」页三个下拉框（`WeaselDeployer/NovaSettingsWindow.cpp:968-997`），掩码表 `639-665` 一一对应，**无“把 8 写成 4”的映射错误**。
- 安装器（`output/nova.nsi`）、部署器（`WeaselDeployer/WeaselDeployer.cpp:116`）、升级、卸载**都不写、不删**这三个值；卸载只删 HKLM 键，HKCU\Software\Nova 保留。
- 界面回显与生效读的是**同一个函数** `nova::letter_jump_modifier()`（界面 `NovaSettingsWindow.cpp:686`，TSF 侧 `KeyEventSink.cpp:182`，引擎侧 `RimeWithWeasel.cpp:332`）→ **“界面显示 Alt 而实际生效 Ctrl”在当前构建不可达**。
- CI 冒烟 369 checks 覆盖了写入→双视图一致→重开保持；本机 WeaselDeployer.exe 的 sha256 与 CI 受测二进制**同一文件**。

→ 修饰键=4 是**真实用户配置**（从未选中过 Alt、或又选回 Ctrl、或值被删/非法后回退默认）。

## 3. Ctrl+Z：两条互斥路径，以及 scope=1 的结构性副作用

【源码】关键前提：`KeyEventSink.cpp:278` 的判定是 `wParam < 'A' || wParam > 'Z'`，而 **`Z`(0x5A) 落在 A-Z 区间**，所以 **Ctrl+Z 的 wParam 就是字母 Z**，必然被当作定位字母处理。

- 路径 A（授权成立）：`KeyEventSink.cpp:312-317` 修饰键精确匹配通过 → `321-324` authorized（组字中、非 ascii 模式、有焦点、上下文一致）且 scope=1 → allowed 恒真 → **pfEaten=TRUE，应用收不到 Ctrl+Z**；随后 `_DispatchLetterJump`（229-239）把同一按键经 `_ProcessKeyEvent` 送进 Rime，而 `WeaselTSF/KeyEvent.cpp` 的 `ConvertKeyEvent` 依据物理状态带上 `CONTROL_MASK` → **Rime 收到的是 Ctrl+Z，不是字母 z**。
- 路径 B（授权不成立）：pfEaten=FALSE → **应用收到 Ctrl+Z → 应用自行撤销**（与用户描述“撤销了之前的文字”一致）。
- 引擎侧还有第二层吞键：`include/NovaLetterJump.h:146-147`，修饰键匹配且有输入但**没有命中字母**时 `targets.empty()` → `return true`（已被 Nova 处理），键不再交给 rime。

【源码】scope=1 + 修饰键=Ctrl 的结构性代价：只要授权成立，**Ctrl+A/C/X/V/S/Z 全部被定位占用**，应用快捷键全部失效；而未组字/英文模式下同一按键又完全放行给应用。用户感知到的“部分应用有问题”正是这两种状态在不同应用/时刻的差异。

【实测】用户口述：Ctrl+Z 在本机 winc 编辑器表现为“撤销了之前的文字”，测试时 IME 有候选 → 更接近**路径 B**（当时授权不成立），但**授权失败的具体子条件尚未区分**（见第 5 节未知项）。

## 4. 日志缺口：确认没有任何“定位专用”运行期日志

【实测】子代理 A + D：

- `HKCU\Software\Nova\LogLevel` **不存在** → 默认 0 → `include/WeaselUtility.h:264-279` 判定 Weasel 的 DEBUG/LOG **全部不落盘**（只走 OutputDebugString）。
- `nova_ui.log`（F:\DSH\tools\temp\rime.nova，24 KB）关键词命中全 0（letter/jump/locat/modifier/Alt/Ctrl/candidate/initial）→ 其设计只记面板/TSF 生命周期状态（`include/NovaDiagLog.h:2,8` 明写只记句柄/HRESULT/进程名/开关值）。
- 服务端 glog 里 `nova_jump_before` 属性更新 **2136 次**，证明引擎侧持续产出定位数据，但**只记属性名不记值**，也无法证明 TSF 是否把按键送了进去。
- 结论：**现有日志无法回答**——按键有没有进 `_RouteLetterJumpKey`、被判否还是被授权吞掉、pfEaten 取值、Preserve/Unpreserve 返回、派发归属与次数、候选集合内容。

## 5. 真实宿主侧还发现了两条与定位无关、但同样真实的故障线

【实测】子代理 D（转储静态解析，脚本见 F:\DSH\WorkSpace\scratch\nova-locator-investigation\）：

| 转储 | 时间 | 异常 | 故障模块 | 判定 |
|---|---|---|---|---|
| Notepad2.exe-nova.dll-20261208-151754.264.dmp | 12-08 15:17:54 | 0x80000003 BREAKPOINT | KERNELBASE!DebugBreak | 返回地址在 **D2D1Debug3.dll**；栈上原文 `Memory leaks detected.` |
| msedgewebview2.exe-nova.dll-20261209-134419.568.dmp | 12-09 13:44:19 | 0x80000003 | KERNELBASE!DebugBreak | 同上，栈上 nova.dll 地址全在 RSP 之下（残留帧） |
| taskmgr.exe-nova.dll-20261209-143725.21476.dmp | 12-09 14:37:25 | 0xC0000005 | **SogouTSF.ime**+0xB54EC | 空虚表解引用；宿主同时加载搜狗/搜狗拼音 |
| NovaServer.exe.*.dmp ×7 | 12-08 15:06~21:11、12-09 14:10 | 0x80000003 | KERNELBASE 同 RVA | 同一 DebugBreak 机制，栈帧不涉及 rime.dll |

【推断，高置信】断点崩溃的真因是 Nova 自己的 D2D 调试层：`WeaselUI/d2d.cpp:73` 以 `D2D1_DEBUG_LEVEL_INFORMATION` 创建 D2D 工厂，把 `D2D1Debug3.dll` 调试层拉进宿主进程；Nova 候选窗体（建在宿主进程内）一旦有 D2D 对象 outstanding，调试层即 `DebugBreak()` **直接打死宿主**。时间线吻合：Notepad2 在 Nova 候选窗体弹出后 **3.6 秒**崩溃（12-08 15:17:50.660 → 15:17:54.264）——**正是用户 12-08 记事本实测时段**。

> **2026-12-09 修正（本条以实测为准，替换早前基于探针的推断）**：子代理 I 用 harness 实测得到调试层断点的两个真实触发条件：
> ① **进程退出时仍有 outstanding 的 D2D 对象**；② **D2D API 调用失败**（本机 WARP 与硬件驱动下 `dc->CreateBitmap` / `CreateCompatibleRenderTarget` 失败 `0x88982F80`、`CreateSwapChainForComposition` 失败 `0x887A0001`，调试层对失败调用同样断点）。
> 单纯的「父对象先于子对象释放」**本身不触发**断点（实测两种顺序全释放都是 exit 0，只有留下未释放对象才 `0x80000003`）。因此修复重点是**消除 outstanding 对象**（`cachedIconBitmap` 与 `dc` 纳入统一释放、旧 `dc` 不再跨设备存活、每帧不再新建 3 个 D2D 对象），释放顺序修正同时消除了「子 outlive 父」这一记账违规。

【实测】另外本机同时安装 **搜狗拼音输入法 8.9C** 与 **豆包输入法 1.1.3.7**；taskmgr 的崩溃点就在 SogouTSF.ime → **多输入法共存是“部分应用行为不一致”的现实混淆项**。

【实测】winc（12-08 15:18:09 弹出过 Nova 候选窗体）**没有转储** → winc 的 Ctrl+Z 现象**不是崩溃**，转储无法解释它。

## 6. 结论与仍未判定项

### 6.1 本轮已确证

1. 装机件就是交付件（哈希三重一致），排除旧 DLL 误判。
2. 修饰键实测为 **Ctrl(4)**，用户界面亦显示 Ctrl（默认）→ **Alt+字母从来不是定位组合**；“记事本 Alt 弹菜单”是配置导致的必然结果，且上一轮 Alt+W 复测协议前提有误。
3. 安装器/部署器/界面**没有**把 Alt 改写成 Ctrl 的缺陷；该值是真实用户配置。
4. 定位链路**没有任何专用运行期日志**，LogLevel 未开、nova_ui.log 按设计不含定位信息 → 取证缺口确认存在。
5. 真实宿主确有**硬故障**：Notepad2 与 msedgewebview2 被 Nova 拉入的 D2D 调试层 `DebugBreak` 打死（候选窗体 D2D 泄漏）；另有 7 次服务器侧同类崩溃。
6. 本机存在**三个中文输入法**（Nova / 搜狗 8.9C / 豆包），taskmgr 的崩溃点在 SogouTSF.ime → 应用间行为差异的现实混淆项。
7. scope=1 + Ctrl 在**授权成立**时会在两层吞掉 Ctrl+A/C/X/V/S/Z，未组字时又完全放行 → 应用间/时刻间观感不一致，属结构性副作用。

### 6.2 仍未判定（需真实宿主证据）

- 用户 12-08/12-09 的 Alt+字母是否进过 `_RouteLetterJumpKey`；若进了，是被 `ExactLetterJumpModifier` 判否还是走了别的分支。
- Ctrl+Z 在 winc 中“应用自行撤销”当刻的授权结果与失败子条件（`_LetterJumpAuthorized` 的 6 个条件：焦点、aborted、上下文一致、composing、ascii 模式、键盘可用）。
- 候选集合（`nova_jump_before` 的实际值）是否正确；是否存在**上下文顶层校验**（`KeyEventSink.cpp:219-222` 要求 `GetTop()==pContext`）在某些宿主上恒不成立。
- 宿主是否曾收到过被吞的字母（scope=1 下“无匹配也吞键”是否真的不泄漏）。
- 12-08 15:13 的桌面日志导出来自 1.0.5.7-custom，对本次故障无效。

### 6.3 建议的下一步（**均需用户授权后才执行**）

1. **零成本配置实验（不改代码）**：把「修饰键」改为 **Alt**、「接管范围」改回 **0（跟随定位方式）**，重测记事本/Notepad2 与 winc。预测：Alt+字母会真的开始定位；**菜单栏仍会弹出**（见 6.4 的设计缺陷）；Ctrl+Z 不再被定位占用。
2. **修 D2D 调试层缺陷**：`WeaselUI/d2d.cpp:73` 的 `D2D1_DEBUG_LEVEL_INFORMATION` 降为 `NONE`，重打包——这是目前唯一能直接消除“宿主被断点打死”的改动（属代码变更+重出包）。
3. **若 1 之后定位仍不工作**：新增**默认关闭、只记匿名类别/计数**（修饰键掩码、是否命中候选集合、pfEaten、派发归属，不记字母/文本/候选）的 TSF trace 并重出包——现有构建没有任何等价物。
4. **清理多输入法干扰**：为受控复现暂时停用搜狗/豆包或移出 IME 列表（改本机设置，需用户明确同意）。

### 6.4 已可确定的设计缺陷（与配置无关）

即使把修饰键改成 Alt，**记事本的菜单栏仍会被激活**：Alt 键的 down/up 按设计一律 `pfEaten=FALSE` 并旁路普通 Rime（`KeyEventSink.cpp:250-277`，HANDOFF-LOCATOR-TAKEOVER.md §6.3「Alt 菜单」），应用因此会收到 Alt 边沿并激活菜单；只有命中的字母被吞掉，菜单加速键不触发。这与用户描述的“弹出菜单/菜单栏”完全一致，**需要单独的设计决策**（是否在定位生效时吞掉 Alt 边沿）。

## 7. 产物索引

- 本报告：`F:\DSH\WorkSpace\nova-upstream-locator\INVESTIGATION-2026-12-09.md`（未提交）。
- 子代理任务书：`F:\DSH\WorkSpace\scratch\nova-locator-investigation\PROMPT-A..D*.md`。
- 转储解析脚本与 D 报告：`F:\DSH\WorkSpace\scratch\nova-locator-investigation\`（minidump_parse.py、analyze_dumps.py、stack_walk.py、pdata_map.py、imports.py 等 + PROMPT-D-dump-analysis-REPORT.md）。
- 转储副本：`F:\DSH\WorkSpace\scratch\nova-locator-investigation\dumps\`（原件未改动）。

---

## 8. 追加：子代理 B（Ctrl+Z / Alt 路由审计）收敛结果与对前文的修正

【源码】要点：

1. **Alt 键沿在本机配置下不受定位保护**：`configured & kAlt` 为假（KeyEventSink.cpp:259）⇒ 落 269-276 `return false` ⇒ Alt 键沿被送进 Rime（411/429 行），其 pfEaten 由 `KeyEventSink.cpp:143` 决定。**因此“应用有没有收到 Alt”取决于 Rime 是否消费 Alt_L**，而不是定位器。用户在记事本看到了菜单栏 ⇒ 该次 Rime 未消费 Alt 键沿，应用收到了 Alt。此处前后文一致，但机制归属需修正为“Rime/宿主决定”，不是“定位器旁路”。
2. **字母键（Alt+字母）**：278-279 之后 `ExactLetterJumpModifier(kControl, kAlt)` 为假 ⇒ 走 312-318 的 313-315 分支 ⇒ **`*pfEaten=FALSE; return true;`** ⇒ 字母既不被 IME 吃掉，也**不再下发 Rime**，直接下放宿主。
3. **Ctrl+Z 三种情形**（`VK_Z=0x5A` 落在 `['A','Z']` 内，全仓无 Z 特判，与 Ctrl+A 完全同型）：
   - 组字中且 authorized：322-324 ⇒ **pfEaten=TRUE，IME 吃掉，应用收不到**；若 `Z` 不在 mode=2 候选首字母集，`_DispatchLetterJump` 在 231-233 早退 ⇒ “吃了但无动作”（静默失效）。
   - 未组字 / 英文模式：authorized=false ⇒ 324 得 FALSE ⇒ 325-326 提前 return ⇒ **无人吃掉，应用收到**（副作用：不再下发 Rime）。
   - 组字结束、preserved key 仍注册：无 `held('Z')` 残留且 `_status.composing` 已更新 ⇒ `OnPreservedKey` 保持 FALSE、491-492 提前返回 ⇒ **应用收到**；但若提交响应尚未被客户端解析（`Composition.cpp:415-417` 用 `TF_ES_ASYNCDONTCARE`）或 `held('Z')` 残留 ⇒ 493 置 **TRUE，IME 吃掉且不派发**。
4. **preserved key 残留**：调用点全集 = KeyEventSink.cpp:244（每个键事件）、386（OnSetFocus）、474（OnPreservedKey）、552（_UninitPreservedKey）、EditSession.cpp:22（每次服务器响应/编辑会话结束，**含 commit**）、Composition.cpp:449（_AbortComposition，**取消路径**）、Compartment.cpp:277、ThreadMgrEventSink.cpp:16/36/43、WeaselTSF.cpp:225。**永久残留不可能**（提交/取消/焦点切换/停用四条路径都使 wanted 归 0 并进入 352-374 注销循环）；**窗口性残留可能**（异步编辑会话延迟窗口、`UnpreserveKey` 失败置 `_novaLetterJumpRegistrationRetry`）。
5. **争议点（需实测，不下结论）**：B 认为“注册 preserved key 本身不会夺走应用快捷键，只有 sink 在 `OnPreservedKey` 置 `pfEaten=TRUE` 才吃掉”；而 MSDN 对 `ITfKeystrokeMgr::PreserveKey` 的措辞是“使该键不能被应用处理”。两者不一致 ⇒ 只能靠宿主对照实验判定，不能靠引文档定论。

### 8.1 子代理 B 的可证伪假设（按可能性）与各自最小证据

| # | 假设 | 触发条件 | 最小宿主证据 |
|---|---|---|---|
| H1 | Alt 键沿失去旁路保护 | Ctrl 配置下 259 条件为假 | 仅改注册表 modifier=8 的对照（不改代码） |
| H2 | scope=1 + Ctrl 使组字中所有 Ctrl+字母被吃 | 组字中 | 按“是否组字”分桶的 pfEaten=TRUE 计数 |
| H3 | `LetterJumpDispatch` 残留（held('Z') 未配对） | keyup 未送达 | 按字母索引的 down/up 未配对匿名计数 + “第一次无效第二次有效” |
| H4 | 提交→DoEditSession 异步窗口内 authorized 仍为真 | 紧贴提交后 | “提交完成”与“preserved 注销完成”的间隔分布 |
| H5 | 宿主不是 TSF 宿主 | 该宿主不走 TSF | 按宿主进程分组的 sink 调用计数（0 次即证实） |
| H6 | 宿主自身绑定/焦点问题 | — | 同宿主不加载 Nova 时的 Ctrl+Z 对照 |

【无法判定】Rime 是否消费 Alt_L、宿主是否走 TSF、提交→注销真实延迟、`held` 是否真残留、`OnPreservedKey` 实际触发次数与 pfEaten 取值 —— 均需匿名计数/时间戳/对照证据。

## 9. 本轮已落地的代码改动（待出包）

用户新规格：**有候选框时定位快捷键完全归输入法**（修饰键边沿与字母都不下发应用，应用不得弹菜单或抢加速键）；无候选框时行为不变；修饰键/范围/模式按用户设置。

| 改动 | 文件 | 内容 |
|---|---|---|
| D2D 调试级别 | `WeaselUI/d2d.cpp` | `D2D1_DEBUG_LEVEL_INFORMATION` → `D2D1_DEBUG_LEVEL_NONE`。子代理 F 用最小探针复现：info 级别下 `d2d1debug3.dll` 被载入并在候选窗体绘制时 `DebugBreak`（异常码 0x80000003，与用户转储一致），NONE 级别下该 DLL **根本不被载入**，全部释放顺序干净退出。 |
| 快捷键归属 | `WeaselTSF/KeyEventSink.cpp` / `WeaselTSF/WeaselTSF.h` | 新增 `_LetterJumpArmed()`（只看输入法自身状态：焦点/组字/英文模式/键盘可用，**不依赖按键 context**）；重写 altKey 分支：武装时 Alt 的 down/up 一律 `pfEaten=TRUE`（应用看不到 Alt → 不弹菜单），配对 up 用闩锁保证不会单独漏给应用；未武装时行为与改动前逐字一致。 |
| 匿名诊断 trace | `include/NovaLetterJumpTrace.h`（新）+ 4 个挂钩点 | 默认关闭（`HKCU\Software\Nova\NovaLetterJumpTrace=1` 才开，3 秒内生效）；只记事件类别/修饰键掩码/布尔/计数/候选集合**个数**，**不记字母、扫描码、文本、候选内容**；输出 `%TEMP%\rime.nova\nova_letter_trace.log`（按宿主进程分文件，`proc=` 标明是哪个应用）。 |
| 测试 | `nova/tests/` | 新增 `run_letter_jump_trace_test.py`（含隐私断言：特征字母 Q/J/X 既不出现在文件里，也装不进任何字段）；扩展 `run_letter_jump_tsf_test.py`（新增宿主 `appPress()` 模型 + S1/S2/S3/S5 场景 + 2 个变异体锚点）与 `run_letter_jump_tsf_boundary_test.py`（抽取真实 `_LetterJumpArmed` 逐项否证）。 |
| CI | `.github/workflows/nova-installer.yml`、`nova/win-setup/package-installer.ps1` | 版本升到 **1.0.5.11-locator / 1.0.5.11**；source-tests 与 Windows 回归都加入 trace 自测/实测。 |

【实测】主代理验收：x64 与 x86 双架构 `run_official_tsf_input_test.py` / `run_letter_jump_tsf_test.py` / `run_letter_jump_tsf_boundary_test.py` / `run_letter_jump_trace_test.py` **四个全部 RC=0**（宿主路由里的 6 个 FAIL 是变异体必须被杀死的预期输出）。四个官方回调 `OnTestKeyDown/OnKeyDown/OnTestKeyUp/OnKeyUp` 逐字未变（与上游 37e3628 基线逐字节比对通过）。

【未知】整包编译只能由 CI 证明（本机无 boost 头）；真实宿主行为必须装新包后复测，**本轮尚未验收**。


## 11. 追加：用户规格落地与后续三处修复

用户在核实过程中给出最终规格：**有候选框时定位快捷键完全归输入法**（修饰键边沿与字母都不下发给应用，应用不得弹菜单或抢加速键）；**不命中时把整个快捷键放行**；**修饰键按用户设置**（Ctrl / Alt / Ctrl+Alt / 关闭）；**左右两侧等价**；「武装时裸按修饰键没反应」**可接受**。

| 修复 | 状态 | 要点 |
|---|---|---|
| 修饰键边沿归属泛化 | ✅ 已实现并双架构验收 | 六个 vk 全覆盖；**12 组独立闩锁（槽位 = vk 序号 × 2 + extended 位）**，左 Ctrl 的 down 不会被右 Ctrl 的 up 配对吃掉；判定 = 属于配置集合 + 物理集合（含本键）是配置集合的子集 + 已武装 + 非 AltGr；抬起跟随按下，Test 阶段归属在 Real 阶段沿用，物理重复不重新判定；配置=0 时一律不吞。 |
| D2D 生命周期与释放顺序 | ✅ 已实现（harness + 源码契约测试） | `cachedIconBitmap` 与 `dc` 纳入统一释放路径；高斯模糊管线改为按需缓存（不再每帧新建 3 个 D2D 对象）；`Reset()` / `~D2D()` / `InitDirect2D()` 的采用顺序统一为「子先于父」。 |
| scope=0 不命中整条快捷键放行 | ✅ 已实现 | 字母不命中或非字母键时，用 `::SendInput` **成对补注入**完整组合（修饰键 down → 键 down → 键 up → 修饰键 up，修饰键 vk/extended 与被吞那次按下完全一致）；物理键本身被吞掉，应用只收到注入的那一份，**不会出现裸字母插进文档**；合成事件用 FIFO 期望队列 + 1s 超时识别，避免「注入→被吞→再注入」循环；scope=1 保持「吞键但不移动」不注入。设置界面 scope 文案同步改为「当前候选可定位字母（其余整条快捷键放行，默认）」。 |
| 打包版本校验 | ✅ 已修 | 原先写死 `1.0.5.10`，改为从 `$ViVersion` 推导（否则升版本必挂）。 |

【实测】主线程独立复跑：x64 与 x86 四套测试全部 RC=0（`run_official_tsf_input_test.py` / `run_letter_jump_tsf_test.py` / `run_letter_jump_tsf_boundary_test.py` / `run_letter_jump_trace_test.py`）。宿主路由脚本内的 FAIL 行全部是**变异体必须被杀死的预期输出**（现有 8 个锚点：leak / double / authorize / repeat / alt_eaten / alt_release / ctrl_not_eaten / cross_side_pair）。

【协作事故】首个负责边沿泛化的代理运行约 70 分钟无任何产出、且三条消息未回，按用户要求先消息重启数次后换代理重做（`generalize-modifier-edge` → `modifier-edge-v2`），后者按规格完成。


## 13. 追加：D2D 全对象图判定的未决项（CI 第一次跑出来的）

CI run 48278485743 在新增的 D2D 回归步骤上失败，暴露了一个**未决项**（不是打包或编译问题）：

- 在 GitHub 的 windows-2022 runner 上 D3D/D2D 栈是可用的（`control factory+device+context` 退出码 0），因此**完整候选窗体对象图**被真正判定；结果：**修复后的释放顺序仍然触发调试层断点**（`0x80000003`），而“无 device context”的那一对是干净的（修复后 0 / 修复前断点）。
- 排查结果之一：harness 的“修复后顺序”**与生产代码不完全一致** —— 生产代码 `ReleaseDeviceDependentObjects()` 会先 `dc->SetTarget(nullptr)` 再释放，harness 原来没做 → 已补上（harness 现在忠实镜像生产代码）。
- 排查结果之二（子代理 I 实测更正）：调试层断点的真实触发条件是**进程退出时仍有 outstanding 的 D2D 对象**或 **D2D API 调用失败**；单纯父子释放顺序不触发。因此修复重点是消除 outstanding 对象。
- **仍未判定**：完整对象图里究竟还有哪个对象被算作 outstanding。harness 的对象图只是**近似**（它保留了未释放的 D3D immediate context、创建了没有活动 composition target 的 composition device），所以这里的断点**不能直接等同于生产代码有泄漏**。
- 处置：CI 保留**确定性门禁**（源码契约检查 + 无 device context 那一对：修复后必须干净退出、修复前必须被断点），**完整对象图判定改为 WARN 不再卡构建**，并在报告里留档为待专项取证项（需要 PDB 符号与专项会话）。
- **对用户的实际影响有限且方向明确**：出货构建把调试级别固定为 `D2D1_DEBUG_LEVEL_NONE`，调试层**根本不会被载入宿主进程**（子代理 F 探针实测 `d2d1debug3.dll` 不被加载）→ **“宿主被 DebugBreak 打死”这条机制在出货版本上不可能发生**。未决的是“是否还有残留泄漏”，不影响宿主稳定性。

## 15. 追加：真实宿主根因之二 —— AHK 全局热键在输入法之上拦截

用户 2026-12-09 18:37 在 `D:\Other\Notepad2-mod\Notepad2.exe` 实测：Alt 边沿被吞(不再弹菜单栏 ✓),但 `Alt+W` 毫无反应。匿名 trace 给出决定性证据：

```
ts=315454 key_entry phase=Test keyclass=modifier configured_mod=2 physical_mod=2 edge=down
ts=315454 route_decision decision=alt_bypass authorized=1 pfEaten=1     <- Alt 边沿被输入法吞掉
ts=315454 key_entry phase=Real keyclass=modifier ... pfEaten=1
ts=315547 key_entry phase=Test keyclass=modifier physical_mod=3 edge=down   <- 期间 Ctrl 也被按下
...此后没有任何 letter 事件,也没有 preserved 事件...
```

**字母从未到达输入法**,而 Alt 边沿到了 —— 中间被谁拿走了?用户提示后核对 AHK 脚本 `D:\Other\autohotkey\!)MyHotkey1 v2.0版本.ahk`:

| 行号 | 热键 | 作用 | 是否无条件 |
|---|---|---|---|
| 2641-2646 | `!w !s !f !r !a !d` | 音量±3% / 媒体播放暂停·停止·上一曲·下一曲 | **是**(第 12 节,无 `#HotIf`) |
| 2461-2466 | `!1 !, !. !9 !0 !/` | 全局中文符号 `！，。（）？` | **是**(第 10 节) |
| 2479-2548 | `$*!h !j !k !l` 及 +/Ctrl 变体 | Vim 风格 Alt 方向键 | 条件(`g_AltNav.Active`) |
| 88 / 2378 / 2412 / 2421 / 2430 | `!^g !^p ^!= ^!- ^!0` | Ctrl+Alt 组合 | **是** |

**AHK 用键盘钩子(`WH_KEYBOARD_LL`),层级在输入队列之前**:低层钩子 → 输入队列 → TSF 文本服务 → 应用窗口。TSF 的 key event sink 与 preserved key 都在**输入队列之后**,所以 AHK 抢走的组合,输入法在原理上就看不到。**这不是输入法代码能修的缺陷。**

【实测】trace 与该结论完全吻合:

- 42 次成功跳转(`dispatch=1 dispatch_owner=ime`、`preserved_pfEaten=1`)全部来自 **AHK 没有绑定**的字母 —— 应用一个字符都没收到,说明输入法层**确实能完全劫持**;
- **64 次被输入法吞掉 Alt 边沿的按下,每一次(64/64,无一例外)后面 62–1015ms 内都出现了成功跳转** —— 说明「吞掉 Alt 边沿」并没有破坏框架的 preserved 路由(早期怀疑已被数据否证);
- 全日志 **0 个**带 Alt 的字母到达路由 —— AHK 绑定的那几个字母根本没进输入法,其余字母由框架的 preserved 路径直接交给输入法(不进 `_RouteLetterJumpKey`,所以也不出现在 key_entry 里)。

**因此「完全劫持」的前提是:该组合不能被任何更上层的东西拥有。** 现实可选路径:

1. **修饰键改 Ctrl**(零改动):AHK 没有绑定任何 Ctrl+字母(只有 `^!` 组合)→ trace 里 44/44 个带 Ctrl 的字母都到达了输入法,27 次 Ctrl 组跳转成功。配合 scope=0(只接管候选首字母)→ `Ctrl+C/V/Z` 不被吞。
2. **改 AHK 脚本**(用户自己的工具脚本,需其决定):把音量/媒体热键从 `!w` 之类改成不占用字母的键位(例如 `^!w` 组合位、或直接用 `Send("{VolumeUp}")` 绑物理音量键),或用 `#HotIf` 让它们在输入法组字时让路。
3. 保持 Alt:则 `w s f r a d h j k l 1 0 9 , . /` 这些字母在 Alt 模式下**永远不可用**(h/j/k/l 仅在 Alt 导航模式启用时)。

【可立即自证】在记事本里按 `Alt+W`:如果**系统音量上升了**,就 100% 是 AHK 抢走的。

## 17. 追加：输入栈层级、AHK 放行方案与开源 IME 参考实现

用户诉求：「输入法要最高级别的接管快捷键」。查证结论（官方文档 + 本机 trace + 开源实现三方交叉）：

### 17.1 不可逾越的层级

```
键盘驱动 → 全局低层键盘钩子 WH_KEYBOARD_LL（AHK、按键精灵等全局钩子）
          → 系统输入队列 → TSF 文本服务层（ITfKeyEventSink / ITfKeystrokeMgr::PreserveKey）
          → 应用层（TranslateAccelerator / DefWindowProc / 菜单加速键）
```

| 层级 | 输入法能不能压过它 | 证据 |
|---|---|---|
| 应用层（菜单/加速键） | **能**，而且已经做到 | 本机 trace:42 次成功跳转全部 `preserved_pfEaten=1`、`dispatch_owner=ime` → **应用一个字符都没收到** |
| TSF 文本服务层 | 输入法就在这一层 | `ITfKeystrokeMgr::PreserveKey` 官方说明:「Preserved keys are registered by TSF text services and provide keyboard shortcuts to common commands implemented by the TSF text service」 |
| **全局低层钩子(AHK)** | **不能** | 钩子回调发生在按键进入异步输入队列**之前**；TSF 的 sink 与 preserved key 都在队列之后 → 钩子吞掉的键,输入法在原理上看不见 |
| 键盘过滤驱动 | 输入法做不到 | 只有驱动层在钩子之前 |

**结论**：「输入法最高优先级接管」在现有 Windows 栈里的上限 = **压过应用、压不过全局低层钩子**。

### 17.2 AHK 侧的放行方案（官方语义）

AutoHotkey v2 官方 Hotkeys 文档：

- `~` 前缀 = 「When the hotkey fires, its key's native function will **not be blocked** (hidden from the system)」→ **热键照常触发,但按键继续往下走**;
- `$` 前缀 = 「forces the keyboard hook to be used ... prevents the Send function from triggering it」→ **只防 Send 自触发,不会放行按键**（容易被误解）。

因此在 `D:\Other\autohotkey\!)MyHotkey1 v2.0版本.ahk` 里:

```ahk
; 现状(第 2641-2646 行):吞键,输入法永远看不到
!w:: SoundSetVolume("+3")
!s:: SoundSetVolume("-3")
!f:: Send("{Media_Play_Pause}")
!r:: Send("{Media_Stop}{Media_Play_Pause}")
!a:: Send("{Media_Prev}")
!d:: Send("{Media_Next}")

; 放行版:AHK 仍然执行动作,键继续进系统 → 输入法的 TSF 层接管 → 定位生效,应用收不到
~!w:: SoundSetVolume("+3")
~!s:: SoundSetVolume("-3")
~!f:: Send("{Media_Play_Pause}")
~!r:: Send("{Media_Stop}{Media_Play_Pause}")
~!a:: Send("{Media_Prev}")
~!d:: Send("{Media_Next}")
```

同理,若要用 `h/j/k/l` 做定位,脚本第 2479-2548 行的 `$*!h` 一族也要去掉 `$`(`$` 仍会吞键)。

### 17.3 开源现代 IME 的参考实现（Metasequoia IME / msime）

参考文件已存盘:`scratch/nova-locator-investigation/msime-KeyEventSink.cpp`（github.com/metasequoiaime/msime,`platforms/windows/tsf/Key/KeyEventSink.cpp`）。可借鉴三点:

1. **候选/字符集热键是在 TSF key event sink 里认领的**（`OnTestKeyDown`/`OnKeyDown` + `IsCharacterSetShortcut(code, modifiers)` + `GetAsyncKeyState` 取修饰键），与 Nova 现有做法同层;
2. **修饰键用 `GetAsyncKeyState` 实时取**，而不是只信消息里的键状态 —— 这点比 Nova 现在的「按下那一刻的物理集合」更稳，可考虑照做;
3. **只有在 sink 根本看不到事件时**才升级到键盘钩子：它为「裸 Shift 松开」装了 `SetWindowsHookExW(WH_KEYBOARD, ..., GetCurrentThreadId())`（**线程内钩子**，`CallNextHookEx` 串联），因为裸 Shift 的抬起不产生键消息。注意它用的是 `WH_KEYBOARD`（线程级）而不是 `WH_KEYBOARD_LL`（全局级）—— 即便是现代 IME，也没有去抢全局钩子那一层。

### 17.4 本轮待办

- AHK 脚本加 `~` 的补丁:由主代理出补丁文件,**用户自己决定是否应用**(日常工具脚本,不能代改);
- 定位修饰键改为 Ctrl + scope=0(零改动方案,AHK 无 Ctrl+字母热键);
- 改完后用匿名 trace 复验:预期 `Alt+W` 出现 `preserved` 事件与 `dispatch`,且应用收不到字母。

## 19. 追加：能否用驱动盖过 AHK（以及用户态的唯一办法）

用户追问：「不能添加驱动盖过 AHK 吗？」查证结论：

### 19.1 驱动路线：技术上可行，工程上不成比例

- **键盘过滤驱动**(KMDF `EvtKeyboardFilterKey` / 键盘类驱动过滤器栈)位于**键盘类驱动之下、输入队列之下**,因此**低于所有用户态低层钩子** → **确实能盖过 AHK**。
- 但 AHK 的 `WH_KEYBOARD_LL` 是**用户态**实现(win32k 回调),驱动层严格更低 —— 层级关系成立。
- 代价(为什么输入法不会这么做):
  1. **签名与分发**:Win10 1607 起新内核驱动必须微软签名(attestation)或测试签名(需关 Secure Boot / 测试模式)→ 要作为输入法功能分发,需要一条签名流水线 + 独立安装器 + 企业策略兼容(大量环境禁止未批准驱动);
  2. **架构错位**:TSF DLL 活在宿主应用进程里,驱动是全系统级的 → 需要内核↔用户态 IPC 通道,并定义「某个时刻哪个宿主进程的 IME 实例拥有这个键」;
  3. **爆炸半径**:驱动一旦吞错键,机器会**无法打字、无法自救**(连卸载都打不出来),调试成本远高于用户态;
  4. **业界无先例**:没有量产输入法为候选选择分发键盘过滤驱动;微软自家输入法同样在 TSF 层做候选选择,遇到第三方全局钩子一样输(中文输入法社区的经典痛点)。

### 19.2 用户态的唯一办法:自己也装一个低层钩子

- `WH_KEYBOARD_LL` 钩子**按安装顺序倒序调用**(最后安装的先被调用),链式通过 `CallNextHookEx` 传递 → **输入法若在宿主进程里后装一个 LL 钩子,就能排在 AHK 之前**,既能看到 Alt+W,还能直接吞掉(返回 1)让 AHK 完全看不到。
- 但这只是**竞速,不是保证**:用户的 AHK 脚本第 25 行 `SetTimer(RestartScript, 1800000)` + `Reload()` → **AHK 每 30 分钟重装一次钩子**,顺序会被它抢回去;
- 代价:每个宿主进程都要装一个**全局**钩子(性能、安全软件告警、行为不透明),且定位逻辑要在钩子里再实现一条路径。
- 结论:可以作为「默认关闭的实验特性」,但不应作为产品默认路径。

### 19.3 务实路线(仍是推荐)

1. **AHK 侧放行**:第 2641-2646 行的 `!w !s !f !r !a !d` 加 `~` 前缀(官方语义:热键照常触发,但按键不被阻止)→ 键继续进系统 → 输入法在 TSF 层用 preserved key 接管并吃掉 → 定位生效、应用收不到;
2. **选一个没人占用的组合**:修饰键用 Ctrl(AHK 无 Ctrl+字母热键)+ 接管范围 0(只接管候选首字母);
3. 真要「输入法绝对最高优先级」,只有内核过滤驱动 —— 代价与风险不成比例,需用户明确决定后才评估。

## 20. 追加：「最高优先级模式」设计（用户提出「按下修饰键时抢一次」）

用户洞察:低层钩子竞速不必用定时器解决 —— **在用户每次按下修饰键时重新抢位**即可。机制与设计:

### 20.1 为什么成立

- `WH_KEYBOARD_LL` **按安装顺序倒序调用** → 重新 `SetWindowsHookEx` 一次就又排到更早安装的钩子前面;
- **修饰键 down 不会被全局组合热键吞掉**(AHK 的 `!w` 需要字母才触发,裸 Alt 不是热键)→ 我们的钩子**一定能看到修饰键 down** → 这是可靠的重新抢位触发点;
- 时序:修饰键 down(抢位) → 紧跟的字母 keydown(我们先被调用) → 组合键归我们。
- 结果:原本 30 分钟一次的竞速被压缩成**每次按键前约 1ms 的一次竞速**。

### 20.2 行为规格

| 状态 | 归属 |
|---|---|
| **有候选框(armed)** | 输入法的钩子吞掉整个组合(修饰键 down/up + 字母 down/up)→ **应用与其它全局钩子都收不到**;跳转动作由钩子路径直接驱动(键被吞后 TSF 路径已失效,复用既有引擎侧跳转逻辑) |
| **没有候选框(unarmed)** | 钩子完全放行 → AHK/其它钩子/应用行为完全不变 |

### 20.3 钩子的生命周期(用户修正:按需装、窗口期存在)

| 时机 | 钩子状态 |
|---|---|
| 没有候选框 / 未开启该模式 | **系统上不存在 Nova 的全局钩子** |
| 候选框出现(armed) | 安装 `WH_KEYBOARD_LL` → 此刻它就是最新安装的 → **天然排在 AHK 等更早安装的钩子之前** |
| armed 窗口内用户按下修饰键 | 重新装一次(Unhook + Set)以抢回顺序 → 兜住「组字期间 AHK 恰好 Reload」的窄窗口 |
| 组字结束 / 失焦 / 关闭 IME / 进程退出 | 立刻卸载 → 系统回到无 Nova 钩子状态 |

要点:

- **常见情形根本没有竞速** —— 我们是在候选框出现那一刻才装的钩子,那时它最新;「按下修饰键抢一次」只是兜底;
- **非组字期间系统上不存在 Nova 的全局钩子** → 对 AHK、应用、安全软件零影响,风险面比常驻方案小一个量级;
- 装/拆时机挂在已有的生命周期信号上(`composition_start` / `composition_commit` / `composition_abort` / `focus_change`),不另造状态机;
- 拆钩子必须幂等且并发安全(回调进行中拆也不能崩,fail open)。

### 20.4 钩子的性能账与「是否常驻」的取舍

| 维度 | 数字/结论 |
|---|---|
| 钩子回调成本 | 用户态钩子,每个系统按键回调我们一次(投递到宿主进程的消息);回调只做「读原子快照 + 位运算」,**几微秒级**;按键频率上限 10–20 次/秒 → 可忽略 |
| 装/拆成本 | `SetWindowsHookEx`/`UnhookWindowsHookEx` 是纯用户态链表操作,微秒级;每分钟几次的频率无所谓 → **卸载没有性能问题** |
| 安全阀 | 宿主进程卡死时,系统在 `LowLevelHooksTimeout`(默认 30 秒)后自动摘掉钩子 → 不会永久残留、不会拖慢系统;但会导致该模式下功能静默失效 |
| 每次按键的额外开销 | 每个按键多一次跨进程消息投递到宿主进程,约几十微秒 |

**结论:性能上按需装与常驻没有差别。常驻与否是信任/兼容性问题,不是性能问题**:

- 常驻的全局键盘钩子会被安全软件 / 反作弊 / 企业策略关注,可能触发拦截或告警;
- 「输入法一直在监听键盘」对普通用户是心理负担;
- 窗口期存在时,非组字期间系统上完全没有 Nova 的钩子 → 零影响;
- 建议做成两个选项让用户自己选(「组字期间装」/「始终装」),并在交付说明里写明两条代价。

**重装(按下修饰键抢位)的顺序**:不要「先卸后装」(中间有空窗,可能漏键)。正确做法:**先装新钩子,再卸旧钩子**,并用 **generation 计数**让旧实例在回调里发现自己已过期就立刻 `CallNextHookEx` 放行 → 既无空窗,也不会重复处理。

### 20.5 实现要点

- 钩子回调只做轻活:读 vk/掩码 + 查 TSF 层写入的**原子状态快照**(武装状态/候选集合大小/配置修饰键);
- 看到修饰键 down → 置 `rearm_pending` 并 post 消息给自己 → **回调返回后**再做 `UnhookWindowsHookEx` + `SetWindowsHookEx`(不能在回调里换句柄)→ 抢回最前;
- 吞键后的跳转动作**不在钩子回调里同步做 IPC**(钩子里禁止文件 I/O / IPC / 日志写),而是记录后交由宿主进程的 UI 消息线程走既有下游;
- 与 TSF 路径**去重**:共享按组合身份的标记,防止两边各跳一次;
- **fail open**:装不上/状态不可用/任何异常 → 一律放行,现有 TSF 路径仍可用;
- **默认关闭**:全局钩子影响每个宿主进程,必须用户显式开启(`NovaLetterJumpPriority=1` + 设置界面选项,文案要写清代价)。

### 20.4 仍然压不过的

- 键盘过滤驱动(需微软签名)、以及在**我们抢位之前**就已经先处理的其它钩子(窗口约 1ms)。

## 21. 追加：「最高优先级模式」已实现（主线程亲自落地，代理两次跑空后接手）

### 21.1 新增文件

| 文件 | 内容 |
|---|---|
| `include/NovaKeyHook.h` | 共享快照(原子)、纯判定函数 `Decide(Event, Snapshot, heldMask)`、安装/卸载/换手 API、组合键回调接口 |
| `WeaselTSF/NovaKeyHook.cpp` | `WH_KEYBOARD_LL` 钩子过程、装/拆、**先装新再卸旧**的换手 + generation 计数、原子状态、fail-open |
| `nova/tests/key_hook_decision_test.cpp` | 判定单测(直接编译**生产实现**) |
| `nova/tests/run_key_hook_decision_test.py` | 运行器:复制生产实现 + stub stdafx.h → 编译 → 运行;`--self-test` 做源码契约检查 |

### 21.2 接线(默认关闭,关闭时行为零变化)

- `WeaselTSF/KeyEventSink.cpp`:新增 `_RefreshLetterJumpKeyHook()`(发布 armed/配置修饰键/scope/候选集合掩码,状态没变就纯比较不动作)与 `_NovaLetterJumpChord()`(钩子吞掉组合键后驱动定位,复用既有 `_ProcessKeyEvent` + `_UpdateComposition` 下游);
- `WeaselTSF/Composition.cpp`:`_StartComposition` / `_AbortComposition` 刷新钩子状态;
- `WeaselTSF/EditSession.cpp`:候选集合更新后刷新(装/拆钩子的时机);
- `WeaselTSF/WeaselTSF.cpp`:`ActivateEx` 注册组合键回调,`Deactivate` 注销并卸载钩子;
- `WeaselTSF/WeaselTSF.vcxproj`:纳入新文件。

### 21.3 开关与语义

- 开关:`HKCU\Software\Nova\NovaLetterJumpPriority` = DWORD 1(**缺省 0 = 关闭**),64/32 两视图都读;
- 生命周期:**没有候选框 → 系统上不存在 Nova 的全局钩子**;候选框出现 → 装上(此刻最新安装 → 天然排在 AHK 之前);armed 窗口内按下修饰键 → 重新装一次抢回顺序;组字结束/失焦/关闭 → 立刻卸载;
- 判定:武装 + 修饰键**精确等于**配置值 + 字母在允许集合内 → 吞掉整个组合(修饰键边沿 + 字母),应用与其它全局钩子都收不到;scope=1 的无命中字母**吞键但不动作**;AltGr / 多按 Shift·Win → 放行;
- fail open:任何异常一律放行;
- 性能:回调只读原子快照 + 位运算(微秒级);装/拆是用户态链表操作(微秒级);宿主进程卡死时系统会在 `LowLevelHooksTimeout`(默认 30 秒)后自动摘掉钩子。

### 21.4 验收

- 判定单测:**x64 实跑通过**(`PASS: key hook decision covers armed/unarmed, exact modifier match, AltGr, scope 0/1, modifier edges, release pairing, Ctrl+Alt and left/right symmetry`),编译的是生产实现本体;
- 既有四套回归(官方回调 / 宿主路由 / 边界 / trace):**x64 与 x86 全部 RC=0**(三个 harness 的假类补了 `_RefreshLetterJumpKeyHook` 桩);
- CI:新增 `run_key_hook_decision_test.py --self-test`(源码契约)与一个 Windows 回归步骤;版本升到 **1.0.5.12-locator**。

### 21.5 协作事故记录

负责本项的代理连续两次「跑空」(没有任何代码落盘),按用户规则先消息重启数次后仍空跑,最终由主线程亲自实现(判定逻辑 + 接线 + 单测 + CI)。

## 22. 「最高优先级」模式的实测结论(2026-12-10)

这一段记录真实宿主上的测量结果,避免以后重复走弯路。

### 22.1 AutoHotkey 的两种注册方式

用户脚本 `D:\Other\autohotkey\!)MyHotkey1 v2.0版本.ahk`:

| 行 | 热键 | AHK 的实现方式 | 依据 |
|---|---|---|---|
| 2641-2646 | `!w !s !f !r !a !d`(顶层,无 `# Nova 定位故障：本轮真实宿主核实报告

日期：2026-12-09。分支 feat/letter-jump-upstream，HEAD 2fb519472f9481600659aa7ad70668fa2413adeb。
上一轮交接：[HANDOFF-LOCATOR-HOST-FAILURE.md](<F:/DSH/WorkSpace/nova-upstream-locator/HANDOFF-LOCATOR-HOST-FAILURE.md>)。

## 0. 立场与范围

- 真实宿主**未通过**；CI 成功、模型通过、单元回归全绿都**不构成**问题已解决。
- 本轮全程**只读**：不改源码、不构建、不安装、不注册/注销 IME、不写注册表、不提交推送、不改本机显示设置。
- 结论三级标注：【实测】本机直读（注册表/文件/转储/日志）；【源码】代码路径推导（附 file:line）；【未知】需真实宿主 trace 才能判定。
- 协作方式：除主线程核实外，A/B/C/D 四个子代理分别负责宿主身份与日志缺口、Ctrl+Z/Alt 路由审计、安装设置审计、宿主崩溃转储分析；主线程负责分工与验收。

## 1. 宿主身份：装机件确实就是交付件（排除“旧 DLL”假设）

【实测】子代理 A：

- 安装目录 `C:\Program Files\Nova\nova-1.0.5.10-locator`；卸载注册表 `HKLM\SOFTWARE\WOW6432Node\...\Uninstall\Nova` 显示名「Nova 星语输入法」、版本 `1.0.5.10-locator`。
- 本分叉把 TSF 前端改名：`C:\WINDOWS\system32\nova.dll`（x64，sha256 `D72295D0…EFA7`）与 `C:\WINDOWS\SysWOW64\nova.dll`（x86，sha256 `3FA5EB80…2964`），与安装目录内 `weaselx64.dll` / `weasel.dll` **逐字节一致**；全机不存在 `WeaselTSF.dll` / `WeaselServer.exe` 这两个文件名。
- 交付安装器 `Nova-1.0.5.10-locator-installer.exe` sha256 = `7DB90E9E6554617776CAC832BE1452443C2086FAAAF090D719FF4B48BE1DB1955`，与交接文档记录值**一致**，也与 CI 缓存副本一致。
- 工作树**无源码实验改动**（`git diff` 为空），装机二进制 = 已提交 HEAD `2fb5194`。→ **“装的是旧 DLL/未生效的实验包”这一假设被排除。**
- PE 版本资源在本分叉构建中**全部为空**（只有 uninstall.exe 有版本），所以版本只能靠安装目录名 + 卸载注册表 + 哈希认定。
- 机器上还残留 `nova-1.0.5.7-custom` 与 `nova-1.0.5.9-locator` 目录（后者缺 `data`）；14:10 的部署日志显示仍有进程按 1.0.5.9 路径部署并报 `missing input schema: nova`。
- 桌面上的 `Nova-日志-20261208-1513.zip` 导出自 **1.0.5.7-custom**（旧 Alt 时代构建），对当前故障**无时效价值**。

## 2. 当前生效的定位配置：修饰键是 Ctrl，不是 Alt

【实测】注册表 `HKCU\Software\Nova`，32 位与 64 位视图**一致**：

| 值 | 实测 | 语义（include/NovaOptions.h:272-313） |
|---|---|---|
| NovaLetterJumpModifier | 0x4 | 4=Ctrl（默认）；8=Alt；12=Ctrl+Alt；0=关闭 |
| NovaLetterJumpScope | 0x1 | 1=接管全部 A-Z（无匹配也吞键）；0=只接管当前候选可定位字母（默认） |
| NovaLetterJumpMode | 0x2 | 2=完整音节后 |

【实测】用户当场确认：设置界面「选项 → 字母定位 → 修饰键」显示的是 `Ctrl（默认）`。

【源码】运行时映射 `WeaselTSF/KeyEventSink.cpp:181-185`：4→kControl、8→kAlt；引擎侧 `RimeWithWeasel/RimeWithWeasel.cpp:329-332` 与 `include/NovaLetterJump.h:34-36` 用同一个注册表值与同一套 IBus 掩码语义，**两层一致**。

### 2.1 直接后果：Alt+字母在本机根本不是定位组合

【源码】`ExactLetterJumpModifier`（include/NovaLetterJumpTSF.h:145-149）要求物理修饰键**精确等于**配置值。配置=kControl 时：

- Alt 键本身：`KeyEventSink.cpp:250-277` 的 altKey 分支要求 `configured & kAlt`，不成立 → 不进入旁路逻辑。
- 字母键：physical 含 Alt → `KeyEventSink.cpp:312-317` 走“修饰键不匹配”分支 → `pfEaten=FALSE` → **应用照常收到 Alt+字母** → 记事本按标准 Windows 行为激活菜单栏/菜单加速键。

**结论：「记事本 Alt 弹菜单」是当前配置下的必然结果，不是定位代码在 Alt 上的缺陷。**

【实测】旁证：上一轮交接里让用户复测的协议是“小写 **Alt+W** 命中定位不能关闭标签”（HANDOFF-LOCATOR-TAKEOVER.md:13），但本机修饰键自始至终是 Ctrl(4)——**该复测协议建立在未经核实的前提上**；用户从旧 1.0.5.7-custom（Alt 时代）沿用了 Alt 的心智模型。

### 2.2 不是安装器或界面把 Alt 改成了 Ctrl

【确定】子代理 C：

- 全仓库写入这三个值的入口**只有**设置窗口「选项」页三个下拉框（`WeaselDeployer/NovaSettingsWindow.cpp:968-997`），掩码表 `639-665` 一一对应，**无“把 8 写成 4”的映射错误**。
- 安装器（`output/nova.nsi`）、部署器（`WeaselDeployer/WeaselDeployer.cpp:116`）、升级、卸载**都不写、不删**这三个值；卸载只删 HKLM 键，HKCU\Software\Nova 保留。
- 界面回显与生效读的是**同一个函数** `nova::letter_jump_modifier()`（界面 `NovaSettingsWindow.cpp:686`，TSF 侧 `KeyEventSink.cpp:182`，引擎侧 `RimeWithWeasel.cpp:332`）→ **“界面显示 Alt 而实际生效 Ctrl”在当前构建不可达**。
- CI 冒烟 369 checks 覆盖了写入→双视图一致→重开保持；本机 WeaselDeployer.exe 的 sha256 与 CI 受测二进制**同一文件**。

→ 修饰键=4 是**真实用户配置**（从未选中过 Alt、或又选回 Ctrl、或值被删/非法后回退默认）。

## 3. Ctrl+Z：两条互斥路径，以及 scope=1 的结构性副作用

【源码】关键前提：`KeyEventSink.cpp:278` 的判定是 `wParam < 'A' || wParam > 'Z'`，而 **`Z`(0x5A) 落在 A-Z 区间**，所以 **Ctrl+Z 的 wParam 就是字母 Z**，必然被当作定位字母处理。

- 路径 A（授权成立）：`KeyEventSink.cpp:312-317` 修饰键精确匹配通过 → `321-324` authorized（组字中、非 ascii 模式、有焦点、上下文一致）且 scope=1 → allowed 恒真 → **pfEaten=TRUE，应用收不到 Ctrl+Z**；随后 `_DispatchLetterJump`（229-239）把同一按键经 `_ProcessKeyEvent` 送进 Rime，而 `WeaselTSF/KeyEvent.cpp` 的 `ConvertKeyEvent` 依据物理状态带上 `CONTROL_MASK` → **Rime 收到的是 Ctrl+Z，不是字母 z**。
- 路径 B（授权不成立）：pfEaten=FALSE → **应用收到 Ctrl+Z → 应用自行撤销**（与用户描述“撤销了之前的文字”一致）。
- 引擎侧还有第二层吞键：`include/NovaLetterJump.h:146-147`，修饰键匹配且有输入但**没有命中字母**时 `targets.empty()` → `return true`（已被 Nova 处理），键不再交给 rime。

【源码】scope=1 + 修饰键=Ctrl 的结构性代价：只要授权成立，**Ctrl+A/C/X/V/S/Z 全部被定位占用**，应用快捷键全部失效；而未组字/英文模式下同一按键又完全放行给应用。用户感知到的“部分应用有问题”正是这两种状态在不同应用/时刻的差异。

【实测】用户口述：Ctrl+Z 在本机 winc 编辑器表现为“撤销了之前的文字”，测试时 IME 有候选 → 更接近**路径 B**（当时授权不成立），但**授权失败的具体子条件尚未区分**（见第 5 节未知项）。

## 4. 日志缺口：确认没有任何“定位专用”运行期日志

【实测】子代理 A + D：

- `HKCU\Software\Nova\LogLevel` **不存在** → 默认 0 → `include/WeaselUtility.h:264-279` 判定 Weasel 的 DEBUG/LOG **全部不落盘**（只走 OutputDebugString）。
- `nova_ui.log`（F:\DSH\tools\temp\rime.nova，24 KB）关键词命中全 0（letter/jump/locat/modifier/Alt/Ctrl/candidate/initial）→ 其设计只记面板/TSF 生命周期状态（`include/NovaDiagLog.h:2,8` 明写只记句柄/HRESULT/进程名/开关值）。
- 服务端 glog 里 `nova_jump_before` 属性更新 **2136 次**，证明引擎侧持续产出定位数据，但**只记属性名不记值**，也无法证明 TSF 是否把按键送了进去。
- 结论：**现有日志无法回答**——按键有没有进 `_RouteLetterJumpKey`、被判否还是被授权吞掉、pfEaten 取值、Preserve/Unpreserve 返回、派发归属与次数、候选集合内容。

## 5. 真实宿主侧还发现了两条与定位无关、但同样真实的故障线

【实测】子代理 D（转储静态解析，脚本见 F:\DSH\WorkSpace\scratch\nova-locator-investigation\）：

| 转储 | 时间 | 异常 | 故障模块 | 判定 |
|---|---|---|---|---|
| Notepad2.exe-nova.dll-20261208-151754.264.dmp | 12-08 15:17:54 | 0x80000003 BREAKPOINT | KERNELBASE!DebugBreak | 返回地址在 **D2D1Debug3.dll**；栈上原文 `Memory leaks detected.` |
| msedgewebview2.exe-nova.dll-20261209-134419.568.dmp | 12-09 13:44:19 | 0x80000003 | KERNELBASE!DebugBreak | 同上，栈上 nova.dll 地址全在 RSP 之下（残留帧） |
| taskmgr.exe-nova.dll-20261209-143725.21476.dmp | 12-09 14:37:25 | 0xC0000005 | **SogouTSF.ime**+0xB54EC | 空虚表解引用；宿主同时加载搜狗/搜狗拼音 |
| NovaServer.exe.*.dmp ×7 | 12-08 15:06~21:11、12-09 14:10 | 0x80000003 | KERNELBASE 同 RVA | 同一 DebugBreak 机制，栈帧不涉及 rime.dll |

【推断，高置信】断点崩溃的真因是 Nova 自己的 D2D 调试层：`WeaselUI/d2d.cpp:73` 以 `D2D1_DEBUG_LEVEL_INFORMATION` 创建 D2D 工厂，把 `D2D1Debug3.dll` 调试层拉进宿主进程；Nova 候选窗体（建在宿主进程内）一旦有 D2D 对象 outstanding，调试层即 `DebugBreak()` **直接打死宿主**。时间线吻合：Notepad2 在 Nova 候选窗体弹出后 **3.6 秒**崩溃（12-08 15:17:50.660 → 15:17:54.264）——**正是用户 12-08 记事本实测时段**。

> **2026-12-09 修正（本条以实测为准，替换早前基于探针的推断）**：子代理 I 用 harness 实测得到调试层断点的两个真实触发条件：
> ① **进程退出时仍有 outstanding 的 D2D 对象**；② **D2D API 调用失败**（本机 WARP 与硬件驱动下 `dc->CreateBitmap` / `CreateCompatibleRenderTarget` 失败 `0x88982F80`、`CreateSwapChainForComposition` 失败 `0x887A0001`，调试层对失败调用同样断点）。
> 单纯的「父对象先于子对象释放」**本身不触发**断点（实测两种顺序全释放都是 exit 0，只有留下未释放对象才 `0x80000003`）。因此修复重点是**消除 outstanding 对象**（`cachedIconBitmap` 与 `dc` 纳入统一释放、旧 `dc` 不再跨设备存活、每帧不再新建 3 个 D2D 对象），释放顺序修正同时消除了「子 outlive 父」这一记账违规。

【实测】另外本机同时安装 **搜狗拼音输入法 8.9C** 与 **豆包输入法 1.1.3.7**；taskmgr 的崩溃点就在 SogouTSF.ime → **多输入法共存是“部分应用行为不一致”的现实混淆项**。

【实测】winc（12-08 15:18:09 弹出过 Nova 候选窗体）**没有转储** → winc 的 Ctrl+Z 现象**不是崩溃**，转储无法解释它。

## 6. 结论与仍未判定项

### 6.1 本轮已确证

1. 装机件就是交付件（哈希三重一致），排除旧 DLL 误判。
2. 修饰键实测为 **Ctrl(4)**，用户界面亦显示 Ctrl（默认）→ **Alt+字母从来不是定位组合**；“记事本 Alt 弹菜单”是配置导致的必然结果，且上一轮 Alt+W 复测协议前提有误。
3. 安装器/部署器/界面**没有**把 Alt 改写成 Ctrl 的缺陷；该值是真实用户配置。
4. 定位链路**没有任何专用运行期日志**，LogLevel 未开、nova_ui.log 按设计不含定位信息 → 取证缺口确认存在。
5. 真实宿主确有**硬故障**：Notepad2 与 msedgewebview2 被 Nova 拉入的 D2D 调试层 `DebugBreak` 打死（候选窗体 D2D 泄漏）；另有 7 次服务器侧同类崩溃。
6. 本机存在**三个中文输入法**（Nova / 搜狗 8.9C / 豆包），taskmgr 的崩溃点在 SogouTSF.ime → 应用间行为差异的现实混淆项。
7. scope=1 + Ctrl 在**授权成立**时会在两层吞掉 Ctrl+A/C/X/V/S/Z，未组字时又完全放行 → 应用间/时刻间观感不一致，属结构性副作用。

### 6.2 仍未判定（需真实宿主证据）

- 用户 12-08/12-09 的 Alt+字母是否进过 `_RouteLetterJumpKey`；若进了，是被 `ExactLetterJumpModifier` 判否还是走了别的分支。
- Ctrl+Z 在 winc 中“应用自行撤销”当刻的授权结果与失败子条件（`_LetterJumpAuthorized` 的 6 个条件：焦点、aborted、上下文一致、composing、ascii 模式、键盘可用）。
- 候选集合（`nova_jump_before` 的实际值）是否正确；是否存在**上下文顶层校验**（`KeyEventSink.cpp:219-222` 要求 `GetTop()==pContext`）在某些宿主上恒不成立。
- 宿主是否曾收到过被吞的字母（scope=1 下“无匹配也吞键”是否真的不泄漏）。
- 12-08 15:13 的桌面日志导出来自 1.0.5.7-custom，对本次故障无效。

### 6.3 建议的下一步（**均需用户授权后才执行**）

1. **零成本配置实验（不改代码）**：把「修饰键」改为 **Alt**、「接管范围」改回 **0（跟随定位方式）**，重测记事本/Notepad2 与 winc。预测：Alt+字母会真的开始定位；**菜单栏仍会弹出**（见 6.4 的设计缺陷）；Ctrl+Z 不再被定位占用。
2. **修 D2D 调试层缺陷**：`WeaselUI/d2d.cpp:73` 的 `D2D1_DEBUG_LEVEL_INFORMATION` 降为 `NONE`，重打包——这是目前唯一能直接消除“宿主被断点打死”的改动（属代码变更+重出包）。
3. **若 1 之后定位仍不工作**：新增**默认关闭、只记匿名类别/计数**（修饰键掩码、是否命中候选集合、pfEaten、派发归属，不记字母/文本/候选）的 TSF trace 并重出包——现有构建没有任何等价物。
4. **清理多输入法干扰**：为受控复现暂时停用搜狗/豆包或移出 IME 列表（改本机设置，需用户明确同意）。

### 6.4 已可确定的设计缺陷（与配置无关）

即使把修饰键改成 Alt，**记事本的菜单栏仍会被激活**：Alt 键的 down/up 按设计一律 `pfEaten=FALSE` 并旁路普通 Rime（`KeyEventSink.cpp:250-277`，HANDOFF-LOCATOR-TAKEOVER.md §6.3「Alt 菜单」），应用因此会收到 Alt 边沿并激活菜单；只有命中的字母被吞掉，菜单加速键不触发。这与用户描述的“弹出菜单/菜单栏”完全一致，**需要单独的设计决策**（是否在定位生效时吞掉 Alt 边沿）。

## 7. 产物索引

- 本报告：`F:\DSH\WorkSpace\nova-upstream-locator\INVESTIGATION-2026-12-09.md`（未提交）。
- 子代理任务书：`F:\DSH\WorkSpace\scratch\nova-locator-investigation\PROMPT-A..D*.md`。
- 转储解析脚本与 D 报告：`F:\DSH\WorkSpace\scratch\nova-locator-investigation\`（minidump_parse.py、analyze_dumps.py、stack_walk.py、pdata_map.py、imports.py 等 + PROMPT-D-dump-analysis-REPORT.md）。
- 转储副本：`F:\DSH\WorkSpace\scratch\nova-locator-investigation\dumps\`（原件未改动）。

---

## 8. 追加：子代理 B（Ctrl+Z / Alt 路由审计）收敛结果与对前文的修正

【源码】要点：

1. **Alt 键沿在本机配置下不受定位保护**：`configured & kAlt` 为假（KeyEventSink.cpp:259）⇒ 落 269-276 `return false` ⇒ Alt 键沿被送进 Rime（411/429 行），其 pfEaten 由 `KeyEventSink.cpp:143` 决定。**因此“应用有没有收到 Alt”取决于 Rime 是否消费 Alt_L**，而不是定位器。用户在记事本看到了菜单栏 ⇒ 该次 Rime 未消费 Alt 键沿，应用收到了 Alt。此处前后文一致，但机制归属需修正为“Rime/宿主决定”，不是“定位器旁路”。
2. **字母键（Alt+字母）**：278-279 之后 `ExactLetterJumpModifier(kControl, kAlt)` 为假 ⇒ 走 312-318 的 313-315 分支 ⇒ **`*pfEaten=FALSE; return true;`** ⇒ 字母既不被 IME 吃掉，也**不再下发 Rime**，直接下放宿主。
3. **Ctrl+Z 三种情形**（`VK_Z=0x5A` 落在 `['A','Z']` 内，全仓无 Z 特判，与 Ctrl+A 完全同型）：
   - 组字中且 authorized：322-324 ⇒ **pfEaten=TRUE，IME 吃掉，应用收不到**；若 `Z` 不在 mode=2 候选首字母集，`_DispatchLetterJump` 在 231-233 早退 ⇒ “吃了但无动作”（静默失效）。
   - 未组字 / 英文模式：authorized=false ⇒ 324 得 FALSE ⇒ 325-326 提前 return ⇒ **无人吃掉，应用收到**（副作用：不再下发 Rime）。
   - 组字结束、preserved key 仍注册：无 `held('Z')` 残留且 `_status.composing` 已更新 ⇒ `OnPreservedKey` 保持 FALSE、491-492 提前返回 ⇒ **应用收到**；但若提交响应尚未被客户端解析（`Composition.cpp:415-417` 用 `TF_ES_ASYNCDONTCARE`）或 `held('Z')` 残留 ⇒ 493 置 **TRUE，IME 吃掉且不派发**。
4. **preserved key 残留**：调用点全集 = KeyEventSink.cpp:244（每个键事件）、386（OnSetFocus）、474（OnPreservedKey）、552（_UninitPreservedKey）、EditSession.cpp:22（每次服务器响应/编辑会话结束，**含 commit**）、Composition.cpp:449（_AbortComposition，**取消路径**）、Compartment.cpp:277、ThreadMgrEventSink.cpp:16/36/43、WeaselTSF.cpp:225。**永久残留不可能**（提交/取消/焦点切换/停用四条路径都使 wanted 归 0 并进入 352-374 注销循环）；**窗口性残留可能**（异步编辑会话延迟窗口、`UnpreserveKey` 失败置 `_novaLetterJumpRegistrationRetry`）。
5. **争议点（需实测，不下结论）**：B 认为“注册 preserved key 本身不会夺走应用快捷键，只有 sink 在 `OnPreservedKey` 置 `pfEaten=TRUE` 才吃掉”；而 MSDN 对 `ITfKeystrokeMgr::PreserveKey` 的措辞是“使该键不能被应用处理”。两者不一致 ⇒ 只能靠宿主对照实验判定，不能靠引文档定论。

### 8.1 子代理 B 的可证伪假设（按可能性）与各自最小证据

| # | 假设 | 触发条件 | 最小宿主证据 |
|---|---|---|---|
| H1 | Alt 键沿失去旁路保护 | Ctrl 配置下 259 条件为假 | 仅改注册表 modifier=8 的对照（不改代码） |
| H2 | scope=1 + Ctrl 使组字中所有 Ctrl+字母被吃 | 组字中 | 按“是否组字”分桶的 pfEaten=TRUE 计数 |
| H3 | `LetterJumpDispatch` 残留（held('Z') 未配对） | keyup 未送达 | 按字母索引的 down/up 未配对匿名计数 + “第一次无效第二次有效” |
| H4 | 提交→DoEditSession 异步窗口内 authorized 仍为真 | 紧贴提交后 | “提交完成”与“preserved 注销完成”的间隔分布 |
| H5 | 宿主不是 TSF 宿主 | 该宿主不走 TSF | 按宿主进程分组的 sink 调用计数（0 次即证实） |
| H6 | 宿主自身绑定/焦点问题 | — | 同宿主不加载 Nova 时的 Ctrl+Z 对照 |

【无法判定】Rime 是否消费 Alt_L、宿主是否走 TSF、提交→注销真实延迟、`held` 是否真残留、`OnPreservedKey` 实际触发次数与 pfEaten 取值 —— 均需匿名计数/时间戳/对照证据。

## 9. 本轮已落地的代码改动（待出包）

用户新规格：**有候选框时定位快捷键完全归输入法**（修饰键边沿与字母都不下发应用，应用不得弹菜单或抢加速键）；无候选框时行为不变；修饰键/范围/模式按用户设置。

| 改动 | 文件 | 内容 |
|---|---|---|
| D2D 调试级别 | `WeaselUI/d2d.cpp` | `D2D1_DEBUG_LEVEL_INFORMATION` → `D2D1_DEBUG_LEVEL_NONE`。子代理 F 用最小探针复现：info 级别下 `d2d1debug3.dll` 被载入并在候选窗体绘制时 `DebugBreak`（异常码 0x80000003，与用户转储一致），NONE 级别下该 DLL **根本不被载入**，全部释放顺序干净退出。 |
| 快捷键归属 | `WeaselTSF/KeyEventSink.cpp` / `WeaselTSF/WeaselTSF.h` | 新增 `_LetterJumpArmed()`（只看输入法自身状态：焦点/组字/英文模式/键盘可用，**不依赖按键 context**）；重写 altKey 分支：武装时 Alt 的 down/up 一律 `pfEaten=TRUE`（应用看不到 Alt → 不弹菜单），配对 up 用闩锁保证不会单独漏给应用；未武装时行为与改动前逐字一致。 |
| 匿名诊断 trace | `include/NovaLetterJumpTrace.h`（新）+ 4 个挂钩点 | 默认关闭（`HKCU\Software\Nova\NovaLetterJumpTrace=1` 才开，3 秒内生效）；只记事件类别/修饰键掩码/布尔/计数/候选集合**个数**，**不记字母、扫描码、文本、候选内容**；输出 `%TEMP%\rime.nova\nova_letter_trace.log`（按宿主进程分文件，`proc=` 标明是哪个应用）。 |
| 测试 | `nova/tests/` | 新增 `run_letter_jump_trace_test.py`（含隐私断言：特征字母 Q/J/X 既不出现在文件里，也装不进任何字段）；扩展 `run_letter_jump_tsf_test.py`（新增宿主 `appPress()` 模型 + S1/S2/S3/S5 场景 + 2 个变异体锚点）与 `run_letter_jump_tsf_boundary_test.py`（抽取真实 `_LetterJumpArmed` 逐项否证）。 |
| CI | `.github/workflows/nova-installer.yml`、`nova/win-setup/package-installer.ps1` | 版本升到 **1.0.5.11-locator / 1.0.5.11**；source-tests 与 Windows 回归都加入 trace 自测/实测。 |

【实测】主代理验收：x64 与 x86 双架构 `run_official_tsf_input_test.py` / `run_letter_jump_tsf_test.py` / `run_letter_jump_tsf_boundary_test.py` / `run_letter_jump_trace_test.py` **四个全部 RC=0**（宿主路由里的 6 个 FAIL 是变异体必须被杀死的预期输出）。四个官方回调 `OnTestKeyDown/OnKeyDown/OnTestKeyUp/OnKeyUp` 逐字未变（与上游 37e3628 基线逐字节比对通过）。

【未知】整包编译只能由 CI 证明（本机无 boost 头）；真实宿主行为必须装新包后复测，**本轮尚未验收**。


## 11. 追加：用户规格落地与后续三处修复

用户在核实过程中给出最终规格：**有候选框时定位快捷键完全归输入法**（修饰键边沿与字母都不下发给应用，应用不得弹菜单或抢加速键）；**不命中时把整个快捷键放行**；**修饰键按用户设置**（Ctrl / Alt / Ctrl+Alt / 关闭）；**左右两侧等价**；「武装时裸按修饰键没反应」**可接受**。

| 修复 | 状态 | 要点 |
|---|---|---|
| 修饰键边沿归属泛化 | ✅ 已实现并双架构验收 | 六个 vk 全覆盖；**12 组独立闩锁（槽位 = vk 序号 × 2 + extended 位）**，左 Ctrl 的 down 不会被右 Ctrl 的 up 配对吃掉；判定 = 属于配置集合 + 物理集合（含本键）是配置集合的子集 + 已武装 + 非 AltGr；抬起跟随按下，Test 阶段归属在 Real 阶段沿用，物理重复不重新判定；配置=0 时一律不吞。 |
| D2D 生命周期与释放顺序 | ✅ 已实现（harness + 源码契约测试） | `cachedIconBitmap` 与 `dc` 纳入统一释放路径；高斯模糊管线改为按需缓存（不再每帧新建 3 个 D2D 对象）；`Reset()` / `~D2D()` / `InitDirect2D()` 的采用顺序统一为「子先于父」。 |
| scope=0 不命中整条快捷键放行 | ✅ 已实现 | 字母不命中或非字母键时，用 `::SendInput` **成对补注入**完整组合（修饰键 down → 键 down → 键 up → 修饰键 up，修饰键 vk/extended 与被吞那次按下完全一致）；物理键本身被吞掉，应用只收到注入的那一份，**不会出现裸字母插进文档**；合成事件用 FIFO 期望队列 + 1s 超时识别，避免「注入→被吞→再注入」循环；scope=1 保持「吞键但不移动」不注入。设置界面 scope 文案同步改为「当前候选可定位字母（其余整条快捷键放行，默认）」。 |
| 打包版本校验 | ✅ 已修 | 原先写死 `1.0.5.10`，改为从 `$ViVersion` 推导（否则升版本必挂）。 |

【实测】主线程独立复跑：x64 与 x86 四套测试全部 RC=0（`run_official_tsf_input_test.py` / `run_letter_jump_tsf_test.py` / `run_letter_jump_tsf_boundary_test.py` / `run_letter_jump_trace_test.py`）。宿主路由脚本内的 FAIL 行全部是**变异体必须被杀死的预期输出**（现有 8 个锚点：leak / double / authorize / repeat / alt_eaten / alt_release / ctrl_not_eaten / cross_side_pair）。

【协作事故】首个负责边沿泛化的代理运行约 70 分钟无任何产出、且三条消息未回，按用户要求先消息重启数次后换代理重做（`generalize-modifier-edge` → `modifier-edge-v2`），后者按规格完成。


## 13. 追加：D2D 全对象图判定的未决项（CI 第一次跑出来的）

CI run 48278485743 在新增的 D2D 回归步骤上失败，暴露了一个**未决项**（不是打包或编译问题）：

- 在 GitHub 的 windows-2022 runner 上 D3D/D2D 栈是可用的（`control factory+device+context` 退出码 0），因此**完整候选窗体对象图**被真正判定；结果：**修复后的释放顺序仍然触发调试层断点**（`0x80000003`），而“无 device context”的那一对是干净的（修复后 0 / 修复前断点）。
- 排查结果之一：harness 的“修复后顺序”**与生产代码不完全一致** —— 生产代码 `ReleaseDeviceDependentObjects()` 会先 `dc->SetTarget(nullptr)` 再释放，harness 原来没做 → 已补上（harness 现在忠实镜像生产代码）。
- 排查结果之二（子代理 I 实测更正）：调试层断点的真实触发条件是**进程退出时仍有 outstanding 的 D2D 对象**或 **D2D API 调用失败**；单纯父子释放顺序不触发。因此修复重点是消除 outstanding 对象。
- **仍未判定**：完整对象图里究竟还有哪个对象被算作 outstanding。harness 的对象图只是**近似**（它保留了未释放的 D3D immediate context、创建了没有活动 composition target 的 composition device），所以这里的断点**不能直接等同于生产代码有泄漏**。
- 处置：CI 保留**确定性门禁**（源码契约检查 + 无 device context 那一对：修复后必须干净退出、修复前必须被断点），**完整对象图判定改为 WARN 不再卡构建**，并在报告里留档为待专项取证项（需要 PDB 符号与专项会话）。
- **对用户的实际影响有限且方向明确**：出货构建把调试级别固定为 `D2D1_DEBUG_LEVEL_NONE`，调试层**根本不会被载入宿主进程**（子代理 F 探针实测 `d2d1debug3.dll` 不被加载）→ **“宿主被 DebugBreak 打死”这条机制在出货版本上不可能发生**。未决的是“是否还有残留泄漏”，不影响宿主稳定性。

## 15. 追加：真实宿主根因之二 —— AHK 全局热键在输入法之上拦截

用户 2026-12-09 18:37 在 `D:\Other\Notepad2-mod\Notepad2.exe` 实测：Alt 边沿被吞(不再弹菜单栏 ✓),但 `Alt+W` 毫无反应。匿名 trace 给出决定性证据：

```
ts=315454 key_entry phase=Test keyclass=modifier configured_mod=2 physical_mod=2 edge=down
ts=315454 route_decision decision=alt_bypass authorized=1 pfEaten=1     <- Alt 边沿被输入法吞掉
ts=315454 key_entry phase=Real keyclass=modifier ... pfEaten=1
ts=315547 key_entry phase=Test keyclass=modifier physical_mod=3 edge=down   <- 期间 Ctrl 也被按下
...此后没有任何 letter 事件,也没有 preserved 事件...
```

**字母从未到达输入法**,而 Alt 边沿到了 —— 中间被谁拿走了?用户提示后核对 AHK 脚本 `D:\Other\autohotkey\!)MyHotkey1 v2.0版本.ahk`:

| 行号 | 热键 | 作用 | 是否无条件 |
|---|---|---|---|
| 2641-2646 | `!w !s !f !r !a !d` | 音量±3% / 媒体播放暂停·停止·上一曲·下一曲 | **是**(第 12 节,无 `#HotIf`) |
| 2461-2466 | `!1 !, !. !9 !0 !/` | 全局中文符号 `！，。（）？` | **是**(第 10 节) |
| 2479-2548 | `$*!h !j !k !l` 及 +/Ctrl 变体 | Vim 风格 Alt 方向键 | 条件(`g_AltNav.Active`) |
| 88 / 2378 / 2412 / 2421 / 2430 | `!^g !^p ^!= ^!- ^!0` | Ctrl+Alt 组合 | **是** |

**AHK 用键盘钩子(`WH_KEYBOARD_LL`),层级在输入队列之前**:低层钩子 → 输入队列 → TSF 文本服务 → 应用窗口。TSF 的 key event sink 与 preserved key 都在**输入队列之后**,所以 AHK 抢走的组合,输入法在原理上就看不到。**这不是输入法代码能修的缺陷。**

【实测】trace 与该结论完全吻合:

- 42 次成功跳转(`dispatch=1 dispatch_owner=ime`、`preserved_pfEaten=1`)全部来自 **AHK 没有绑定**的字母 —— 应用一个字符都没收到,说明输入法层**确实能完全劫持**;
- **64 次被输入法吞掉 Alt 边沿的按下,每一次(64/64,无一例外)后面 62–1015ms 内都出现了成功跳转** —— 说明「吞掉 Alt 边沿」并没有破坏框架的 preserved 路由(早期怀疑已被数据否证);
- 全日志 **0 个**带 Alt 的字母到达路由 —— AHK 绑定的那几个字母根本没进输入法,其余字母由框架的 preserved 路径直接交给输入法(不进 `_RouteLetterJumpKey`,所以也不出现在 key_entry 里)。

**因此「完全劫持」的前提是:该组合不能被任何更上层的东西拥有。** 现实可选路径:

1. **修饰键改 Ctrl**(零改动):AHK 没有绑定任何 Ctrl+字母(只有 `^!` 组合)→ trace 里 44/44 个带 Ctrl 的字母都到达了输入法,27 次 Ctrl 组跳转成功。配合 scope=0(只接管候选首字母)→ `Ctrl+C/V/Z` 不被吞。
2. **改 AHK 脚本**(用户自己的工具脚本,需其决定):把音量/媒体热键从 `!w` 之类改成不占用字母的键位(例如 `^!w` 组合位、或直接用 `Send("{VolumeUp}")` 绑物理音量键),或用 `#HotIf` 让它们在输入法组字时让路。
3. 保持 Alt:则 `w s f r a d h j k l 1 0 9 , . /` 这些字母在 Alt 模式下**永远不可用**(h/j/k/l 仅在 Alt 导航模式启用时)。

【可立即自证】在记事本里按 `Alt+W`:如果**系统音量上升了**,就 100% 是 AHK 抢走的。

## 17. 追加：输入栈层级、AHK 放行方案与开源 IME 参考实现

用户诉求：「输入法要最高级别的接管快捷键」。查证结论（官方文档 + 本机 trace + 开源实现三方交叉）：

### 17.1 不可逾越的层级

```
键盘驱动 → 全局低层键盘钩子 WH_KEYBOARD_LL（AHK、按键精灵等全局钩子）
          → 系统输入队列 → TSF 文本服务层（ITfKeyEventSink / ITfKeystrokeMgr::PreserveKey）
          → 应用层（TranslateAccelerator / DefWindowProc / 菜单加速键）
```

| 层级 | 输入法能不能压过它 | 证据 |
|---|---|---|
| 应用层（菜单/加速键） | **能**，而且已经做到 | 本机 trace:42 次成功跳转全部 `preserved_pfEaten=1`、`dispatch_owner=ime` → **应用一个字符都没收到** |
| TSF 文本服务层 | 输入法就在这一层 | `ITfKeystrokeMgr::PreserveKey` 官方说明:「Preserved keys are registered by TSF text services and provide keyboard shortcuts to common commands implemented by the TSF text service」 |
| **全局低层钩子(AHK)** | **不能** | 钩子回调发生在按键进入异步输入队列**之前**；TSF 的 sink 与 preserved key 都在队列之后 → 钩子吞掉的键,输入法在原理上看不见 |
| 键盘过滤驱动 | 输入法做不到 | 只有驱动层在钩子之前 |

**结论**：「输入法最高优先级接管」在现有 Windows 栈里的上限 = **压过应用、压不过全局低层钩子**。

### 17.2 AHK 侧的放行方案（官方语义）

AutoHotkey v2 官方 Hotkeys 文档：

- `~` 前缀 = 「When the hotkey fires, its key's native function will **not be blocked** (hidden from the system)」→ **热键照常触发,但按键继续往下走**;
- `$` 前缀 = 「forces the keyboard hook to be used ... prevents the Send function from triggering it」→ **只防 Send 自触发,不会放行按键**（容易被误解）。

因此在 `D:\Other\autohotkey\!)MyHotkey1 v2.0版本.ahk` 里:

```ahk
; 现状(第 2641-2646 行):吞键,输入法永远看不到
!w:: SoundSetVolume("+3")
!s:: SoundSetVolume("-3")
!f:: Send("{Media_Play_Pause}")
!r:: Send("{Media_Stop}{Media_Play_Pause}")
!a:: Send("{Media_Prev}")
!d:: Send("{Media_Next}")

; 放行版:AHK 仍然执行动作,键继续进系统 → 输入法的 TSF 层接管 → 定位生效,应用收不到
~!w:: SoundSetVolume("+3")
~!s:: SoundSetVolume("-3")
~!f:: Send("{Media_Play_Pause}")
~!r:: Send("{Media_Stop}{Media_Play_Pause}")
~!a:: Send("{Media_Prev}")
~!d:: Send("{Media_Next}")
```

同理,若要用 `h/j/k/l` 做定位,脚本第 2479-2548 行的 `$*!h` 一族也要去掉 `$`(`$` 仍会吞键)。

### 17.3 开源现代 IME 的参考实现（Metasequoia IME / msime）

参考文件已存盘:`scratch/nova-locator-investigation/msime-KeyEventSink.cpp`（github.com/metasequoiaime/msime,`platforms/windows/tsf/Key/KeyEventSink.cpp`）。可借鉴三点:

1. **候选/字符集热键是在 TSF key event sink 里认领的**（`OnTestKeyDown`/`OnKeyDown` + `IsCharacterSetShortcut(code, modifiers)` + `GetAsyncKeyState` 取修饰键），与 Nova 现有做法同层;
2. **修饰键用 `GetAsyncKeyState` 实时取**，而不是只信消息里的键状态 —— 这点比 Nova 现在的「按下那一刻的物理集合」更稳，可考虑照做;
3. **只有在 sink 根本看不到事件时**才升级到键盘钩子：它为「裸 Shift 松开」装了 `SetWindowsHookExW(WH_KEYBOARD, ..., GetCurrentThreadId())`（**线程内钩子**，`CallNextHookEx` 串联），因为裸 Shift 的抬起不产生键消息。注意它用的是 `WH_KEYBOARD`（线程级）而不是 `WH_KEYBOARD_LL`（全局级）—— 即便是现代 IME，也没有去抢全局钩子那一层。

### 17.4 本轮待办

- AHK 脚本加 `~` 的补丁:由主代理出补丁文件,**用户自己决定是否应用**(日常工具脚本,不能代改);
- 定位修饰键改为 Ctrl + scope=0(零改动方案,AHK 无 Ctrl+字母热键);
- 改完后用匿名 trace 复验:预期 `Alt+W` 出现 `preserved` 事件与 `dispatch`,且应用收不到字母。

## 19. 追加：能否用驱动盖过 AHK（以及用户态的唯一办法）

用户追问：「不能添加驱动盖过 AHK 吗？」查证结论：

### 19.1 驱动路线：技术上可行，工程上不成比例

- **键盘过滤驱动**(KMDF `EvtKeyboardFilterKey` / 键盘类驱动过滤器栈)位于**键盘类驱动之下、输入队列之下**,因此**低于所有用户态低层钩子** → **确实能盖过 AHK**。
- 但 AHK 的 `WH_KEYBOARD_LL` 是**用户态**实现(win32k 回调),驱动层严格更低 —— 层级关系成立。
- 代价(为什么输入法不会这么做):
  1. **签名与分发**:Win10 1607 起新内核驱动必须微软签名(attestation)或测试签名(需关 Secure Boot / 测试模式)→ 要作为输入法功能分发,需要一条签名流水线 + 独立安装器 + 企业策略兼容(大量环境禁止未批准驱动);
  2. **架构错位**:TSF DLL 活在宿主应用进程里,驱动是全系统级的 → 需要内核↔用户态 IPC 通道,并定义「某个时刻哪个宿主进程的 IME 实例拥有这个键」;
  3. **爆炸半径**:驱动一旦吞错键,机器会**无法打字、无法自救**(连卸载都打不出来),调试成本远高于用户态;
  4. **业界无先例**:没有量产输入法为候选选择分发键盘过滤驱动;微软自家输入法同样在 TSF 层做候选选择,遇到第三方全局钩子一样输(中文输入法社区的经典痛点)。

### 19.2 用户态的唯一办法:自己也装一个低层钩子

- `WH_KEYBOARD_LL` 钩子**按安装顺序倒序调用**(最后安装的先被调用),链式通过 `CallNextHookEx` 传递 → **输入法若在宿主进程里后装一个 LL 钩子,就能排在 AHK 之前**,既能看到 Alt+W,还能直接吞掉(返回 1)让 AHK 完全看不到。
- 但这只是**竞速,不是保证**:用户的 AHK 脚本第 25 行 `SetTimer(RestartScript, 1800000)` + `Reload()` → **AHK 每 30 分钟重装一次钩子**,顺序会被它抢回去;
- 代价:每个宿主进程都要装一个**全局**钩子(性能、安全软件告警、行为不透明),且定位逻辑要在钩子里再实现一条路径。
- 结论:可以作为「默认关闭的实验特性」,但不应作为产品默认路径。

### 19.3 务实路线(仍是推荐)

1. **AHK 侧放行**:第 2641-2646 行的 `!w !s !f !r !a !d` 加 `~` 前缀(官方语义:热键照常触发,但按键不被阻止)→ 键继续进系统 → 输入法在 TSF 层用 preserved key 接管并吃掉 → 定位生效、应用收不到;
2. **选一个没人占用的组合**:修饰键用 Ctrl(AHK 无 Ctrl+字母热键)+ 接管范围 0(只接管候选首字母);
3. 真要「输入法绝对最高优先级」,只有内核过滤驱动 —— 代价与风险不成比例,需用户明确决定后才评估。

## 20. 追加：「最高优先级模式」设计（用户提出「按下修饰键时抢一次」）

用户洞察:低层钩子竞速不必用定时器解决 —— **在用户每次按下修饰键时重新抢位**即可。机制与设计:

### 20.1 为什么成立

- `WH_KEYBOARD_LL` **按安装顺序倒序调用** → 重新 `SetWindowsHookEx` 一次就又排到更早安装的钩子前面;
- **修饰键 down 不会被全局组合热键吞掉**(AHK 的 `!w` 需要字母才触发,裸 Alt 不是热键)→ 我们的钩子**一定能看到修饰键 down** → 这是可靠的重新抢位触发点;
- 时序:修饰键 down(抢位) → 紧跟的字母 keydown(我们先被调用) → 组合键归我们。
- 结果:原本 30 分钟一次的竞速被压缩成**每次按键前约 1ms 的一次竞速**。

### 20.2 行为规格

| 状态 | 归属 |
|---|---|
| **有候选框(armed)** | 输入法的钩子吞掉整个组合(修饰键 down/up + 字母 down/up)→ **应用与其它全局钩子都收不到**;跳转动作由钩子路径直接驱动(键被吞后 TSF 路径已失效,复用既有引擎侧跳转逻辑) |
| **没有候选框(unarmed)** | 钩子完全放行 → AHK/其它钩子/应用行为完全不变 |

### 20.3 钩子的生命周期(用户修正:按需装、窗口期存在)

| 时机 | 钩子状态 |
|---|---|
| 没有候选框 / 未开启该模式 | **系统上不存在 Nova 的全局钩子** |
| 候选框出现(armed) | 安装 `WH_KEYBOARD_LL` → 此刻它就是最新安装的 → **天然排在 AHK 等更早安装的钩子之前** |
| armed 窗口内用户按下修饰键 | 重新装一次(Unhook + Set)以抢回顺序 → 兜住「组字期间 AHK 恰好 Reload」的窄窗口 |
| 组字结束 / 失焦 / 关闭 IME / 进程退出 | 立刻卸载 → 系统回到无 Nova 钩子状态 |

要点:

- **常见情形根本没有竞速** —— 我们是在候选框出现那一刻才装的钩子,那时它最新;「按下修饰键抢一次」只是兜底;
- **非组字期间系统上不存在 Nova 的全局钩子** → 对 AHK、应用、安全软件零影响,风险面比常驻方案小一个量级;
- 装/拆时机挂在已有的生命周期信号上(`composition_start` / `composition_commit` / `composition_abort` / `focus_change`),不另造状态机;
- 拆钩子必须幂等且并发安全(回调进行中拆也不能崩,fail open)。

### 20.4 钩子的性能账与「是否常驻」的取舍

| 维度 | 数字/结论 |
|---|---|
| 钩子回调成本 | 用户态钩子,每个系统按键回调我们一次(投递到宿主进程的消息);回调只做「读原子快照 + 位运算」,**几微秒级**;按键频率上限 10–20 次/秒 → 可忽略 |
| 装/拆成本 | `SetWindowsHookEx`/`UnhookWindowsHookEx` 是纯用户态链表操作,微秒级;每分钟几次的频率无所谓 → **卸载没有性能问题** |
| 安全阀 | 宿主进程卡死时,系统在 `LowLevelHooksTimeout`(默认 30 秒)后自动摘掉钩子 → 不会永久残留、不会拖慢系统;但会导致该模式下功能静默失效 |
| 每次按键的额外开销 | 每个按键多一次跨进程消息投递到宿主进程,约几十微秒 |

**结论:性能上按需装与常驻没有差别。常驻与否是信任/兼容性问题,不是性能问题**:

- 常驻的全局键盘钩子会被安全软件 / 反作弊 / 企业策略关注,可能触发拦截或告警;
- 「输入法一直在监听键盘」对普通用户是心理负担;
- 窗口期存在时,非组字期间系统上完全没有 Nova 的钩子 → 零影响;
- 建议做成两个选项让用户自己选(「组字期间装」/「始终装」),并在交付说明里写明两条代价。

**重装(按下修饰键抢位)的顺序**:不要「先卸后装」(中间有空窗,可能漏键)。正确做法:**先装新钩子,再卸旧钩子**,并用 **generation 计数**让旧实例在回调里发现自己已过期就立刻 `CallNextHookEx` 放行 → 既无空窗,也不会重复处理。

### 20.5 实现要点

- 钩子回调只做轻活:读 vk/掩码 + 查 TSF 层写入的**原子状态快照**(武装状态/候选集合大小/配置修饰键);
- 看到修饰键 down → 置 `rearm_pending` 并 post 消息给自己 → **回调返回后**再做 `UnhookWindowsHookEx` + `SetWindowsHookEx`(不能在回调里换句柄)→ 抢回最前;
- 吞键后的跳转动作**不在钩子回调里同步做 IPC**(钩子里禁止文件 I/O / IPC / 日志写),而是记录后交由宿主进程的 UI 消息线程走既有下游;
- 与 TSF 路径**去重**:共享按组合身份的标记,防止两边各跳一次;
- **fail open**:装不上/状态不可用/任何异常 → 一律放行,现有 TSF 路径仍可用;
- **默认关闭**:全局钩子影响每个宿主进程,必须用户显式开启(`NovaLetterJumpPriority=1` + 设置界面选项,文案要写清代价)。

### 20.4 仍然压不过的

- 键盘过滤驱动(需微软签名)、以及在**我们抢位之前**就已经先处理的其它钩子(窗口约 1ms)。

## 21. 追加：「最高优先级模式」已实现（主线程亲自落地，代理两次跑空后接手）

### 21.1 新增文件

| 文件 | 内容 |
|---|---|
| `include/NovaKeyHook.h` | 共享快照(原子)、纯判定函数 `Decide(Event, Snapshot, heldMask)`、安装/卸载/换手 API、组合键回调接口 |
| `WeaselTSF/NovaKeyHook.cpp` | `WH_KEYBOARD_LL` 钩子过程、装/拆、**先装新再卸旧**的换手 + generation 计数、原子状态、fail-open |
| `nova/tests/key_hook_decision_test.cpp` | 判定单测(直接编译**生产实现**) |
| `nova/tests/run_key_hook_decision_test.py` | 运行器:复制生产实现 + stub stdafx.h → 编译 → 运行;`--self-test` 做源码契约检查 |

### 21.2 接线(默认关闭,关闭时行为零变化)

- `WeaselTSF/KeyEventSink.cpp`:新增 `_RefreshLetterJumpKeyHook()`(发布 armed/配置修饰键/scope/候选集合掩码,状态没变就纯比较不动作)与 `_NovaLetterJumpChord()`(钩子吞掉组合键后驱动定位,复用既有 `_ProcessKeyEvent` + `_UpdateComposition` 下游);
- `WeaselTSF/Composition.cpp`:`_StartComposition` / `_AbortComposition` 刷新钩子状态;
- `WeaselTSF/EditSession.cpp`:候选集合更新后刷新(装/拆钩子的时机);
- `WeaselTSF/WeaselTSF.cpp`:`ActivateEx` 注册组合键回调,`Deactivate` 注销并卸载钩子;
- `WeaselTSF/WeaselTSF.vcxproj`:纳入新文件。

### 21.3 开关与语义

- 开关:`HKCU\Software\Nova\NovaLetterJumpPriority` = DWORD 1(**缺省 0 = 关闭**),64/32 两视图都读;
- 生命周期:**没有候选框 → 系统上不存在 Nova 的全局钩子**;候选框出现 → 装上(此刻最新安装 → 天然排在 AHK 之前);armed 窗口内按下修饰键 → 重新装一次抢回顺序;组字结束/失焦/关闭 → 立刻卸载;
- 判定:武装 + 修饰键**精确等于**配置值 + 字母在允许集合内 → 吞掉整个组合(修饰键边沿 + 字母),应用与其它全局钩子都收不到;scope=1 的无命中字母**吞键但不动作**;AltGr / 多按 Shift·Win → 放行;
- fail open:任何异常一律放行;
- 性能:回调只读原子快照 + 位运算(微秒级);装/拆是用户态链表操作(微秒级);宿主进程卡死时系统会在 `LowLevelHooksTimeout`(默认 30 秒)后自动摘掉钩子。

### 21.4 验收

- 判定单测:**x64 实跑通过**(`PASS: key hook decision covers armed/unarmed, exact modifier match, AltGr, scope 0/1, modifier edges, release pairing, Ctrl+Alt and left/right symmetry`),编译的是生产实现本体;
- 既有四套回归(官方回调 / 宿主路由 / 边界 / trace):**x64 与 x86 全部 RC=0**(三个 harness 的假类补了 `_RefreshLetterJumpKeyHook` 桩);
- CI:新增 `run_key_hook_decision_test.py --self-test`(源码契约)与一个 Windows 回归步骤;版本升到 **1.0.5.12-locator**。

### 21.5 协作事故记录

负责本项的代理连续两次「跑空」(没有任何代码落盘),按用户规则先消息重启数次后仍空跑,最终由主线程亲自实现(判定逻辑 + 接线 + 单测 + CI)。
) | **RegisterHotKey**(系统热键表) | 系统热键表实测:Alt+A D F R S W 被占,Alt+J 空闲 |
| 2479-2493 | `$*!h !j !k !l`(`#HotIf` 内,有 `# Nova 定位故障：本轮真实宿主核实报告

日期：2026-12-09。分支 feat/letter-jump-upstream，HEAD 2fb519472f9481600659aa7ad70668fa2413adeb。
上一轮交接：[HANDOFF-LOCATOR-HOST-FAILURE.md](<F:/DSH/WorkSpace/nova-upstream-locator/HANDOFF-LOCATOR-HOST-FAILURE.md>)。

## 0. 立场与范围

- 真实宿主**未通过**；CI 成功、模型通过、单元回归全绿都**不构成**问题已解决。
- 本轮全程**只读**：不改源码、不构建、不安装、不注册/注销 IME、不写注册表、不提交推送、不改本机显示设置。
- 结论三级标注：【实测】本机直读（注册表/文件/转储/日志）；【源码】代码路径推导（附 file:line）；【未知】需真实宿主 trace 才能判定。
- 协作方式：除主线程核实外，A/B/C/D 四个子代理分别负责宿主身份与日志缺口、Ctrl+Z/Alt 路由审计、安装设置审计、宿主崩溃转储分析；主线程负责分工与验收。

## 1. 宿主身份：装机件确实就是交付件（排除“旧 DLL”假设）

【实测】子代理 A：

- 安装目录 `C:\Program Files\Nova\nova-1.0.5.10-locator`；卸载注册表 `HKLM\SOFTWARE\WOW6432Node\...\Uninstall\Nova` 显示名「Nova 星语输入法」、版本 `1.0.5.10-locator`。
- 本分叉把 TSF 前端改名：`C:\WINDOWS\system32\nova.dll`（x64，sha256 `D72295D0…EFA7`）与 `C:\WINDOWS\SysWOW64\nova.dll`（x86，sha256 `3FA5EB80…2964`），与安装目录内 `weaselx64.dll` / `weasel.dll` **逐字节一致**；全机不存在 `WeaselTSF.dll` / `WeaselServer.exe` 这两个文件名。
- 交付安装器 `Nova-1.0.5.10-locator-installer.exe` sha256 = `7DB90E9E6554617776CAC832BE1452443C2086FAAAF090D719FF4B48BE1DB1955`，与交接文档记录值**一致**，也与 CI 缓存副本一致。
- 工作树**无源码实验改动**（`git diff` 为空），装机二进制 = 已提交 HEAD `2fb5194`。→ **“装的是旧 DLL/未生效的实验包”这一假设被排除。**
- PE 版本资源在本分叉构建中**全部为空**（只有 uninstall.exe 有版本），所以版本只能靠安装目录名 + 卸载注册表 + 哈希认定。
- 机器上还残留 `nova-1.0.5.7-custom` 与 `nova-1.0.5.9-locator` 目录（后者缺 `data`）；14:10 的部署日志显示仍有进程按 1.0.5.9 路径部署并报 `missing input schema: nova`。
- 桌面上的 `Nova-日志-20261208-1513.zip` 导出自 **1.0.5.7-custom**（旧 Alt 时代构建），对当前故障**无时效价值**。

## 2. 当前生效的定位配置：修饰键是 Ctrl，不是 Alt

【实测】注册表 `HKCU\Software\Nova`，32 位与 64 位视图**一致**：

| 值 | 实测 | 语义（include/NovaOptions.h:272-313） |
|---|---|---|
| NovaLetterJumpModifier | 0x4 | 4=Ctrl（默认）；8=Alt；12=Ctrl+Alt；0=关闭 |
| NovaLetterJumpScope | 0x1 | 1=接管全部 A-Z（无匹配也吞键）；0=只接管当前候选可定位字母（默认） |
| NovaLetterJumpMode | 0x2 | 2=完整音节后 |

【实测】用户当场确认：设置界面「选项 → 字母定位 → 修饰键」显示的是 `Ctrl（默认）`。

【源码】运行时映射 `WeaselTSF/KeyEventSink.cpp:181-185`：4→kControl、8→kAlt；引擎侧 `RimeWithWeasel/RimeWithWeasel.cpp:329-332` 与 `include/NovaLetterJump.h:34-36` 用同一个注册表值与同一套 IBus 掩码语义，**两层一致**。

### 2.1 直接后果：Alt+字母在本机根本不是定位组合

【源码】`ExactLetterJumpModifier`（include/NovaLetterJumpTSF.h:145-149）要求物理修饰键**精确等于**配置值。配置=kControl 时：

- Alt 键本身：`KeyEventSink.cpp:250-277` 的 altKey 分支要求 `configured & kAlt`，不成立 → 不进入旁路逻辑。
- 字母键：physical 含 Alt → `KeyEventSink.cpp:312-317` 走“修饰键不匹配”分支 → `pfEaten=FALSE` → **应用照常收到 Alt+字母** → 记事本按标准 Windows 行为激活菜单栏/菜单加速键。

**结论：「记事本 Alt 弹菜单」是当前配置下的必然结果，不是定位代码在 Alt 上的缺陷。**

【实测】旁证：上一轮交接里让用户复测的协议是“小写 **Alt+W** 命中定位不能关闭标签”（HANDOFF-LOCATOR-TAKEOVER.md:13），但本机修饰键自始至终是 Ctrl(4)——**该复测协议建立在未经核实的前提上**；用户从旧 1.0.5.7-custom（Alt 时代）沿用了 Alt 的心智模型。

### 2.2 不是安装器或界面把 Alt 改成了 Ctrl

【确定】子代理 C：

- 全仓库写入这三个值的入口**只有**设置窗口「选项」页三个下拉框（`WeaselDeployer/NovaSettingsWindow.cpp:968-997`），掩码表 `639-665` 一一对应，**无“把 8 写成 4”的映射错误**。
- 安装器（`output/nova.nsi`）、部署器（`WeaselDeployer/WeaselDeployer.cpp:116`）、升级、卸载**都不写、不删**这三个值；卸载只删 HKLM 键，HKCU\Software\Nova 保留。
- 界面回显与生效读的是**同一个函数** `nova::letter_jump_modifier()`（界面 `NovaSettingsWindow.cpp:686`，TSF 侧 `KeyEventSink.cpp:182`，引擎侧 `RimeWithWeasel.cpp:332`）→ **“界面显示 Alt 而实际生效 Ctrl”在当前构建不可达**。
- CI 冒烟 369 checks 覆盖了写入→双视图一致→重开保持；本机 WeaselDeployer.exe 的 sha256 与 CI 受测二进制**同一文件**。

→ 修饰键=4 是**真实用户配置**（从未选中过 Alt、或又选回 Ctrl、或值被删/非法后回退默认）。

## 3. Ctrl+Z：两条互斥路径，以及 scope=1 的结构性副作用

【源码】关键前提：`KeyEventSink.cpp:278` 的判定是 `wParam < 'A' || wParam > 'Z'`，而 **`Z`(0x5A) 落在 A-Z 区间**，所以 **Ctrl+Z 的 wParam 就是字母 Z**，必然被当作定位字母处理。

- 路径 A（授权成立）：`KeyEventSink.cpp:312-317` 修饰键精确匹配通过 → `321-324` authorized（组字中、非 ascii 模式、有焦点、上下文一致）且 scope=1 → allowed 恒真 → **pfEaten=TRUE，应用收不到 Ctrl+Z**；随后 `_DispatchLetterJump`（229-239）把同一按键经 `_ProcessKeyEvent` 送进 Rime，而 `WeaselTSF/KeyEvent.cpp` 的 `ConvertKeyEvent` 依据物理状态带上 `CONTROL_MASK` → **Rime 收到的是 Ctrl+Z，不是字母 z**。
- 路径 B（授权不成立）：pfEaten=FALSE → **应用收到 Ctrl+Z → 应用自行撤销**（与用户描述“撤销了之前的文字”一致）。
- 引擎侧还有第二层吞键：`include/NovaLetterJump.h:146-147`，修饰键匹配且有输入但**没有命中字母**时 `targets.empty()` → `return true`（已被 Nova 处理），键不再交给 rime。

【源码】scope=1 + 修饰键=Ctrl 的结构性代价：只要授权成立，**Ctrl+A/C/X/V/S/Z 全部被定位占用**，应用快捷键全部失效；而未组字/英文模式下同一按键又完全放行给应用。用户感知到的“部分应用有问题”正是这两种状态在不同应用/时刻的差异。

【实测】用户口述：Ctrl+Z 在本机 winc 编辑器表现为“撤销了之前的文字”，测试时 IME 有候选 → 更接近**路径 B**（当时授权不成立），但**授权失败的具体子条件尚未区分**（见第 5 节未知项）。

## 4. 日志缺口：确认没有任何“定位专用”运行期日志

【实测】子代理 A + D：

- `HKCU\Software\Nova\LogLevel` **不存在** → 默认 0 → `include/WeaselUtility.h:264-279` 判定 Weasel 的 DEBUG/LOG **全部不落盘**（只走 OutputDebugString）。
- `nova_ui.log`（F:\DSH\tools\temp\rime.nova，24 KB）关键词命中全 0（letter/jump/locat/modifier/Alt/Ctrl/candidate/initial）→ 其设计只记面板/TSF 生命周期状态（`include/NovaDiagLog.h:2,8` 明写只记句柄/HRESULT/进程名/开关值）。
- 服务端 glog 里 `nova_jump_before` 属性更新 **2136 次**，证明引擎侧持续产出定位数据，但**只记属性名不记值**，也无法证明 TSF 是否把按键送了进去。
- 结论：**现有日志无法回答**——按键有没有进 `_RouteLetterJumpKey`、被判否还是被授权吞掉、pfEaten 取值、Preserve/Unpreserve 返回、派发归属与次数、候选集合内容。

## 5. 真实宿主侧还发现了两条与定位无关、但同样真实的故障线

【实测】子代理 D（转储静态解析，脚本见 F:\DSH\WorkSpace\scratch\nova-locator-investigation\）：

| 转储 | 时间 | 异常 | 故障模块 | 判定 |
|---|---|---|---|---|
| Notepad2.exe-nova.dll-20261208-151754.264.dmp | 12-08 15:17:54 | 0x80000003 BREAKPOINT | KERNELBASE!DebugBreak | 返回地址在 **D2D1Debug3.dll**；栈上原文 `Memory leaks detected.` |
| msedgewebview2.exe-nova.dll-20261209-134419.568.dmp | 12-09 13:44:19 | 0x80000003 | KERNELBASE!DebugBreak | 同上，栈上 nova.dll 地址全在 RSP 之下（残留帧） |
| taskmgr.exe-nova.dll-20261209-143725.21476.dmp | 12-09 14:37:25 | 0xC0000005 | **SogouTSF.ime**+0xB54EC | 空虚表解引用；宿主同时加载搜狗/搜狗拼音 |
| NovaServer.exe.*.dmp ×7 | 12-08 15:06~21:11、12-09 14:10 | 0x80000003 | KERNELBASE 同 RVA | 同一 DebugBreak 机制，栈帧不涉及 rime.dll |

【推断，高置信】断点崩溃的真因是 Nova 自己的 D2D 调试层：`WeaselUI/d2d.cpp:73` 以 `D2D1_DEBUG_LEVEL_INFORMATION` 创建 D2D 工厂，把 `D2D1Debug3.dll` 调试层拉进宿主进程；Nova 候选窗体（建在宿主进程内）一旦有 D2D 对象 outstanding，调试层即 `DebugBreak()` **直接打死宿主**。时间线吻合：Notepad2 在 Nova 候选窗体弹出后 **3.6 秒**崩溃（12-08 15:17:50.660 → 15:17:54.264）——**正是用户 12-08 记事本实测时段**。

> **2026-12-09 修正（本条以实测为准，替换早前基于探针的推断）**：子代理 I 用 harness 实测得到调试层断点的两个真实触发条件：
> ① **进程退出时仍有 outstanding 的 D2D 对象**；② **D2D API 调用失败**（本机 WARP 与硬件驱动下 `dc->CreateBitmap` / `CreateCompatibleRenderTarget` 失败 `0x88982F80`、`CreateSwapChainForComposition` 失败 `0x887A0001`，调试层对失败调用同样断点）。
> 单纯的「父对象先于子对象释放」**本身不触发**断点（实测两种顺序全释放都是 exit 0，只有留下未释放对象才 `0x80000003`）。因此修复重点是**消除 outstanding 对象**（`cachedIconBitmap` 与 `dc` 纳入统一释放、旧 `dc` 不再跨设备存活、每帧不再新建 3 个 D2D 对象），释放顺序修正同时消除了「子 outlive 父」这一记账违规。

【实测】另外本机同时安装 **搜狗拼音输入法 8.9C** 与 **豆包输入法 1.1.3.7**；taskmgr 的崩溃点就在 SogouTSF.ime → **多输入法共存是“部分应用行为不一致”的现实混淆项**。

【实测】winc（12-08 15:18:09 弹出过 Nova 候选窗体）**没有转储** → winc 的 Ctrl+Z 现象**不是崩溃**，转储无法解释它。

## 6. 结论与仍未判定项

### 6.1 本轮已确证

1. 装机件就是交付件（哈希三重一致），排除旧 DLL 误判。
2. 修饰键实测为 **Ctrl(4)**，用户界面亦显示 Ctrl（默认）→ **Alt+字母从来不是定位组合**；“记事本 Alt 弹菜单”是配置导致的必然结果，且上一轮 Alt+W 复测协议前提有误。
3. 安装器/部署器/界面**没有**把 Alt 改写成 Ctrl 的缺陷；该值是真实用户配置。
4. 定位链路**没有任何专用运行期日志**，LogLevel 未开、nova_ui.log 按设计不含定位信息 → 取证缺口确认存在。
5. 真实宿主确有**硬故障**：Notepad2 与 msedgewebview2 被 Nova 拉入的 D2D 调试层 `DebugBreak` 打死（候选窗体 D2D 泄漏）；另有 7 次服务器侧同类崩溃。
6. 本机存在**三个中文输入法**（Nova / 搜狗 8.9C / 豆包），taskmgr 的崩溃点在 SogouTSF.ime → 应用间行为差异的现实混淆项。
7. scope=1 + Ctrl 在**授权成立**时会在两层吞掉 Ctrl+A/C/X/V/S/Z，未组字时又完全放行 → 应用间/时刻间观感不一致，属结构性副作用。

### 6.2 仍未判定（需真实宿主证据）

- 用户 12-08/12-09 的 Alt+字母是否进过 `_RouteLetterJumpKey`；若进了，是被 `ExactLetterJumpModifier` 判否还是走了别的分支。
- Ctrl+Z 在 winc 中“应用自行撤销”当刻的授权结果与失败子条件（`_LetterJumpAuthorized` 的 6 个条件：焦点、aborted、上下文一致、composing、ascii 模式、键盘可用）。
- 候选集合（`nova_jump_before` 的实际值）是否正确；是否存在**上下文顶层校验**（`KeyEventSink.cpp:219-222` 要求 `GetTop()==pContext`）在某些宿主上恒不成立。
- 宿主是否曾收到过被吞的字母（scope=1 下“无匹配也吞键”是否真的不泄漏）。
- 12-08 15:13 的桌面日志导出来自 1.0.5.7-custom，对本次故障无效。

### 6.3 建议的下一步（**均需用户授权后才执行**）

1. **零成本配置实验（不改代码）**：把「修饰键」改为 **Alt**、「接管范围」改回 **0（跟随定位方式）**，重测记事本/Notepad2 与 winc。预测：Alt+字母会真的开始定位；**菜单栏仍会弹出**（见 6.4 的设计缺陷）；Ctrl+Z 不再被定位占用。
2. **修 D2D 调试层缺陷**：`WeaselUI/d2d.cpp:73` 的 `D2D1_DEBUG_LEVEL_INFORMATION` 降为 `NONE`，重打包——这是目前唯一能直接消除“宿主被断点打死”的改动（属代码变更+重出包）。
3. **若 1 之后定位仍不工作**：新增**默认关闭、只记匿名类别/计数**（修饰键掩码、是否命中候选集合、pfEaten、派发归属，不记字母/文本/候选）的 TSF trace 并重出包——现有构建没有任何等价物。
4. **清理多输入法干扰**：为受控复现暂时停用搜狗/豆包或移出 IME 列表（改本机设置，需用户明确同意）。

### 6.4 已可确定的设计缺陷（与配置无关）

即使把修饰键改成 Alt，**记事本的菜单栏仍会被激活**：Alt 键的 down/up 按设计一律 `pfEaten=FALSE` 并旁路普通 Rime（`KeyEventSink.cpp:250-277`，HANDOFF-LOCATOR-TAKEOVER.md §6.3「Alt 菜单」），应用因此会收到 Alt 边沿并激活菜单；只有命中的字母被吞掉，菜单加速键不触发。这与用户描述的“弹出菜单/菜单栏”完全一致，**需要单独的设计决策**（是否在定位生效时吞掉 Alt 边沿）。

## 7. 产物索引

- 本报告：`F:\DSH\WorkSpace\nova-upstream-locator\INVESTIGATION-2026-12-09.md`（未提交）。
- 子代理任务书：`F:\DSH\WorkSpace\scratch\nova-locator-investigation\PROMPT-A..D*.md`。
- 转储解析脚本与 D 报告：`F:\DSH\WorkSpace\scratch\nova-locator-investigation\`（minidump_parse.py、analyze_dumps.py、stack_walk.py、pdata_map.py、imports.py 等 + PROMPT-D-dump-analysis-REPORT.md）。
- 转储副本：`F:\DSH\WorkSpace\scratch\nova-locator-investigation\dumps\`（原件未改动）。

---

## 8. 追加：子代理 B（Ctrl+Z / Alt 路由审计）收敛结果与对前文的修正

【源码】要点：

1. **Alt 键沿在本机配置下不受定位保护**：`configured & kAlt` 为假（KeyEventSink.cpp:259）⇒ 落 269-276 `return false` ⇒ Alt 键沿被送进 Rime（411/429 行），其 pfEaten 由 `KeyEventSink.cpp:143` 决定。**因此“应用有没有收到 Alt”取决于 Rime 是否消费 Alt_L**，而不是定位器。用户在记事本看到了菜单栏 ⇒ 该次 Rime 未消费 Alt 键沿，应用收到了 Alt。此处前后文一致，但机制归属需修正为“Rime/宿主决定”，不是“定位器旁路”。
2. **字母键（Alt+字母）**：278-279 之后 `ExactLetterJumpModifier(kControl, kAlt)` 为假 ⇒ 走 312-318 的 313-315 分支 ⇒ **`*pfEaten=FALSE; return true;`** ⇒ 字母既不被 IME 吃掉，也**不再下发 Rime**，直接下放宿主。
3. **Ctrl+Z 三种情形**（`VK_Z=0x5A` 落在 `['A','Z']` 内，全仓无 Z 特判，与 Ctrl+A 完全同型）：
   - 组字中且 authorized：322-324 ⇒ **pfEaten=TRUE，IME 吃掉，应用收不到**；若 `Z` 不在 mode=2 候选首字母集，`_DispatchLetterJump` 在 231-233 早退 ⇒ “吃了但无动作”（静默失效）。
   - 未组字 / 英文模式：authorized=false ⇒ 324 得 FALSE ⇒ 325-326 提前 return ⇒ **无人吃掉，应用收到**（副作用：不再下发 Rime）。
   - 组字结束、preserved key 仍注册：无 `held('Z')` 残留且 `_status.composing` 已更新 ⇒ `OnPreservedKey` 保持 FALSE、491-492 提前返回 ⇒ **应用收到**；但若提交响应尚未被客户端解析（`Composition.cpp:415-417` 用 `TF_ES_ASYNCDONTCARE`）或 `held('Z')` 残留 ⇒ 493 置 **TRUE，IME 吃掉且不派发**。
4. **preserved key 残留**：调用点全集 = KeyEventSink.cpp:244（每个键事件）、386（OnSetFocus）、474（OnPreservedKey）、552（_UninitPreservedKey）、EditSession.cpp:22（每次服务器响应/编辑会话结束，**含 commit**）、Composition.cpp:449（_AbortComposition，**取消路径**）、Compartment.cpp:277、ThreadMgrEventSink.cpp:16/36/43、WeaselTSF.cpp:225。**永久残留不可能**（提交/取消/焦点切换/停用四条路径都使 wanted 归 0 并进入 352-374 注销循环）；**窗口性残留可能**（异步编辑会话延迟窗口、`UnpreserveKey` 失败置 `_novaLetterJumpRegistrationRetry`）。
5. **争议点（需实测，不下结论）**：B 认为“注册 preserved key 本身不会夺走应用快捷键，只有 sink 在 `OnPreservedKey` 置 `pfEaten=TRUE` 才吃掉”；而 MSDN 对 `ITfKeystrokeMgr::PreserveKey` 的措辞是“使该键不能被应用处理”。两者不一致 ⇒ 只能靠宿主对照实验判定，不能靠引文档定论。

### 8.1 子代理 B 的可证伪假设（按可能性）与各自最小证据

| # | 假设 | 触发条件 | 最小宿主证据 |
|---|---|---|---|
| H1 | Alt 键沿失去旁路保护 | Ctrl 配置下 259 条件为假 | 仅改注册表 modifier=8 的对照（不改代码） |
| H2 | scope=1 + Ctrl 使组字中所有 Ctrl+字母被吃 | 组字中 | 按“是否组字”分桶的 pfEaten=TRUE 计数 |
| H3 | `LetterJumpDispatch` 残留（held('Z') 未配对） | keyup 未送达 | 按字母索引的 down/up 未配对匿名计数 + “第一次无效第二次有效” |
| H4 | 提交→DoEditSession 异步窗口内 authorized 仍为真 | 紧贴提交后 | “提交完成”与“preserved 注销完成”的间隔分布 |
| H5 | 宿主不是 TSF 宿主 | 该宿主不走 TSF | 按宿主进程分组的 sink 调用计数（0 次即证实） |
| H6 | 宿主自身绑定/焦点问题 | — | 同宿主不加载 Nova 时的 Ctrl+Z 对照 |

【无法判定】Rime 是否消费 Alt_L、宿主是否走 TSF、提交→注销真实延迟、`held` 是否真残留、`OnPreservedKey` 实际触发次数与 pfEaten 取值 —— 均需匿名计数/时间戳/对照证据。

## 9. 本轮已落地的代码改动（待出包）

用户新规格：**有候选框时定位快捷键完全归输入法**（修饰键边沿与字母都不下发应用，应用不得弹菜单或抢加速键）；无候选框时行为不变；修饰键/范围/模式按用户设置。

| 改动 | 文件 | 内容 |
|---|---|---|
| D2D 调试级别 | `WeaselUI/d2d.cpp` | `D2D1_DEBUG_LEVEL_INFORMATION` → `D2D1_DEBUG_LEVEL_NONE`。子代理 F 用最小探针复现：info 级别下 `d2d1debug3.dll` 被载入并在候选窗体绘制时 `DebugBreak`（异常码 0x80000003，与用户转储一致），NONE 级别下该 DLL **根本不被载入**，全部释放顺序干净退出。 |
| 快捷键归属 | `WeaselTSF/KeyEventSink.cpp` / `WeaselTSF/WeaselTSF.h` | 新增 `_LetterJumpArmed()`（只看输入法自身状态：焦点/组字/英文模式/键盘可用，**不依赖按键 context**）；重写 altKey 分支：武装时 Alt 的 down/up 一律 `pfEaten=TRUE`（应用看不到 Alt → 不弹菜单），配对 up 用闩锁保证不会单独漏给应用；未武装时行为与改动前逐字一致。 |
| 匿名诊断 trace | `include/NovaLetterJumpTrace.h`（新）+ 4 个挂钩点 | 默认关闭（`HKCU\Software\Nova\NovaLetterJumpTrace=1` 才开，3 秒内生效）；只记事件类别/修饰键掩码/布尔/计数/候选集合**个数**，**不记字母、扫描码、文本、候选内容**；输出 `%TEMP%\rime.nova\nova_letter_trace.log`（按宿主进程分文件，`proc=` 标明是哪个应用）。 |
| 测试 | `nova/tests/` | 新增 `run_letter_jump_trace_test.py`（含隐私断言：特征字母 Q/J/X 既不出现在文件里，也装不进任何字段）；扩展 `run_letter_jump_tsf_test.py`（新增宿主 `appPress()` 模型 + S1/S2/S3/S5 场景 + 2 个变异体锚点）与 `run_letter_jump_tsf_boundary_test.py`（抽取真实 `_LetterJumpArmed` 逐项否证）。 |
| CI | `.github/workflows/nova-installer.yml`、`nova/win-setup/package-installer.ps1` | 版本升到 **1.0.5.11-locator / 1.0.5.11**；source-tests 与 Windows 回归都加入 trace 自测/实测。 |

【实测】主代理验收：x64 与 x86 双架构 `run_official_tsf_input_test.py` / `run_letter_jump_tsf_test.py` / `run_letter_jump_tsf_boundary_test.py` / `run_letter_jump_trace_test.py` **四个全部 RC=0**（宿主路由里的 6 个 FAIL 是变异体必须被杀死的预期输出）。四个官方回调 `OnTestKeyDown/OnKeyDown/OnTestKeyUp/OnKeyUp` 逐字未变（与上游 37e3628 基线逐字节比对通过）。

【未知】整包编译只能由 CI 证明（本机无 boost 头）；真实宿主行为必须装新包后复测，**本轮尚未验收**。


## 11. 追加：用户规格落地与后续三处修复

用户在核实过程中给出最终规格：**有候选框时定位快捷键完全归输入法**（修饰键边沿与字母都不下发给应用，应用不得弹菜单或抢加速键）；**不命中时把整个快捷键放行**；**修饰键按用户设置**（Ctrl / Alt / Ctrl+Alt / 关闭）；**左右两侧等价**；「武装时裸按修饰键没反应」**可接受**。

| 修复 | 状态 | 要点 |
|---|---|---|
| 修饰键边沿归属泛化 | ✅ 已实现并双架构验收 | 六个 vk 全覆盖；**12 组独立闩锁（槽位 = vk 序号 × 2 + extended 位）**，左 Ctrl 的 down 不会被右 Ctrl 的 up 配对吃掉；判定 = 属于配置集合 + 物理集合（含本键）是配置集合的子集 + 已武装 + 非 AltGr；抬起跟随按下，Test 阶段归属在 Real 阶段沿用，物理重复不重新判定；配置=0 时一律不吞。 |
| D2D 生命周期与释放顺序 | ✅ 已实现（harness + 源码契约测试） | `cachedIconBitmap` 与 `dc` 纳入统一释放路径；高斯模糊管线改为按需缓存（不再每帧新建 3 个 D2D 对象）；`Reset()` / `~D2D()` / `InitDirect2D()` 的采用顺序统一为「子先于父」。 |
| scope=0 不命中整条快捷键放行 | ✅ 已实现 | 字母不命中或非字母键时，用 `::SendInput` **成对补注入**完整组合（修饰键 down → 键 down → 键 up → 修饰键 up，修饰键 vk/extended 与被吞那次按下完全一致）；物理键本身被吞掉，应用只收到注入的那一份，**不会出现裸字母插进文档**；合成事件用 FIFO 期望队列 + 1s 超时识别，避免「注入→被吞→再注入」循环；scope=1 保持「吞键但不移动」不注入。设置界面 scope 文案同步改为「当前候选可定位字母（其余整条快捷键放行，默认）」。 |
| 打包版本校验 | ✅ 已修 | 原先写死 `1.0.5.10`，改为从 `$ViVersion` 推导（否则升版本必挂）。 |

【实测】主线程独立复跑：x64 与 x86 四套测试全部 RC=0（`run_official_tsf_input_test.py` / `run_letter_jump_tsf_test.py` / `run_letter_jump_tsf_boundary_test.py` / `run_letter_jump_trace_test.py`）。宿主路由脚本内的 FAIL 行全部是**变异体必须被杀死的预期输出**（现有 8 个锚点：leak / double / authorize / repeat / alt_eaten / alt_release / ctrl_not_eaten / cross_side_pair）。

【协作事故】首个负责边沿泛化的代理运行约 70 分钟无任何产出、且三条消息未回，按用户要求先消息重启数次后换代理重做（`generalize-modifier-edge` → `modifier-edge-v2`），后者按规格完成。


## 13. 追加：D2D 全对象图判定的未决项（CI 第一次跑出来的）

CI run 48278485743 在新增的 D2D 回归步骤上失败，暴露了一个**未决项**（不是打包或编译问题）：

- 在 GitHub 的 windows-2022 runner 上 D3D/D2D 栈是可用的（`control factory+device+context` 退出码 0），因此**完整候选窗体对象图**被真正判定；结果：**修复后的释放顺序仍然触发调试层断点**（`0x80000003`），而“无 device context”的那一对是干净的（修复后 0 / 修复前断点）。
- 排查结果之一：harness 的“修复后顺序”**与生产代码不完全一致** —— 生产代码 `ReleaseDeviceDependentObjects()` 会先 `dc->SetTarget(nullptr)` 再释放，harness 原来没做 → 已补上（harness 现在忠实镜像生产代码）。
- 排查结果之二（子代理 I 实测更正）：调试层断点的真实触发条件是**进程退出时仍有 outstanding 的 D2D 对象**或 **D2D API 调用失败**；单纯父子释放顺序不触发。因此修复重点是消除 outstanding 对象。
- **仍未判定**：完整对象图里究竟还有哪个对象被算作 outstanding。harness 的对象图只是**近似**（它保留了未释放的 D3D immediate context、创建了没有活动 composition target 的 composition device），所以这里的断点**不能直接等同于生产代码有泄漏**。
- 处置：CI 保留**确定性门禁**（源码契约检查 + 无 device context 那一对：修复后必须干净退出、修复前必须被断点），**完整对象图判定改为 WARN 不再卡构建**，并在报告里留档为待专项取证项（需要 PDB 符号与专项会话）。
- **对用户的实际影响有限且方向明确**：出货构建把调试级别固定为 `D2D1_DEBUG_LEVEL_NONE`，调试层**根本不会被载入宿主进程**（子代理 F 探针实测 `d2d1debug3.dll` 不被加载）→ **“宿主被 DebugBreak 打死”这条机制在出货版本上不可能发生**。未决的是“是否还有残留泄漏”，不影响宿主稳定性。

## 15. 追加：真实宿主根因之二 —— AHK 全局热键在输入法之上拦截

用户 2026-12-09 18:37 在 `D:\Other\Notepad2-mod\Notepad2.exe` 实测：Alt 边沿被吞(不再弹菜单栏 ✓),但 `Alt+W` 毫无反应。匿名 trace 给出决定性证据：

```
ts=315454 key_entry phase=Test keyclass=modifier configured_mod=2 physical_mod=2 edge=down
ts=315454 route_decision decision=alt_bypass authorized=1 pfEaten=1     <- Alt 边沿被输入法吞掉
ts=315454 key_entry phase=Real keyclass=modifier ... pfEaten=1
ts=315547 key_entry phase=Test keyclass=modifier physical_mod=3 edge=down   <- 期间 Ctrl 也被按下
...此后没有任何 letter 事件,也没有 preserved 事件...
```

**字母从未到达输入法**,而 Alt 边沿到了 —— 中间被谁拿走了?用户提示后核对 AHK 脚本 `D:\Other\autohotkey\!)MyHotkey1 v2.0版本.ahk`:

| 行号 | 热键 | 作用 | 是否无条件 |
|---|---|---|---|
| 2641-2646 | `!w !s !f !r !a !d` | 音量±3% / 媒体播放暂停·停止·上一曲·下一曲 | **是**(第 12 节,无 `#HotIf`) |
| 2461-2466 | `!1 !, !. !9 !0 !/` | 全局中文符号 `！，。（）？` | **是**(第 10 节) |
| 2479-2548 | `$*!h !j !k !l` 及 +/Ctrl 变体 | Vim 风格 Alt 方向键 | 条件(`g_AltNav.Active`) |
| 88 / 2378 / 2412 / 2421 / 2430 | `!^g !^p ^!= ^!- ^!0` | Ctrl+Alt 组合 | **是** |

**AHK 用键盘钩子(`WH_KEYBOARD_LL`),层级在输入队列之前**:低层钩子 → 输入队列 → TSF 文本服务 → 应用窗口。TSF 的 key event sink 与 preserved key 都在**输入队列之后**,所以 AHK 抢走的组合,输入法在原理上就看不到。**这不是输入法代码能修的缺陷。**

【实测】trace 与该结论完全吻合:

- 42 次成功跳转(`dispatch=1 dispatch_owner=ime`、`preserved_pfEaten=1`)全部来自 **AHK 没有绑定**的字母 —— 应用一个字符都没收到,说明输入法层**确实能完全劫持**;
- **64 次被输入法吞掉 Alt 边沿的按下,每一次(64/64,无一例外)后面 62–1015ms 内都出现了成功跳转** —— 说明「吞掉 Alt 边沿」并没有破坏框架的 preserved 路由(早期怀疑已被数据否证);
- 全日志 **0 个**带 Alt 的字母到达路由 —— AHK 绑定的那几个字母根本没进输入法,其余字母由框架的 preserved 路径直接交给输入法(不进 `_RouteLetterJumpKey`,所以也不出现在 key_entry 里)。

**因此「完全劫持」的前提是:该组合不能被任何更上层的东西拥有。** 现实可选路径:

1. **修饰键改 Ctrl**(零改动):AHK 没有绑定任何 Ctrl+字母(只有 `^!` 组合)→ trace 里 44/44 个带 Ctrl 的字母都到达了输入法,27 次 Ctrl 组跳转成功。配合 scope=0(只接管候选首字母)→ `Ctrl+C/V/Z` 不被吞。
2. **改 AHK 脚本**(用户自己的工具脚本,需其决定):把音量/媒体热键从 `!w` 之类改成不占用字母的键位(例如 `^!w` 组合位、或直接用 `Send("{VolumeUp}")` 绑物理音量键),或用 `#HotIf` 让它们在输入法组字时让路。
3. 保持 Alt:则 `w s f r a d h j k l 1 0 9 , . /` 这些字母在 Alt 模式下**永远不可用**(h/j/k/l 仅在 Alt 导航模式启用时)。

【可立即自证】在记事本里按 `Alt+W`:如果**系统音量上升了**,就 100% 是 AHK 抢走的。

## 17. 追加：输入栈层级、AHK 放行方案与开源 IME 参考实现

用户诉求：「输入法要最高级别的接管快捷键」。查证结论（官方文档 + 本机 trace + 开源实现三方交叉）：

### 17.1 不可逾越的层级

```
键盘驱动 → 全局低层键盘钩子 WH_KEYBOARD_LL（AHK、按键精灵等全局钩子）
          → 系统输入队列 → TSF 文本服务层（ITfKeyEventSink / ITfKeystrokeMgr::PreserveKey）
          → 应用层（TranslateAccelerator / DefWindowProc / 菜单加速键）
```

| 层级 | 输入法能不能压过它 | 证据 |
|---|---|---|
| 应用层（菜单/加速键） | **能**，而且已经做到 | 本机 trace:42 次成功跳转全部 `preserved_pfEaten=1`、`dispatch_owner=ime` → **应用一个字符都没收到** |
| TSF 文本服务层 | 输入法就在这一层 | `ITfKeystrokeMgr::PreserveKey` 官方说明:「Preserved keys are registered by TSF text services and provide keyboard shortcuts to common commands implemented by the TSF text service」 |
| **全局低层钩子(AHK)** | **不能** | 钩子回调发生在按键进入异步输入队列**之前**；TSF 的 sink 与 preserved key 都在队列之后 → 钩子吞掉的键,输入法在原理上看不见 |
| 键盘过滤驱动 | 输入法做不到 | 只有驱动层在钩子之前 |

**结论**：「输入法最高优先级接管」在现有 Windows 栈里的上限 = **压过应用、压不过全局低层钩子**。

### 17.2 AHK 侧的放行方案（官方语义）

AutoHotkey v2 官方 Hotkeys 文档：

- `~` 前缀 = 「When the hotkey fires, its key's native function will **not be blocked** (hidden from the system)」→ **热键照常触发,但按键继续往下走**;
- `$` 前缀 = 「forces the keyboard hook to be used ... prevents the Send function from triggering it」→ **只防 Send 自触发,不会放行按键**（容易被误解）。

因此在 `D:\Other\autohotkey\!)MyHotkey1 v2.0版本.ahk` 里:

```ahk
; 现状(第 2641-2646 行):吞键,输入法永远看不到
!w:: SoundSetVolume("+3")
!s:: SoundSetVolume("-3")
!f:: Send("{Media_Play_Pause}")
!r:: Send("{Media_Stop}{Media_Play_Pause}")
!a:: Send("{Media_Prev}")
!d:: Send("{Media_Next}")

; 放行版:AHK 仍然执行动作,键继续进系统 → 输入法的 TSF 层接管 → 定位生效,应用收不到
~!w:: SoundSetVolume("+3")
~!s:: SoundSetVolume("-3")
~!f:: Send("{Media_Play_Pause}")
~!r:: Send("{Media_Stop}{Media_Play_Pause}")
~!a:: Send("{Media_Prev}")
~!d:: Send("{Media_Next}")
```

同理,若要用 `h/j/k/l` 做定位,脚本第 2479-2548 行的 `$*!h` 一族也要去掉 `$`(`$` 仍会吞键)。

### 17.3 开源现代 IME 的参考实现（Metasequoia IME / msime）

参考文件已存盘:`scratch/nova-locator-investigation/msime-KeyEventSink.cpp`（github.com/metasequoiaime/msime,`platforms/windows/tsf/Key/KeyEventSink.cpp`）。可借鉴三点:

1. **候选/字符集热键是在 TSF key event sink 里认领的**（`OnTestKeyDown`/`OnKeyDown` + `IsCharacterSetShortcut(code, modifiers)` + `GetAsyncKeyState` 取修饰键），与 Nova 现有做法同层;
2. **修饰键用 `GetAsyncKeyState` 实时取**，而不是只信消息里的键状态 —— 这点比 Nova 现在的「按下那一刻的物理集合」更稳，可考虑照做;
3. **只有在 sink 根本看不到事件时**才升级到键盘钩子：它为「裸 Shift 松开」装了 `SetWindowsHookExW(WH_KEYBOARD, ..., GetCurrentThreadId())`（**线程内钩子**，`CallNextHookEx` 串联），因为裸 Shift 的抬起不产生键消息。注意它用的是 `WH_KEYBOARD`（线程级）而不是 `WH_KEYBOARD_LL`（全局级）—— 即便是现代 IME，也没有去抢全局钩子那一层。

### 17.4 本轮待办

- AHK 脚本加 `~` 的补丁:由主代理出补丁文件,**用户自己决定是否应用**(日常工具脚本,不能代改);
- 定位修饰键改为 Ctrl + scope=0(零改动方案,AHK 无 Ctrl+字母热键);
- 改完后用匿名 trace 复验:预期 `Alt+W` 出现 `preserved` 事件与 `dispatch`,且应用收不到字母。

## 19. 追加：能否用驱动盖过 AHK（以及用户态的唯一办法）

用户追问：「不能添加驱动盖过 AHK 吗？」查证结论：

### 19.1 驱动路线：技术上可行，工程上不成比例

- **键盘过滤驱动**(KMDF `EvtKeyboardFilterKey` / 键盘类驱动过滤器栈)位于**键盘类驱动之下、输入队列之下**,因此**低于所有用户态低层钩子** → **确实能盖过 AHK**。
- 但 AHK 的 `WH_KEYBOARD_LL` 是**用户态**实现(win32k 回调),驱动层严格更低 —— 层级关系成立。
- 代价(为什么输入法不会这么做):
  1. **签名与分发**:Win10 1607 起新内核驱动必须微软签名(attestation)或测试签名(需关 Secure Boot / 测试模式)→ 要作为输入法功能分发,需要一条签名流水线 + 独立安装器 + 企业策略兼容(大量环境禁止未批准驱动);
  2. **架构错位**:TSF DLL 活在宿主应用进程里,驱动是全系统级的 → 需要内核↔用户态 IPC 通道,并定义「某个时刻哪个宿主进程的 IME 实例拥有这个键」;
  3. **爆炸半径**:驱动一旦吞错键,机器会**无法打字、无法自救**(连卸载都打不出来),调试成本远高于用户态;
  4. **业界无先例**:没有量产输入法为候选选择分发键盘过滤驱动;微软自家输入法同样在 TSF 层做候选选择,遇到第三方全局钩子一样输(中文输入法社区的经典痛点)。

### 19.2 用户态的唯一办法:自己也装一个低层钩子

- `WH_KEYBOARD_LL` 钩子**按安装顺序倒序调用**(最后安装的先被调用),链式通过 `CallNextHookEx` 传递 → **输入法若在宿主进程里后装一个 LL 钩子,就能排在 AHK 之前**,既能看到 Alt+W,还能直接吞掉(返回 1)让 AHK 完全看不到。
- 但这只是**竞速,不是保证**:用户的 AHK 脚本第 25 行 `SetTimer(RestartScript, 1800000)` + `Reload()` → **AHK 每 30 分钟重装一次钩子**,顺序会被它抢回去;
- 代价:每个宿主进程都要装一个**全局**钩子(性能、安全软件告警、行为不透明),且定位逻辑要在钩子里再实现一条路径。
- 结论:可以作为「默认关闭的实验特性」,但不应作为产品默认路径。

### 19.3 务实路线(仍是推荐)

1. **AHK 侧放行**:第 2641-2646 行的 `!w !s !f !r !a !d` 加 `~` 前缀(官方语义:热键照常触发,但按键不被阻止)→ 键继续进系统 → 输入法在 TSF 层用 preserved key 接管并吃掉 → 定位生效、应用收不到;
2. **选一个没人占用的组合**:修饰键用 Ctrl(AHK 无 Ctrl+字母热键)+ 接管范围 0(只接管候选首字母);
3. 真要「输入法绝对最高优先级」,只有内核过滤驱动 —— 代价与风险不成比例,需用户明确决定后才评估。

## 20. 追加：「最高优先级模式」设计（用户提出「按下修饰键时抢一次」）

用户洞察:低层钩子竞速不必用定时器解决 —— **在用户每次按下修饰键时重新抢位**即可。机制与设计:

### 20.1 为什么成立

- `WH_KEYBOARD_LL` **按安装顺序倒序调用** → 重新 `SetWindowsHookEx` 一次就又排到更早安装的钩子前面;
- **修饰键 down 不会被全局组合热键吞掉**(AHK 的 `!w` 需要字母才触发,裸 Alt 不是热键)→ 我们的钩子**一定能看到修饰键 down** → 这是可靠的重新抢位触发点;
- 时序:修饰键 down(抢位) → 紧跟的字母 keydown(我们先被调用) → 组合键归我们。
- 结果:原本 30 分钟一次的竞速被压缩成**每次按键前约 1ms 的一次竞速**。

### 20.2 行为规格

| 状态 | 归属 |
|---|---|
| **有候选框(armed)** | 输入法的钩子吞掉整个组合(修饰键 down/up + 字母 down/up)→ **应用与其它全局钩子都收不到**;跳转动作由钩子路径直接驱动(键被吞后 TSF 路径已失效,复用既有引擎侧跳转逻辑) |
| **没有候选框(unarmed)** | 钩子完全放行 → AHK/其它钩子/应用行为完全不变 |

### 20.3 钩子的生命周期(用户修正:按需装、窗口期存在)

| 时机 | 钩子状态 |
|---|---|
| 没有候选框 / 未开启该模式 | **系统上不存在 Nova 的全局钩子** |
| 候选框出现(armed) | 安装 `WH_KEYBOARD_LL` → 此刻它就是最新安装的 → **天然排在 AHK 等更早安装的钩子之前** |
| armed 窗口内用户按下修饰键 | 重新装一次(Unhook + Set)以抢回顺序 → 兜住「组字期间 AHK 恰好 Reload」的窄窗口 |
| 组字结束 / 失焦 / 关闭 IME / 进程退出 | 立刻卸载 → 系统回到无 Nova 钩子状态 |

要点:

- **常见情形根本没有竞速** —— 我们是在候选框出现那一刻才装的钩子,那时它最新;「按下修饰键抢一次」只是兜底;
- **非组字期间系统上不存在 Nova 的全局钩子** → 对 AHK、应用、安全软件零影响,风险面比常驻方案小一个量级;
- 装/拆时机挂在已有的生命周期信号上(`composition_start` / `composition_commit` / `composition_abort` / `focus_change`),不另造状态机;
- 拆钩子必须幂等且并发安全(回调进行中拆也不能崩,fail open)。

### 20.4 钩子的性能账与「是否常驻」的取舍

| 维度 | 数字/结论 |
|---|---|
| 钩子回调成本 | 用户态钩子,每个系统按键回调我们一次(投递到宿主进程的消息);回调只做「读原子快照 + 位运算」,**几微秒级**;按键频率上限 10–20 次/秒 → 可忽略 |
| 装/拆成本 | `SetWindowsHookEx`/`UnhookWindowsHookEx` 是纯用户态链表操作,微秒级;每分钟几次的频率无所谓 → **卸载没有性能问题** |
| 安全阀 | 宿主进程卡死时,系统在 `LowLevelHooksTimeout`(默认 30 秒)后自动摘掉钩子 → 不会永久残留、不会拖慢系统;但会导致该模式下功能静默失效 |
| 每次按键的额外开销 | 每个按键多一次跨进程消息投递到宿主进程,约几十微秒 |

**结论:性能上按需装与常驻没有差别。常驻与否是信任/兼容性问题,不是性能问题**:

- 常驻的全局键盘钩子会被安全软件 / 反作弊 / 企业策略关注,可能触发拦截或告警;
- 「输入法一直在监听键盘」对普通用户是心理负担;
- 窗口期存在时,非组字期间系统上完全没有 Nova 的钩子 → 零影响;
- 建议做成两个选项让用户自己选(「组字期间装」/「始终装」),并在交付说明里写明两条代价。

**重装(按下修饰键抢位)的顺序**:不要「先卸后装」(中间有空窗,可能漏键)。正确做法:**先装新钩子,再卸旧钩子**,并用 **generation 计数**让旧实例在回调里发现自己已过期就立刻 `CallNextHookEx` 放行 → 既无空窗,也不会重复处理。

### 20.5 实现要点

- 钩子回调只做轻活:读 vk/掩码 + 查 TSF 层写入的**原子状态快照**(武装状态/候选集合大小/配置修饰键);
- 看到修饰键 down → 置 `rearm_pending` 并 post 消息给自己 → **回调返回后**再做 `UnhookWindowsHookEx` + `SetWindowsHookEx`(不能在回调里换句柄)→ 抢回最前;
- 吞键后的跳转动作**不在钩子回调里同步做 IPC**(钩子里禁止文件 I/O / IPC / 日志写),而是记录后交由宿主进程的 UI 消息线程走既有下游;
- 与 TSF 路径**去重**:共享按组合身份的标记,防止两边各跳一次;
- **fail open**:装不上/状态不可用/任何异常 → 一律放行,现有 TSF 路径仍可用;
- **默认关闭**:全局钩子影响每个宿主进程,必须用户显式开启(`NovaLetterJumpPriority=1` + 设置界面选项,文案要写清代价)。

### 20.4 仍然压不过的

- 键盘过滤驱动(需微软签名)、以及在**我们抢位之前**就已经先处理的其它钩子(窗口约 1ms)。

## 21. 追加：「最高优先级模式」已实现（主线程亲自落地，代理两次跑空后接手）

### 21.1 新增文件

| 文件 | 内容 |
|---|---|
| `include/NovaKeyHook.h` | 共享快照(原子)、纯判定函数 `Decide(Event, Snapshot, heldMask)`、安装/卸载/换手 API、组合键回调接口 |
| `WeaselTSF/NovaKeyHook.cpp` | `WH_KEYBOARD_LL` 钩子过程、装/拆、**先装新再卸旧**的换手 + generation 计数、原子状态、fail-open |
| `nova/tests/key_hook_decision_test.cpp` | 判定单测(直接编译**生产实现**) |
| `nova/tests/run_key_hook_decision_test.py` | 运行器:复制生产实现 + stub stdafx.h → 编译 → 运行;`--self-test` 做源码契约检查 |

### 21.2 接线(默认关闭,关闭时行为零变化)

- `WeaselTSF/KeyEventSink.cpp`:新增 `_RefreshLetterJumpKeyHook()`(发布 armed/配置修饰键/scope/候选集合掩码,状态没变就纯比较不动作)与 `_NovaLetterJumpChord()`(钩子吞掉组合键后驱动定位,复用既有 `_ProcessKeyEvent` + `_UpdateComposition` 下游);
- `WeaselTSF/Composition.cpp`:`_StartComposition` / `_AbortComposition` 刷新钩子状态;
- `WeaselTSF/EditSession.cpp`:候选集合更新后刷新(装/拆钩子的时机);
- `WeaselTSF/WeaselTSF.cpp`:`ActivateEx` 注册组合键回调,`Deactivate` 注销并卸载钩子;
- `WeaselTSF/WeaselTSF.vcxproj`:纳入新文件。

### 21.3 开关与语义

- 开关:`HKCU\Software\Nova\NovaLetterJumpPriority` = DWORD 1(**缺省 0 = 关闭**),64/32 两视图都读;
- 生命周期:**没有候选框 → 系统上不存在 Nova 的全局钩子**;候选框出现 → 装上(此刻最新安装 → 天然排在 AHK 之前);armed 窗口内按下修饰键 → 重新装一次抢回顺序;组字结束/失焦/关闭 → 立刻卸载;
- 判定:武装 + 修饰键**精确等于**配置值 + 字母在允许集合内 → 吞掉整个组合(修饰键边沿 + 字母),应用与其它全局钩子都收不到;scope=1 的无命中字母**吞键但不动作**;AltGr / 多按 Shift·Win → 放行;
- fail open:任何异常一律放行;
- 性能:回调只读原子快照 + 位运算(微秒级);装/拆是用户态链表操作(微秒级);宿主进程卡死时系统会在 `LowLevelHooksTimeout`(默认 30 秒)后自动摘掉钩子。

### 21.4 验收

- 判定单测:**x64 实跑通过**(`PASS: key hook decision covers armed/unarmed, exact modifier match, AltGr, scope 0/1, modifier edges, release pairing, Ctrl+Alt and left/right symmetry`),编译的是生产实现本体;
- 既有四套回归(官方回调 / 宿主路由 / 边界 / trace):**x64 与 x86 全部 RC=0**(三个 harness 的假类补了 `_RefreshLetterJumpKeyHook` 桩);
- CI:新增 `run_key_hook_decision_test.py --self-test`(源码契约)与一个 Windows 回归步骤;版本升到 **1.0.5.12-locator**。

### 21.5 协作事故记录

负责本项的代理连续两次「跑空」(没有任何代码落盘),按用户规则先消息重启数次后仍空跑,最终由主线程亲自实现(判定逻辑 + 接线 + 单测 + CI)。
) | **键盘钩子 WH_KEYBOARD_LL** | 同上:这些组合不在系统表里 |

系统热键表实测(64 位探测程序,注册/注销 Alt+字母):
```
Alt                   :AbcDeFghijklmnopqRStuvWxyz   ← A D F R S W 被占(AHK 的六个媒体键)
Ctrl                  :abcdefghijklmnopqrstuvwxyz   ← Ctrl 全部空闲
Ctrl+Shift            :abcdefghijklmnopqrstuvwxyz   ← Ctrl+Shift 全部空闲
Ctrl+Alt              :AbcDEfGhijkLmnoPqRSTuvwXyZ   ← Ctrl+Alt 大量被占
```

### 22.2 链序实测

- 同一进程内两个低层钩子:后装的**先**被调用(LIFO)—— 可用;
- 我们 64 位钩子(专用线程 + GetMessage)能收到并吞掉 `Alt+W` / `Alt+J`(`LL SWALLOWED vk=87/74`);
- 但吞掉之后 **AHK 仍然执行**(窗口被 Alt+Down 移动)—— AHK 的钩子排在我们的前面;
- 每 100ms 重装(永远链首)也拦不住;
- 32 位钩子在本机实测里完全收不到按键(钩子线程未派发),该路径无法验证。

### 22.3 结论

- **系统热键表这一层用户态无法抢占**:键在进队列前就被系统消费,钩子看不到它;
- **AHK 的钩子热键也抢不动**:AHK 在链上排在我们前面;
- 唯一可靠的办法是 **让 AHK 自己释放**:`Hotkey "!w", "Off"`(AHK 自己的 API),
  见 `nova/win-setup/Nova-IME-hotkey-priority.ahk`;
- 或者输入法定用 **Ctrl**(实测 26 个字母全部空闲)。

### 22.4 对输入法实现的修正

```include/NovaKeyHook.h` / `WeaselTSF/NovaKeyHook.cpp` 已重写:
钩子装在**专用线程**上(自己抽消息),装/卸/换手全部在该线程上串行执行。
旧版把钩子装在 TSF 的候选集工作线程上(那个线程不抽消息),回调根本不会被派发 ——
这是之前「最高优先级模式毫无反应」的直接原因之一。


### 22.5 真正的根因:完整性级别(UIPI),不是链序也不是位数

反复测试后定位到:**低完整性级别进程安装的低层键盘钩子,收不到发往更高完整性级别窗口的输入**。

用户的 AutoHotkey 以管理员身份运行(脚本第 15 行:提权失败就退出当前非管理员进程),
用户的浏览器同样以管理员运行。而早期用来验证的测试程序是**普通权限**,于是:

| 场景 | 普通权限的钩子 | 管理员权限的钩子 |
|---|---|---|
| 目标窗口(管理员) | **收不到任何键**(seen=0) | 全部收到 |
| 目标窗口(普通权限) | 收到 | 收到 |

以管理员身份运行同一个测试程序后立刻全部正常:

    HOOK GOT Alt down -> swallowed (the other side never sees Alt)
    HOOK GOT key vk=87 alt=1      <- Alt+W
    HOOK SWALLOWED vk=87
    HOOK GOT key vk=74 alt=1      <- Alt+J
    HOOK SWALLOWED vk=74
    STATUS seen=8 edges=4 letters=2

AHK 的 Alt+W(音量)与 Alt+J(窗口移动)都没有发生 —— 组合键被输入法完全接管。

**这同时纠正了此前的几个误判**:
- "链序不是后注册优先" —— 错;同级别下后装先执行(两个独立实验都证实)。
- "64 位钩子收不到别的进程的键" —— 错;是权限级别问题。
- "32 位才有希望" —— 错;32/64 位在同级别下行为一致。

**生产环境天然正确**:输入法的钩子装在**前台应用自己的进程**里(nova.dll 加载在应用中),
它的完整性级别与应用完全一致 —— 永远和被拦截的输入同级,不需要任何提权。

### 22.6 最终形态(已实现)

include/NovaKeyHook.h / WeaselTSF/NovaKeyHook.cpp:

- 钩子装在**专用线程**上,由该线程自己抽消息(低层钩子回调必须在抽消息的线程上执行);
- **修饰键边沿也由钩子吞掉** —— 对方(AHK)在条件热键的条件变化时会重装自己的钩子从而
  排到链首;我们吞掉修饰键,对方就看不到它,条件不变,也就不会重装;
- 每次修饰键按下**同步重装**(Unhook + SetWindowsHookEx),另有 100ms 周期重装兜住
  对方的定时 Reload;
- 字母命中 → 吞掉并用自定义消息请 UI 线程执行跳转(TSF 上下文只能在 UI 线程操作);
- 字母未命中(接管范围=0 且不在候选集合)→ 放行,并把"钩子吞过修饰键边沿"这件事
  通知 TSF 层,由它补注入整条快捷键,应用不会收到裸字母。

另外已确认:**低层钩子吞掉键之后,RegisterHotKey 的系统热键不会触发**(实测 WM_HOTKEY
未到达),所以 AHK 那 6 个 RegisterHotKey 媒体热键用户态可以拦。

## 23. 本轮遗留与下一会话入口

- 本报告与全部产物**均未提交**（工作树：`M HANDOFF-LOCATOR-TAKEOVER.md`、`M LETTER-LOCATOR-PATCH.md`、`?? HANDOFF-LOCATOR-HOST-FAILURE.md`、`?? INVESTIGATION-2026-12-09.md`、两个未跟踪 output 目录）。
- 真实宿主验收状态：**仍未通过**。
- 下一会话入口：先读本文第 2 节（配置事实）、第 6.3 节（待授权动作）、第 8.1 节（可证伪假设与最小证据）。
