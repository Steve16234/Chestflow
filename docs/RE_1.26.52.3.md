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
