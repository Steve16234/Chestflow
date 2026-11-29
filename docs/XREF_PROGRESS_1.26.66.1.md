# 无需 IDA 的轻量分析进展（1.26.66.1）

IDA 打开 326 MiB 的 `libminecraftpe.so` 会卡在自动分析阶段。已改用本地轻量脚本直接解析 ELF 和 AArch64 指令，避免全量反编译。

## 已确认的重要字符串 / 类型名

### ChestBlockActor

在 `.rodata` 中找到：

- `15ChestBlockActor`（Itanium 长度前缀类型名）
- `20EnderChestBlockActor`
- `NSt6__ndk120__shared_ptr_pointerIP15ChestBlockActorNS_14default_deleteIS1_EENS_9allocatorIS1_EEEE`
- `ZN15ChestBlockActor22serverInitItemStackIdsEiiNSt6__ndk18functionIFviRK9ItemStackEEEE3$_0`
  - 说明存在函数 `ChestBlockActor::serverInitItemStackIds(int, int, std::function<void(int, ItemStack const&)>)`
- `NSt6__ndk120__shared_ptr_emplaceIN15ChestBlockActor11ChestCloserENS_9allocatorIS2_EEEE`（ChestCloser 内部类）

关键文件偏移（== VA，因为该 ELF 的段布局使这些区域 file offset == VA）：

- `15ChestBlockActor` @ `0x349a1b5`
- `ChestBlockActor::serverInitItemStackIds` mangled @ `0x349b5c1`
- `ChestCloser` @ `0x349b61b`

### ContainerScreenSimulation

找到错误日志与类型名：

- `Enable use of ContainerScreenSimulation on the client`
- `ContainerScreenSimulation::tryAutoPlace - failed to init source sparsecontainer`
- `ContainerScreenSimulation::trySplitMultiple - failed to init destination sparse container`
- `ContainerScreenSimulation::_tryTransfer - invalid source container enum name`
- `ContainerScreenSimulation::tryCoalesce - failed to init destination sparse container`
- `25ContainerScreenSimulation` @ `0x3430ab4`
- 派生类：`ContainerScreenSimulationCrafting`、`AnvilContainerScreenSimulation`、`CartographyContainerScreenSimulation`、`StonecutterContainerScreenSimulation`

这些日志字符串非常关键：它们所在函数就是客户端模拟容器操作（auto-place、split、transfer、coalesce）的地方，和“跨箱整理”高度相关。

### ItemStackResponsePacket

找到：

- `ItemStackResponsePacket` @ `0x25c6644`
- `ItemStackResponsePacketPayload`
- `PacketHandlerDispatcherInstance<ItemStackResponsePacket, false>`
- `cereal::internal::TypeSchema/CompositeSchema<ItemStackResponsePacket>`

已用 `tools/find_xrefs.py` 扫到两处 AArch64 ADRP+ADD 代码引用：

- `VA=0xdba70b0`（file offset 同为 `0xdba70b0`）
- `VA=0xdba7b2c`

这两个地址很可能位于处理 `ItemStackResponsePacket` 的函数附近，是从服务端同步容器槽位结果的核心路径。

## 工具

- `tools/find_xrefs.py`
  - 直接解析 ELF section，扫描 `.text` 的 ADRP+ADD 指令对，定位引用指定字符串的代码地址。
  - 不需要 IDA。
  - 用法：
    ```powershell
    python tools/find_xrefs.py <so> "15ChestBlockActor" "ItemStackResponsePacket"
    ```

## 建议的下一步

1. 不要整文件开 IDA。可以只截取 `0xdba6000`–`0xdba9000` 这一小段 `.text` 做反汇编，观察 `0xdba70b0` / `0xdba7b2c` 附近函数。
2. 搜索日志字符串（如 `ContainerScreenSimulation::_tryTransfer - ...`）的交叉引用，定位 `tryTransfer` 函数。
3. 从 `ItemStackResponsePacket` handler 逆推容器槽位结构，再实现 `GameBridge`。

## 仍需注意

- `resolveVtableFunction()` 需要 `_ZTS...` RTTI 字符串；虽然找到 `15ChestBlockActor` 这样的类型名，但没有发现独立的 `_ZTS15ChestBlockActor` 符号，所以 vtable resolver 不一定能直接用。
- 更稳妥的路线是从日志字符串 xref / packet handler 入手，生成字节签名。
