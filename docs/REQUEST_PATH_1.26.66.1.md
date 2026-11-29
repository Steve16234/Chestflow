# Minecraft PE 1.26.66.1 — ItemStackRequest 发包路径验证

## 目标

验证路线 A 是否可行：能否构造 `ItemStackRequestPacket` 发给本地 server 并被接受。这是决定整个模组可行性的最小验证。

## 关键发现

### 1. Request 结构类型存在（客户端发包方向）

在字符串表中确认了 1.26 新协议所需的全部结构：

- `ItemStackRequestPacketData::RequestData`（`0x246a6a8`）
- `ItemStackRequestCereal::SwapActionData`（`0x242a212`）
- `ItemStackRequestCereal::DestroyActionData`
- `ItemStackRequestActionType`
- `ItemStackRequestSlotInfo`（`0x25c5bdf`）

### 2. 发包函数已定位

`ItemStackRequestSlotInfo` 的交叉引用定位到 `0xC646xxx` 一片构造/发送函数：

- `0xC645F30`、`0xC646130`、`0xC6462E0`：`ADRL X4, "ItemStackRequestPacket"`
- 每次创建 packet 后都调用同一组函数：
  - `0xC71BD50` ← **最可能是 PacketSender::send / sendToServer**
  - `0xC6490B8`、`0xC649434`、`0xC6497A8`、`0xC649A1C` ← 序列化/校验相关
- 典型序列（在 `0xC645EA4` 附近）：
  - `operator new` 分配 packet
  - 设置 vtable（`off_13769F98`）
  - `bl unk_C71BC5C`（构造/初始化）
  - `bl unk_AB7E8EC`（查询本地玩家/容器？）
  - 检查 `[X0,#0x60]` vs `W9`，取 `[X0,#0x68]` 指针，读 `[X8,#0x18]`
  - `ADRL X4, "ItemStackRequestPacket"`, `MOV W5,#0x17`
  - `bl unk_C71BD50` ← 发送
  - `bl unk_C6490B8` 等后续处理

反汇编在 [IDA_REQUEST.txt](Q:/levilauncher-android-mod-template-main/docs/IDA_REQUEST.txt)（1481 行）。

### 3. Response 路径（对照）

`ItemStackResponsePacket` 相关：

- name 函数：`0xDBA70AC`（返回 "ItemStackResponsePacket"，长度 0x17）
- 大 handler：`0xDBA70CC`（栈帧 0x380，含 `Responses` 字符串 `0xDBA7AC8`）
- 校验/日志：`0xDBA7B28`（`[cereal:packet]` 日志）

完整反汇编见 [IDA_FULL.txt](Q:/levilauncher-android-mod-template-main/docs/IDA_FULL.txt)。

## 结论：路线 A 有明确可行性

**发包链路是存在的，且由 3 个近乎相同的函数负责**（`0xC645F30`、`0xC646130`、`0xC6462E0` 各自是一个 send 动作），ida 里能直接看到 packet 构造 → `bl 0xC71BD50`（发送）的固定模式。

剩下要确认的是：
1. `0xC71BD50` 的确切签名（是不是 `PacketSender::send(Packet const&)`）
2. 构造一个 request 需要哪些字段（requestId、source/destination slot、action type）
3. 本地 server 是否接受（这需要真机验证，但协议路径对得上）

## 下一步（最小验证脚本）

1. Hook `0xC71BD50`，打印调用参数，看正常游戏操作（手动拿放物品）时 request 的字段。
2. 复制一次真实 request 结构，改成跨箱移动的 source/destination，再调用发包函数。
3. 观察本地 server 是否返回成功的 `ItemStackResponsePacket`（hook `0xDBA70CC` 看 response 状态）。

如果第 3 步成功 → 路线 A 确定可行，整个模组可以做完。
