# Minecraft PE 1.26.66.1 v8a APK 初步分析

分析对象：`C:\Users\Administrator\Desktop\Minecraft PE 1.26.66.1 v8a.apk`

## APK 内容

- `lib/arm64-v8a/libminecraftpe.so`
  - 未压缩大小：342,231,392 bytes（326.4 MiB）
  - 压缩大小：102,300,328 bytes
- 其它库：`libc++_shared.so`、`libfmod.so`、`libmaesdk.so` 等

## ELF / 符号情况

`libminecraftpe.so` 是 stripped 的：

- `.dynsym` 有 91,691 个动态符号，主要是 JNI、第三方库（V8、cohtml、xbox services、leveldb、FMOD 等）。
- 没有导出这些关键游戏类符号：
  - `ChestBlockActor`
  - `BlockActor`
  - `ItemStack`
  - `ContainerScreenSimulation`
  - `ClientInstance`
  - `ScreenController`
  - `ItemStackResponsePacket`
- 因此 SDK 的 `resolveSignature("符号名", "libminecraftpe.so")` 和 `resolveVtableFunction()` 不能靠公开导出符号直接命中这些类。

## 在字符串/RTTI 区域找到的线索

虽然符号被 strip 了，文件里保留了大量字符串和类型描述：

- `ChestBlockActor`
  - 文件偏移约 `0x2b03b79`
  - 上下文：`std::shared_ptr_pointer<...ChestBlockActor...>` / `default_delete<ChestBlockActor>`
- `ItemStackResponsePacket`
  - 文件偏移约 `0x244b859`
  - 上下文：`const char *entt::internal::pretty_function() [Type = ItemStackResponsePacket]`
- `ContainerScreenSimulation`
  - 文件偏移约 `0x2472e5d`
  - 上下文出现在 `taken_from_chest` 附近
- `container.chest`、`container.shulkerbox`、`container.enderchest` 等 UI/容器标识符存在。
- `EntityInventoryComponent`、`inventorySize` 等脚本/组件系统字符串存在。

但没找到独立的 `_ZTS15ChestBlockActor` / `_ZTI15ChestBlockActor` / `_ZTV15ChestBlockActor` 字符串，说明不能直接依赖 SDK 的 RTTI vtable resolver。

## 结论

这个 APK 可以分析，但要做“扫描附近箱子并跨箱转移物品”，还必须做真正逆向：

1. 用 Ghidra/IDA/Binary Ninja 打开 `libminecraftpe.so`。
2. 从 `ChestBlockActor`、`ContainerScreenSimulation`、`ItemStackResponsePacket` 等字符串交叉引用入手。
3. 找到：
   - 当前打开容器对象
   - 容器槽位 / ItemStack 读取
   - 附近 BlockActor / 容器遍历
   - 移动物品或发送合法 InventoryTransaction 的函数
4. 为 1.26.66.1 生成字节签名或相对偏移配置。
5. 把这些签名填进 `ModConfig` 的 `currentContainerSignature`、`nearbyContainersSignature`、`moveItemSignature` 等字段，并实现 `GameBridge`。

## 已有的研究脚本

仓库 `tools/` 下加入了几个轻量分析脚本：

- `analyze_apk.py`：从 APK 提取并解析 ELF 符号、RTTI 线索
- `find_strings.py`：按关键词搜索原始字符串
- `find_symbols.py`：搜索动态符号
- `find_mangled.py`：搜索 C++/Itanium 风格符号片段
- `find_jni.py`：列出 JNI 导出

这些只是研究辅助脚本，不参与 Android mod 构建。
