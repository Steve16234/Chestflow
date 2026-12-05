# 版本配置（version profiles）

Minecraft 每次更新，`libminecraftpe.so` 的结构和地址都会变。所以这里**每个 MC 版本一个 JSON**，
代码永远不改，只换文件。

```
config/versions/
  1.26.52.3.json     ← 你现在的版本
  1.26.66.1.json     ← 之前分析过的版本（还没填）
```

Mod 启动时按**当前游戏版本号**找对应文件；找不到就明确报错并保持禁用，而不是拿别的版本的地址去猜。

## 为什么不能硬编码

`0xC71BD50` 这类地址只在 1.26.66.1 上有效。放到 1.26.52.3 上那是另一段代码，hook 上去
轻则无效，重则崩溃。所以：

- 地址值只放在 JSON 里
- 没填的字段就是「不知道」，代码拒绝使用
- 优先用**字节签名**（跨小版本更稳），RVA 只当兜底

## 字段含义

### offsets（结构体内部偏移，从基址算起）

| 名字 | 含义 |
|---|---|
| `localPlayer` | `ClientInstance*` → `LocalPlayer*` 的偏移 |
| `containerManager` | `Player*` → `ContainerManager*`（或 `std::unique_ptr` 成员）的偏移 |
| `currentContainer` | `ContainerManager*` → 当前打开窗口的偏移 |
| `containerItems` | `Container*` → `ItemStack` 数组起始的偏移 |
| `containerSize` | `Container*` → 槽位数量（int）的偏移 |
| `itemStride` | 一个 `ItemStack` 占多少字节（不是偏移，是跨度） |
| `itemCount` | `ItemStack*` → 数量（int）的偏移 |
| `itemIdPtr` | `ItemStack*` → `Item*` 指针的偏移（再读出物品 id 字符串） |
| `itemNetId` | `ItemStack*` → `mStackNetId` 的偏移（发请求时服务端要校验这个值） |

### signatures / rvas（代码地址，二选一）

| 名字 | 含义 |
|---|---|
| `clientInstance` | 返回 `ClientInstance*` 的函数；整条对象链的入口 |
| `moveItem` | `ContainerManager::moveItem` 或 UI 的 quick-move（搬物品用） |
| `pushScreen` | 建屏函数；后面用它抑制开箱界面闪烁 |

`signatures` 填字节签名（如 `"FF 43 05 D1 FD 7B ..."`），`rvas` 填模块内地址。
**两者都填时签名优先**，因为签名跨小版本更耐用。

`signatures` 里留空串 = 没填。不要把别的版本的地址填进来。

## 怎么得到这些值

```powershell
# 1) 从你的 APK 里取出 libminecraftpe.so，并扫描关键字符串/交叉引用
python tools/build_profile.py "Minecraft PE 1.26.52.3 v8a.apk" --version 1.26.52.3 `
    --out config/versions/1.26.52.3.json

# 2) 工具会写进 hints 段：关键字符串的 VA、引用它的代码地址
#    这些是"从哪开始看"的线索，不是最终答案

# 3) 用 IDA 打开 so，跳到 hints 里的地址，确认结构，再填 offsets / signatures
```

工具**不会**自动算出结构体偏移——那必须人工确认，因为填错就是读错数据甚至崩溃。

## 校验

填完 read 路径的字段（见 `src/game/VersionProfile.h` 里的 `readRequirementNames`），
在游戏里打开一个箱子、点一次按钮，看 `chestflow.log` 里 dump 出来的槽位能否和肉眼所见对上。
对得上，才继续做移动。

## 新增一个版本

1. 复制最新的 JSON，改 `version` 字段
2. 跑 `tools/build_profile.py` 得到新版本的 hints
3. 在 IDA 里逐项确认并填写
4. 放进包，重装即可——不需要重新编译
