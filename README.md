# Chestflow for LeviLauncher (Android)

基于 LeviLauncher Android Mod Template 的跨箱整理 Mod（内部 ID `chest_sorter`）。

## 当前实现状态

- ✅ Mod 生命周期、配置、日志、打包流程
- ✅ ModMenu 覆盖层按钮（开箱时显示，由游戏适配器调用 `setContainerOpen(true/false)`）
- ✅ 纯逻辑整理引擎：规则匹配、排序键、目标容器选择、移动计划生成
- ✅ `rules.json` 自定义规则（按 ID / 名称 / 颜色 / NBT hash 匹配；glob / regex）
- ✅ `dryRun` 安全模式、最大移动次数限制
- ⚠️ **真正的 Minecraft 游戏接入尚未实现**：SDK 不提供 Player / Level / BlockActor / Container / ItemStack API，也不提供开箱事件。按钮点击后目前会提示需要游戏适配器。

## 整理策略

`config/rules.json` 由 Mod 首次加载时自动生成。示例：

```json
{
  "strategy": "merge_into_current",
  "source_mode": "all_nearby",
  "destination_mode": "current_only",
  "radius": 6.0,
  "include_current_container": true,
  "include_barrels": false,
  "include_shulker_boxes": false,
  "sort_keys": ["item_id"],
  "rules": [
    {
      "id": "wool_by_color",
      "name": "Wool by color",
      "enabled": true,
      "match_type": "color",
      "pattern": "red",
      "destination_container_id": "red_buffer",
      "sort_by": "color",
      "priority": 10
    }
  ]
}
```

字段说明：

- `strategy`：`merge_into_current`（默认，汇入当前箱子）、`balance_by_key`、`distribute_by_key`（后两个保留字段，当前引擎按同键汇总）
- `source_mode`：`all_nearby` / `only_whitelisted` / `only_matching_rules`
- `destination_mode`：`current_only` / `allow_any`
- `radius`：搜索半径（方块）
- `include_barrels` / `include_shulker_boxes`：是否把木桶、潜影盒当作可扫描/目标容器
- `sort_keys`：`item_id`、`display_name`、`color`、`count_desc`、`durability_desc`、`enchantment_count`
- `rules`：按 `priority` 从小到大优先匹配；`match_type` 支持 `item_id`、`display_name`、`color`、`nbt_hash`、`regex`。`pattern` 是 glob（`*` / `?`），`regex` 类型走正则表达式。

附魔/NBT 物品：`ItemStack` 结构已预留 `nbtHash` 和 `enchantmentCount` 字段，后续适配器填入即可参与匹配/排序。

## 构建

```powershell
$env:ANDROID_HOME = "C:/Users/<you>/AppData/Local/Android/Sdk"
./scripts/package.ps1 -Abi arm64-v8a
```

产物：`.levipack`，导入 LeviLauncher。

## 如何完成适配器（下一步）

1. 在 `src/game/GameBridge.h` 实现自己的 `GameBridge`，替换 `StubGameBridge`。
2. 使用 `pl::memory::resolveSignature` / `resolveVtableFunction` 在 `libminecraftpe.so` 中定位：
   - 当前打开的容器（Chest / Barrel / ShulkerBox BlockActor）
   - 附近容器遍历（Level / Dimension / chunk/entity list）
   - 容器物品读取（ItemStack、显示名、颜色、NBT hash）
   - 物品移动函数（`Container::moveItem` / `takeItem` / `setSlot`）
3. Hook 容器打开/关闭函数，调用 `ClangeMeMod::instance().setContainerOpen(true/false)` 控制按钮可见性。
4. 目标版本：当前先按 1.26.* 框架；签名建议放入外部 JSON 配置文件，按版本加载。
5. 多人服注意：Bedrock 服务器权威，纯客户端转移物品通常只在单人/本地世界生效。

## 文档来源

- [preloader-android 0.2.2 公开头文件](https://github.com/LiteLDev/preloader-android/tree/0.2.2/include/pl)
- [GameHooks.cpp（签名 + Hook 示例）](https://github.com/LiteLDev/preloader-android/blob/0.2.2/src/pl/runtime/GameHooks.cpp)
