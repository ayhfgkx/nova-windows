# 字母光标键位 · 实现与验收交接（2026-12-12）

## 当前结论

用户已安装基础版并反馈“我测试了好像初步没什么问题”，随后要求接通管理员助手，并按官方方式拆分分发：主程序不捆绑字母定位插件，插件独立编译以便向 plugins 仓库提交 PR。宿主保留受控导航/捕获和显式授权助手，插件拥有行为及设置。三个上游已先同步，独立插件已提交至个人 fork，新的 `1.0.6.3-letter-cursor` 分发接线与本地测试已完成，**CI 已全绿并完成独立核验，可交付。** 宿主 `785c306` 的 [49095101495](https://github.com/ayhfgkx/nova-windows/actions/runs/49095101495) 三个 job 全部 success，medium 探针 x64/x86 双架构 `medium_probe_verified=true`，独立核验 `VERIFICATION.json` 状态 `passed`。 旧捆绑 `1.0.6.2` 的 [49063310090](https://github.com/ayhfgkx/nova-windows/actions/runs/49063310090) 在中权限测试进程启动处失败，不能沿用其构建/新装通过记录替代新版验收。真实 UAC/AHK 竞争须另实机确认；原版 1.0.6 无导航桥，单装插件不能启用。尚无上游 PR 或正式发布。

用户约束：
- “能插件做的就插件做, 不能插件做的才合并到主程序pr”。
- “记得多加日志锚点, 到时候测试用.”
- “修饰键只用保留ctrl或者alt就行, 不用ctrl+alt的方案.”
- 定位单位是字母行显示的输入片段，不是中文候选词块。
- “我想和官方一样了, 官方主程序就不直接打包字母定位插件了, 插件单独编译, 后面方便pr到plugins仓库”。
- “记得先同步上游解决潜在冲突”。

## 源码及建议 PR 拆分

| 层 | 源码/交付 | 职责 |
|---|---|---|
| 插件 PR | [hook.lua](../nova-plugins/plugins/keymap-letter-cursor/hook.lua)、[manifest.yaml](../nova-plugins/plugins/keymap-letter-cursor/manifest.yaml)、[插件测试](../nova-plugins/scripts/test_letter_cursor_plugin.lua) | 字母搜索、首字母选择、循环、Ctrl/Alt/off、any/before/after、matched/all 和 hook 设置 |
| 共享宿主 PR | [导航实现](../nova-macos-upstream/nova-schema/lua/nova_navigation.lua)、[会话关联](../nova-macos-upstream/nova-schema/lua/nova_navigation_session.lua)、hooks/quanpin/tree_keys/sentences 接线 | 复用内部 raw/code 映射、对齐 LetterBreaks 分段、受控移动/焦点/刷新、快照失效与日志 |
| Windows 宿主 PR | [快照解析](include/NovaKeyCapture.h)、[旧配置迁移](include/NovaLetterCursorMigration.h)、TSF/IPC/server 接线 | 原键交给 Lua，验证并转送插件接管快照，维护修饰键所有权、回放、可选普通钩子及生命周期 |
| 分支构建配套 | [共享补丁](nova/patches/shared-navigation.patch)、[运行时暂存](nova/win-setup/stage_navigation_runtime.py)、[CI](.github/workflows/nova-installer.yml) | 固定官方 1.0.6 静态数据载体，补丁化最新共享 Lua；宿主不携带字母插件，CI 独立构建插件并真实导入验收 |

当前上游：Windows `2b5859d49cb65b7dcb2f3db5a4c54776d6c47627`（本轮重新 fetch，behind=0），plugins `8e06dc64b06aec1645dc00013c6180a691dea7a2`（先快进同步，无冲突），共享 `4af06f5d864857d03e3358f6442782ea8d57ba07`（8 新提交）。共享导航先保存 `97f1482` 再合并，feature `fcbe28ff511234a2dac791eae37c4487e1c44f74`；唯一 tree_keys 导出冲突同时保留 clear_clause 与 set_cursor/navigation_enabled。独立插件提交 `a94f7a9c909873824003e0a08ef1d8ec24e6d3aa` 已推个人 fork 功能分支，未发正式 PR。主仓的插件源码/旧包副本已移除，旧 stash 未动。

官方 Vim 插件提供静态键位映射；动态按字母查找使用 hook，复用相同的“插件决定行为、宿主执行动作”边界。主程序不再在 `rime_api->process_key` 前调用旧 `HandleLetterJump`；目标掩码和落点均来自插件。旧原生定位头文件/历史测试不代表新生产路径，准备真实上游 PR 时应按上述范围选取，不能把整个历史分支差异不加区分地提交。

## 2026-12-13 独立分发与最新上游追加验收

- 主程序、plugins、共享Lua均先fetch同步：Windows无落后；plugins快进无冲突；共享唯一tree_keys导出冲突已解决。
- 合并共享4af06f5与独立插件后的真实Rime/GPT-2为 **6402 checks / 0 failures**；[stdout](<build/letter-cursor-plugin-engine/run-20261213-115646-431750/stdout.log>)，读取已安装DLL/数据，写入仅隔离用户fixture。
- 合并后14组共享Lua回归通过；额外test-learned第489排序断言失败已在纯上游4af06f5同值复现，非导航回归；test-rmb-uppercase因跨checkout fixture路径被runner拒绝，未绕过，均不列PASS。
- 独立包已推个人fork的feat/letter-cursor-v106，未创建PR。新CI中插件包单独job构建/上传，不并入宿主安装器。
- 提交前重新fetch三个官方上游，Windows/plugins/shared均behind=0。新增真实导入检查保留fresh、自有窗口、manifest/idle/目标详情与逐文件hash；市场回调会覆盖状态文案，故文案只作诊断，不是完成条件。源契约9项及PowerShell AST通过。

## 行为和安全边界

默认 Ctrl、before、matched，普通钩子关闭。仅 ctrl/alt/off，不支持 Ctrl+Alt；组合掩码 12 在插件和宿主解析中拒绝。旧配置 12 迁为 off，显式 TSV 值优先；禁用插件不创建迁移文件，不迁移管理员选项。

若真实字母行是 `ni | hc | abc`：A 在 before 到 raw=4，在 after 到 7，在 any 到 5；before/after 不匹配 abc 内部 B/C。自然码实测该原串是 `ni | hcabc`，因此 A 不作为首字母命中；不能用固定 fixture 取代真实引擎分段。

受控桥接口及协议见 [宿主 API 说明](../nova-plugins/docs/letter-cursor-host-api.md)。ctx 保持只读；插件无任意 set_property/process_key/系统钩子/进程权限，不可修改输入或候选。导航请求在回调成功退出沙盒后执行，失败丢弃，成功只刷新一次并消费原键。跨组件使用宿主私有会话 token，不依赖 Context userdata 相等。

接管快照绑定输入和树，输入/树变化、commit、空输入、ASCII、异常/禁用/卸载及 Windows 失焦会清理；缺失或损坏快照默认不接管。UI 关闭也传输控制快照。普通钩子必须由插件显式启用；不开钩子仍可通过 TSF 定位，无热键冲突时开关表现可相同。新管理员助手仅设置 UI 显式授权启动，TSF 不自动弹 UAC，取消回退、关闭停止；只有 helper 确认安装钩子才进入 ready，否则保留普通钩子。当前开发状态不等于已验收，不承诺压过所有应用/系统/高权限快捷键。

aux/typo 的候选保护与 add_alts 拒绝逻辑保留；作者关于 aux/typo“增强插件什么都不做”的规范是否覆盖显式主动导航，仍须上游维护者确认，不宣称已经获准。

## 管理员助手接线（2026-12-13）

- 宿主助手为 [NovaKeyHookHost.exe 的源码](nova/hookhost/hook_host.cpp)，随主程序安装，不在插件包内。用户在插件设置先开普通钩子、再开“捕获高权限热键”，才会显式请求 UAC；取消回退。关高权限、关普通钩子或禁用插件均停止助手。重启后不自动提权，需在设置里关再开重新授权。
- [客户端及协议](include/NovaKeyHookHost.h) 使用仅本机、同 SID/会话的命名管道。内核提供真实 caller/server PID；再核对进程创建时间、安装根、前台窗口/编辑焦点和系统 nova.dll。已弃用不能认证发送方的 WM_COPYDATA 入口。
- 捕获需当前 TSF 上下文授权，matched+空目标不得武装；快照 250ms 刷新，1s 到期撤销，失焦/安全桌面/退出清理。按键匹配、模式及循环仍由插件决定；助手不执行命令、不提供任意输入注入、不记录键值。首次 ARM 等提交确认后才报告 ready；授权 STOP 不因回执超时失效。
- 本地真实 MSVC x64/x86 编译并执行 helper 共享生产 kernel、自检、14 项注册表视图验证；抽取生产 TSF 的 104 项断言和设置 UI 的 13 场景均通过。新真实 Rime/GPT-2 链为 **6394 checks / 0 failures**，插件 Lua 123 断言；[引擎证据](build/letter-cursor-plugin-engine/run-20261213-093515-563783/stdout.log)。新增生产通信 glue 抽取回归在 x64/x86 各 40 项通过，覆盖最终回执读取后断管、ACK/期限失败、精确 epoch 回收与不可撤销 STOP；client receipt 顺序另有源码契约。模拟 OS 边界不替代真实 IPC、UAC 或物理键盘验收。
- 2026-12-13 再次 fetch 后发现上游新增暂存标点失焦提交与中文词库 ID 修复，已合入 upstream/nova **2b5859d49cb65b7dcb2f3db5a4c54776d6c47627**，合并 **92a4770debce8616ce73ad7e96ef5e4fc5ed547e**。完整头文件换行冲突保留本地导航/助手字段并补齐上游三个方法；ordinary callback 基线同步，trace fixture 增加新 _LeaveComposition 边界。首次CI后再fetch仍behind=0。
- 首次CI [49061423739](https://github.com/ayhfgkx/nova-windows/actions/runs/49061423739) 在降IL失败：CreateRestrictedToken沿用源句柄权限，缺TOKEN_ADJUST_DEFAULT/ASSIGN_PRIMARY；fixture补齐后，最新旧版CI [49063310090](https://github.com/ayhfgkx/nova-windows/actions/runs/49063310090) 已过降IL，但在spawn_real_medium_probe_or_fail_unavailable失败（catch时Win32=5，不能断言原始API错误根因）。
- 本次只改fixture：自己的restricted primary路线用CreateProcessAsUserW，linked UAC token仍用WithTokenW；按路线强检caller quota/impersonate privilege的BOOL及NOT_ALL_ASSIGNED，传实际Unicode环境，立即保存失败错误并记spawn API/privilege状态。仍强制子进程真实medium且非elevated、helper身份及只读RPC，无skip、无ACL放宽。纯源码契约5项通过，MSVC /W4 /WX x64/x86编译和--self-test均exit0；[日志](<build/medium-spawn-verify.log>)。这不证明live spawn或中权限ARM，实际spawn待新CI。

## 验证结果

| 验证 | 结果与限制 |
|---|---|
| 当前参数化真实 DLL + GPT-2 + 工作区 Lua + Windows 随包插件 | **6157 checks / 0 failures**；自然码、小鹤、全拼；模型 ready=1；验证实际 Lua 加载路径 |
| 插件/导航/导航事务回归 | 122 / 143 / 12 项通过 |
| 官方 hooks/sessions/hotkeys/learning/layout 回归 | 89 / 23 / 94 / 147 / 866 项通过 |
| Windows 模拟路由及编译 | ordinary/route/boundary/hook 的 x64/x86 基线通过；6 个 TSF 生产编译单元双架构语法检查通过 |
| 协议/迁移 | 严格解析及生产 hook Decide 测试通过；迁移 x64/x86 各 50 项 |
| stage fixture | 新版24项通过；仅shared/data/patch接口，旧plugin参数/receipt拒绝，载体已有该插件（含大小写及空目录）写入前拒绝，精确复制/幂等/数据保护保留 |
| installer-data fixture | 新版17项，Windows本地3项条件跳过，其余通过；新增主仓无插件源码/包、prepare/package无plugin输入、CI独立包及真实导入契约 |
| 日志回归 | 修复旧原生配置抽取 fixture，生产路由抽取后的匿名字段白名单/开关 x64、x86 均编译运行通过 |
| D2D 既有合并残留 | 清理重复 InitDirect2D/Reset/debug 初始化，恢复释放前 loader-lock 守卫；源码契约及生产 d2d.cpp 双架构语法编译通过（有既有警告）；运行时 harness x64 编译通过但启动被 WinError 5 拒绝，未运行，不绕过 |
| 独立插件包 | 官方39个例子/插件checker、37市场registry checker及独立包测试通过；原33个dist SHA不变，新增包精确3文件，无exe/dll；Lua123通过。包SHA256 19f8a701fa2205d50f6b61f788e31484908ce5a184e8d40bf6fcccffadee87f4（5261 bytes） |
| 最终独立离线 stage | **提权后通过**：真实固定版本隔离 checkout，两次 stage，29 Lua/3 插件文件；回执字节及写入元数据幂等，模型/字典哨兵保留，原安装 Lua 哈希/写入元数据未变（atime 因读取变化） |
| 完整 Windows/安装/UI（基础版） | 同步后 `92df338` 的 CI `48986598505` 全部通过，数字 APP/VI 与包展示标签分离修复已验收；这不是新管理员助手的验收结果 |
| 新管理员助手 | 本地x64/x86 kernel/协议自检、TSF104/UI13/transport40通过；两轮旧版CI build/新装通过但实装IPC先后卡降IL和spawn，x86 IPC/UI未执行。当前fixture路线/环境/即时错误已修，新版未捆绑CI必须完整跑通；不跳过medium |

最终真实引擎证据：[stdout](build/letter-cursor-plugin-engine/run-20261212-214919-114061/stdout.log)、[运行时哈希](build/letter-cursor-plugin-engine/run-20261212-214919-114061/runtime-sha256.json)、[Lua 哈希](build/letter-cursor-plugin-engine/run-20261212-214919-114061/current-lua-sha256.json)。安装目录只作读取；runner 校验 DLL 哈希及数据文件大小/写入时间不变，不宣称所有 NTFS 元数据不变（读取可更新 atime）。

离线 stage 最新通过证据：[验收汇总](build/stage-final/evidence-20261212-220848-718619/summary.json)。第一次获准执行后在工作区 CRLF 与隔离 checkout LF 的逐字节比较处失败；修正为仅源码比较允许 CRLF→LF，仍记录原始哈希，暂存对隔离源码、密封插件及回执均逐字节验证，随后再次获准执行并通过两次幂等。CI 在两套 checkout 之前固定 core.autocrlf=false。旧权限失败记录仍保留为历史，不代表当前 stage 状态。本验收以已安装数据的 Lua 副本作载体及模型/字典哨兵，不等于已验证正式安装器的抽取、完整模型复制或完整主程序构建。变异测试早轮 x64 拒绝 11 个突变，后续被 WinError 5 中断；不声称完整最终变异矩阵通过。

本轮最终检查额外修复了旧合并的 [D2D 残留](WeaselUI/d2d.cpp) 和 [对应契约](nova/tests/run_d2d_lifetime_test.py)，这属于历史分支稳定性修复，应与最小导航宿主 PR 分开。数据准备及 [安装烟测](nova/tests/installer_smoke.ps1) 已改为正式 1.0.6 的 codes.tsv 名称，normalizer 仍兼容旧 aux.tsv→_aux.tsv，且不重写 manifest。独立复核子代理多次异常结束，除已确认并修复的辅助码准备问题外，不将其余未完成复核算成独立审核通过；最终差异由主代理审阅。

## 远端构建及上游同步范围

用户已选择 CI，运行：[48984315396](https://github.com/ayhfgkx/nova-windows/actions/runs/48984315396)，对应 Windows SHA `29082eae1758e2d350e8bb269ac93dcd74c225d6`。仓库由 hhuimie 迁至 ayhfgkx，旧 origin 重定向推送成功，用户名变化没有阻碍源码检出或数据准备。不要用此前 1.0.5.16 的绿色记录代替本次结果。

用户再次指出应先同步上游，已纠正出包顺序：在正式 v1.0.6 标签 `ebfff51`（历史合并 `c87b973`）之上，合入最新 upstream/nova `bf28279dbc2d22ad2af0d359e820367a8be47669` 的 3 个提交（README、53 文件统一格式、官方 CI 插件门禁）。唯一显式冲突为 NovaData 的 key_capture 字段与上游换行重叠，保留字段并采用上游格式；其余自动合并后复核。严格 ordinary callback 对拍基线改为这个完整 SHA，未放宽比较。使用上游 clang-format 18.1.8 校正本地增量，完整既有 lint 范围 dry-run 通过；合并后数据15项（3跳过）、stage17项、全部源码门禁通过，ordinary/route/boundary/trace 双架构编译运行及五个TSF生产单元+D2D双架构语法检查通过。该同步合并的完整构建/安装/UI后来由 `92df338` 的 CI `48986598505` 全部通过；新增助手必须再跑新的 CI，不沿用基础版绿灯。fork 首页默认分支与功能分支不能混为一谈；共享Lua仍固定正式1.0.6对应834ce7d加导航补丁。

实际暂存产物接已装 Rime DLL/GPT-2 的追加验收为 **6157 / 0**，证据 [stdout](build/letter-cursor-plugin-engine/run-20261212-221016-242691/stdout.log)。

## 重现核心测试

在 Windows 源码根目录运行（只写 build 隔离目录，勿改为真实 AppData）：

```powershell
python -X utf8 -B nova/tests/run_letter_cursor_plugin_engine.py --installed "C:/Program Files/Nova/nova-1.0.6.99" --data "C:/Program Files/Nova/nova-1.0.6.99/data" --lua-dir ../nova-macos-upstream/nova-schema/lua --plugin-dir ../nova-plugins/plugins/keymap-letter-cursor
python -X utf8 -B nova/tests/run_stage_navigation_runtime_tests.py
python -X utf8 -B nova/tests/run_installer_data_tests.py
git -c core.whitespace=cr-at-eol diff --check
```

打包使用约定的 nova-build/nova-windows 与同级 nova-macos；prepare 校验官方静态数据载体安装器 SHA256 6b20a709560855a384a13e47126c9c9556d51b39d0ac5a00ecd8b788cd718573，只抽取静态数据，再应用基于4af06f5的共享补丁（SHA256 1a00b608c867a465037f4ff86e9154b047ba0913a5e1af7e31b953cbb063e99b）。宿主构建不接受plugin输入，不带字母插件源/包；插件job单独checkout已固定SHA的plugins仓库，按官方registry生成的独立包上传，Windows验收只解包给隔离引擎并通过真实插件中心导入用户目录。新分发版为 1.0.6.3-letter-cursor / APP/ViVersion 1.0.6.3，区别旧捆绑1.0.6.2；仍是未发布验收版。

## 日志与下一轮实机验收

HKCU `Software/Nova` 的 DWORD `NovaLetterJumpTrace=1` 开日志，默认关闭；Windows 开关缓存最多 3 秒，Lua 会话需切换/刷新设置下发 `nova_navigation_trace=1`。TSF 写 `%TEMP%/rime.nova/nova_letter_trace.log`，目录不存在则不创建不写；Lua 通过 Rime INFO 日志搜索 `nova_navigation`。

关键链：`capture_requested/published` → Windows `capture_received` → `key_route_dispatch` → `target_selected/navigation_requested` → `navigation_applied` 或 `move.apply`；未命中看 `target_miss/key_route_miss/key_route_replay`，关闭/失焦看 `capture_cleared/hook_disarm`。管理员助手就绪迁移看 `elevated_ready/elevated_unavailable/elevated_disarm`，只在相应迁移时记录；普通钩子与助手共用 `dispatch_phase=Hook`，单凭 Hook 不足以证明走了管理员助手。`miss_reinject` 表示拦原键以补送完整快捷键，不等于无条件吞键；回放日志也不能证明应用实际收到。Windows 字段受白名单约束，不记录具体字母、原始输入或候选正文；测试专用日志可包含固定 fixture 文本，不应混作生产隐私策略。

启用步骤：先安装宿主，再通过插件中心“导入”或拖入独立 .novaplugin 包（不是只安装宿主就默认有插件）。托盘“插件…” → 插件中心“已安装” → “字母光标键位” → “插件设置”。先启用插件并勾选“启用普通窗口按键钩子”，再勾选“捕获高权限热键”，确认 UAC。成功提示“已授权助手；仅在有效组字期间请求捕获，不代表当前已捕获。”取消高权限、取消普通钩子或停用插件会停止助手；“修饰键：关闭”只撤销捕获请求，不能当作助手进程退出的证明。重启后若复选框仍开着，应先关再开以重新授权。遇“无法确认助手已停止”或“关闭设置未能保存”须保留提示并人工复核。

本轮 CI 负责完整构建、一次性安装、真实 RPC/lease 与设置持久化；真实键盘仍按下列六项验收，不给绝对优先级保证：

1. 管理员 AHK 配冲突快捷键，普通与管理员编辑器内分别测命中只跳转、不触发 AHK；AHK Reload/重装钩子后，重新按下修饰键复测。结束组字后应用快捷键恢复。
2. 左右 Ctrl/Alt 以及双侧同时按住依次松开；不残留修饰键、不误弹 Alt 菜单；额外 Shift/Win、Ctrl+Alt/AltGr 不误当纯修饰键定位。
3. “仅命中字母”的非命中组合完整交还一次，无裸字母、重复或卡键；“全部字母”下非命中不触发应用。
4. 按住组合键切 Ctrl/Alt、范围、关闭捕获或停用插件；旧重复/松开不误派发，全部松开后新按下服从新设置。
5. 按住切窗口、失焦、提交/取消/ASCII；不跨窗口沿用捕获，回原窗口重新组字恢复。
6. UAC 取消后复选框回退且无助手遗留；重启不自动提权，关→开重新授权；关闭确认正常停止提示。

## 可交付文件

独立插件位于 [keymap-letter-cursor.novaplugin](<../nova-plugins/dist/keymap-letter-cursor.novaplugin>)，源码/manifest/registry与官方确定性ZIP测试通过；包内只有manifest、README、hook，不含助手exe/dll。主仓旧包及插件源码副本已删除。最终交付须提供不带插件的宿主安装器与独立插件包，以及各自来源清单/校验和；必须等待新分发版CI的未捆绑安装检查、真实独立导入、IPC及设置回执，不能沿用旧捆绑CI。插件依赖带导航桥的宿主，原版1.0.6不支持；尚无上游PR或正式发布。

## 2026-12-13 验收结论与 medium 子进程根因

宿主提交 `785c306e3857d404f29d040e121760c7a272443f`（个人分支 `feat/letter-jump-upstream`）。

此前三次 hosted 运行（49086927332、49089460998、49090464803）都失败在同一处：
medium 子进程被 `CreateProcessAsUserW` 成功创建后 4ms 内死于 `0xC0000142`（STATUS_DLL_INIT_FAILED）。

根因：夹具用 `CREATE_NO_WINDOW` 启动子进程，而子进程是 console 子系统程序，
内核会为它启动 `conhost.exe`；受限 medium 令牌拉不起 conhost，于是子进程在 DLL
初始化阶段就死了。**与默认 DACL 无关，也与 LUA_TOKEN 无关**——在提权本机上用
真实夹具与真实令牌构造实测：

    flags=nowin    child_exit=3221225794 (0xC0000142)
    flags=inherit  child_exit=0  （子进程启动并通过 hosted 身份校验）
    flags=detached child_exit=0

修复：`nova/tests/hook_host_ipc_test.cpp` 改用 `DETACHED_PROCESS | CREATE_UNICODE_ENVIRONMENT`。
令牌构造、DACL、helper 身份校验与只读 RPC 全部未改，未放宽任何生产授权。

验收结果（[49095101495](https://github.com/ayhfgkx/nova-windows/actions/runs/49095101495)）：

- 安装包 SHA256 `2b2350b6c6d9d1fbab5bdd3f5d0dd1e64fef8a87dd520f8a71cffbc5f5371c1c`
- 独立插件 SHA256 `19f8a701fa2205d50f6b61f788e31484908ce5a184e8d40bf6fcccffadee87f4`（5,261 字节）
- 安装器内不含字母插件（`letter_cursor_plugin_bundled=false`），9 个原生二进制、97 个数据文件
- x64/x86 IPC 各 149 项检查、29 项拒绝检查、15 项生命周期检查，medium 只读 RPC 通过
- 设置 UI 244 项检查；未触发 UAC 弹窗；无自启项；服务可停止；注册表根一致
- 共享 Lua 29 个文件与合并提交 `3ba0dd8` 逐字节一致

仍需实机确认：UAC 确认与取消、管理员 AHK 竞争、按住组合键与焦点/设置切换、
未命中快捷键回放、升级/注销/重启/卸载、多显示器与 DPI。
