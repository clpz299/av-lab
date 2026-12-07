# L3-03 ICE/STUN/TURN 穿透实战

素材依据：`article/050`（STUN 原理理解）、`article/007`（webrtc 建立连接之 ICE 框架）、`protocol/UDP-rfc3489.txt.pdf`（STUN 原始 RFC 3489）

## 目标

理解 **STUN（RFC 5389）消息** 的字节级结构，掌握「按字段构造」「按字段解析」与「指纹计算」三个方向的实现，并用自研命令行工具 `stun_tool` 完成一次可复现的 STUN 消息**构造 → 十六进制落盘 → 解析回读 → 指纹校验**闭环。工具为**离线确定性**程序，只做报文编解码，不发起真实 UDP 收发。

## 核心概念（工具实现依据）

- **STUN 头（固定 20 字节）**：消息类型（2）+ 消息长度（2）+ Magic Cookie（4）+ Transaction ID（12）；
- **Message Length**：只统计**属性部分**的字节数（不含 20 字节头），且必须是 4 的倍数；
- **Magic Cookie**：固定 `0x2112A442`，用于与 RFC 3489 老版本区分，也是 XOR 混淆的盐值；
- **TLV 属性与 4 字节对齐**：每个属性为 `Type(2) + Length(2) + Value`；`Length` 只记 Value 真实长度，Value 在实际存储时需补齐（padding）到 4 字节边界，**padding 不计入 Length**；
- **XOR-MAPPED-ADDRESS 混淆算法**：服务器把观测到的公网地址回填时做异或混淆，抵御部分 NAT/中间盒对地址字段的改写：
  - 端口：`X-Port = port ^ (Magic Cookie >> 16) = port ^ 0x2112`；
  - IPv4：`X-Address = address ^ Magic Cookie`；
  - Value 布局为 `Reserved(1)=0x00 + Family(1)=0x01(IPv4) + X-Port(2) + X-Address(4)`；
- **FINGERPRINT 的 `CRC32 ^ 0x5354554E`**：对**从消息起始到 FINGERPRINT 属性之前**的整包做 CRC-32（反射多项式 `0xEDB88320`，初值 `0xFFFFFFFF`，结果按位取反），再异或 `0x5354554E`；用于快速校验报文完整性；
- **ICE 候选类型与连通性检查**：ICE 收集三类候选地址，通过 SDP 交换后两两组成 candidate pair，按优先级形成 checklist，再逐对做连通性检查（发送检查 + 接收检查），最终提名最佳路径：
  - **host**：本机网卡地址；
  - **srflx（server reflexive，反射候选）**：经 STUN 服务器探测到的 NAT 公网映射地址（即本工具 `build` 里 XOR-MAPPED-ADDRESS 所表达的地址）；
  - **relay（中继候选）**：由 TURN 服务器分配的转发地址；
- **TURN 中继的作用**：当双方处于对称 NAT 等情况导致直连/打洞失败时，退化为经 TURN 服务器中转，保证连接可达（牺牲带宽与时延换取连通性）；
- **NAT 类型**：Full Cone / Restricted Cone / Port Restricted Cone（合称 Cone NAT）与 Symmetric，是决定能否直连打洞的关键（详见 `article/050`）。

## 子命令

```
stun_tool build <username> <mapped_ip> <mapped_port>
stun_tool parse <hexstring>
stun_tool fingerprint <hexstring>
```

- `build`：构造一个 **Binding Request**（MessageType `0x0001`），含属性 `USERNAME(0x0006)`、`XOR-MAPPED-ADDRESS(0x0020)`（对 `mapped_ip/port` 做 XOR 混淆）、`FINGERPRINT(0x8028)`（取整包直到 FINGERPRINT 前的 CRC32 再异或 `0x5354554E`）。整包以**十六进制大写无分隔**打印（`Hex:` 行），并打印各字段摘要；
- `parse`：解析给定十六进制 STUN 消息，打印 `MessageType`（含英文名）、`MessageLength`、`MagicCookie`、`TransactionID`，以及**每条属性**的 Type 名与长度；对 `XOR-MAPPED-ADDRESS` 还原真实 `IP:port`，对 `FINGERPRINT` 打印其值；
- `fingerprint`：计算并打印该包的 `CRC32` 与 `XOR 0x5354554E` 得到的 `Fingerprint`，并读取包内（若存在）`AttrFingerprint` 用于比对，给出 `Match: yes/no`。

退出码：`0` 成功；`1` 参数 / 格式错误（十六进制非法、IPv4 / 端口非法等）；`2` 协议错误（Magic Cookie 不符、长度非法）。

## 依赖

- 便携工具链（gcc），见仓库根 README；本模块为**纯 C 单文件工具**，无第三方依赖、**不需要 ffmpeg，也不依赖真实网络**；
- 测试素材由 `scripts/stun_practice.ps1` 用 `stun_tool build` 自产，无需外部文件。

## 构建与运行

```powershell
powershell -NoProfile -File tools/build.ps1

# 单独跑本模块测试
powershell -NoProfile -File modules/L3-03-ice-lab/scripts/stun_practice.ps1 build/modules/L3-03-ice-lab/stun_tool.exe
```

手工调用示例（直接用便携 gcc 自测）：

```powershell
. ./tools/avtool.ps1
& $AvTool.Gcc -Wall -Wextra -std=c11 -O2 -o build/_artifacts/L3-03-ice-lab/stun_tool.exe modules/L3-03-ice-lab/src/stun_tool.c
build/_artifacts/L3-03-ice-lab/stun_tool.exe build bob 192.0.2.1 32853
build/_artifacts/L3-03-ice-lab/stun_tool.exe parse <上面打印的 Hex>
build/_artifacts/L3-03-ice-lab/stun_tool.exe fingerprint <上面打印的 Hex>
```

## 预期输出（实测）

`scripts/stun_practice.ps1` 打印 4 个实验段并断言，最终 `stun_practice PASS`、退出码 `0`：

1. **build 构造 Binding Request**：`bob / 192.0.2.1 / 32853`；
2. **parse 回读往返一致**：`MessageType = 0x0001 (BindingRequest)`、`MagicCookie = 0x2112A442`、含 `USERNAME`、`XORMappedAddress` 解出 `192.0.2.1:32853`；
3. **fingerprint 指纹一致**：计算值与包内 `FINGERPRINT` 相同，`Match: yes`；
4. **踩坑用例**：篡改 Magic Cookie 后 `parse` 返回退出码 `2`。

`stun_tool build bob 192.0.2.1 32853` 实测输出：

```
Hex: 0001001C2112A4420A2E8BB832C30BE38368DDB900060003626F6200002000080001A147E112A643802800042070DF9A
MessageType: 0x0001 (BindingRequest)
MessageLength: 28
MagicCookie: 0x2112A442
TransactionID: 0A2E8BB832C30BE38368DDB9
Attr: USERNAME len=3
Attr: XOR-MAPPED-ADDRESS len=8
XORMappedAddress: 192.0.2.1:32853
Attr: FINGERPRINT len=4
Fingerprint: 0x2070DF9A
OK
```

`stun_tool parse <hex>` 实测输出：

```
MessageType: 0x0001 (BindingRequest)
MessageLength: 28
MagicCookie: 0x2112A442
TransactionID: 0A2E8BB832C30BE38368DDB9
Attr: USERNAME len=3
Attr: XOR-MAPPED-ADDRESS len=8
XORMappedAddress: 192.0.2.1:32853
Attr: FINGERPRINT len=4
Fingerprint: 0x2070DF9A
OK
```

`stun_tool fingerprint <hex>` 实测输出：

```
CRC32: 0x73248AD4
Fingerprint: 0x2070DF9A
AttrFingerprint: 0x2070DF9A
Match: yes
OK
```

> 校验：`0x73248AD4 ^ 0x5354554E = 0x2070DF9A`，与包内 `FINGERPRINT` 一致。

脚本最终输出：

```
stun_practice PASS
产物目录: <repo>/build/_artifacts/L3-03-ice-lab
```

## 踩坑清单

- **Message Length 不含 20 字节头**：它只统计属性部分的字节数（本例 `28`），且必须是 4 的倍数；若把头部也计入，长度校验必然失败；
- **padding 不计入 Length**：`USERNAME` 值为 `bob`（3 字节），属性在存储时补 1 个 `0x00` 对齐到 4 字节，但 `Length` 仍是 `3`；CRC32 要覆盖这些 padding 字节；
- **FINGERPRINT 的 CRC 范围**：CRC-32 只对**到 FINGERPRINT 属性起始之前**的字节做计算（此时 Message Length 已含 FINGERPRINT），再异或 `0x5354554E`；若对整个含 FINGERPRINT 的包求 CRC，结果对不上；
- **CRC-32 是反射式**：使用反射多项式 `0xEDB88320`、初值 `0xFFFFFFFF`、结果取反（与 zlib `crc32` 一致）；写成「正序多项式 `0x04C11DB7`」会得到完全不同的值；
- **XOR 字段大端**：`X-Port`、`X-Address` 都是网络字节序；解析时先按大端取 16/32 位再异或，且端口异或的是 `Magic Cookie >> 16 = 0x2112`（不是整 32 位）；
- **Magic Cookie 必须校验**：非 STUN 数据（随机字节）`bytes4-8` 几乎不会是 `0x2112A442`；本工具不符即返回退出码 `2`，避免「看似能解析」；
- **属性长度溢出**：解析逐条属性时若某条 `Length` 越过消息末尾，判为协议错误（退出码 `2`），防止越界读；
- **Transaction ID 确定性**：本工具为离线可复现，Transaction ID 由 `username|ip|port` 经 FNV-1a 确定性派生，而非随机数；真实实现应每次随机生成；
- **不要混淆 ICE 的「地址」与「协议」**：STUN 只解决「发现自身公网映射地址」，TURN 才提供中继转发；ICE 是把 host / srflx / relay 三类候选组织起来做连通性检查的框架。

## 实测环境

| 项 | 值 |
|---|---|
| OS | Windows 10 19044 (x64) |
| 编译器 | gcc 16.2.0 (w64devkit 2.11.0) |
| 编译命令 | `gcc -Wall -Wextra -std=c11 -O2 -o stun_tool.exe src/stun_tool.c`（0 警告） |
| 运行方式 | `powershell -NoProfile -File modules/L3-03-ice-lab/scripts/stun_practice.ps1 <stun_tool.exe>` |
