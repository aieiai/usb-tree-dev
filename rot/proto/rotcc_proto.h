// Rays Of Trace Control Center protocol
#ifndef ROTCC_PROTO_H
#define ROTCC_PROTO_H

#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>

#include "rotsta.h"
#include "rotutil.h"


/* Rot-CC payload: cmd(1) subcmd(1) reserve(2) payload(n). */
#define ROTCC_PROTO_VERSION         (1U)
#define ROTCC_MSG_HEADER_SIZE       (4U)
#define ROTCC_UPGRADE_INFO_LEN      (48U)
#define ROTCC_UPGRADE_REQUEST_LEN   (14U)
#define ROTCC_SENSOR_RPT_LEN        (2U)
#define ROTCC_SENSOR_FREQ_LEN       (4U)
#define ROTCC_SENSOR_DATA_LEN       (6U)
#define ROTCC_GP_MODE_LEN           (2U)

/*
 * Per-key commands:
 *   get: payload is {start, end, rsv, rsv} and the reply carries one entry per key;
 *   set: payload is {start, end, entry} and the same entry is applied to the range.
 */
#define ROTCC_KC_QUERY_LEN          (4U)
#define ROTCC_KC_RANGE_HEADER_LEN   (2U)
#define ROTCC_KC_CODE_LEN           (4U)
#define ROTCC_KC_TICK_LEN           (8U)
#define ROTCC_KC_TRG_LEN            (4U)
#define ROTCC_KC_DZ_LEN             (4U)
#define ROTCC_KC_NOM_LEN            (4U)
#define ROTCC_KC_RT_LEN             (4U)
#define ROTCC_KC_AXIS_LEN           (4U)

enum {
    ROTCC_CMD_SYS = 0x00,
    ROTCC_CMD_UPGRADE = 0x01,
    ROTCC_CMD_KC = 0x02,
    ROTCC_CMD_AXIS = 0x03,
    ROTCC_CMD_CALIB = 0x04,
    ROTCC_CMD_NOTIFY = 0x05,
    ROTCC_CMD_GP = 0x06,
    ROTCC_CMD_ADV = 0x07,
};

enum {
    ROTCC_SYS_HANDSHAKE = 0x01,
    ROTCC_SYS_INFO = 0x02,
    ROTCC_SYS_REBOOT = 0x03,
    ROTCC_SYS_RESET = 0x04,
    ROTCC_SYS_KEY_COUNT = 0x05,
    ROTCC_SYS_POPUP_SUPPORT = 0x06,
    ROTCC_SYS_POPUP_GET = 0x07,
    ROTCC_SYS_POPUP_SET = 0x08,
};

enum {
    ROTCC_UPGRADE_INFO = 0x00,
    ROTCC_UPGRADE_REQUEST = 0x01,
    ROTCC_UPGRADE_DATA = 0x02,
};

enum {
    ROTCC_KC_GET = 0x00,
    ROTCC_KC_SET = 0x01,
    ROTCC_KC_LAYER_COUNT = 0x02,
    ROTCC_KC_ACTIVE_LAYER = 0x03,
    ROTCC_KC_SET_ACTIVE_LAYER = 0x04,
    ROTCC_KC_TICK_GET = 0x05,
    ROTCC_KC_TICK_SET = 0x06,
    ROTCC_KC_TRG_GET = 0x07,
    ROTCC_KC_TRG_SET = 0x08,
    ROTCC_KC_DZ_GET = 0x09,
    ROTCC_KC_DZ_SET = 0x0A,
    ROTCC_KC_NOM_GET = 0x0B,
    ROTCC_KC_NOM_SET = 0x0C,
    ROTCC_KC_RT_GET = 0x0D,
    ROTCC_KC_RT_SET = 0x0E,
};

enum {
    ROTCC_AXIS_LIST = 0x00,
    ROTCC_AXIS_GET = 0x01,
    ROTCC_AXIS_SET = 0x02,
};

enum {
    ROTCC_CALIB_STATUS_GET = 0x00,
    ROTCC_CALIB_STATUS_SET = 0x01,
    ROTCC_CALIB_AUTO_GET = 0x02,
    ROTCC_CALIB_AUTO_SET = 0x03,
    ROTCC_CALIB_SENSOR_RPT_SET = 0x04,
    ROTCC_CALIB_SENSOR_FREQ_SET = 0x05,
};

enum {
    ROTCC_NOTIFY_EXCEPTION = 0x00,
    ROTCC_NOTIFY_SENSOR = 0x01,
    ROTCC_NOTIFY_CALIB_STA = 0x02,
};

enum {
    ROTCC_GP_MODE_GET = 0x00,
    ROTCC_GP_MODE_SET = 0x01,
};

enum {
    ROTCC_ADV_INFO = 0x00,
    ROTCC_ADV_STEP_GET = 0x03,
    ROTCC_ADV_STEP_SET = 0x04,
    ROTCC_ADV_BIND = 0x0A,     /* 一步绑定：写定义并映射物理键，固件分配 idx */
    ROTCC_ADV_GET_KEY = 0x0B,  /* 按物理键读取已绑定的高级键 */
    ROTCC_ADV_UNBIND = 0x0C,   /* 解除物理键上的高级键并恢复默认映射 */
};

#define ROTCC_ADV_DEF_WIRE_LEN  (32U)
#define ROTCC_ADV_DKS_WIRE_LEN  (46U) /* DKS 条目：2 B idx + 44 B 载荷 */
#define ROTCC_ADV_INFO_LEN      (36U)
#define ROTCC_ADV_BIND_HDR_LEN  (8U)  /* BIND 请求头：layer/ty/ki0/ki1/flags/rsv[3] */
#define ROTCC_ADV_BIND_RSP_LEN  (8U)  /* BIND 响应：idx/ty/ki0/ki1/rsv[3] */
#define ROTCC_ADV_GET_KEY_HDR   (8U)  /* GET_KEY 响应头：ty/side/idx/ki/layer/rsv[2] */
#define ROTCC_ADV_KEY_NONE      (0xFFU)

/* sensor_data_t.dat_ty: which union member the record carries.
 * CMP_* records hold two values: raw (before filter) then filtered. */
enum {
    ROTCC_SENSOR_DAT_VAL = 0,
    ROTCC_SENSOR_DAT_DIST = 1,
    ROTCC_SENSOR_DAT_CMP_VAL = 2,
    ROTCC_SENSOR_DAT_CMP_DIST = 3,
};

/* Request types carried by ROTCC_UPGRADE_REQUEST. */
enum {
    ROTCC_UPGRADE_REQ_START = 1,
    ROTCC_UPGRADE_REQ_STOP = 2,
    ROTCC_UPGRADE_REQ_FINISH = 3,
};

/* reset options, see the Rot-CC specification */
enum {
    ROTCC_RESET_KC          = (1UL << 0),
    ROTCC_RESET_RGB         = (1UL << 1),
    ROTCC_RESET_ADV_MT      = (1UL << 2),
    ROTCC_RESET_ADV_COMBO   = (1UL << 3),
    ROTCC_RESET_ADV_SHORTCUT= (1UL << 4),
    ROTCC_RESET_ADV_REPLACE = (1UL << 5),
    ROTCC_RESET_ADV_MACRO   = (1UL << 6),
    ROTCC_RESET_ADV_TGL     = (1UL << 7),
    ROTCC_RESET_ADV_SOCD    = (1UL << 8),
    ROTCC_RESET_ADV_RS      = (1UL << 9),
    ROTCC_RESET_ADV_MPT     = (1UL << 10),
    ROTCC_RESET_ADV_END     = (1UL << 11),
    ROTCC_RESET_ADV_DKS     = (1UL << 12),
    ROTCC_RESET_ALL         = 0xFFFFFFFFUL,
};


typedef struct {
    uint8_t cmd;
    uint8_t subcmd;
    uint16_t reserve;
    uint16_t payload_len;
    const uint8_t *payload;
} rotcc_msg_t;

// Handler runs in the CC thread, so replies must not block.
typedef void (*rotcc_cmd_handler_t)(const rotcc_msg_t *msg);


// Binds the device protocol to rotcc. Call once after rotcc_init().
rotsta_t rotcc_proto_init(void);

// Builds a response with the request's cmd/subcmd/reserve.
rotsta_t rotcc_proto_reply(const rotcc_msg_t *msg, const void *payload, uint16_t payload_len);
/*
 * 异步发送一条设备主动上报（0x05）。
 * 编码进 rotcc 的发送槽后立刻返回，不等 USB 完成：8kHz sensor 上报用它，
 * 打包与传输并行；任何失败都是丢这一帧，不阻塞调用者。单一生产者（xx 线程）。
 */
rotsta_t rotcc_proto_notify_async(uint8_t cmd, uint8_t subcmd, const void *payload, uint16_t payload_len);
// Largest Rot-CC payload one frame can carry on the current CC endpoint.
uint16_t rotcc_proto_payload_max(void);
rotsta_t rotcc_proto_register_cmd(uint8_t cmd, uint8_t subcmd, rotcc_cmd_handler_t handler);
rotsta_t rotcc_proto_unregister_cmd(uint8_t cmd, uint8_t subcmd);


#ifdef __cplusplus
}
#endif

#endif
