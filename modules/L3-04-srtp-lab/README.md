# L3-04 SRTP/DTLS 安全传输

素材依据：`article/018`（WebRTC 传输安全机制第二话：深入显出 SRTP 协议），并对照规范原文 **RFC 3711（SRTP）**、**RFC 2202（HMAC-SHA1 测试向量）**、**RFC 3174（SHA-1）**、**FIPS-197（AES）**。

## 目标

WebRTC 里 RTP/RTCP 之所以能安全传输，靠的是底层的 **SRTP/SRTCP**；而 SRTP 的安全根基是三件事：**DTLS 握手协商出主密钥 → 密钥导出函数（KDF）派生出各类会话密钥 → AES-CM 加密 + HMAC-SHA1 认证**。

本模块不依赖 libsrtp、更不链接 OpenSSL，用一个**零第三方依赖的单文件 C11 工具 `srtp_tool`**，把这条链路里最核心的**密码学内核**逐一自行实现并用**标准测试向量**验证：

- AES-128 单分组加密（FIPS-197）；
- SHA-1 与 HMAC-SHA1（RFC 3174 / RFC 2202）；
- AES-CM 密钥流（RFC 3711 §4.1.1）；
- SRTP 密钥导出函数 KDF（RFC 3711 §4.3）。

目标是把“SRTP 到底怎么把一把 master key 变成能用的会话密钥”这件事，变成可编译、可运行、可逐字节验证的代码。

## 核心概念（工具实现依据）

- **DTLS-SRTP 握手与密钥导出**：WebRTC 先用 DTLS 握手完成证书校验与密钥协商（RFC 5764：DTLS 承载 SRTP）。握手结束后双方用 `use_srtp` 扩展里的 exporter，从 TLS 主密钥导出 128-bit `master_key` 与 112-bit `master_salt`。之后 SRTP 层不再交换密钥，而是各自用同一套 KDF 从这对主密钥派生出会话密钥。
- **SRTP 包结构**：`SRTP = RTP 头 + 加密载荷 + 认证标签`。加密只覆盖 RTP 载荷（以及可选的 RTP 头扩展），RTP 头本身不加密（因为路由/序列号需要明文可见），但会被一并纳入 HMAC-SHA1 的认证范围，防止被篡改。默认套件 `SRTP_AES128_CM_HMAC_SHA1_80`：AES-CM 加密 + HMAC-SHA1，认证标签截断为 80 bit（10 字节）。
- **AES-CM 加密与 HMAC-SHA1 认证**：加密用 AES 的分段整数计数器模式（Segmented Integer Counter Mode）：`counter block = session_salt(112bit) || 16bit 块索引`，对每个计数器块做 AES-ECB 得到密钥流，再与明文逐字节异或。解密就是同一密钥流再异或一次。认证用标准 HMAC-SHA1（RFC 2104/RFC 2202）。
- **KDF(label) 机制**：一把主密钥要派生出多种用途的密钥（加密密钥、认证密钥、盐），靠 `<label>` 区分：`0x00` SRTP 加密密钥、`0x01` SRTP 认证密钥、`0x02` SRTP 盐、`0x03/0x04/0x05` 对应 SRTCP 的三种。KDF 的构造是：`x = (label || r) XOR master_salt`（右对齐，默认 `key_derivation_rate=0` 故 `r=0`，label 落在 14 字节 salt 的第 7 字节），再用 `master_key` 做一次 AES-CM：`PRF = AES-CM(key=master_key, IV = x·2^16)`，取最左侧若干字节作为派生长度。
- **为何 WebRTC 用 DTLS-SRTP**：SRTP 本身只定义“怎么加密/认证”，不定义“密钥从哪来”。WebRTC 选择了成熟、可复用的 DTLS 做密钥协商（复用 TLS 的证书体系、握手、exporter），把 SRTP 当成 DTLS 的“应用数据保护层”。好处是安全边界清晰（DTLS 负责身份与密钥，SRTP 负责媒体保护），且能直接复用浏览器现成的 TLS 栈，无需为媒体单独设计密钥管理协议。

### 本工具实现的 KDF 细节（与 RFC 3711 对应）

```
r        = packet_index / key_derivation_rate      # 默认 rate=0 => r=0
key_id   = <label> || r                            # label 8bit
x        = key_id XOR master_salt                  # 右对齐（label 落在 salt[7]）
PRF_n(k_master, x) = AES-CM(k_master, IV = x·2^16) # 取最左 n 字节
```

## 子命令

```
srtp_tool aes  <hex_plaintext_block16> <hex_key16>     # AES-128 ECB 单分组加密，输出 16 字节 hex
srtp_tool hmac <hex_key> <ascii_message>               # HMAC-SHA1，输出 20 字节 hex
srtp_tool kdf  <hex_master_key16> <hex_master_salt14> <label>
                                                       # 导出会话密钥，输出 hex（长度由 label 决定）
srtp_tool demo                                         # 内置标准测试向量自检
```

`kdf` 支持的 `label`：

| label | 含义 | 导出长度 |
|---|---|---|
| `cipher_key` / `session_enc_key` | SRTP 加密密钥（label `0x00`） | 16 字节 |
| `auth_key` / `session_auth_key` | SRTP 认证密钥（label `0x01`） | 20 字节 |
| `cipher_salt` / `session_salt` | SRTP 盐（label `0x02`） | 14 字节 |

退出码：`0` 成功；`1` 参数错误；`2` 自检 / 验证失败。`demo` 逐行打印 `name: PASS/FAIL`，全部通过再打印 `OK`。

## 依赖

- 便携工具链中的 gcc（C11），见仓库根 README；
- **零第三方依赖**：AES / SHA-1 / HMAC-SHA1 / AES-CM / KDF 全部为本文件自行实现，**不链接 OpenSSL，也不依赖 libsrtp**；
- 测试素材（各条命令的输入）全部为内置常量，脚本不需要任何外部文件。

## 构建与运行

用仓库统一构建（会把工具放进 `build/bin`）：

```powershell
powershell -NoProfile -File tools/build.ps1
```

单独用 gcc 直接编译自测（本模块开发时采用的方式）：

```powershell
. .\tools\avtool.ps1
& $AvTool.Gcc -Wall -Wextra -std=c11 -O2 -o .\modules\L3-04-srtp-lab\build\srtp_tool.exe .\modules\L3-04-srtp-lab\src\srtp_tool.c
```

端到端验证脚本：

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\modules\L3-04-srtp-lab\scripts\srtp_practice.ps1 ".\modules\L3-04-srtp-lab\build\srtp_tool.exe"
```

## 预期输出（实测）

### 自检所用的标准测试向量及出处（如实标注）

| 项 | 输入 | 期望输出 | 出处 |
|---|---|---|---|
| AES-128 | key=`000102030405060708090a0b0c0d0e0f`，明文=`00112233445566778899aabbccddeeff` | `69c4e0d86a7b0430d8cdb78070b4c55a` | **FIPS-197 附录 C.1** |
| SHA-1 | `"abc"` | `a9993e364706816aba3e25717850c26c9cd0d89d` | **RFC 3174 附录 A** |
| HMAC-SHA1 | key=`0b`×20，data=`"Hi There"` | `b617318655057264e28bc0b6fb378c8ef146be00` | **RFC 2202 用例 1** |
| KDF cipher_key | master_key=`E1F97A0D3E018BE0D64FA32C06DE4139`，master_salt=`0EC675AD498AFEEBB6960B3AABE6`，label=`0x00` | `c61e7a93744f39ee10734afe3ff7a087` | **RFC 3711 附录 B.3** |
| KDF cipher_salt | 同上主密钥，label=`0x02` | `30cbbc08863d8c85d49db34a9ae1` | **RFC 3711 附录 B.3** |
| KDF auth_key | 同上主密钥，label=`0x01` | `cebe321f6ff7716b6fd4ab49af256a156d38baa4` | **RFC 3711 附录 B.3** |
| AES-CM 往返 | 用 B.3 派生出的 cipher_key/cipher_salt 对一段明文先加密再解密 | 密文 ≠ 明文，且解密还原 = 明文 | 自洽性校验（配套上述 KDF 向量） |

> KDF 的三组向量直接取自 RFC 3711 附录 B.3（主密钥/盐 → 派生值），因此 KDF 的实现**是逐字节对照规范验证的**，而非仅做长度/往返自洽。

### `srtp_tool demo` 完整 stdout（实测）

```
aes128_ecb: PASS
sha1: PASS
hmac_sha1: PASS
kdf_cipher_key: PASS
kdf_cipher_salt: PASS
kdf_auth_key: PASS
aes_cm_roundtrip: PASS
OK
```

单条命令实测（与规范向量逐字节一致）：

```
$ srtp_tool aes 00112233445566778899aabbccddeeff 000102030405060708090a0b0c0d0e0f
69c4e0d86a7b0430d8cdb78070b4c55a

$ srtp_tool hmac 0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b "Hi There"
b617318655057264e28bc0b6fb378c8ef146be00

$ srtp_tool kdf E1F97A0D3E018BE0D64FA32C06DE4139 0EC675AD498AFEEBB6960B3AABE6 cipher_key
c61e7a93744f39ee10734afe3ff7a087
```

### `scripts/srtp_practice.ps1` 实测输出

```
== 1) demo 自检（AES/SHA1/HMAC/KDF/AES-CM 往返）==
  $ srtp_tool demo
    aes128_ecb: PASS
    sha1: PASS
    hmac_sha1: PASS
    kdf_cipher_key: PASS
    kdf_cipher_salt: PASS
    kdf_auth_key: PASS
    aes_cm_roundtrip: PASS
    OK
== 2) aes AES-128 ECB（FIPS-197 C.1）==
  $ srtp_tool aes 00112233445566778899aabbccddeeff 000102030405060708090a0b0c0d0e0f
    69c4e0d86a7b0430d8cdb78070b4c55a
== 3) hmac HMAC-SHA1（RFC 2202 case 1）==
  $ srtp_tool hmac 0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b Hi There
    b617318655057264e28bc0b6fb378c8ef146be00
== 4) kdf 密钥导出（RFC 3711 B.3）==
  $ srtp_tool kdf E1F97A0D3E018BE0D64FA32C06DE4139 0EC675AD498AFEEBB6960B3AABE6 cipher_key
    c61e7a93744f39ee10734afe3ff7a087
srtp_practice PASS
产物目录: <repo>/build/_artifacts/L3-04-srtp-lab
```

## 踩坑清单

- **AES 状态矩阵是“列优先”**：16 字节输入 `in[0..15]` 直接对应状态 `s[r+4c]`，`in[0..3]` 是第 0 列。`ShiftRows` 是“第 r 行循环左移 r”，在列优先下标下为 `t[r+4c] = s[r+4((c+r)%4)]`，写错方向会得到一个“看起来像 AES 但向量对不上”的结果。
- **只需实现 AES 加密方向**：AES-CM 是流密码（加解密同为与密钥流异或），KDF 的 PRF 也只用 AES 加密，因此**不需要实现 AES 解密**，少写一大块易错代码。
- **KDF 的 label 位置**：`x = (label||r) XOR master_salt` 是**右对齐**；默认 `rate=0` 时 `key_id` 即 `<label>` 左移，落在 14 字节 salt 的**第 7 字节**（bit 48..55）。把 label 放错字节会得到完全不同的派生值（本模块已用 RFC 3711 B.3 向量锁死这一点）。
- **AES-CM 的 counter block 组成**：`session_salt(14 字节) || 16bit 块计数（大端）`。KDF 里 `IV = x·2^16` 就是把 x 当作 counter block 的高 112 位、低 16 位作为块计数器（从 0 起）。
- **HMAC key 超过 64 字节要先哈希**：RFC 2104 规定 key 长于分组大小时先做一次 SHA-1 再补零到 64 字节；本工具对该分支做了实现，虽然给定向量并未覆盖。
- **SHA-1 填充的收尾**：先补 `0x80`，再补 `0` 直到长度 ≡ 56 (mod 64)，最后写 8 字节大端“比特长度”。填充过程会顺带把长度计数器改掉，所以**必须在填充前先保存原始比特长度**。
- **不要混淆“主密钥”与“会话密钥”**：master_key/master_salt 由 DTLS 导出、整条链路只有一对；cipher_key/auth_key/cipher_salt 才是每次 KDF 派生出来、真正喂给 AES-CM 与 HMAC 的密钥。
- **PowerShell 脚本需要 UTF-8 BOM**：脚本含中文注释/提示，PowerShell 5.1 默认按当前代码页读取无 BOM 文件会导致中文乱码甚至解析失败，必须写成 `UTF-8 with BOM`。

## 实测环境

| 项 | 值 |
|---|---|
| OS | Windows 10 19044 (x64) |
| 编译器 | gcc 16.2.0 (w64devkit) |
| 编译命令 | `gcc -Wall -Wextra -std=c11 -O2`（零警告） |
| 运行方式 | `powershell -NoProfile -ExecutionPolicy Bypass -File modules/L3-04-srtp-lab/scripts/srtp_practice.ps1 <srtp_tool.exe>` |
| 脚本编码 | UTF-8 with BOM (EF BB BF) |
