# 实现计划：让 Chestflow 真正搬动物品

> 本文记录「功能怎么实现」的结论，替代早先的猜测。结论来自 1.26.66.1 arm64 的静态分析
> （`IDA_REQUEST.txt`、`XREF_PROGRESS_1.26.66.1.md`）与 Bedrock 协议约束。

## 1. 三条硬约束

1. **服务端权威**：直接改客户端内存里的容器槽位没用，下一次同步会被覆盖。唯一合法路径是
   客户端发 `ItemStackRequest`，服务端校验后回 `ItemStackResponse`（= 玩家手动拖拽的链路）。
2. **只能操作已同步到客户端的窗口**：玩家背包（含快捷栏）+ 当前打开的那一个容器。
   `chestA → chestB` 不是一次请求，必须拆成 `chestA → 背包` 再 `背包 → chestB`，
   且两个箱子必须先后打开、不能同时。
3. **没打开过的箱子，客户端不知道内容**：世界遍历只能拿到容器位置（BlockActor），
   内容必须真的 open 一次（客户端会收到 `ContainerOpenPacket`）。排序本质上是
   「逐箱 open → 读 → 搬 → close」的会话。

由此：功能 = 读当前容器 + 执行移动 + （可选）遍历容器位置 + 读物品属性。

## 2. 三条实现路线

| 路线 | 做法 | 适用 |
|---|---|---|
| **A. 借游戏自己的移动函数** | 调用 `ContainerManager::moveItem` 或 UI quick-move（`ContainerScreenSimulation::_tryTransfer` 等） | **首选**。报文、`stackNetId`、合并规则、客户端预测都由游戏负责，几乎不会 desync |
| B. 合成 `ItemStackRequestPacket` | 构造 `Take`/`Place` 动作自行发送 | A 调不通时兜底。需拿到 `ContainerEnumName`、`slot`、`stackNetId`，字段布局用探针抓包核对 |
| C. 直改服务端容器 | 本地世界主机的服务端侧直接 `setItem` | 唯一能做到「无感 + 无视距离」，但 RE 深一层，且仅本地世界可用 |

## 3. 移动的落地形态

```
open(A) ──> 读槽位 ──> 发 Take(chestA[3] → 背包空位) ──> 等 response OK
        ──> close(A)
open(B) ──> 发 Place(背包[x] → chestB[7]) ──> 等 response OK ──> close(B)
```

实施要点：

- **必须分批**：背包 36 格，不能「全取出再全放回」；每批 3~6 堆。
- **必须算一步、执行一步、重读一次**：`stackNetId` 每次响应后都会变，
  预计算好的整套 move 在第一条成功后即失效。`core::buildPlan` 保持纯函数，由会话循环调用。
- **限速**：单条请求之间留 1~2 帧（30~50ms）；一个箱子的 open→close 控制在 200~400ms。

## 4. 「窗口不闪」

GUI 不是 open 造成的，而是 `ContainerOpenPacket` handler 里 `pushScreen(ContainerScreenController)`
造成的。所以拦截「建屏」，不拦「建模型」：

1. hook `pushScreen`，**先只记录** `screen` 指针与其 vtable，手动开一次箱子拿到特征；
2. 之后按「vtable == 容器屏」+「本次 open 由本 mod 发起」双重条件抑制；
3. RAII guard + 3 秒超时兜底；玩家自己开任何界面 → 立即中止会话并清标记；
4. abort 路径也要发 close，否则服务端会认为玩家一直开着容器。

副作用说明：箱子盖动画来自服务端广播的 `BlockEventPacket(ChestOpen)`，自己会看到；
要彻底干净需在客户端拦截该 block event 分支。中转物品建议只用背包 9~35 格（不碰快捷栏）。

## 5. 需要从 IDA 拿到的 5 个数值

| # | 内容 | 用途 |
|---|---|---|
| 1 | `LocalPlayer → ContainerManager`、当前容器窗口的取法 | `getOpenContainer` |
| 2 | `Container` 槽位数组偏移 + 容量字段 | 读槽位 |
| 3 | `ItemStack`：`itemId`、`count`、`mStackNetId` 偏移 | 槽位内容与请求合法性 |
| 4 | 移动函数地址与参数形状 | `executeMove`（路线 A） |
| 5 | `pushScreen` 地址 | 窗口不闪 |

拿到 1~3 即可验证「读到的槽位 == 界面所见」，这是最有价值的校验点。

## 6. 分期与验收

| 阶段 | 内容 | 验收 |
|---|---|---|
| P0 | 出包、进游戏、按钮出现 | logcat 有加载日志；点击提示缺适配器 |
| P1 | 探针抓一次真实 Take/Place | `data/packet_probe.log` 里有报文；response status=OK |
| P2 | 只读适配器：dump 当前容器 | dump 的 id/数量与界面一致 |
| P3 | 单窗口合并整理（dryRun → 实跑） | 界面上的同 id 物品真的并堆 |
| P4 | 多箱分流 + 抑制建屏 | 开第二个箱子时无界面闪烁 |
| P5 | 附近容器扫描（仅本地世界） | 一键汇总多个箱子 |

## 7. 风险

- `stackNetId` 编造 → 请求被拒；必须从客户端 `ItemStack` 读。
- 远程服反作弊对高频请求敏感 → 默认只允许本地世界（`enabled` 由适配器判定）。
- 失败不回滚会让物品卡在背包 → 记录未完成的 deposit，下次优先补完。
- **发错报文可能丢物品** → 先只做「同 id 可堆叠合并」这类绝对安全的操作。
- 潜影盒含物品、末影箱共享、创造模式客户端预测：各自单独处理，MVP 里直接跳过。
