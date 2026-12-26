# Chestflow for LeviLauncher (Android)

基于 LeviLauncher Android Mod Template 的箱子整理 Mod（内部 ID `chestflow`）。
目标版本 `1.26.*`，构建产物为 `.levipack`。

## 附近箱子整理

新配置默认使用 `collect_shared`。已有配置可在 `rules.json` 中将 `strategy` 改为 `collect_shared`。当前打开的箱子是目标箱，也参与统计。适配器负责按玩家位置扫描默认 6 格范围，提供唯一箱子 ID、维度、真实槽号和所有空格，并将双箱视作一个容器。

同一物品 ID 在至少两个不同箱子中出现才会跨箱收集。目标箱先合并兼容堆叠，再接收物品，最后按 `sort_keys` 排列全部物品，默认按 ID 升序、同类同 NBT 大堆在前。空间不足的部分留在原箱。该策略固定使用当前箱，规则仅在 `only_matching_rules` 下筛选外部物品。

适配器需提供完整堆叠属性与 NBT 标识，执行前复核槽位和游戏堆叠条件。`swapSlots=true` 表示原子交换两整堆，无法交换时应返回失败。每步确认成功后再执行下一步，失败或达到移动上限后需重新扫描。

## 当前状态

| 能力 | 状态 | 说明 |
|---|---|---|
| Mod 生命周期 / 配置 / 日志 / 打包 | ✅ 完成 | `config/config.json` + `config.schema.json` 已随仓库提供 |
| Mod Menu 覆盖层按钮 | ✅ 完成 | 箱子打开时显示，由适配器调用 `setContainerOpen(true/false)` |
| 纯逻辑整理引擎 | ✅ 完成 | 规则匹配、排序键、目标容器选择、移动计划生成，含 65+ 断言的主机端测试 |
| `rules.json` 自定义规则 | ✅ 完成 | 按 ID / 名称 / 颜色 / NBT hash 匹配；glob 或 regex；带 `validateSettings` 诊断 |
| Host 端单元测试 + CI | ✅ 完成 | `tests/`（不需要 Android 工具链），GitHub Actions 独立 job |
| `ItemStackRequest` 发包探针 | ⚠️ 可运行，待真机验证 | hook `0xC71BD50`，dump 参数与 256 字节报文，落盘到 `data/packet_probe.log` |
| **真正的游戏接入（GameBridge 实现）** | ❌ 未实现 | 缺少 `libminecraftpe.so` 的对象偏移与函数地址，见下节 |

按钮点击目前会提示 `No game adapter installed...`，这是预期行为。

## 目录

```
src/
  main.cpp              入口，PL_REGISTER_MOD
  mod/                  生命周期、ModMenu 注册、配置与规则加载
  core/                 纯逻辑整理引擎（无 SDK 依赖，可主机测试）
  game/                 GameBridge 抽象、PacketProbe（发包探针）
  config_generator.cpp  从 ModConfig 生成 config.json / config.schema.json
config/                 随包发布的默认配置与规则
tests/                  排序引擎主机测试
tools/                  APK / ELF 静态分析脚本（不参与构建）
docs/                   IDA 反汇编摘录与逆向进度
_research/              preloader-android 0.2.2 公开头文件与源码快照
```

## 构建

CI（推荐，无需本地工具链）：推送后 GitHub Actions 的 `Build` workflow 产出
`chestflow-<version>-<abi>.levipack`，在 run 的 Artifacts 里下载。

本地构建：

```powershell
$env:ANDROID_HOME = "C:/Users/<you>/AppData/Local/Android/Sdk"   # 含 NDK 28.2.13676358
./scripts/package.ps1 -Abi arm64-v8a                             # 或 -Abi all
```

## 测试

```powershell
cmake -S tests -B build-tests -G Ninja
cmake --build build-tests
ctest --test-dir build-tests -V
```

覆盖：默认值、JSON 往返、glob/regex 匹配、优先级与禁用、并堆容量上限、
空位填充、多来源不超填同一格、`max_moves`、木桶/潜影盒/白名单过滤、
目标箱路由与缺失告警、`sort_by` 覆盖分组键、规则校验、规则文件读写。

## 配置

`config/config.json`（字段与 `ModConfig` 一一对应，改结构后请跑
`levi_generate_config` 重新生成）：

- `enabled` / `dryRun`：总开关 / 只打印计划不落地
- `radius`、`includeBarrels`、`includeShulkerBoxes`、`respectWhitelist`、`maxMovesPerClick`
- `useRulesFile` + `rulesFileName`：规则文件位置（默认 `rules.json`）
- `enablePacketProbe` + `probeDumpFile`：调试用发包探针
- `currentContainerSignature` / `nearbyContainersSignature` / `moveItemSignature` /
  `itemIdSignature` / `displayNameSignature` / `colorSignature`：游戏侧签名，留空表示尚未逆向

`config/rules.json`（首次运行会自动生成，随包提供了默认内容）：

```json
{
  "strategy": "merge_into_current",
  "source_mode": "all_nearby",
  "destination_mode": "current_only",
  "radius": 6.0,
  "include_current_container": true,
  "include_barrels": false,
  "include_shulker_boxes": false,
  "respect_whitelist": true,
  "max_moves": 200,
  "sort_keys": ["item_id"],
  "rules": []
}
```

- `strategy`：`merge_into_current`（默认）、`balance_by_key`、`distribute_by_key`
- `source_mode`：`all_nearby` / `only_whitelisted` / `only_matching_rules`
- `destination_mode`：`current_only` / `allow_any`（`allow_any` 时规则里的
  `destination_container_id` 才会生效）
- `sort_keys`：`item_id`、`display_name`、`color`、`count_desc`、`durability_desc`、`enchantment_count`
- `rules`：按 `priority` 从小到大匹配；`match_type` 支持 `item_id`、`display_name`、
  `color`、`nbt_hash`、`regex:id` / `regex:name` / `regex:color` / `regex:nbt`；
  `pattern` 为 glob（`*` / `?`）或正则；`sort_by` 覆盖该规则命中项的分组键

## 调试：抓真实发包

1. `config.json` 里设 `"enablePacketProbe": true`；
2. 进游戏手动开箱并拿/放一次物品；
3. logcat（tag `ChestProbe`）与 `data/packet_probe.log` 里会有 x0–x7 与 256 字节报文 dump。

探针优先用字节签名定位，签名失配时回退到「模块基址 + RVA」（基址从
`/proc/self/maps` 解析），因此小版本更新通常仍能命中。

## 游戏接入还缺什么

需要在 IDA 里确认并填入 `config.json`（详见 `docs/IMPLEMENTATION_PLAN.md`）：

1. `LocalPlayer` → `ContainerManager` → 当前容器窗口 的偏移；
2. `Container` 槽位数组偏移与容量字段；
3. `ItemStack` 的 `itemId` / `count` / **`mStackNetId`** 偏移；
4. 移动函数（`ContainerManager::moveItem` 或 UI quick-move）；
5. `pushScreen`（用于抑制开箱界面闪烁）。

填入后由 `GameBridge` 实现接管，按钮即从「提示缺适配器」变为真正整理。

## 发布

```powershell
./scripts/publish.ps1 -Message "feat: ..."          # 提交并推送到 origin/main
./scripts/publish.ps1 -InstallGit                   # 本机没有 git 时先装
$env:GITHUB_TOKEN = "ghp_..." ; ./scripts/publish.ps1
```

## 文档来源

- [preloader-android 0.2.2 公开头文件](https://github.com/LiteLDev/preloader-android/tree/0.2.2/include/pl)
- [GameHooks.cpp（签名 + Hook 示例）](https://github.com/LiteLDev/preloader-android/blob/0.2.2/src/pl/runtime/GameHooks.cpp)
