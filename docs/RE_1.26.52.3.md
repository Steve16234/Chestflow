# 1.26.52.3 arm64 逆向记录（不依赖 IDA）

## 为什么不用 IDA

`libminecraftpe.so` 313 MB，IDA 9.x 打开后要跑全量 autoanalysis，几小时甚至卡死
（1.26.66.1 时就是这个问题，见 `XREF_PROGRESS_1.26.66.1.md`）。

实际不需要全量分析。只需要看几个具体函数，用 NDK 自带的 `llvm-objdump` 定点反汇编：

```powershell
# 单个函数窗口，313 MB 的库大约 0.5 秒
./scripts/disasm.ps1 -Address 0xC25A2F0 -Length 0x180

# 输出到文件
./scripts/disasm.ps1 -Address 0xBFE5BF0 -Length 0x400 -Out slice.txt
```

配合 `tools/build_profile.py`（纯 Python，5 秒扫完全库）先找出"哪几个地址值得看"：

```powershell
python tools/build_profile.py "Minecraft PE 1.26.52.3.apk" --version 1.26.52.3 --scan-offsets
```

## ItemStackRequestAction 布局（已反编译确认，probe 0.2.6 起解码）

全部 Take/Place/Swap/Drop 动作共享 `ItemStackRequestActionTransferBase` 的 `write()`
（`0xF87A058`），反编译后字段如下，`config/versions/1.26.52.3.json` 里的
`amountFlag/amount/descriptor/slot/netIdVariant/secondDescriptorFlag` 就来自这里：

| 偏移 | 类型 | 含义 |
|---|---|---|
| `+0x00` | `void*` | vtable：Take `0x13014D98` / Place `0x13014DE0` / Swap `0x13014E28` / Drop `0x13014E70` |
| `+0x08` | `u8` | `ItemStackRequestActionType`：`0=Take 1=Place 2=Swap 3=Drop 4=Destroy` |
| `+0x09` | `bool` | 是否带第二组 descriptor/slot/variant（`+0x38/+0x44/+0x48`） |
| `+0x0A` | `bool` | 是否有 `Amount` |
| `+0x0B` | `u8` | `Amount`（数量） |
| `+0x10` | `NetworkItemStackDescriptor` | `+0` kind，`+4` u32 itemId，`+8` bool hasNetId，`+0xC` u32 netId |
| `+0x1C` | `u8` | `Slot`（本动作操作的槽位） |
| `+0x20` | `ItemStackNetIdVariant` | `+0x10` 处 int tag：0/1/2（决定写 netId 还是 itemId） |
| `+0x38` | `NetworkItemStackDescriptor` | 第二组（仅 `+0x09` 为真时） |
| `+0x44` | `u8` | 第二个 `Slot` |
| `+0x48` | `ItemStackNetIdVariant` | 第二个 variant |

基类构造函数 `0xF893084(this, type)` 只写 `+0x08 = type` 和 vtable，证实类型字节就是 `+0x08`
（与 `_isRequestActionAllowed` 的 `a2[8]` 一致）。RTTI 名称串在 `0x32CA7xx`，typeinfo 的
`+8` 槽位存名字指针、`+0x10` 存基类，vtable 的 typeinfo 指针在 `vtable+8`，
slots 从 `+0x10` 开始。

一次"移动一叠" = 一个 Take(源槽位) + 一个 Place(目标槽位)，两者共享同一个 request id；
实测 `clientRequestId` 为负数且每次用户操作递减 2（-3,-5,-7…），**不要当成错误**。

## 已确认的锚点

`llvm-objdump` 显示的符号名（`Java_com_mojang_minecraftpe_...`）是 stripped 库最近的
导出符号，**不是函数真名**，忽略即可。

### ContainerOpenPacket

| 项 | 值 |
|---|---|
| 默认构造 | `0xC25A2F0` |
| 拷贝/带参构造 | `0xC25A330` |
| vtable | `0x12E0E200` |
| 数据包 ID | `0x2E` = 46（`0xC25A370: mov w0, #0x2e; ret`） |
| 名称字符串 | `0x23BC0CD`，长度 `0x13` = 19 → `"ContainerOpenPacket"` |
| 字段读写 | `0xC25A388` 读 `[+0x48]`，`0xC25A390` 写 `[+0x48]` |

构造时写入的字段（可作为布局假设，需在游戏里验证）：

```
+0x00  vtable 0x12E0E200
+0x08  double（常量 0.0）
+0x10  u16 = 0
+0x18  qword = 0
+0x20  qword = 0
+0x28  u32 = 0
+0x2C  u16 = 0
+0x30  16 字节块（拷贝构造时整块搬 128 位 → 疑似 BlockPos / Vec3）
+0x40  int64 = -1        （疑似 containerEntityUniqueId）
+0x48  int   = 1         （疑似 containerType 枚举）
```

### ContainerClosePacket

| 项 | 值 |
|---|---|
| 构造 | `0xC2568DC` |
| vtable | `0x12E0E160` |
| 数据包 ID | `0x2F` = 47 |
| 名称字符串 | `0x27A907D`，长度 `0x14` = 20 |
| 字段读写 | `0xC256930` 读 `[+0x30]`，`0xC256938` 写 `[+0x30]` |

构造时 `+0x2C` 存 u16、`+0x2E` 存 byte（都来自第一个参数 `w1`），`+0x30 = 1`。
`+0x2C`/`+0x2E` 很可能是 `windowId` 与 `containerType`。

### ItemStackRequestPacket

| 项 | 值 |
|---|---|
| 构造 | `0xBFE5BF0` |
| 名称字符串 | `0x26A2AED` |

### ItemStackResponsePacket

| 项 | 值 |
|---|---|
| 候选 1 | `0x100421A0`（字符串 `0x24A7E72` 含 `**** START ****` 标记） |
| 候选 2 | `0xBFEB038`（字符串 `0x250A0A0`） |

### 类名线索（日志字符串，指向真正的处理逻辑）

- `ItemStackNetManagerBase::_isRequestActionAllowed`（`0xF88A7F4` 附近）
- `ItemStackNetManagerClient::addRequestAction() FAILED`（`0xF88F288`）
- `ItemStackNetManagerServer::_handleRequestData`（`0xF891A80`）
- `Invalid container type publisher in ContainerManagerModel`（`0xF959214` 等 3 处）

这几个 `ItemStackNetManager*` 函数就是"移动物品"的核心，`_isRequestActionAllowed`
是服务端校验入口 —— 后面实现 `executeMove` 应该从这里入手。

## 注意事项

1. **`functionSignature` 不可直接当字节签名用**。构造函数开头字节在多处重复
   （例如 `FD 7B BD A9 F5 0B 00 F9 F4 4F 02 A9 FD 03 00 91` 同时出现在
   ContainerOpenPacket 与 ItemStackRequestPacket 的构造里），只能作为"从哪开始看"的线索。
   真正的签名要选唯一性足够的指令序列。
2. `build_profile.py` 的 `functionStartVA` 是"向上找最近的 `STP X29,X30,[SP,...]`"，
   是启发式，可能落在上一个函数里。用它定位后再用 `disasm.ps1` 确认。
3. 结构体偏移只能靠**运行时验证**：先做只读 dump，和肉眼看到的箱子内容比对。

## 下一步

1. 反汇编 `0xF88A7F4`、`0xF88F288`、`0xF891A80` 一带，找 `ItemStackNetManager` 的
   成员访问，得出 `ItemStack` / `ContainerManager` 的偏移假设。
2. 用 `0xC25A2F0` 做 hook，dump `ContainerOpenPacket` 构造后的字段，确认 `windowId`。
3. 把确认的值填进 `config/versions/1.26.52.3.json`。

## IDA 切片法（推荐）

313 MB 的库 IDA 全量分析会超时，但**只映射需要的地址窗口**就能秒开，并且地址与原库完全一致：

```powershell
python tools/make_ida_slice.py .analysis/libminecraftpe.so .analysis/mini.so `
    --range 0xC25A000-0xC25C000 --rdata 0x23BC000-0x23BD000

./scripts/disasm.ps1 -Address 0xC25A2F0 -Length 0x100      # objdump 预览
# 或走 IDA MCP: open_database(.analysis/mini.so) -> db.pseudocode.get_text(0xC25A2F0)
```

窗口别贪大：460 KB 的切片在 MCP 里会 timeout，16~40 KB 的切片正常。
一次只放一个函数区 + 它引用的 .rodata 页即可。

## IDA 反编译确认：ContainerOpenPacket

`0xC25A2F0`（默认构造）反编译结果：

```c
double sub_C25A2F0(__int64 a1) {
  *(_WORD *)(a1 + 16) = 0;              // +0x10 u16
  result = MEMORY[0x27BF5D0];           // 常量 8 字节：02 00 00 00 01 00 00 00
  *(_QWORD *)a1 = 0x12E0E200u;          // +0x00 vtable
  *(_QWORD *)(a1 + 56) = 0;             // +0x38
  *(_QWORD *)(a1 + 64) = -1;            // +0x40  int64 = -1  (entityUniqueId)
  *(_QWORD *)(a1 + 24) = 0;             // +0x18
  *(_QWORD *)(a1 + 32) = 0;             // +0x20
  *(double *)(a1 + 8) = result;         // +0x08 两个 u32：2 和 1
  *(_DWORD *)(a1 + 40) = 0;             // +0x28
  *(_WORD *)(a1 + 48) = 0;              // +0x30
  *(_DWORD *)(a1 + 52) = 0;             // +0x34
  *(_DWORD *)(a1 + 72) = 1;             // +0x48  int = 1，且有 getter/setter
  return result;
}
```

| 偏移 | 类型 | 说明 |
|---|---|---|
| `+0x00` | `void*` | vtable `0x12E0E200` |
| `+0x08` | 两个 u32 | 初值 2 和 1（疑似两个枚举字段） |
| `+0x10` | u16 | 0（疑似 `windowId` + `containerType`） |
| `+0x18` / `+0x20` | qword | 0 |
| `+0x28` | u32 | 0 |
| `+0x30` | 16 字节块 | 由另一构造函数整块拷入（`BlockPos` 12 字节占 16） |
| `+0x38` | qword | 0 |
| `+0x40` | int64 | -1（`entityUniqueId`） |
| `+0x48` | int | 1，`0xC25A388` 读 / `0xC25A390` 写 |

`0xC25A370` 返回 46（包 ID），`0xC25A378` 返回 `"ContainerOpenPacket"`，与 `0xC25A250`
一带的 `.text` 完全吻合 —— 这三个函数就是 `Packet::getId` / `getName` / 字段存取。

> 注：`0xC25A330` 那个"拷贝构造"实际是从**另一个类型**（16 字节块 + 8 字节 id）初始化，
> 更像是 `ContainerOpenPacket(BlockPos, ActorUniqueID)` 这类重载，不要当成拷贝构造使用。
