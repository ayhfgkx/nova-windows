# 字母光标键位 · 实现与验收交接（2026-12-12）

## 当前结论

已在官方 v1.0.6 源码基线上接通插件优先实现。**这是源码与插件包交付，不是已经完整编译/安装验收的发行版。原版 1.0.6 不含新增导航桥，单装插件不能启用功能。** Windows 实现已提交并推送 `29082ea` 到 fork 功能分支；未提交真实上游 PR 或安装到本机。

用户约束：
- “能插件做的就插件做, 不能插件做的才合并到主程序pr”。
- “记得多加日志锚点, 到时候测试用.”
- “修饰键只用保留ctrl或者alt就行, 不用ctrl+alt的方案.”
- 定位单位是字母行显示的输入片段，不是中文候选词块。

## 源码及建议 PR 拆分

| 层 | 源码/交付 | 职责 |
|---|---|---|
| 插件 PR | [hook.lua](../nova-plugins/plugins/keymap-letter-cursor/hook.lua)、[manifest.yaml](../nova-plugins/plugins/keymap-letter-cursor/manifest.yaml)、[插件测试](../nova-plugins/scripts/test_letter_cursor_plugin.lua) | 字母搜索、首字母选择、循环、Ctrl/Alt/off、any/before/after、matched/all 和 hook 设置 |
| 共享宿主 PR | [导航实现](../nova-macos-upstream/nova-schema/lua/nova_navigation.lua)、[会话关联](../nova-macos-upstream/nova-schema/lua/nova_navigation_session.lua)、hooks/quanpin/tree_keys/sentences 接线 | 复用内部 raw/code 映射、对齐 LetterBreaks 分段、受控移动/焦点/刷新、快照失效与日志 |
| Windows 宿主 PR | [快照解析](include/NovaKeyCapture.h)、[旧配置迁移](include/NovaLetterCursorMigration.h)、TSF/IPC/server 接线 | 原键交给 Lua，验证并转送插件接管快照，维护修饰键所有权、回放、可选普通钩子及生命周期 |
| 分支构建配套 | [共享补丁](nova/patches/shared-navigation.patch)、[运行时暂存](nova/win-setup/stage_navigation_runtime.py)、[CI](.github/workflows/nova-installer.yml) | 固定官方 1.0.6 静态数据载体，补丁化共享 Lua，携带插件与来源回执 |

基线：Windows `ebfff516a1b22947bf555afb5b4b587796f123c7`；共享 `834ce7de64f49086585a72f4ec306c12dda0a91a`；插件 `ca466f336d9fbe7509aa6feacc4a0a79ce0cb88e`。Windows 已有合并提交 `c87b973`，本轮 Windows 实现提交为 `29082ea`，共享与插件独立工作树仍保留未提交改动；Windows 提交已携带共享补丁和密封插件。旧 stash 保持不动。

官方 Vim 插件提供静态键位映射；动态按字母查找使用 hook，复用相同的“插件决定行为、宿主执行动作”边界。主程序不再在 `rime_api->process_key` 前调用旧 `HandleLetterJump`；目标掩码和落点均来自插件。旧原生定位头文件/历史测试不代表新生产路径，准备真实上游 PR 时应按上述范围选取，不能把整个历史分支差异不加区分地提交。

## 行为和安全边界

默认 Ctrl、before、matched，普通钩子关闭。仅 ctrl/alt/off，不支持 Ctrl+Alt；组合掩码 12 在插件和宿主解析中拒绝。旧配置 12 迁为 off，显式 TSV 值优先；禁用插件不创建迁移文件，不迁移管理员选项。

若真实字母行是 `ni | hc | abc`：A 在 before 到 raw=4，在 after 到 7，在 any 到 5；before/after 不匹配 abc 内部 B/C。自然码实测该原串是 `ni | hcabc`，因此 A 不作为首字母命中；不能用固定 fixture 取代真实引擎分段。

受控桥接口及协议见 [宿主 API 说明](../nova-plugins/docs/letter-cursor-host-api.md)。ctx 保持只读；插件无任意 set_property/process_key/系统钩子/进程权限，不可修改输入或候选。导航请求在回调成功退出沙盒后执行，失败丢弃，成功只刷新一次并消费原键。跨组件使用宿主私有会话 token，不依赖 Context userdata 相等。

接管快照绑定输入和树，输入/树变化、commit、空输入、ASCII、异常/禁用/卸载及 Windows 失焦会清理；缺失或损坏快照默认不接管。UI 关闭也传输控制快照。普通钩子必须由插件显式启用；管理员助手未接线，不显示虚假的生效选项，不承诺压过所有应用/系统/高权限快捷键。

aux/typo 的候选保护与 add_alts 拒绝逻辑保留；作者关于 aux/typo“增强插件什么都不做”的规范是否覆盖显式主动导航，仍须上游维护者确认，不宣称已经获准。

## 验证结果

| 验证 | 结果与限制 |
|---|---|
| 当前参数化真实 DLL + GPT-2 + 工作区 Lua + Windows 随包插件 | **6157 checks / 0 failures**；自然码、小鹤、全拼；模型 ready=1；验证实际 Lua 加载路径 |
| 插件/导航/导航事务回归 | 122 / 143 / 12 项通过 |
| 官方 hooks/sessions/hotkeys/learning/layout 回归 | 89 / 23 / 94 / 147 / 866 项通过 |
| Windows 模拟路由及编译 | ordinary/route/boundary/hook 的 x64/x86 基线通过；6 个 TSF 生产编译单元双架构语法检查通过 |
| 协议/迁移 | 严格解析及生产 hook Decide 测试通过；迁移 x64/x86 各 50 项 |
| stage fixture | 17 项通过（新增 CRLF 载体的来源回执/精确复制和幂等验证；来源、哈希、拒绝错误输入、保护模型/字典） |
| installer-data fixture | 14 项执行，3 项按 Windows 条件跳过，其余通过；新增 codes.tsv 原样验证/错误哈希及歧义 manifest 拒绝，安装数据只读 --check 通过 |
| 日志回归 | 修复旧原生配置抽取 fixture，生产路由抽取后的匿名字段白名单/开关 x64、x86 均编译运行通过 |
| D2D 既有合并残留 | 清理重复 InitDirect2D/Reset/debug 初始化，恢复释放前 loader-lock 守卫；源码契约及生产 d2d.cpp 双架构语法编译通过（有既有警告）；运行时 harness x64 编译通过但启动被 WinError 5 拒绝，未运行，不绕过 |
| 插件密封及字节一致性 | 官方 checker 通过，插件源码与 Windows 随包副本逐文件 SHA256 相同；定向 -text 属性防止 Git 改写密封字节 |
| 最终独立离线 stage | **提权后通过**：真实固定版本隔离 checkout，两次 stage，29 Lua/3 插件文件；回执字节及写入元数据幂等，模型/字典哨兵保留，原安装 Lua 哈希/写入元数据未变（atime 因读取变化） |
| 完整 Windows/安装/UI | **验收进行中**：CI 48984315396 已通过 source-tests、正式数据准备、x64 TSF/边界/D2D/钩子回归，首轮完整编译因带后缀安装包版本被传入数字运行时版本检查而失败；已分离 NOVA_APP_VERSION=1.0.6.1 与包名，补批处理覆盖/回退测试，待重新CI；引擎/打包/安装/UI 未通过 |

最终真实引擎证据：[stdout](build/letter-cursor-plugin-engine/run-20261212-214919-114061/stdout.log)、[运行时哈希](build/letter-cursor-plugin-engine/run-20261212-214919-114061/runtime-sha256.json)、[Lua 哈希](build/letter-cursor-plugin-engine/run-20261212-214919-114061/current-lua-sha256.json)。安装目录只作读取；runner 校验 DLL 哈希及数据文件大小/写入时间不变，不宣称所有 NTFS 元数据不变（读取可更新 atime）。

离线 stage 最新通过证据：[验收汇总](build/stage-final/evidence-20261212-220848-718619/summary.json)。第一次获准执行后在工作区 CRLF 与隔离 checkout LF 的逐字节比较处失败；修正为仅源码比较允许 CRLF→LF，仍记录原始哈希，暂存对隔离源码、密封插件及回执均逐字节验证，随后再次获准执行并通过两次幂等。CI 在两套 checkout 之前固定 core.autocrlf=false。旧权限失败记录仍保留为历史，不代表当前 stage 状态。本验收以已安装数据的 Lua 副本作载体及模型/字典哨兵，不等于已验证正式安装器的抽取、完整模型复制或完整主程序构建。变异测试早轮 x64 拒绝 11 个突变，后续被 WinError 5 中断；不声称完整最终变异矩阵通过。

本轮最终检查额外修复了旧合并的 [D2D 残留](WeaselUI/d2d.cpp) 和 [对应契约](nova/tests/run_d2d_lifetime_test.py)，这属于历史分支稳定性修复，应与最小导航宿主 PR 分开。数据准备及 [安装烟测](nova/tests/installer_smoke.ps1) 已改为正式 1.0.6 的 codes.tsv 名称，normalizer 仍兼容旧 aux.tsv→_aux.tsv，且不重写 manifest。独立复核子代理多次异常结束，除已确认并修复的辅助码准备问题外，不将其余未完成复核算成独立审核通过；最终差异由主代理审阅。

## 远端构建及上游同步范围

用户已选择 CI，运行：[48984315396](https://github.com/ayhfgkx/nova-windows/actions/runs/48984315396)，对应 Windows SHA `29082eae1758e2d350e8bb269ac93dcd74c225d6`。仓库由 hhuimie 迁至 ayhfgkx，旧 origin 重定向推送成功，用户名变化没有阻碍源码检出或数据准备。不要用此前 1.0.5.16 的绿色记录代替本次结果。

用户再次指出应先同步上游，已纠正出包顺序：在正式 v1.0.6 标签 `ebfff51`（历史合并 `c87b973`）之上，合入最新 upstream/nova `bf28279dbc2d22ad2af0d359e820367a8be47669` 的 3 个提交（README、53 文件统一格式、官方 CI 插件门禁）。唯一显式冲突为 NovaData 的 key_capture 字段与上游换行重叠，保留字段并采用上游格式；其余自动合并后复核。严格 ordinary callback 对拍基线改为这个完整 SHA，未放宽比较。使用上游 clang-format 18.1.8 校正本地增量，完整既有 lint 范围 dry-run 通过；合并后数据15项（3跳过）、stage17项、全部源码门禁通过，ordinary/route/boundary/trace 双架构编译运行及五个TSF生产单元+D2D双架构语法检查通过。完整构建/安装/UI须等待同步后新CI，不沿用旧基线绿灯。fork 首页默认分支与功能分支不能混为一谈；共享Lua仍固定正式1.0.6对应834ce7d加导航补丁。

实际暂存产物接已装 Rime DLL/GPT-2 的追加验收为 **6157 / 0**，证据 [stdout](build/letter-cursor-plugin-engine/run-20261212-221016-242691/stdout.log)。

## 重现核心测试

在 Windows 源码根目录运行（只写 build 隔离目录，勿改为真实 AppData）：

```powershell
python -X utf8 -B nova/tests/run_letter_cursor_plugin_engine.py --installed "C:/Program Files/Nova/nova-1.0.6.99" --data "C:/Program Files/Nova/nova-1.0.6.99/data" --lua-dir ../nova-macos-upstream/nova-schema/lua --plugin-dir nova/plugins/keymap-letter-cursor
python -X utf8 -B nova/tests/run_stage_navigation_runtime_tests.py
python -X utf8 -B nova/tests/run_installer_data_tests.py
git -c core.whitespace=cr-at-eol diff --check
```

打包必须使用约定的 `nova-build/nova-windows` 与同级 `nova-macos`；prepare 校验官方静态数据安装器 SHA256 `6b20a709560855a384a13e47126c9c9556d51b39d0ac5a00ecd8b788cd718573`，只抽取数据，再应用共享补丁并校验插件。共享补丁 SHA256 为 `88800c7f0213616230cd036a57161f2a7fb4cb71effd7b5d51f9968099688e6d`。构建目标 `1.0.6.1-letter-cursor` / ViVersion `1.0.6.1` 是验收版本，不是已发布版本。

## 日志与下一轮实机验收

HKCU `Software/Nova` 的 DWORD `NovaLetterJumpTrace=1` 开日志，默认关闭；Windows 开关缓存最多 3 秒，Lua 会话需切换/刷新设置下发 `nova_navigation_trace=1`。TSF 写 `%TEMP%/rime.nova/nova_letter_trace.log`，目录不存在则不创建不写；Lua 通过 Rime INFO 日志搜索 `nova_navigation`。

关键链：`capture_requested/published` → Windows `capture_received` → `key_route_dispatch` → `target_selected/navigation_requested` → `navigation_applied` 或 `move.apply`；未命中看 `target_miss/key_route_miss/key_route_replay`，关闭/失焦看 `capture_cleared/hook_disarm`。字段受白名单约束，不记录原始输入或候选正文；测试专用日志可包含固定 fixture 文本，不应混作生产隐私策略。

后续验收重点：编译完整 server/IPC/TSF；在一次性 hosted runner 上执行安装和设置持久化烟测；真实应用逐测左右 Ctrl/Alt、未命中完整回放、按住切换窗口、禁用/卸载/ASCII/提交、普通钩子开关；高权限和其他热键冲突单独记录，不给绝对优先级保证。

## 可交付文件

[插件包](output/keymap-letter-cursor-1.0.0.novaplugin) 已生成并密封；hook/README payload 与源码逐字节一致，官方 pack 会把 manifest 的 CRLF 正规化为 LF（声明值与 files 哈希不变），**仅适用于带此导航桥的宿主，不是完整安装器**。不为安装原版 1.0.6 的用户推荐直接装包。完整补丁安装器、远端 CI 运行结果及上游接受均尚未取得。
