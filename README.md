# mpt-msg
Micro Parameter Message — a message format in MPT (Micro Parameter Transfer) framework

# MPT-msg

**MPT-M = Micro Parameter Message** — a message format in **MPT (Micro Parameter Transfer)** framework.

> 核心主张：**零假设（Assumption-Free）+ 归一化扁平（Normalized-Flat）**

## 特性

- **无 schema**：类型随数据走（一个类型码 + 数据），无需外部描述
- **无长度前缀依赖**：`Frame` 用 `0xCA … 0xCA 0x35` 自定界
- **0 拷贝**：`De_*` 返回指向 `buf` 内的指针，而非复制
- **随机访问**：可选的 `view` 数组（`mpt_msg_elem_t`），支持树形遍历
- **可硬件化**：类型判别是 4 级掩码树，约 40 门，可手工搭建
- **不接管内存**：`buf` / `view` 由调用方提供，内核不分配、不释放

## 目录

| 文件 | 内容 |
|---|---|
| `mpt_msg.h` | 公共声明、类型码、结构体、注释 |
| `mpt_msg.c` | 实现（内核层 / 封装层 / 应用层） |
| `MPT-msg_介绍.md` | 介绍文档 |
| `MPT-msg_测试计划.md` | 测试计划（六端一致性/性能/膨胀/JS 桥） |

## 快速开始

```c
#include "mpt_msg.h"

uint8_t buf[256];
mpt_msg_elem_t view[16];
mpt_msg_codec_t ctx;

MPT_Ctx_Create(&ctx, buf, sizeof(buf), view, 16);

int32_t v = 42;
MPT_En_Auto(&ctx, &v, MPT_int32_t, 4, 0, 0);

MPT_Ctx_Destroy(&ctx, false, false);
```

## 层次结构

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

## 文档

- [`MPT-msg_介绍.md`](./MPT-msg_介绍.md) — 整体介绍、层次、类型系统、设计要点
- [`MPT-msg_测试计划.md`](./MPT-msg_测试计划.md) — 测试计划（含六端）

## 测试

六端一致性：win-c（核心）/ linux / esp32 / STM32 / c51（大端）/ win-web(JS)。
详见测试计划。

## 许可证

[MIT](./LICENSE)

## 作者

Bingxi Chen
