#ifndef MPT_MSG_H
#define MPT_MSG_H

#include <stdint.h>
#include <stdbool.h>

/* ===================== 环境声明 =====================
 *
 * mpt_msg 默认依托 MPT 框架运行：
 *   · 返回码 / mpt_len_t / MPT_LEN_COPY / MPT_BE 由 mpt_defs.h 提供；
 *   · MPT_Free（无堆平台的预制池分配）由 mpt_utils.h 提供；
 *   · 平台参数（MPT_LEN_BYTES 等）在 mpt_defs.h 里配置。
 *
 * 但 mpt_msg 也允许【独立编译运行】（只带 mpt_msg.h / mpt_msg.c，没有框架）：
 *   此时上述"依托于框架"的声明不存在 → 本文件在 #else 分支内联一份
 *   等价声明作为替代（返回码 / mpt_len_t / MPT_BE / MPT_M_FREE），
 *   让单模块也能自洽编译。
 *
 * 判断依据：
 *   MICRO_PARAM_TRANS_DEFS_H 已定义 → 有 mpt_defs.h（框架在）→ 直接引用；
 *   未定义 → 框架不在 → 内联替代（本段 #else 下的声明）。
 * ==================================================== */
#ifdef MICRO_PARAM_TRANS_DEFS_H
#include "mpt_defs.h"
#else
/* ---- 返回码 ----
 * uint16_t：bit15 来源层；bit9 不可恢复；bit8 用户可改；
 * bit7-bit2 错误类别（按位或可组合）。*/
#define MPT_RET_OK            0x0000u   /* 无错误 */
#define MPT_RET_LAYER_MSG     0x8000u   /* bit15 msg  */
#define MPT_RET_FATAL         0x0200u   /* bit9  不可恢复，终止流程 */
#define MPT_RET_USER          0x0100u   /* bit8  1=用户可改，0=系统 */

#define MPT_RET_CLASS_VALIDATE 0x0080u  /* bit7 校验：格式/截断/CRC/tag/码本/密钥 */
#define MPT_RET_CLASS_ACCESS   0x0040u  /* bit6 权限：用户等级/链路等级/只读 */
#define MPT_RET_CLASS_RESOURCE 0x0020u  /* bit5 资源：池满/缓冲不足/队列满 */
#define MPT_RET_CLASS_STATE    0x0010u  /* bit4 状态：不存在/重复/忙/未初始化 */
#define MPT_RET_CLASS_RANGE    0x0008u  /* bit3 范围：越界/类型不符/超长 */
#define MPT_RET_CLASS_TIMEOUT  0x0004u  /* bit2 超时：无 ACK/重试耗尽 */

/* ---- 长度类型 ----
 * mpt_len_t 宽度由 MPT_LEN_BYTES 决定（2/4/8，默认 8）。
 * MPT_LEN_COPY(n) = min(n, MPT_LEN_BYTES)：写/读长度字段时最多用这么多字节
 * （防止超出 mpt_len_t 宽度）；8 字节时零开销（= n）。
 * 小平台解大平台的包时会被截断——这是设计允许的（发送端控制 data_len）。*/
#ifndef MPT_LEN_BYTES
#define MPT_LEN_BYTES  8 /**< 2/4/8，默认 8 */
#endif

#if   MPT_LEN_BYTES == 8
  typedef uint64_t mpt_len_t;
  #define MPT_LEN_COPY(n)  (n) /**< 零开销 */
#elif MPT_LEN_BYTES == 4
  typedef uint32_t mpt_len_t;
  #define MPT_LEN_COPY(n)  (((MPT_LEN_BYTES) < (n)) ? (MPT_LEN_BYTES) : (n))
#elif MPT_LEN_BYTES == 2
  typedef uint16_t mpt_len_t;
  #define MPT_LEN_COPY(n)  (((MPT_LEN_BYTES) < (n)) ? (MPT_LEN_BYTES) : (n))
#else
  #error "MPT_LEN_BYTES 必须是 2、4 或 8"
#endif
/* 一致性校验（C90 兼容写法）：mpt_len_t 宽度必须 == MPT_LEN_BYTES */
typedef char mpt_len_bytes_check[(sizeof(mpt_len_t) == MPT_LEN_BYTES) ? 1 : -1];

/* ---- 端序 ----
 * 协议恒小端；大端平台取消下一行注释，启用内核内长度字段/标量转换。
 * 其余载荷（Str/Bin/Layout/Ext）不转，由调用方按语义处理。*/
//#define MPT_BE
#endif

/* ---- 释放钩子 ----
 * 未定义时按平台探测：mpt_utils.h → MPT_Free；有 stdlib.h → free；
 * 都没有 → 不定义（Ctx_Destroy 的释放段被 #ifdef 跳过 = 最小编译）。
 * 释放依据：mpt_msg_elem_t.flags 的 bit0（MPT_MSG_FLAG_MANAGED）。
 * 注意：MPT_M_FREE 未定义时，free_buf/free_view/MANAGED 都不生效，
 *       调用方须自行释放（无堆平台的正常状态，不是错误）。*/
#ifndef MPT_M_FREE
  #ifdef MPT_UTILS_H
    #define MPT_M_FREE(ptr) MPT_Free((ptr)) /**< 无堆平台预制池接管 */
  #elif defined(__has_include)
      #if __has_include(<stdlib.h>)
        #include <stdlib.h>
        #define MPT_M_FREE(ptr)  free((ptr))
      #endif
  #elif defined(__STDC_HOSTED__) && __STDC_HOSTED__
    #include <stdlib.h>
    #define MPT_M_FREE(ptr)  free((ptr))
  #else   
    /* 无自动释放能力：不定义 MPT_M_FREE，Ctx_Destroy 跳过释放段 */
  #endif
#endif

/* ===================== 内核层 =====================
 *
 * 内核：按"已确定的类型"搬运字节，不做边界/合法性检查。
 *       调用方负责：选对内核、保证 data/len/cap 合法、offset 指向 type 之后。
 *
 * 本层包括（按下面顺序）：
 *   1. 辅助宏      —— 算长度 / 判类型 / 容器步长 / 限制
 *   2. 类型码      —— MPT_DT_*（1 字节变量 MPT_DataType_t）
 *   3. 数据结构    —— mpt_msg_elem_t / mpt_msg_codec_t
 *   4. 六组内核    —— En/De 的 Byte/Scalar/FixBuf/VarBuf/Container/Frame
 * ==================================================== *

/* ---- 辅助宏 ---- */

/* 2 的幂次（0-3）：n=1→0, 2→1, 4→2, 8→3 */
#define MPT_LOG2(n)  \
    ( (n) == 1 ? 0 :          \
      (n) == 2 ? 1 :          \
      (n) == 4 ? 2 : 3        )


#define MPT_GET_LEN(type) (1 << ((type) & 0x03))       /**< 定长类型的数据体长度：len = 1 << (type & 3)（Float、UInt/Int、FixExt）*/
#define MPT_FIX_LEN(type) ((type) & 0x1F)              /**< FixStr 长度：len = type & 0x1F（最大 31 字节）*/
#define MPT_KIND_OF(type) ((((type) & 0x0C) >> 2) + 1) /**< 容器步长（kind_stack 的 1..4）：bit3-2 加一 */

/* ---- 类型判断 ---- */
#define IS_EXT(t)       (((t) & 0xEC) == 0x8C)   /**< 是 Ext（FixExt 或 VarExt）*/
#define IS_FIX_EXT(t)   (((t) & 0xFC) == 0x8C)   /**< FixExt：0x8C–0x8F（无长度字段）*/
#define IS_VAR_EXT(t)   (((t) & 0xFC) == 0x9C)   /**< VarExt：0x9C–0x9F（有长度字段）*/

/* ---- 元素 flags 位 ---- */
#define MPT_MSG_FLAG_MANAGED   0x01  /**< bit0：跨函数管理（malloc 释放依据），0-跳过，1-自动free*/
#define MPT_MSG_FLAG_ENDIAN    0x02  /**< bit1：端序（应用层解释），0-小端，1-大端*/
#define MPT_MSG_FLAG_BITORDER  0x04  /**< bit2：位序（应用层解释），0-MSB-first，1-LSB-first*/

/* 一帧最大载荷（建议值，非协议硬限制）：发送端超了另起一帧；接收端建议 ≥ 此值；
 * 底层解析只检查调用方给的 cap，不检查此值。*/
#ifndef MPT_SEGMENT_MAX
#define MPT_SEGMENT_MAX  1500
#endif
/* 嵌套深度上限（arr/map），避免栈溢出；超限返回错误 */
#ifndef MPT_MAX_NEST_DEPTH
#define MPT_MAX_NEST_DEPTH 8
#endif

/* ---- 类型码 MPT_DT_* ----
 *
 * 类型码 1 字节（MPT_DataType_t = uint8_t）。按最高位分区：
 *   0x00–0x7F  标签类（正 FixInt，值=码）
 *   0x80–0x8F  Scalar（定长标量：float/uint/int/FixExt/续行）
 *   0x90–0x9F  Buf（变长：Bin/Str/Layout/Ext，低 2 位 = 长度字段宽度）
 *   0xA0–0xBF  FixStr（短字符串，≤31 字节）
 *   0xC0–0xC7  容器（Arr=0xC0-0xC3、Map=0xC4-0xC7）
 *   0xCA       Frame；0xDD–0xDF 约定值（TRUE/FALSE/NIL）
 *
 * 布局（线格式）总览：
 *   标签/Bool  : [type]                      1 字节（值=type）
 *   Scalar     : [type][T?][data]            T 仅 FixExt 有；data 宽 1<<(type&3)
 *   Buf        : [type][T?][len][data]       T 仅 Ext 有；len 宽 1<<(type&3)
 *   FixStr     : [type][data]                len = type & 0x1F
 *   容器       : [type][len][elems...]        len 宽 1<<(type&3)
 *   Frame      : [0xCA][data...][0xCA 0x35]  data 中 0xCA 转义为 0xCA 0xCA
 *   约定值     : [type]                      1 字节
 * ==================================================== */
typedef uint8_t MPT_DataType_t;   /**< 类型码（1 字节变量）*/
/* ---- 标签/Bool（复用正 FixInt 区）----
 * 布局： [type]  （1 字节，值即类型码）*/
#define MPT_DT_BOOL       0x00u   /**< 布尔（0x00=FALSE, 0x01=TRUE）*/
#define MPT_DT_FIXINT     0x02u   /**< 正 FixInt 基类型（0x00-0x7F，值=码）*/

/* ---- Scalar（0x80-0x8F，定长）----
 * 布局： [type][T?][data]；T 仅 FixExt 有；data 宽 = 1<<(type&3) */
#define MPT_DT_CONT8      0x80u   /**< 续行编号 1 字节（≤255 片）*/
#define MPT_DT_CONT16     0x81u   /**< 续行编号 2 字节（≤65535 片）*/
#define MPT_DT_FLOAT32    0x82u   /**< float32 */
#define MPT_DT_FLOAT64    0x83u   /**< double */
#define MPT_DT_UINT8      0x84u   /**< uint8 */
#define MPT_DT_UINT16     0x85u   /**< uint16 */
#define MPT_DT_UINT32     0x86u   /**< uint32 */
#define MPT_DT_UINT64     0x87u   /**< uint64 */
#define MPT_DT_INT8       0x88u   /**< int8 */
#define MPT_DT_INT16      0x89u   /**< int16 */
#define MPT_DT_INT32      0x8Au   /**< int32 */
#define MPT_DT_INT64      0x8Bu   /**< int64 */
#define MPT_DT_FIXEXT8    0x8Cu   /**< FixExt 1 字节（带T）*/
#define MPT_DT_FIXEXT16   0x8Du   /**< FixExt 2 字节（带T）*/
#define MPT_DT_FIXEXT32   0x8Eu   /**< FixExt 4 字节（带T）*/
#define MPT_DT_FIXEXT64   0x8Fu   /**< FixExt 8 字节（带T）*/

/* ---- Buf（0x90-0x9F，低 2 位 = 长度字段宽度：8/16/32/64）----
 * 布局： [type][T?][len][data]；T 仅 Ext 有；len 宽 = 1<<(type&3) */
#define MPT_DT_BIN8       0x90u   /**< 二进制数据，长度 1 字节 */
#define MPT_DT_BIN16      0x91u   /**< 二进制数据，长度 2 字节 */
#define MPT_DT_BIN32      0x92u   /**< 二进制数据，长度 4 字节 */
#define MPT_DT_BIN64      0x93u   /**< 二进制数据，长度 8 字节 */
#define MPT_DT_STR8       0x94u   /**< 字符串，长度 1 字节 */
#define MPT_DT_STR16      0x95u   /**< 字符串，长度 2 字节 */
#define MPT_DT_STR32      0x96u   /**< 字符串，长度 4 字节 */
#define MPT_DT_STR64      0x97u   /**< 字符串，长度 8 字节 */
#define MPT_DT_LAYOUT8    0x98u   /**< 位置式结构，长度 1 字节 */
#define MPT_DT_LAYOUT16   0x99u   /**< 位置式结构，长度 2 字节 */
#define MPT_DT_LAYOUT32   0x9Au   /**< 位置式结构，长度 4 字节 */
#define MPT_DT_LAYOUT64   0x9Bu   /**< 位置式结构，长度 8 字节 */
#define MPT_DT_EXT8       0x9Cu   /**< 扩展类型（带 T），长度 1 字节 */
#define MPT_DT_EXT16      0x9Du   /**< 扩展类型（带 T），长度 2 字节 */
#define MPT_DT_EXT32      0x9Eu   /**< 扩展类型（带 T），长度 4 字节 */
#define MPT_DT_EXT64      0x9Fu   /**< 扩展类型（带 T），长度 8 字节 */

/* ---- FixStr（0xA0-0xBF，≤31 字节）----
 * 布局： [type][data]；len = type & 0x1F */
#define MPT_DT_FIXSTR     0xA0u   /**< 短字符串基码（0xA0|len）*/

/* ---- 容器（0xC0-0xC7）----
 * 布局： [type][len][elems...]；len 宽 = 1<<(type&3)；map 为"键值对"（成对元素）*/
#define MPT_DT_ARR8       0xC0u   /**< 数组，元素数 1 字节 */
#define MPT_DT_ARR16      0xC1u   /**< 数组，元素数 2 字节 */
#define MPT_DT_ARR32      0xC2u   /**< 数组，元素数 4 字节 */
#define MPT_DT_ARR64      0xC3u   /**< 数组，元素数 8 字节 */
#define MPT_DT_MAP8       0xC4u   /**< 映射，键值对数 1 字节 */
#define MPT_DT_MAP16      0xC5u   /**< 映射，键值对数 2 字节 */
#define MPT_DT_MAP32      0xC6u   /**< 映射，键值对数 4 字节 */
#define MPT_DT_MAP64      0xC7u   /**< 映射，键值对数 8 字节 */

/* ---- Frame / 约定值 ----
 * Frame : [0xCA][data...][0xCA 0x35]（data 中 0xCA → 0xCA 0xCA）
 * 约定值: [type]（1 字节）*/
#define MPT_DT_FRAME      0xCAu   /**< 帧起始符（结束：0xCA 0x35）*/
#define MPT_DT_FRAME_END  0x35u   /**< 帧结束占位（0xCA 的按位反码），其他非0xCA也合法*/
#define MPT_DT_NIL        0xDFu   /**< nil（约定值）*/
#define MPT_DT_FALSE      0xDEu   /**< false（约定值）*/
#define MPT_DT_TRUE       0xDDu   /**< true（约定值）*/

/* ---- auto 派生基类型（配合 En_Auto/De_Auto）----
 * 基类型 = 该区最小码（如 BIN 区 = 0x90）；由 Auto 按长度派生具体码 */
#define MPT_AT_BIN        0x90u   /**< Bin 基类型（= BIN8），只能在auto函数中使用*/
#define MPT_AT_STR        0x94u   /**< Str 基类型（= STR8），只能在auto函数中使用*/
#define MPT_AT_LAYOUT     0x98u   /**< Layout 基类型（= LAYOUT8），只能在auto函数中使用*/
#define MPT_AT_EXT        0x9Cu   /**< Ext 基类型（= EXT8），只能在auto函数中使用*/
#define MPT_AT_ARR        0xC0u   /**< Arr 基类型（= ARR8），只能在auto函数中使用*/
#define MPT_AT_MAP        0xC4u   /**< Map 基类型（= MAP8），只能在auto函数中使用*/
#define MPT_AT_SCALAR     0x80u   /**< Scalar 基类型（= 0x80），只能在auto函数中使用*/

/* ---- 元素描述符 mpt_msg_elem_t ----
 *
 * 一个元素 = 描述（ptr/len/cap/type/ext/flags）+ 数据体指针。
 *   容器元素：ptr 指向"子元素数组"（mpt_msg_elem_t*），len 是子元素个数
 *             （map 为键值对数）；标量/字符串：len 是字节数。
 *   cap  ：可写容量（原地写审查用；En 路径时 = len）
 *   flags：bit0 MANAGED / bit1 ENDIAN / bit2 BITORDER（见辅助宏）
 */
typedef struct 
{
    void*     ptr;    /**< 数据体指针（容器时指向子元素数组）*/
    mpt_len_t len;    /**< 数据字节数（容器时为子元素数）*/
    mpt_len_t cap;    /**< 可写容量（原地写审查）*/
    uint8_t   type;   /**< 类型码（MPT_DT_*）*/
    uint8_t   ext;    /**< 扩展类型码（仅 FixExt/VarExt）*/
    uint8_t   flags;  /**< 位标志：MANAGED/ENDIAN/BITORDER */
}mpt_msg_elem_t;

/* ---- 编解码上下文 mpt_msg_codec_t ----
 *
 * 不负责内存管理：buf / view 由调用方提供（view 可为 NULL = 流式）。
 * 分三组：
 *   顺序内核：buf / cap / offset       （线性读写的当前位置）
 *   容器栈  ：ctop / rem_stack / kind_stack / view_cursor
 *             （显式栈，代替递归；深度上限 MPT_MAX_NEST_DEPTH）
 *   随机视图：view / view_cap / view_len / view_used（可选）
 * 另有：frame_off（帧起点）、elem（当前元素 / 解析输出）。*/
typedef struct {
    /* ---- 顺序内核 ---- */
    uint8_t*  buf;      /**< 数据缓冲区（调用方提供）*/
    mpt_len_t cap;      /**< 缓冲区容量（字节）*/
    mpt_len_t offset;   /**< 当前读写偏移 */
    /* ---- 帧 ---- */
    mpt_len_t frame_off;/**< 当前帧起点偏移（0 = 无帧）*/
    /* ---- 容器栈（显式栈）---- */
    uint8_t   ctop;                             /**< 当前层（顶层 = 0）*/
    mpt_len_t rem_stack[MPT_MAX_NEST_DEPTH+1];  /**< 每层剩余元素数 */
    uint8_t   kind_stack[MPT_MAX_NEST_DEPTH+1]; /**< 每层步长（arr=1 / map=2）*/
    mpt_msg_elem_t* view_cursor[MPT_MAX_NEST_DEPTH+1];/**< 每层下一个写入位置 */
    /* ---- 当前元素 ---- */
    mpt_msg_elem_t  elem;     /**< 当前元素信息（De 路径输出）*/
    /* ---- 随机视图（可选）---- */
    mpt_msg_elem_t* view;     /**< 元素数组（随机访问入口）*/
    mpt_len_t       view_cap; /**< view 容量（元素数）*/
    mpt_len_t       view_len; /**< 顶层已用（前向分配，从 0 递增）*/
    mpt_len_t       view_used;/**< 嵌套已用（后向分配，从 view_cap 递减）*/
} mpt_msg_codec_t;

/* ---- 辅助函数 ---- */

/* MPT_Ctx_Create：初始化编解码上下文。
 *   msg_buf/msg_cap：顺序读写缓冲区（必须给）；
 *   view/view_cap  ：随机视图数组（可选，NULL = 流式）。
 *   不分配内存，只记录指针并清零状态（view_len/view_used = 0）。
 *   返回 OK / RESOURCE（ctx 或 msg_buf 为空）。*/
uint16_t MPT_Ctx_Create(mpt_msg_codec_t* ctx, uint8_t* msg_buf, mpt_len_t msg_cap, mpt_msg_elem_t* view, mpt_len_t view_cap);

/* MPT_Ctx_Destroy：清理编解码上下文。
 *   free_buf/free_view：是否释放 buf / view；
 *   会自动释放 view 中带 MANAGED 标记（flags bit0）的 ptr。
 *   注意：MPT_M_FREE 未定义时释放不生效（无堆平台的正常状态）。
 *   清理后 ctx 重置为空。*/
uint16_t MPT_Ctx_Destroy(mpt_msg_codec_t* ctx ,bool free_buf,bool free_view);

/* MPT_Bytes_Reverse：反转缓冲区的 len 个字节（端序转换）。
 *   原地修改，返回 buf（便于链式使用）。*/
uint8_t* MPT_Bytes_Reverse(uint8_t *buf, mpt_len_t len);

/* MPT_Container_Pop：消费当前层一个元素。
 *   更新 ctop / rem_stack / view_cursor；当前层消费完则退栈。
 *   返回：该元素在 view 中的位置（view 为空或已满 → NULL）。
 *   供高速内核使用（不做边界检查）。*/
mpt_msg_elem_t* MPT_Container_Pop(mpt_msg_codec_t* ctx);

/* ===================== 高速内核 =====================
 *
 * 内核：按"已确定的类型"搬运字节，不做边界/合法性检查。
 * 通用约定：
 *   · 调用前 offset 指向 type 之后（内核读 buf[offset-1] 取 type）；
 *   · 返回 NULL ≠ 失败（view==NULL / view 爆了 / 栈溢出，编码已完成）；
 *   · datatype 必须与内核区域匹配；
 *   · 端序/内存/释放见 flags 与 Ctx_Destroy。
 * 接口：En/De 各 6 个内核的签名统一为 MPT_MsgEncoder / MPT_MsgDecoder
 *       函数指针类型，可按需绑定/派发（直接调用仍是默认路径）。
 * 详细见各函数上方注释。
 * ==================================================== */

typedef mpt_msg_elem_t* (*MPT_MsgEncoder)(mpt_msg_codec_t* ctx, const void* data, mpt_len_t data_len, uint8_t ext);
typedef mpt_msg_elem_t* (*MPT_MsgDecoder)(mpt_msg_codec_t* ctx, void** data, mpt_len_t* data_len, uint8_t* ext);

/* ---- MPT_En_Byte：编码单字节（值 = 类型码）
 * 【用途】把 1 字节值编码到 buf（type 字节即值本身）。
 * 【参数】data / data_len / ext 均未用（值由调用方先写入 buf[offset-1]）。
 * 【返回】view 位置（NULL = 无 view 位置）。
 * 【安全边界】调用前 offset ≥ 1；不检查 cap；不检查 offset,注意主动截断frame帧。
 * 【案例】
 *     ctx->buf[ctx->offset++] = 0x05;          // 写 type（值）
 *     slot = MPT_En_Byte(ctx, NULL, 0, 0);     // 只做 Pop
 */
mpt_msg_elem_t* MPT_En_Byte(mpt_msg_codec_t* ctx, const void* data, mpt_len_t data_len, uint8_t ext);
/* ---- MPT_De_Byte：解码单字节（标签类）
 * 【用途】读取 type 字节，*data 指向它。
 * 【参数】*data 输出（指向 buf[offset-1]）；*data_len 输出 1；*ext 输出 0（可 NULL）。
 * 【返回】view 位置。
 * 【安全边界】调用前 offset 已指向 type 之后；不检查 cap。
 * 【案例】
 *     void *p; mpt_len_t n; uint8_t ext;
 *     MPT_De_Byte(ctx, &p, &n, &ext);          // p → type 字节, n=1
 */
mpt_msg_elem_t* MPT_De_Byte(mpt_msg_codec_t* ctx, void** data, mpt_len_t* data_len, uint8_t* ext);

/* ---- MPT_En_Scalar：编码定长标量
 * 【用途】写入 type +（FixExt 时）ext + 数据体（N=1<<(type&3) 字节）。
 * 【参数】data：数据体（N 字节）；data_len：会被 MPT_GET_LEN(type) 覆盖；ext：FixExt 用。
 * 【返回】view 位置。
 * 【安全边界】data 必须 ≥ N 字节；不检查 cap；大端时由 MPT_BE 自动反转,注意主动截断frame帧。
 * 【案例】
 *     ctx->buf[ctx->offset++] = MPT_DT_INT32;
 *     MPT_En_Scalar(ctx, &v32, 4, 0);
 */
mpt_msg_elem_t* MPT_En_Scalar(mpt_msg_codec_t* ctx, const void* data, mpt_len_t data_len, uint8_t ext);
/* ---- MPT_De_Scalar：解码定长标量
 * 【用途】读 type（+FixExt 的 ext）+ 数据体；*data 指向 buf 内（0 拷贝）。
 * 【参数】*data、*data_len、*ext 输出（*ext 可 NULL，但 offset 照样跳过 T）。
 * 【返回】view 位置。
 * 【安全边界】不检查 cap；ext 为 NULL 时 ext 字节仍被跳过。
 * 【案例】
 *     void *p; mpt_len_t n; uint8_t ext;
 *     MPT_De_Scalar(ctx, &p, &n, &ext);        // p 指向数据体
 */
mpt_msg_elem_t* MPT_De_Scalar(mpt_msg_codec_t* ctx, void** data, mpt_len_t* data_len, uint8_t* ext);

/* ---- MPT_En_FixBuf：编码短字符串（FixStr）
 * 【用途】写 type（0xA0|len）+ 数据（≤31 字节）。
 * 【参数】data：数据体；data_len：长度（>31 会被 &0x1F 静默截断）；ext 未用。
 * 【返回】view 位置。
 * 【安全边界】data_len 必须 ≤ 31；不检查 cap,注意主动截断frame帧。
 * 【案例】
 *     ctx->buf[ctx->offset++] = 0xA0 | 5;
 *     MPT_En_FixBuf(ctx, "hello", 5, 0);
 */
mpt_msg_elem_t* MPT_En_FixBuf(mpt_msg_codec_t* ctx, const void* data, mpt_len_t data_len, uint8_t ext);
/* ---- MPT_De_FixBuf：解码短字符串
 * 【用途】len = type & 0x1F；*data 指向 buf 内（0 拷贝）。
 * 【参数】*data、*data_len 输出；*ext 输出 0。
 * 【返回】view 位置。
 * 【安全边界】len ≤ 31（由 type 决定）；不检查 cap。
 * 【案例】
 *     void *p; mpt_len_t n;
 *     MPT_De_FixBuf(ctx, &p, &n, NULL);        // p → 字符串
 */
mpt_msg_elem_t* MPT_De_FixBuf(mpt_msg_codec_t* ctx, void** data, mpt_len_t* data_len, uint8_t* ext);

/* ---- MPT_En_VarBuf：编码变长块（Bin/Str/Layout/Ext）
 * 【用途】写 type（+Ext 的 ext）+ len + 数据体。
 * 【参数】data：数据体；data_len：数据字节数（不含 len 字段）；ext：Ext 用。
 * 【返回】view 位置。
 * 【安全边界】len 字段宽 = 1<<(type&3)，用 MPT_LEN_COPY 截取；
 *             大端反转整个 mpt_len_t 后写入；不检查 cap,注意主动截断frame帧。
 * 【案例】
 *     ctx->buf[ctx->offset++] = MPT_DT_STR8;
 *     MPT_En_VarBuf(ctx, s, strlen(s), 0);
 */
mpt_msg_elem_t* MPT_En_VarBuf(mpt_msg_codec_t* ctx, const void* data, mpt_len_t data_len, uint8_t ext);
/* ---- MPT_De_VarBuf：解码变长块
 * 【用途】读 type/len（+Ext 的 ext）/数据体；*data 指向 buf（0 拷贝）。
 * 【参数】*data、*data_len 输出（*ext 可 NULL）。
 * 【返回】view 位置。
 * 【安全边界】len 先清零再 memcpy；大端反转整个 mpt_len_t；不检查 cap。
 * 【案例】
 *     void *p; mpt_len_t n; uint8_t ext;
 *     MPT_De_VarBuf(ctx, &p, &n, &ext);        // p → 数据体, n → 长度
 */
mpt_msg_elem_t* MPT_De_VarBuf(mpt_msg_codec_t* ctx, void** data, mpt_len_t* data_len, uint8_t* ext);

/* ---- MPT_En_Container：编码容器头（Arr/Map）
 * 【用途】写 type + len，压栈（ctop++、rem_stack、view_cursor 分配）。
 * 【参数】data：可选用户容器（非 NULL 时作为本层 view 位置）；
 *         data_len：元素数（不是字节数）；ext 未用。
 * 【返回】view 位置。
 * 【安全边界】data_len*KIND 不得超 view 容量（En_Container 内有检查）；
 *             不检查 buf 的 cap；栈满返回 NULL,注意主动截断frame帧。
 * 【案例】
 *     ctx->buf[ctx->offset++] = MPT_DT_ARR8;
 *     MPT_En_Container(ctx, NULL, 2, 0);       // 2 个子元素，随后编码子元素
 */
mpt_msg_elem_t* MPT_En_Container(mpt_msg_codec_t* ctx, const void* data, mpt_len_t data_len, uint8_t ext);
/* ---- MPT_De_Container：解码容器头
 * 【用途】读 type + len，压栈（同上）；*data 为用户容器（入参非空时）。
 * 【参数】*data_len 输出元素数；*ext 未用。
 * 【返回】view 位置。
 * 【安全边界】同 En_Container；不检查 cap。
 * 【案例】
 *     void *c = NULL; mpt_len_t n;
 *     MPT_De_Container(ctx, &c, &n, NULL);     // n 个子元素
 */
mpt_msg_elem_t* MPT_De_Container(mpt_msg_codec_t* ctx, void** data, mpt_len_t* data_len, uint8_t* ext);

/* ---- MPT_En_Frame：编码帧（转义+定界）
 * 【用途】逐字节写数据，0xCA 转义为 0xCA 0xCA；新帧写 0xCA 并记录 frame_off。
 * 【参数】data：数据；data_len：字节数；ext 未用。
 * 【返回】新帧才返回 Pop；续写返回 NULL。
 * 【安全边界】frame_off = 0 表示无帧（帧前必有 0xCA，故 frame_off ≥1）；
 *             遇到尾部空间不足会截断；结束后需 MPT_En_Frame_end 收尾。
 * 【案例】
 *     ctx->buf[ctx->offset++] = MPT_DT_FRAME;  // 帧头
 *     MPT_En_Frame(ctx, p, n, 0);
 *     MPT_En_Frame_end(ctx);                   // 写 0xCA 0x35
 */
mpt_msg_elem_t* MPT_En_Frame(mpt_msg_codec_t* ctx, const void* data, mpt_len_t data_len, uint8_t ext);
/* ---- MPT_De_Frame：解码帧（就地反转义）
 * 【用途】读帧数据，就地反转义（读/写双指针）；遇 0xCA 0x35 结束。
 * 【参数】*data：本次起点；*data_len：本次长度；*ext：0x80 = 未读完/续行。
 * 【返回】新帧才返回 Pop；续读返回 NULL。
 * 【安全边界】就地反转义会改 buf；*data 是"本次"起点（拼接由上层累积）；
 *             不检查 cap（到 cap 即止）。
 * 【案例】
 *     void *p; mpt_len_t n; uint8_t ext;
 *     MPT_De_Frame(ctx, &p, &n, &ext);         // ext&0x80 → 还有下一段
 */
mpt_msg_elem_t* MPT_De_Frame(mpt_msg_codec_t* ctx, void** data, mpt_len_t* data_len, uint8_t* ext);

/* ===================== 封装层 =====================
 *
 * 封装层在内核之上，负责"自动派生"与"批量 view 存取"：
 *   1. MPT_ParamType_t  —— 零心智类型（各语言原生类型名的直译，如 MPT_int）
 *   2. En_Auto / De_Auto —— 单元素自动派生（基类型 + 长度 → 具体格式码）
 *   3. En_All / De_All   —— view 批量存取（En 树形递归 / De 线性循环）
 *
 * 与内核的区别：封装层带 cap / 参数检查，内核不做检查（调用方保证）。
 * ==================================================== */

/* ---- MPT_ParamType_t：零心智类型 ----
 *
 * 各语言【原生类型名】的直译：写 MPT_int = 写 int，MPT_long = 写 long，
 * MPT_char = 写 char。宽度由 sizeof() 在本平台决定（用户不用关心 16/32/64）。
 * 迁移到其他语言时"照搬类型名"，不要照搬宽度：
 *   Java int=32 → 仍写 MPT_int；Python int 任意精度 → 按值域选最窄的 MPT_intN_t；
 *   JS/JSON number → 按值域/精度自动扫描。
 * 要"跨平台字节级一致" → 用固定宽度（MPT_int32_t / MPT_uint16_t 等）。
 * ==================================================================== */
typedef uint8_t MPT_ParamType_t;

/* ---- 固定宽度 ---- */
#define MPT_uint8_t   MPT_DT_UINT8    /**< uint8 */
#define MPT_uint16_t  MPT_DT_UINT16   /**< uint16 */
#define MPT_uint32_t  MPT_DT_UINT32   /**< uint32 */
#define MPT_uint64_t  MPT_DT_UINT64   /**< uint64 */
#define MPT_int8_t    MPT_DT_INT8     /**< int8 */
#define MPT_int16_t   MPT_DT_INT16    /**< int16 */
#define MPT_int32_t   MPT_DT_INT32    /**< int32 */
#define MPT_int64_t   MPT_DT_INT64    /**< int64 */
#define MPT_float     MPT_DT_FLOAT32  /**< float32 */
#define MPT_double    MPT_DT_FLOAT64  /**< float64 */
#define MPT_bool      MPT_DT_BOOL     /**< bool（0/1）*/

/* ---- 基类型（交给 En_Auto 派生具体码）---- */
#define MPT_string    MPT_AT_STR      /**< 字符串基类型 */
#define MPT_bin       MPT_AT_BIN      /**< 二进制基类型 */
#define MPT_buf       MPT_AT_BIN      /**< 同 bin */
#define MPT_layout    MPT_AT_LAYOUT   /**< 位置式结构基类型 */
#define MPT_ext       MPT_AT_EXT      /**< 扩展类型基类型 */
#define MPT_frame     MPT_DT_FRAME    /**< 帧（0xCA）*/
#define MPT_NULL      MPT_DT_NIL      /**< nil（约定值）*/

/* ---- C 别名 ---- */
#define MPT_unsigned_short      MPT_DT_UINT16 /**< unsigned short */
#define MPT_unsigned_long_long  MPT_DT_UINT64 /**< unsigned long long */
#define MPT_short               MPT_DT_INT16  /**< short */
#define MPT_long_long           MPT_DT_INT64  /**< long long */

/* ---- 自适应（宽度随平台）---- */
#define MPT_char                MPT_DT_FIXEXT8 | MPT_LOG2(sizeof(char)) /**< char（恒 1 字节）*/
#define MPT_int                 MPT_DT_INT8    | MPT_LOG2(sizeof(int))  /**< 本平台 int */
#define MPT_long                MPT_DT_INT8    | MPT_LOG2(sizeof(long)) /**< 本平台 long */
#define MPT_unsigned_int        MPT_DT_UINT8   | MPT_LOG2(sizeof(unsigned int)) /**< 本平台 unsigned int */
#define MPT_unsigned_long       MPT_DT_UINT8   | MPT_LOG2(sizeof(unsigned long))/**< 本平台 unsigned long */

/* ---- 类型判别（Auto / 硬件共用）----
 *
 * 掩码树：4 级掩码 + 1 个掩码比较 + 1 个相等比较，覆盖全部 256 码点。
 *   t & 0x80 == 0              → 标签类（0x00-0x7F，正 FixInt）
 *   t & 0x80 == 1
 *     t & 0x40 == 0            （0x80-0xBF）
 *       t & 0x20 == 1          → FixBuf（0xA0-0xBF）
 *       t & 0x20 == 0          （0x80-0x9F）
 *         t & 0x10 == 0        → Scalar（0x80-0x8F）
 *         t & 0x10 == 1        → VarBuf（0x90-0x9F）
 *     t & 0x40 == 1            （0xC0-0xFF）
 *       (t & 0xF8) == 0xC0     → Container（0xC0-0xC7）
 *       t == 0xCA              → Frame
 *       其余                   → 标签类（0xC8-0xC9, 0xCB-0xFF）
 * 软件写成 if 链（4 次比较），硬件即 4 级 mux（组合，1 周期）。
 * ==================================================== */

/* ---- MPT_En_Auto：单元素自动编码
 * 【用途】按 auto_type 派生具体格式码、写 buf；按 data_len 选长度字段宽度。
 * 【参数】auto_type：用 MPT_AT_*（基类型）或具体码；data：数据体；
 *         data_len：字节数（容器时为元素数）；ext：Ext 类型用；flags：ENDIAN 等。
 * 【返回】OK / RESOURCE（cap 不足）/ STATE（参数非法）。
 * 【安全边界】内部按 need 预检 cap；非 frame 前会先 MPT_En_Frame_end；
 *             flags&ENDIAN 会整块反转 data（写后恢复）。
 * 【案例】
 *     MPT_En_Auto(ctx, &v, MPT_DT_INT32, 4, 0, 0);
 */
uint16_t MPT_En_Auto(mpt_msg_codec_t* ctx,void* data, uint8_t auto_type, mpt_len_t data_len, uint8_t ext,uint8_t flags);
/* ---- MPT_De_Auto：单元素自动解码
 * 【用途】读 type → 派发到对应内核；结果写 ctx->elem（并填 view 位置）。
 * 【参数】data：目标缓冲（非容器）或用户 view 容器（容器分支）；
 *         data_type/data_len/ext：可 NULL（不输出）。
 * 【返回】OK / STATE（ctx 空）/ RESOURCE（cap 不足）。
 * 【安全边界】data 可为 NULL（只填 type/len）；容器分支 data 作"用户 view 容器"；
 *             不检查 view 溢出（由 De_* 内部处理）。
 * 【案例】
 *     MPT_De_Auto(ctx, NULL, NULL, NULL, NULL, 0);   // 只填 view/elem
 */
uint16_t MPT_De_Auto(mpt_msg_codec_t* ctx, void* data, uint8_t* data_type, mpt_len_t* data_len, uint8_t* ext,uint8_t flags);

/* ---- MPT_En_All：view 批量编码（树形、递归）
 * 【用途】按 view 树递归编码：容器先 En_Auto（头+压栈）再递归子元素。
 * 【参数】view：树形（容器 e->ptr 指向子数组，e->len 为子元素数）；
 *         view_len：顶层元素数。
 * 【返回】错误码（按位或汇总）。
 * 【安全边界】view 会被写回 elem 描述符（故非 const）；e->ptr 为空即报 STATE；
 *             递归深度受 MPT_MAX_NEST_DEPTH 限制。
 * 【案例】
 *     MPT_En_All(ctx, view, view_len);
 */
uint16_t MPT_En_All(mpt_msg_codec_t *ctx, mpt_msg_elem_t *view, mpt_len_t view_len);
/* ---- MPT_De_All：view 批量解码（线性）
 * 【用途】循环 De_Auto 直到 offset == cap；嵌套元素自动用 view 后段。
 * 【参数】view：线性 view（可 NULL，沿用 Ctx_Create 时的 view）；
 *         view_cap：view 容量。
 * 【返回】错误码。
 * 【安全边界】传 view 时重设 ctx->view/view_cap 并重置 view_len/view_used/view_cursor[0]；
 *             未传 view 且 ctx->view 为空则报 STATE。
 * 【案例】
 *     MPT_De_All(ctx, view, view_cap);
 */
uint16_t MPT_De_All(mpt_msg_codec_t *ctx,mpt_msg_elem_t *view, mpt_len_t view_cap);

/* ===================== 应用层 =====================
 *
 * 应用层在内核/封装之上，按业务语义组织数据。
 *
 * 下面给出两个典型案例（不是固定的）：
 *   1. MPT_Layout_Encode/Decode —— 位置式结构
 *      （schema[a].data = &schema[b].len，自描述 [len 表][data]）
 *   2. MPT_Key_Encode/Decode    —— map 的键
 *      （fixint 或 string）
 *
 * 应用层是可拓展的：用户可基于内核/Auto/All 继续写自己的应用层函数
 * （自定义结构、协议字段、业务报文……），不必局限在这两个案例。
 * ==================================================== */

/* ---- mpt_layout_schema_t：一段（字段）的描述 ----
 *
 * schema[i] 描述第 i 段：data 指向数据，len 是长度，flags 是处理方式。
 *   data  : 段数据（Encode 时是源；Decode 时非空=拷贝到它，空=0 拷贝）
 *   len   : 段长度（字节）
 *   flags : 段标志（bit1 ENDIAN：端序调整）
 *
 * 【默认用法】schema 由调用方给出（外部长度表）：
 *   各段 data 指向实际数据、len 为长度；Encode/Decode 按表顺序处理。
 *   这是最主要的用法——不需要在线上写长度表。
 *
 * 【自描述用法（可选扩展）】schema[a].data = &schema[b].len（要求 a < b）
 *   → a 段写的是 b 段的长度（长度表折叠进 schema 自身）；
 *       a > b 不允许（b 的长度尚未确定）。
 *   两次 Encode 可拼出 [len 表][data]：先写 len 表、再写数据。
 */
typedef struct 
{
  void*     data; /**< 段数据（Encode 源 / Decode 目标）*/
  mpt_len_t len;  /**< 段长度（字节）*/
  uint8_t   flags;/**< 段标志（ENDIAN 等）*/
}mpt_layout_schema_t;

/* ---- MPT_Layout_Encode：按 schema 写入 layout
 * 【用途】把各段按 len 顺序写入 layout->ptr（受 cap 限制）。
 * 【参数】layout：目标 elem（ptr=目标缓冲、cap=容量）；len_schema：段表；
 *         count：段数；offset：写入起点（NULL → 从 layout->len 起算并递增）。
 * 【返回】OK / STATE（参数空）/ RESOURCE（cap 不足）。
 * 【安全边界】每段前检查 offset+len ≤ cap；offset 非 NULL 时强制覆盖
 *             （不改 layout->len）；ENDIAN 块会临时反转后恢复。
 * 【案例】
 *     mpt_len_t of = 0;
 *     MPT_Layout_Encode(&layout, schema, count, &of);
 */
uint16_t MPT_Layout_Encode(mpt_msg_elem_t* layout,mpt_layout_schema_t* len_schema,mpt_len_t count, mpt_len_t* offset);
/* ---- MPT_Layout_Decode：按 schema 读出 layout
 * 【用途】按 len 顺序从 layout->ptr 读各段。
 * 【参数】data 非空 → 拷贝到 data；data 为空 → 0 拷贝（指向 buf）。
 *         offset：NULL → 从 0 起算；非 NULL → 从 *offset 起算。
 * 【返回】OK / STATE / RESOURCE（越界）。
 * 【安全边界】每段前检查 offset+len ≤ layout->len；
 *             ENDIAN 段会【原地反转 buf、不恢复】（0 拷贝的代价）。
 * 【案例】
 *     mpt_len_t of = 0;
 *     MPT_Layout_Decode(&layout, schema, count, &of);
 */
uint16_t MPT_Layout_Decode(mpt_msg_elem_t* layout,mpt_layout_schema_t* len_schema,mpt_len_t count, mpt_len_t* offset);

/* ---- MPT_Key_Encode：编码 map 的键
 * 【用途】把 key（mpt_msg_elem_t：ptr 指向 key 数据、len 为长度）编码为
 *        map 键：fixint（单字节）或 string（FixStr/Str8-64）。
 * 【参数】ctx：编解码上下文；key->ptr/len/flags：数据、长度、标志。
 * 【返回】OK / STATE（参数或 key->len==0）/ RESOURCE（cap 不足）。
 * 【安全边界】key->len == 0 拒绝；编码前会先 MPT_En_Frame_end；
 *             fixint 时写 k1 单字节（值=类型码）；FixStr 用 0xA0|len；
 *             长串用 STR 基类型 + 长度字段（含大端转换）；
 *             ENDIAN 会整块反转 key->ptr（写后恢复）。
 *             末尾 slot->type 取实际编码的 type（buf[_off]）。
 * 【案例】
 *     mpt_msg_elem_t key = { .ptr="k", .len=1, .flags=0 };
 *     MPT_Key_Encode(ctx, &key);
 */
uint16_t MPT_Key_Encode(mpt_msg_codec_t* ctx,mpt_msg_elem_t* key);
/* ---- MPT_Key_Decode：解码 map 的键
 * 【用途】从 buf 读出 key（fixint 或 string），填 key 描述符。
 * 【参数】key->type/len/cap 输出；key->ptr 非空 → 拷贝到该缓冲；
 *         为空 → 0 拷贝（指向 buf 内部）。
 * 【返回】OK / STATE / RANGE（非 key 类型）/ RESOURCE（cap 不足）。
 * 【安全边界】各段先检查 cap；str 长度字段用 MPT_LEN_COPY 截取；
 *             key->ptr 为空时 key->ptr = 指向 buf（0 拷贝）；
 *             ENDIAN 会【原地反转 buf、不恢复】。
 * 【案例】
 *     mpt_msg_elem_t key = { .ptr = NULL };
 *     MPT_Key_Decode(ctx, &key);   // key.ptr → buf 内, key.len = 长度
 */
uint16_t MPT_Key_Decode(mpt_msg_codec_t* ctx,mpt_msg_elem_t* key);


#endif // MPT_MSG_H