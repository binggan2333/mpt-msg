# MPT-msg 介绍

> 框架：**MPT = Micro Parameter Transfer**
> 格式：**MPT-M**（MPT-Message，框架的 Message 子模块，代码前缀 `mpt_msg`）

---

## 1. 概述

MPT-msg 面向**低算力、退化链路、随机访问**的二进制消息格式：

- **无 schema**：类型随数据走（一个类型码 + 数据）
- **无长度前缀依赖**：`Frame` 用 `0xCA … 0xCA 0x35` 自定界
- **0 拷贝**：`De_*` 返回指向 `buf` 内的指针，而不是复制
- **随机访问**：可选的 `view` 数组（`mpt_msg_elem_t`），支持树形遍历
- **可硬件化**：类型判别是 4 级掩码树，约 40 门，可手工搭建
- **不接管内存**：`buf` / `view` 由调用方提供，内核不分配、不释放

核心主张：**"零假设（Assumption-Free）+ 归一化扁平（Normalized-Flat）"**。

---

## 2. 文件

| 文件 | 内容 |
|---|---|
| `mpt_msg.h` | 全部公共声明、类型码、结构体、注释 |
| `mpt_msg.c` | 实现（内核、封装层、应用层） |

---

## 3. 快速开始

```c
#include "mpt_msg.h"

uint8_t buf[256];
mpt_msg_elem_t view[16];
mpt_msg_codec_t ctx;

/* 1. 初始化（buf 必给，view 可选；NULL = 流式）*/
MPT_Ctx_Create(&ctx, buf, sizeof(buf), view, 16);

/* 2. 编码一个 int32（自动派生类型码）*/
int32_t v = 42;
MPT_En_Auto(&ctx, &v, MPT_int32_t, 4, 0, 0);

/* 3. 解码（0 拷贝：*data 指向 buf 内）*/
void *p = NULL;
mpt_len_t n = 0;
MPT_De_Auto(&ctx, NULL, NULL, &n, NULL, 0);   /* 结果在 ctx.elem / view */

/* 4. 清理（不释放 buf/view，除非传 true）*/
MPT_Ctx_Destroy(&ctx, false, false);
```

> 注意：`En_Auto` 内部会写 type 字节（`offset++`）；`De_Auto` 会读 type 字节。
> 直接调用内核（`En_Byte` 等）时，type 字节由调用方先写/先读。

---

## 4. 层次结构

```
环境声明（mpt_defs.h / 本文件内联）
  └─ 返回码、mpt_len_t、MPT_LEN_COPY、MPT_BE、MPT_M_FREE
内核层
  └─ 辅助宏、类型码、elem/ctx 结构、六组 En/De 内核
封装层
  └─ MPT_ParamType_t（零心智类型）、En_Auto/De_Auto、En_All/De_All
应用层
  └─ Layout（位置式结构）、Key（map 的键）—— 可自由拓展
```

### 4.1 环境声明

- **返回码** `MPT_RET_*`：`bit15` 层、`bit9` 不可恢复、`bit8` 用户可改、`bit7-2` 类别
- **长度类型** `mpt_len_t`：宽度由 `MPT_LEN_BYTES` 决定（2/4/8，默认 8）
- **`MPT_LEN_COPY(n)`** = `min(n, MPT_LEN_BYTES)`（防止超出 `mpt_len_t` 宽度）
- **`MPT_BE`**：大端平台取消注释，启用内核对长度字段/标量的转换
- **`MPT_M_FREE`**：释放钩子（`mpt_utils.h` → `MPT_Free`；`stdlib.h` → `free`；都没有 → 不定义，释放跳过）

### 4.2 内核层

**六组内核**（统一签名）：

```c
typedef mpt_msg_elem_t* (*MPT_MsgEncoder)(mpt_msg_codec_t*, const void*, mpt_len_t, uint8_t);
typedef mpt_msg_elem_t* (*MPT_MsgDecoder)(mpt_msg_codec_t*, void**, mpt_len_t*, uint8_t*);
```

| 内核 | 区域 | 布局 |
|---|---|---|
| `En/De_Byte` | 标签类（0x00-0x7F 等）| `[type]` 值=type |
| `En/De_Scalar` | 0x80-0x8F | `[type][T?][data]` |
| `En/De_FixBuf` | 0xA0-0xBF | `[type][data]`（len 在 type 低 5 位）|
| `En/De_VarBuf` | 0x90-0x9F | `[type][T?][len][data]` |
| `En/De_Container` | 0xC0-0xC7 | `[type][len][elems...]` |
| `En/De_Frame` | 0xCA | `[0xCA][data...][0xCA 0x35]`（0xCA 转义）|

**通用约定**：

1. 调用前 `offset` 指向 type 之后（内核读 `buf[offset-1]`）
2. 返回 `NULL` ≠ 失败（view 空/爆了/栈溢出，编码已完成）
3. datatype 必须与内核区域匹配
4. 端序/内存/释放见 flags 与 `Ctx_Destroy`

### 4.3 封装层

- **`MPT_ParamType_t`**：零心智类型（`MPT_int` / `MPT_long` / `MPT_string` …）
- **`En_Auto` / `De_Auto`**：单元素自动派生（基类型 + 长度 → 具体码）
- **`En_All` / `De_All`**：view 批量（`En` 树形递归 / `De` 线性循环）
- 与内核的区别：**封装层带 cap/参数检查，内核不做**

### 4.4 应用层

- **`MPT_Layout_Encode/Decode`**：位置式结构（schema 驱动）
  - 自描述：`schema[a].data = &schema[b].len`（a < b），即 a 段写 b 段的长度
- **`MPT_Key_Encode/Decode`**：map 的键（fixint 或 string）

> 应用层**可拓展**：用户可基于内核/Auto/All 写自己的应用层函数；
> `Layout` / `Key` 只是两个典型案例。

---

## 5. 类型系统

### 5.1 类型码

`typedef uint8_t MPT_DataType_t;`，按最高位分区：

| 区间 | 类 |
|---|---|
| 0x00-0x7F | 标签类（正 FixInt，值=码）|
| 0x80-0x8F | Scalar（定长）|
| 0x90-0x9F | Buf（变长：Bin/Str/Layout/Ext）|
| 0xA0-0xBF | FixStr（≤31 字节）|
| 0xC0-0xC7 | 容器（Arr/Map）|
| 0xCA | Frame |
| 0xDD-0xDF | 约定值（TRUE/FALSE/NIL）|

### 5.2 `auto` 基类型 `MPT_AT_*`

| 基类型 | 值 |
|---|---|
| `MPT_AT_BIN` | 0x90 |
| `MPT_AT_STR` | 0x94 |
| `MPT_AT_LAYOUT` | 0x98 |
| `MPT_AT_EXT` | 0x9C |
| `MPT_AT_ARR` | 0xC0 |
| `MPT_AT_MAP` | 0xC4 |
| `MPT_AT_SCALAR` | 0x80 |

### 5.3 flags 位

| 位 | 宏 | 含义 |
|---|---|---|
| bit0 | `MPT_MSG_FLAG_MANAGED` | 跨函数管理（malloc 释放依据）|
| bit1 | `MPT_MSG_FLAG_ENDIAN` | 端序（应用层解释）|
| bit2 | `MPT_MSG_FLAG_BITORDER` | 位序（应用层解释）|

### 5.4 端序 / 位序

- 协议**恒小端**；大端平台用 `MPT_BE` + `MPT_Bytes_Reverse`
- 内核只转"它解释为数值的"：长度字段、定长标量
- `Str`/`Bin`/`Layout`/`Ext` 载荷不转，由调用方处理
- 端序 vs 位序是两个独立维度；位序只在串行化时存在

---

## 6. 错误码

```c
#define MPT_RET_OK            0x0000u
#define MPT_RET_LAYER_MSG     0x8000u   /* bit15 层 */
#define MPT_RET_FATAL         0x0200u   /* bit9 不可恢复 */
#define MPT_RET_USER          0x0100u   /* bit8 用户可改 */
#define MPT_RET_CLASS_VALIDATE 0x0080u /* 校验 */
#define MPT_RET_CLASS_ACCESS   0x0040u /* 权限 */
#define MPT_RET_CLASS_RESOURCE 0x0020u /* 资源 */
#define MPT_RET_CLASS_STATE    0x0010u /* 状态 */
#define MPT_RET_CLASS_RANGE    0x0008u /* 范围 */
#define MPT_RET_CLASS_TIMEOUT  0x0004u /* 超时 */
```

---

## 7. 设计要点

| 要点 | 说明 |
|---|---|
| **0 拷贝** | `De_*` 返回 `buf` 内指针；`*data` 指向数据体 |
| **掩码树判定** | 4 级掩码 + 2 个比较；软件 if 链 / 硬件 4 级 mux（1 周期）|
| **可手工** | 约 40 门，分立元件可搭；不假设 Flash（0 ROM）|
| **不接管内存** | buf/view 由调用方提供；`Ctx_Destroy` 可选释放 |
| **显式栈** | `rem_stack`/`kind_stack`/`view_cursor` 代替递归（深度上限 8）|
| **自描述** | `Layout` 支持 `schema[a].data = &schema[b].len` |

---

## 8. 已知限制 / 待办

- `MPT_ParamType_t` 已是 `typedef uint8_t` + `#define`（1 字节变量）
- 可选：CRC 校验层
- 可选：更多应用层示例
- 硬件参考：判定树 40 门（论文用）
