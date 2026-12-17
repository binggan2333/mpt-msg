#include "mpt_msg.h"
#include <string.h>  // memcpy

// 内核层
uint16_t MPT_Ctx_Create(mpt_msg_codec_t* ctx,
                        uint8_t* msg_buf, mpt_len_t msg_cap,
                        mpt_msg_elem_t* view, mpt_len_t view_cap)
{// 不管理内存；view_cap 需含所有嵌套（arr/map）的元素数
    if (msg_buf == NULL || ctx == NULL) return MPT_RET_LAYER_MSG|MPT_RET_CLASS_RESOURCE;
    ctx->buf = msg_buf;
    ctx->cap = msg_cap;
    ctx->offset = 0;
    ctx->frame_off = 0;
    ctx->ctop = 0;
    int i;
    for(i=0;i<MPT_MAX_NEST_DEPTH+1;i++)
    {
        ctx->rem_stack[i]=0;
        ctx->kind_stack[i]=0;
        ctx->view_cursor[i] = NULL;
    }
    /* 顶层语义：步长 1（arr）、剩余 -1（无限，永不归零） */
    ctx->kind_stack[0] = 1;
    ctx->rem_stack[0] = (mpt_len_t)(-1);
    memset(&ctx->elem, 0, sizeof(mpt_msg_elem_t));
    if(view != NULL)
    {
        ctx->view = view;
        ctx->view_cap = view_cap;
        ctx->view_len = 0;
        ctx->view_used = 0;
        memset(view, 0, (size_t)view_cap * sizeof(mpt_msg_elem_t)); 
        ctx->view_cursor[0] = view; /* 顶层从 view[0] 前向分配 */
    }
    else
    {
        ctx->view = NULL;
        ctx->view_cap = 0;
        ctx->view_len = 0;
        ctx->view_used = 0;
        ctx->view_cursor[0] = NULL;
    }
    return MPT_RET_OK;
}

uint16_t MPT_Ctx_Destroy(mpt_msg_codec_t* ctx ,bool free_buf,bool free_view)
{// 释放在前、清空在后；MPT_M_FREE 未定义时整段释放被跳过
    if (ctx == NULL) return MPT_RET_LAYER_MSG|MPT_RET_CLASS_RESOURCE;
    int i= 0;
#ifdef MPT_M_FREE
    if (free_buf) MPT_M_FREE(ctx->buf);
    if(ctx->view != NULL)
    {/* 遍历 view，释放带 MANAGED 标签的 ptr */
        for(i=0;i<ctx->view_cap;i++)
        {
            if(ctx->view[i].ptr != NULL && (ctx->view[i].flags&MPT_MSG_FLAG_MANAGED))
                MPT_M_FREE(ctx->view[i].ptr);
        }
        if(free_view) MPT_M_FREE(ctx->view);
    }
#endif
    /* 清空状态（释放之后才清）*/
    ctx->buf = NULL;
    ctx->cap = 0;
    ctx->offset = 0;
    ctx->frame_off = 0;
    ctx->ctop = 0;
    for(i=0;i<MPT_MAX_NEST_DEPTH+1;i++)
    {
        ctx->rem_stack[i]=0;
        ctx->kind_stack[i]=0;
        ctx->view_cursor[i] = NULL;
    }
    memset(&ctx->elem, 0, sizeof(mpt_msg_elem_t));
    if(ctx->view != NULL)
    {
        ctx->view = NULL;
        ctx->view_cap = 0;
        ctx->view_len = 0;
        ctx->view_used = 0;
    }
    return MPT_RET_OK;
}
/* 反转 len 个字节（端序转换）；len = 1/2/4/8 时常见。
 * 空/0 长度安全；原地修改，返回 buf 便于链式使用。*/
uint8_t* MPT_Bytes_Reverse(uint8_t *buf, mpt_len_t len)
{
    mpt_len_t i;
    for (i = 0; i < len / 2; i++) {
        uint8_t t = buf[i];
        buf[i] = buf[len - 1 - i];
        buf[len - 1 - i] = t;
    }
    return buf;
}

mpt_msg_elem_t* MPT_Container_Pop(mpt_msg_codec_t* ctx)
{
    mpt_msg_elem_t* ret = NULL;

    if (ctx->rem_stack[ctx->ctop] == 0) return ret; /* 防下溢 */
    if (ctx->ctop == 0 ) ctx->view_len++;           /* 顶层计数 */

    if(ctx->view_cursor[ctx->ctop])
    {
        ret = ctx->view_cursor[ctx->ctop];
        if(ctx->view_used+ctx->view_len < ctx->view_cap) 
            ctx->view_cursor[ctx->ctop] += 1;       /* 游标前移（爆了则不动）*/
    }
    ctx->rem_stack[ctx->ctop]--;
    if (ctx->rem_stack[ctx->ctop] == 0 && ctx->ctop > 0) ctx->ctop--;   /* 退栈 */
    return ret;
}

/* view 线性遍历案例（不作为标准库接口）*/
static inline mpt_msg_elem_t* MPT_View_Peek(mpt_msg_codec_t *ctx)
{
    mpt_msg_elem_t* ret = NULL;
    uint8_t top = ctx->ctop;
    /* 当前层无剩余 → 退一层（根层则返回 NULL）*/
    if (ctx->rem_stack[ctx->ctop] == 0 && (top == 0 || ctx->rem_stack[top--] == 0))
        return NULL;
    if(ctx->view ) ret = ctx->view_cursor[top]; 
    return ret;
}

/* 只做 Pop；type 字节（= 值）由调用方先写 */
mpt_msg_elem_t* MPT_En_Byte(mpt_msg_codec_t* ctx, const void* data, mpt_len_t data_len, uint8_t ext)
{
    return MPT_Container_Pop(ctx);
}
/* 读 type 字节（offset-1），*data 指向它；*data_len=1 */
mpt_msg_elem_t* MPT_De_Byte(mpt_msg_codec_t* ctx, void** data, mpt_len_t* data_len, uint8_t* ext)
{// 
    if(ext) *ext = 0;
    if(data_len) *data_len = 1; 
    *data = &ctx->buf[ctx->offset-1]; 
    return MPT_Container_Pop(ctx);
}

/* 写 1<<(type&3) 字节数据体；FixExt 多写 1 字节 ext */
mpt_msg_elem_t* MPT_En_Scalar(mpt_msg_codec_t* ctx, const void* data, mpt_len_t data_len, uint8_t ext)
{
    uint8_t data_type = ctx->buf[ctx->offset-1];
    data_len = MPT_GET_LEN(data_type);  /* 覆盖传入的 data_len */
    if (IS_EXT(data_type)) ctx->buf[ctx->offset++] = ext;   /* FixExt：写 T */
    memcpy(ctx->buf + ctx->offset, data, data_len);
    ctx->offset += data_len;
    return MPT_Container_Pop(ctx);
}
/* 读数据体（0 拷贝）；FixExt 先读 ext 并跳过 */
mpt_msg_elem_t* MPT_De_Scalar(mpt_msg_codec_t* ctx, void** data, mpt_len_t* data_len, uint8_t* ext)
{
    uint8_t data_type = ctx->buf[ctx->offset-1];
    if (IS_EXT(data_type)) {
        if (ext) *ext = ctx->buf[ctx->offset];
        ctx->offset++;  /* 不论 ext 是否 NULL 都跳过 */
    }
    uint8_t len = MPT_GET_LEN(data_type);
    if(data_len) *data_len = len;
    *data = &ctx->buf[ctx->offset];
    ctx->offset += len;
    return MPT_Container_Pop(ctx);
}

/* FixStr：写 type（0xA0|len）+ len 字节数据；len = data_len & 0x1F（>31 截断） */
mpt_msg_elem_t* MPT_En_FixBuf(mpt_msg_codec_t* ctx, const void* data, mpt_len_t data_len, uint8_t ext)
{
    uint8_t len = data_len & 0x1F;
    ctx->buf[ctx->offset-1] = (uint8_t)(MPT_DT_FIXSTR | len);   /* 按 len 重写 type 低 5 位 */
    memcpy(ctx->buf + ctx->offset, data, len);
    ctx->offset += len;
    return MPT_Container_Pop(ctx);
}
/* FixStr：len = type & 0x1F；0 拷贝（*data 指向 buf） */
mpt_msg_elem_t* MPT_De_FixBuf(mpt_msg_codec_t* ctx, void** data, mpt_len_t* data_len, uint8_t* ext)
{
    if(ext) *ext = 0;
    uint8_t len = MPT_FIX_LEN(ctx->buf[ctx->offset-1]);
    if(data_len) *data_len = len;
    *data = &ctx->buf[ctx->offset];
    ctx->offset += len;
    return MPT_Container_Pop(ctx);
}

/* 写 len（+Ext 的 T）+ 数据；type_len 由 MPT_GET_LEN 定；
 * 大端反转整个 mpt_len_t；memset 保证高字节为 0。*/
mpt_msg_elem_t* MPT_En_VarBuf(mpt_msg_codec_t* ctx, const void* data, mpt_len_t data_len, uint8_t ext)
{
    uint8_t data_type = ctx->buf[ctx->offset-1];
    if(IS_EXT(data_type)) ctx->buf[ctx->offset++] = ext;    /* T 紧跟 type */
    uint8_t type_len = MPT_GET_LEN(data_type);
    memset(ctx->buf + ctx->offset, 0, type_len);            /* 高字节清 0 */
#ifdef MPT_BE
    mpt_len_t data_len_be = data_len;
    MPT_Bytes_Reverse((uint8_t*)&data_len_be, sizeof(mpt_len_t));
    memcpy(ctx->buf + ctx->offset, &data_len_be, MPT_LEN_COPY(type_len));
#else
    memcpy(ctx->buf + ctx->offset, &data_len, MPT_LEN_COPY(type_len));
#endif
    ctx->offset += type_len;
    memcpy(ctx->buf + ctx->offset, data, data_len);
    ctx->offset += data_len;
    return MPT_Container_Pop(ctx);
}
/* 读 len（+Ext 的 T）+ 数据；0 拷贝 */
mpt_msg_elem_t* MPT_De_VarBuf(mpt_msg_codec_t* ctx, void** data, mpt_len_t* data_len, uint8_t* ext)
{
    uint8_t data_type = ctx->buf[ctx->offset-1];
    if (IS_EXT(data_type)) {
        if (ext) *ext = ctx->buf[ctx->offset];
        ctx->offset++;  /* 跳过 T（不论 ext 是否 NULL）*/
    }
    uint8_t type_len = MPT_GET_LEN(data_type);
    mpt_len_t len = 0;
    memcpy(&len, ctx->buf + ctx->offset, MPT_LEN_COPY(type_len));   /* len 先清零 */
#ifdef MPT_BE
    MPT_Bytes_Reverse((uint8_t*)&len, sizeof(mpt_len_t));
#endif
    if(data_len) *data_len = len;
    ctx->offset += type_len;
    *data = &ctx->buf[ctx->offset];
    ctx->offset += len;
    return MPT_Container_Pop(ctx); 
}

// 结构化栈管理层
mpt_msg_elem_t* MPT_En_Container(mpt_msg_codec_t* ctx, const void* data, mpt_len_t data_len, uint8_t ext)
{// data 是可选"用户容器"（非 NULL 时作为本层 view_cursor）
    uint8_t data_type = ctx->buf[ctx->offset-1];
    if(ctx->ctop>=MPT_MAX_NEST_DEPTH && ctx->rem_stack[ctx->ctop] > 0) return NULL; /* 栈溢出 */
    mpt_len_t need = data_len * MPT_KIND_OF(data_type); /* 原子个数 */

    uint8_t type_len = MPT_GET_LEN(data_type);
#ifdef MPT_BE
    mpt_len_t data_len_be = data_len;
    MPT_Bytes_Reverse((uint8_t*)&data_len_be, sizeof(mpt_len_t));
    memcpy(ctx->buf + ctx->offset, &data_len_be, MPT_LEN_COPY(type_len));
#else
    memcpy(ctx->buf + ctx->offset, &data_len, MPT_LEN_COPY(type_len));
#endif
    ctx->offset += type_len;
    mpt_msg_elem_t* ret = MPT_Container_Pop(ctx);           /* 消费当前层一个元素 */
    /* 入栈 */
    if(ctx->rem_stack[ctx->ctop] > 0) ctx->ctop++;          /* 仅当前层有剩余时上移 */
    ctx->kind_stack[ctx->ctop] = MPT_KIND_OF(data_type);    /* 步长：arr=1/map=2 */
    ctx->rem_stack[ctx->ctop] = need;
    if(ctx->view)
    {
        ctx->view_used += need;
        if(ctx->view_used+ctx->view_len < ctx->view_cap) 
            ctx->view_cursor[ctx->ctop] = ctx->view + (ctx->view_cap - ctx->view_used); /* 后向前分配 */
    }
    if(data) ctx->view_cursor[ctx->ctop] = (mpt_msg_elem_t*)data;                       /* 用户容器 */
    return ret;
}

mpt_msg_elem_t* MPT_De_Container(mpt_msg_codec_t* ctx, void** data, mpt_len_t* data_len, uint8_t* ext)
{// *data 是可选"用户容器"（入参非 NULL 时作为本层 view_cursor）
    uint8_t data_type = ctx->buf[ctx->offset-1]; 
    if(ctx->ctop>=MPT_MAX_NEST_DEPTH && ctx->rem_stack[ctx->ctop] > 0) return NULL; /* 栈溢出 */

    uint8_t type_len = MPT_GET_LEN(data_type);
    mpt_len_t len = 0;
    memcpy(&len, ctx->buf + ctx->offset, MPT_LEN_COPY(type_len));
#ifdef MPT_BE
    MPT_Bytes_Reverse((uint8_t*)&len, sizeof(mpt_len_t));
#endif
    if(data_len) *data_len = len;
    ctx->offset += type_len;

    mpt_len_t need = len * MPT_KIND_OF(data_type);
    mpt_msg_elem_t* ret = MPT_Container_Pop(ctx);   /* 消费当前层一个元素 */
    /* 入栈（同 En_Container）*/
    if(ctx->rem_stack[ctx->ctop] > 0) ctx->ctop++;
    ctx->kind_stack[ctx->ctop] = MPT_KIND_OF(data_type);
    ctx->rem_stack[ctx->ctop] = need;
    if(ctx->view)
    {
        ctx->view_used += need;
        if(ctx->view_used+ctx->view_len < ctx->view_cap) 
            ctx->view_cursor[ctx->ctop] = ctx->view + (ctx->view_cap - ctx->view_used);
    }
    if(data) ctx->view_cursor[ctx->ctop] = (mpt_msg_elem_t*)(*data);    /* 用户容器 */
    return ret;
}

/* Frame：逐字节写，0xCA 转义为 0xCA 0xCA；空间不足时截断（留 2 字节） */
mpt_msg_elem_t* MPT_En_Frame(mpt_msg_codec_t* ctx, const void* data, mpt_len_t data_len, uint8_t ext)
{
    bool new_frame = (ctx->frame_off == 0);
    if(new_frame) ctx->frame_off = ctx->offset; /* 记帧起点 */
    for (mpt_len_t i = 0; i < data_len; i++)
    {
        if (ctx->offset > ctx->cap - 2) break;  /* 留 2 字节（数据+转义）*/
        ctx->buf[ctx->offset++] = ((uint8_t*)data)[i];
        if(((uint8_t*)data)[i] == MPT_DT_FRAME) ctx->buf[ctx->offset++] = MPT_DT_FRAME; /* 转义 */
    }
    return new_frame ? MPT_Container_Pop(ctx) : NULL;
}
/* 写帧尾 0xCA 0x35；无帧则直接返回 */
void MPT_En_Frame_end(mpt_msg_codec_t* ctx)
{
    if(ctx->frame_off == 0) return;
    ctx->buf[ctx->offset++] = MPT_DT_FRAME;
    ctx->buf[ctx->offset++] = MPT_DT_FRAME_END;
    ctx->frame_off = 0; /* 重置 */
}
/* Frame：就地反转义（读/写双指针）；帧尾 0xCA 0x35 结束 */
mpt_msg_elem_t* MPT_De_Frame(mpt_msg_codec_t* ctx, void** data, mpt_len_t* data_len, uint8_t* ext)
{
    bool new_frame = (ctx->frame_off == 0);
    if(new_frame) ctx->frame_off = ctx->offset;
    *data = &ctx->buf[ctx->offset];     /* 本次起点（拼接由上层）*/
    mpt_len_t i = 0,s = ctx->offset;
    while (ctx->offset < ctx->cap)
    {
        ctx->buf[s+i] = ctx->buf[ctx->offset++];    /* 就地反转义 */
        if(ctx->buf[s+i]!=MPT_DT_FRAME) i++;
        else
        {
            if(ctx->buf[ctx->offset++]==MPT_DT_FRAME) i++;
            else {ctx->frame_off = 0;break;}        /* 帧尾 */
        }
    }
    if(ctx->frame_off!=0&&ext) *ext=0x80;           /* 未读完/续行 */
    if(data_len) *data_len = i;
    return new_frame ? MPT_Container_Pop(ctx) : NULL;
}

// 封装层
uint16_t MPT_En_Auto(mpt_msg_codec_t* ctx,void* data, uint8_t auto_type, mpt_len_t data_len, uint8_t ext,uint8_t flags)
{
    if(ctx == NULL||data == NULL) return MPT_RET_LAYER_MSG|MPT_RET_CLASS_STATE;
    mpt_msg_elem_t* elem =NULL;
    uint8_t type_l = 0x00;
    if(data_len>0xFFFFFFFFu)  type_l = 0x03;
    else if(data_len>0xFFFFu) type_l = 0x02;
    else if(data_len>0xFFu)   type_l = 0x01;
    /* 预估所需字节：type + data + 1 + ext? + len? */
    mpt_len_t need = ctx->offset+data_len + 1 + ((auto_type&0xE0)==0x80)*(IS_EXT(auto_type)) + (((auto_type&0xF0)==0x90)||((auto_type&0xF8)==0xC0))*(MPT_GET_LEN(type_l));

    if(ctx->cap < need) return MPT_RET_LAYER_MSG|MPT_RET_CLASS_RESOURCE;
    if(flags&MPT_MSG_FLAG_ENDIAN) MPT_Bytes_Reverse(data,data_len);
    if(auto_type == 0xCA)
    {/* Frame：新帧写 0xCA */
        if(ctx->frame_off == 0)ctx->buf[ctx->offset++] = auto_type;
        elem = MPT_En_Frame(ctx,data,data_len,ext);
    }
    else
    {
        MPT_En_Frame_end(ctx);  /* 非 Frame：先结束旧帧 */
        if(auto_type<0x80)
        {/* Byte：值 = type（*data 即 type）*/
            auto_type = *((uint8_t*)data);
            ctx->buf[ctx->offset++] = auto_type;
            elem = MPT_En_Byte(ctx,data,data_len,ext);
        }
        else if((auto_type&0xE0)==0xA0)
        {/* FixStr：0xA0|len */
            ctx->buf[ctx->offset++] = 0xA0|(data_len&0x1F);
            elem = MPT_En_FixBuf(ctx,data,data_len,ext);
        }
        else if ((auto_type&0xF0)==0x80)
        {/* Scalar */
            ctx->buf[ctx->offset++] = auto_type;
            elem = MPT_En_Scalar(ctx,data,data_len,ext);
        }
        else if ((auto_type&0xF0)==0x90)
        {/* VarBuf：派生具体码（基类型|长度档）*/
            auto_type = (auto_type&0xFC)|type_l;
            ctx->buf[ctx->offset++] = auto_type;
            elem = MPT_En_VarBuf(ctx,data,data_len,ext);
        }
        else if (auto_type<0xC8)
        {/* Container：派生具体码 */
            auto_type = (auto_type&0xFC)|type_l;
            ctx->buf[ctx->offset++] = auto_type;
            elem = MPT_En_Container(ctx,data,data_len,ext);
        }
        else
        {/* 其他标签类：值 = type */
            auto_type = *((uint8_t*)data);
            ctx->buf[ctx->offset++] = auto_type;
            elem = MPT_En_Byte(ctx,data,data_len,ext);
        }
    }
    if(flags&MPT_MSG_FLAG_ENDIAN) MPT_Bytes_Reverse(data,data_len);
    if(elem) {elem->ptr = data;elem->len = data_len;elem->cap = data_len;elem->type = auto_type;elem->ext = ext;elem->flags = flags;}
    return MPT_RET_OK;
}
uint16_t MPT_De_Auto(mpt_msg_codec_t* ctx, void* data, uint8_t* data_type, mpt_len_t* data_len, uint8_t* ext,uint8_t flags)
{
    if(ctx == NULL) return MPT_RET_LAYER_MSG|MPT_RET_CLASS_STATE;

    mpt_msg_elem_t* elem;
    ctx->elem.type = ctx->buf[ctx->offset++];
    if(ctx->elem.type < MPT_AT_SCALAR) elem = MPT_De_Byte(ctx, &ctx->elem.ptr, &ctx->elem.len, &ctx->elem.ext);
    else if ((ctx->elem.type&0xE0) == MPT_DT_FIXSTR) elem = MPT_De_FixBuf(ctx, &ctx->elem.ptr, &ctx->elem.len, &ctx->elem.ext);
    else if ((ctx->elem.type&0xF0) == MPT_AT_SCALAR) elem = MPT_De_Scalar(ctx, &ctx->elem.ptr, &ctx->elem.len, &ctx->elem.ext);
    else if ((ctx->elem.type&0xF0) == MPT_AT_BIN) elem = MPT_De_VarBuf(ctx, &ctx->elem.ptr, &ctx->elem.len, &ctx->elem.ext);
    else if (ctx->elem.type == MPT_DT_FRAME) elem = MPT_De_Frame(ctx, &ctx->elem.ptr, &ctx->elem.len, &ctx->elem.ext);
    else if ((ctx->elem.type&0xF8) == MPT_AT_ARR) elem = MPT_De_Container(ctx, (data?&data:NULL), &ctx->elem.len, &ctx->elem.ext);
    else elem =  MPT_De_Byte(ctx, &ctx->elem.ptr, &ctx->elem.len, &ctx->elem.ext);
    ctx->elem.cap = ctx->elem.len;
    ctx->elem.flags = flags;
    if(elem) *elem = ctx->elem;
    if(flags&MPT_MSG_FLAG_ENDIAN) MPT_Bytes_Reverse(ctx->elem.ptr,ctx->elem.len);
    if(data&& ((ctx->elem.type&0xF8) != MPT_AT_ARR)) memcpy(data,ctx->elem.ptr,ctx->elem.len);
    if(data_type) *data_type = ctx->elem.type;
    if(data_len) *data_len = ctx->elem.len;
    if(ext) *ext = ctx->elem.ext;
    return MPT_RET_OK;
}

/* MPT_En_All：按树形 view 递归编码
 *   容器：先 En_Auto（写容器头 + 压栈），再递归子元素；
 *   叶子：直接 En_Auto。
 *   返回错误码（按位或汇总）。*/
uint16_t MPT_En_All(mpt_msg_codec_t *ctx, mpt_msg_elem_t *view, mpt_len_t view_len)
{
    uint16_t ret = MPT_RET_OK;
    for (mpt_len_t i = 0; i < view_len; i++) {
        mpt_msg_elem_t *e = &view[i];
        if (e->ptr == NULL) return MPT_RET_LAYER_MSG | MPT_RET_CLASS_STATE;
        if ((e->type&0xF8) == MPT_AT_ARR) {
            ret |= MPT_En_Auto(ctx, e->ptr, e->type, e->len, e->ext, e->flags); /* 写容器头 + 压栈 */
            ret |= MPT_En_All(ctx, (mpt_msg_elem_t *)e->ptr, e->len);           /* 递归子树 */
        } else {
            ret |= MPT_En_Auto(ctx, e->ptr, e->type, e->len, e->ext, e->flags);
        }
    }
    return ret;
}
/* MPT_De_All：按线性 view 批量解码
 *   view 非 NULL 时重设并重置游标（view_len/view_used/view_cursor[0]）；
 *   循环 De_Auto 直到 offset == cap；嵌套元素自动用 view 后段。*/
uint16_t MPT_De_All(mpt_msg_codec_t *ctx,mpt_msg_elem_t *view, mpt_len_t view_cap)
{
    if(view)
    {/* 重设 view 并重置游标 */
        ctx->view = view;
        ctx->view_cap = view_cap;
        ctx->view_len = 0;
        ctx->view_used = 0;
        ctx->view_cursor[0] = view;
    }
    if(ctx->view == NULL) return MPT_RET_LAYER_MSG | MPT_RET_CLASS_STATE;
    uint16_t ret = MPT_RET_OK;
    while (ctx->offset < ctx->cap) {
        ret |= MPT_De_Auto(ctx, NULL, NULL, NULL, NULL, 0);
        if (ret != MPT_RET_OK) return ret;
    }
    return MPT_RET_OK;
}

// 应用层
/* MPT_Layout_Encode：按 schema 写入 layout->ptr
 *   offset == NULL → 从 layout->len 起算并递增（顺序拼接）；
 *   否则           → 从 *offset 起强制覆盖（不改 layout->len）。
 *   每段前检查 cap；ENDIAN 段临时反转后恢复。*/
uint16_t MPT_Layout_Encode(mpt_msg_elem_t* layout,mpt_layout_schema_t* len_schema,mpt_len_t count, mpt_len_t* offset)
{
    if(layout == NULL || len_schema == NULL || layout->ptr == NULL) return MPT_RET_LAYER_MSG|MPT_RET_CLASS_STATE;
    if(offset == NULL) offset = &layout->len;   /* 顺序拼接：从 len 起算 */
    mpt_len_t i;
    for(i = 0;i<count;i++)
    {
        if(len_schema[i].data == NULL ) return MPT_RET_LAYER_MSG|MPT_RET_CLASS_STATE;
        if(*offset > layout->cap || len_schema[i].len > layout->cap - *offset) return MPT_RET_LAYER_MSG|MPT_RET_CLASS_RESOURCE;
        if(len_schema[i].flags&MPT_MSG_FLAG_ENDIAN) MPT_Bytes_Reverse(len_schema[i].data,len_schema[i].len);    /* 临时反转 */
        memcpy((uint8_t *)layout->ptr + *offset,len_schema[i].data,len_schema[i].len);
        if(len_schema[i].flags&MPT_MSG_FLAG_ENDIAN) MPT_Bytes_Reverse(len_schema[i].data,len_schema[i].len);    /* 恢复 */
        *offset += len_schema[i].len;
    }
    return MPT_RET_OK;
}
/* MPT_Layout_Decode：按 schema 从 layout->ptr 读出
 *   offset == NULL → 从 0 起算；否则从 *offset 起算。
 *   data 非空 → 拷贝到 data；data 为空 → 0 拷贝（指向 buf）。
 *   ENDIAN 段 → 原地反转 buf（不恢复）。*/
uint16_t MPT_Layout_Decode(mpt_msg_elem_t* layout,mpt_layout_schema_t* len_schema,mpt_len_t count, mpt_len_t* offset)
{
    if(layout == NULL || len_schema == NULL || layout->ptr == NULL) return MPT_RET_LAYER_MSG|MPT_RET_CLASS_STATE;
    mpt_len_t _off = 0;
    if(offset == NULL) offset = &_off;      /* 默认从 0 */
    mpt_len_t i;
    for(i=0;i<count;i++)
    {
        if(*offset > layout->len || len_schema[i].len > layout->len - *offset) return MPT_RET_LAYER_MSG|MPT_RET_CLASS_RESOURCE;
        if(len_schema[i].data) memcpy(len_schema[i].data,(uint8_t*)layout->ptr + *offset,len_schema[i].len);
        else len_schema[i].data = (uint8_t*)layout->ptr + *offset;  /* 0 拷贝 */
        if(len_schema[i].flags&MPT_MSG_FLAG_ENDIAN) MPT_Bytes_Reverse(len_schema[i].data,len_schema[i].len);    /* 原地反转（不恢复）*/
        *offset += len_schema[i].len;
    }
    return MPT_RET_OK;
}

/* MPT_Key_Encode：直接写 key（绕过 En_Auto 分发，最快路径）
 *   fixint（len<=1 且 k1 在 -32..127）→ 写 k1
 *   FixStr（len<32）→ 0xA0|len + 数据
 *   长串（len>=32）→ STR|type_l + len + 数据
 *   不检查参数以外的 cap；slot->type 取实际写入的 type。*/
uint16_t MPT_Key_Encode(mpt_msg_codec_t* ctx,mpt_msg_elem_t* key)
{
    if(ctx == NULL || ctx->buf == NULL || key == NULL || key->ptr ==NULL || key->len == 0) return MPT_RET_LAYER_MSG|MPT_RET_CLASS_STATE;
    MPT_En_Frame_end(ctx);
    mpt_len_t _off = ctx->offset;   /* 记住起点，取实际 type 用 */
    uint8_t k1 = *((uint8_t*)(key->ptr));
    if(key->len<=1&&(k1<0x80||k1>0xDF))
    {/* fixint key */
        if(ctx->cap-ctx->offset<1) return MPT_RET_LAYER_MSG|MPT_RET_CLASS_RESOURCE;
        ctx->buf[ctx->offset++] = k1;
    }
    else if(key->len<32)
    {/* FixStr */
        if(ctx->cap-ctx->offset<1+key->len) return MPT_RET_LAYER_MSG|MPT_RET_CLASS_RESOURCE;
        ctx->buf[ctx->offset++] = 0xA0|(key->len & 0x1F);
        if(key->flags&MPT_MSG_FLAG_ENDIAN) MPT_Bytes_Reverse(key->ptr,key->len);
        memcpy(ctx->buf+ctx->offset,(uint8_t*)(key->ptr),key->len);
        if(key->flags&MPT_MSG_FLAG_ENDIAN) MPT_Bytes_Reverse(key->ptr,key->len);
        ctx->offset+=key->len;
    }
    else
    {/* STR（长串）*/
        uint8_t type_l = 0x00;
        if(key->len>0xFFFFFFFFu)  type_l = 0x03;
        else if(key->len>0xFFFFu) type_l = 0x02;
        else if(key->len>0xFFu)   type_l = 0x01;
        uint8_t type_len = MPT_GET_LEN(type_l);
        if(ctx->cap-ctx->offset<1+key->len+type_len) return MPT_RET_LAYER_MSG|MPT_RET_CLASS_RESOURCE;
        
        ctx->buf[ctx->offset++] = (uint8_t)(MPT_AT_STR|type_l);
#ifdef MPT_BE
        mpt_len_t data_len_be = key->len;
        MPT_Bytes_Reverse((uint8_t*)&data_len_be, sizeof(mpt_len_t));
        memcpy(ctx->buf + ctx->offset, &data_len_be, MPT_LEN_COPY(type_len));
#else
        memcpy(ctx->buf + ctx->offset, &key->len, MPT_LEN_COPY(type_len));
#endif
        ctx->offset+=type_len;
        if(key->flags&MPT_MSG_FLAG_ENDIAN) MPT_Bytes_Reverse(key->ptr,key->len);
        memcpy(ctx->buf+ctx->offset,(uint8_t*)(key->ptr),key->len);
        if(key->flags&MPT_MSG_FLAG_ENDIAN) MPT_Bytes_Reverse(key->ptr,key->len);
        ctx->offset+=key->len;
    }
    mpt_msg_elem_t *slot = MPT_Container_Pop(ctx);
    if (slot) {
        *slot = *key;
        slot->type = ctx->buf[_off];        /* 实际 type（fixint: k1 / FixStr: 0xA0|len / STR: STR|type_l）*/
        slot->cap  = key->len;
    }
    return MPT_RET_OK;
}
/* MPT_Key_Decode：读 key（fixint / FixStr / STR）
 *   *data 指向 buf（0 拷贝）；key->ptr 非空则拷贝；
 *   ENDIAN 段原地反转 buf（不恢复）。*/
uint16_t MPT_Key_Decode(mpt_msg_codec_t* ctx,mpt_msg_elem_t* key)
{
    if(ctx == NULL || ctx->buf == NULL || key == NULL) return MPT_RET_LAYER_MSG|MPT_RET_CLASS_STATE;
    if(ctx->cap - ctx->offset<1)return MPT_RET_LAYER_MSG|MPT_RET_CLASS_RESOURCE;
    key->type = ctx->buf[ctx->offset++];
    key->len = 0;
    uint8_t* data;
    if(key->type<0x80||key->type>0xDF)
    {/* fixint */
        data = &ctx->buf[ctx->offset-1];
        key->len = 1;
        key->cap = key->len;
    }
    else if((key->type&0xE0)==MPT_DT_FIXSTR)
    {/* FixStr */
        key->len = key->type&0x1F;
        if(ctx->cap - ctx->offset<key->len)return MPT_RET_LAYER_MSG|MPT_RET_CLASS_RESOURCE;
        key->cap = key->len;
        data = ctx->buf[ctx->offset];
        ctx->offset+=key->len;
    }
    else if((key->type&0xF8)==MPT_AT_BIN)
    {/* 长串 STR（Bin/Str 共用布局）*/
        uint8_t type_len = MPT_GET_LEN(key->type);
        if(ctx->cap - ctx->offset<type_len) return MPT_RET_LAYER_MSG|MPT_RET_CLASS_RESOURCE;
        memcpy(&key->len,ctx->buf+ctx->offset,MPT_LEN_COPY(type_len));
#ifdef MPT_BE
        MPT_Bytes_Reverse(&key->len, sizeof(mpt_len_t));
#endif
        key->cap = key->len;
        ctx->offset+=type_len;
        if(ctx->cap - ctx->offset<key->len) return MPT_RET_LAYER_MSG|MPT_RET_CLASS_RESOURCE;
        data = ctx->buf+ctx->offset;
        ctx->offset+=key->len;
    }
    else
    {
        return MPT_RET_LAYER_MSG|MPT_RET_CLASS_RANGE;
    }
    if(key->flags&MPT_MSG_FLAG_ENDIAN) MPT_Bytes_Reverse(data,key->len);
    if(key->ptr) memcpy(key->ptr,data,key->len);
    else key->ptr = data;   /* 0 拷贝：指向 buf */
    mpt_msg_elem_t *slot = MPT_Container_Pop(ctx);
    if(slot) *slot = *key;
    return MPT_RET_OK;
}