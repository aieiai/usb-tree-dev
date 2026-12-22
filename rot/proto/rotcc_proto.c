#include "rotcc_proto.h"

#include <stddef.h>
#include <string.h>

#include "db.h"

#include "kbd_config.h"
#include "keyprop.h"
#include "keymap.h"
#include "keyadv.h"
#include "keycalib.h"
#include "keymagnet.h"
#include "keyevt.h"
#include "keynom.h"
#include "keyrt.h"


#include "rotcc.h"
#include "rotdt.h"
#include "rotver.h"
#include "upgrade.h"
#include "usb_config.h"
#include "hal_usb.h"


#define TAG "rotcc_proto: "
#define ROTCC_REBOOT_FLUSH_TIMEOUT_MS   (2000U)
#define ROTCC_GP_SAVE_TIMEOUT_MS        (2000U)
#define ROTCC_EXT_CMD_MAX               (8U)

/* 高级键恢复：按类型删除 / 全部恢复；系统 0x00/0x04 和 0x07/0x06 共用。 */
static rotsta_t _adv_reset_types(uint32_t mask);
static rotsta_t _adv_factory_reset(void);

typedef struct {
    uint8_t cmd;
    uint8_t subcmd;
    rotcc_cmd_handler_t handler;
} rotcc_cmd_entry_t;

typedef struct __attribute__((packed)) {
    uint16_t vid;
    uint16_t pid;
    uint8_t pn[16];
    uint8_t sn[16];
    uint64_t fw_ver;
    uint8_t hw_ver;
    uint8_t cd[16];     /* build time, YYYYMMDDHHMMSS */
} rotcc_device_info_t;

/* 手柄模式：0=关闭 1=经典(HID) 2=Xbox，与 g_obi.fs.gp_mode 一致 */
typedef struct __attribute__((packed)) {
    uint8_t gp_mode;
    uint8_t rsv;
} rotcc_gp_mode_t;

_Static_assert(sizeof(rotcc_device_info_t) == 61U, "device info payload layout changed");
_Static_assert(sizeof(rotcc_gp_mode_t) == ROTCC_GP_MODE_LEN, "gp mode payload layout changed");
_Static_assert(sizeof(upgrade_info_t) == ROTCC_UPGRADE_INFO_LEN, "upgrade info payload layout changed");
_Static_assert(sizeof(rotkc_t) == ROTCC_KC_CODE_LEN, "key code payload layout changed");
_Static_assert(sizeof(kadv_step_t) == 8U, "adv step layout changed");


typedef enum {
    WORKER_STATE_IDLE = 0,
    WORKER_STATE_RECEIVING,
    WORKER_STATE_VERIFIED,
} worker_state_t;


static worker_state_t s_worker_state;
static uint32_t s_fw_size;
static uint32_t s_fw_crc32;
static uint32_t s_received_size;
static bool s_initialized;

static uint8_t s_tx_payload[ROTGEN_MAX_PAYLOAD_SIZE] __attribute__((aligned(4)));
/* One entry per key in the requested range; ranges are limited to one frame. */
static uint8_t s_key_payload[ROTGEN_MAX_PAYLOAD_SIZE - ROTCC_MSG_HEADER_SIZE] __attribute__((aligned(4)));

_Static_assert(sizeof(s_key_payload) <= ROTGEN_MAX_PAYLOAD_SIZE, "per-key reply exceeds one frame");



rotsta_t rotcc_proto_reply(const rotcc_msg_t *msg, const void *payload, uint16_t payload_len)
{
    uint16_t total = (uint16_t)(ROTCC_MSG_HEADER_SIZE + payload_len);

    if (total > sizeof(s_tx_payload)) {
        return rotsta_invalid_argument;
    }
    if ((payload == NULL) && (payload_len != 0U)) {
        return rotsta_invalid_argument;
    }

    s_tx_payload[0] = msg->cmd;
    s_tx_payload[1] = msg->subcmd;
    rotutil_put_le16(&s_tx_payload[2], msg->reserve);
    if (payload_len != 0U) {
        memcpy(&s_tx_payload[ROTCC_MSG_HEADER_SIZE], payload, payload_len);
    }
    return rotcc_send_frame(0U, s_tx_payload, total);
}

/*
 * Notifications are sent from the calibration thread, so they must not share
 * the reply buffer above with the CC thread. Only one producer is allowed.
 */
static uint8_t s_notify_payload[ROTGEN_MAX_PAYLOAD_SIZE] __attribute__((aligned(4)));

uint16_t rotcc_proto_payload_max(void)
{
    uint32_t overhead = (uint32_t)ROTGEN_HEADER_SIZE + (uint32_t)ROTCC_MSG_HEADER_SIZE;

    if ((uint32_t)INTF_CC_EP_SIZE <= overhead) {
        return 0U;
    }
    return (uint16_t)((uint32_t)INTF_CC_EP_SIZE - overhead);
}

/*
 * 拼装一条 notify 消息（4 字节消息头 + payload）到 s_notify_payload。
 * 返回总长；0 表示参数非法。
 *
 * 注意：s_notify_payload 是共享缓冲，异步出口在返回前已经把它拷进 rotcc
 * 的发送槽，所以调用者返回后可以安全复用。目前只有 calib 线程用，不存在并发。
 */
static uint16_t _notify_prepare(uint8_t cmd, uint8_t subcmd, const void *payload, uint16_t payload_len)
{
    uint16_t total = (uint16_t)(ROTCC_MSG_HEADER_SIZE + payload_len);

    if ((payload_len > rotcc_proto_payload_max()) || (total > sizeof(s_notify_payload))) {
        return 0U;
    }
    if ((payload == NULL) && (payload_len != 0U)) {
        return 0U;
    }

    s_notify_payload[0] = cmd;
    s_notify_payload[1] = subcmd;
    rotutil_put_le16(&s_notify_payload[2], 0U);
    if (payload_len != 0U) {
        memcpy(&s_notify_payload[ROTCC_MSG_HEADER_SIZE], payload, payload_len);
    }
    return total;
}

rotsta_t rotcc_proto_notify_async(uint8_t cmd, uint8_t subcmd, const void *payload, uint16_t payload_len)
{
    uint16_t total = _notify_prepare(cmd, subcmd, payload, payload_len);

    if (total == 0U) {
        return rotsta_invalid_argument;
    }
    return rotcc_send_notify_async(s_notify_payload, total);
}

static rotsta_t _reply_status(const rotcc_msg_t *msg, rotsta_t state)
{
    uint8_t status[sizeof(uint32_t)];
    rotutil_put_le32(status, state);
    return rotcc_proto_reply(msg, status, sizeof(status));
}

// Sends the final response, waits until the endpoint took it, then resets.
static void _reply_and_reboot(const rotcc_msg_t *msg, rotsta_t state, const char *reason)
{
    rotdt_printf(TAG "%s, result=0x%08x, rebooting\r\n", reason, (unsigned)state);
    _reply_status(msg, state);
    if (!rotcc_wait_idle(ROTCC_REBOOT_FLUSH_TIMEOUT_MS)) {
        rotdt_printf(TAG "response flush timeout before reboot\r\n");
    }
    upgrade_restart();
}


static void _handle_sys_handshake(const rotcc_msg_t *msg)
{
    uint8_t version[sizeof(uint32_t)];

    if (msg->payload_len != 0U) {
        _reply_status(msg, rotsta_invalid_argument);
        return;
    }
    rotutil_put_le32(version, ROTCC_PROTO_VERSION);
    (void)rotcc_proto_reply(msg, version, sizeof(version));
}

static void _handle_sys_key_count(const rotcc_msg_t *msg)
{
    uint8_t count[sizeof(uint32_t)];

    if (msg->payload_len != 0U) {
        _reply_status(msg, rotsta_invalid_argument);
        return;
    }
    rotutil_put_le32(count, KBD_KEY_MAX);
    (void)rotcc_proto_reply(msg, count, sizeof(count));
}

static void _handle_sys_popup_support(const rotcc_msg_t *msg)
{
    uint8_t supported[sizeof(uint32_t)];

    if (msg->payload_len != 0U) {
        _reply_status(msg, rotsta_invalid_argument);
        return;
    }
    rotutil_put_le32(supported, (HAL_USB_WEBUSB_ENABLE != 0) ? 1U : 0U);
    (void)rotcc_proto_reply(msg, supported, sizeof(supported));
}

static void _handle_sys_popup_get(const rotcc_msg_t *msg)
{
    uint8_t enabled[sizeof(uint32_t)];

    if (msg->payload_len != 0U) {
        _reply_status(msg, rotsta_invalid_argument);
        return;
    }
    
    rotutil_put_le32(enabled, (HAL_USB_WEBUSB_ENABLE != 0) ? (uint32_t)g_obi.fs.cc_popup : 0U);
    (void)rotcc_proto_reply(msg, enabled, sizeof(enabled));
}

static void _handle_sys_popup_set(const rotcc_msg_t *msg)
{
    uint8_t prev;
    uint32_t value;
    rotsta_t state;

    if (msg->payload_len != sizeof(uint32_t)) {
        _reply_status(msg, rotsta_invalid_argument);
        return;
    }
    if (HAL_USB_WEBUSB_ENABLE == 0) {
        _reply_status(msg, rotsta_not_supported);
        return;
    }

    value = rotutil_get_le32(msg->payload);
    if (value > 1U) {
        _reply_status(msg, rotsta_invalid_argument);
        return;
    }
    if (g_obi.fs.cc_popup == value) {
        _reply_status(msg, rotsta_success);
        return;
    }

    prev = g_obi.fs.cc_popup;
    g_obi.fs.cc_popup = value ? 1U : 0U;
    state = db_update(DB_ITEM_OBI, DB_SAVE_TY_NOW);
    if (state != rotsta_success) {
        g_obi.fs.cc_popup = prev;
        rotdt_printf(TAG "popup save failed: 0x%08x\r\n", (unsigned)state);
    }
    _reply_status(msg, state);
}

static void _handle_gp_mode_get(const rotcc_msg_t *msg)
{
    rotcc_gp_mode_t info;

    if (msg->payload_len != 0U) {
        _reply_status(msg, rotsta_invalid_argument);
        return;
    }

    info.gp_mode = ((uint32_t)g_obi.fs.gp_mode < (uint32_t)KPROP_GP_MAX) ? (uint8_t)g_obi.fs.gp_mode : (uint8_t)KPROP_GP_OFF;
    info.rsv = 0U;
    (void)rotcc_proto_reply(msg, &info, (uint16_t)sizeof(info));
}

static void _handle_gp_mode_set(const rotcc_msg_t *msg)
{
    uint8_t prev;
    uint8_t mode;
    rotsta_t state;

    if (msg->payload_len != ROTCC_GP_MODE_LEN) {
        _reply_status(msg, rotsta_invalid_argument);
        return;
    }

    mode = msg->payload[0];
    if (mode >= (uint8_t)KPROP_GP_MAX) {
        _reply_status(msg, rotsta_invalid_argument);
        return;
    }
    if ((uint8_t)g_obi.fs.gp_mode == mode) {
        _reply_status(msg, rotsta_success);
        return;
    }

    prev = (uint8_t)g_obi.fs.gp_mode;
    g_obi.fs.gp_mode = (kprop_gp_ty)mode;
    /* 必须等 flash 真正写完再重启，否则掉电/复位会丢掉新模式 */
    state = db_update_sync(DB_ITEM_OBI, ROTCC_GP_SAVE_TIMEOUT_MS);
    if (state != rotsta_success) {
        g_obi.fs.gp_mode = (kprop_gp_ty)prev;
        rotdt_printf(TAG "gp mode save failed: 0x%08x\r\n", (unsigned)state);
        _reply_status(msg, state);
        return;
    }

    /* 手柄模式改变会影响 USB 接口集合，保存成功后自动重启重新枚举 */
    rotdt_printf(TAG "gp mode=%u saved, rebooting\r\n", (unsigned)mode);
    _reply_and_reboot(msg, rotsta_success, "gamepad mode changed");
}

static void _handle_sys_info(const rotcc_msg_t *msg)
{
    rotcc_device_info_t info;

    if (msg->payload_len != 0U) {
        _reply_status(msg, rotsta_invalid_argument);
        return;
    }

    memset(&info, 0, sizeof(info));
    memcpy(info.cd, rotver_get_cd(), sizeof(rotver_get_cd()) - 1);
    info.vid = USBD_VID;
    info.pid = USBD_PID;
    info.fw_ver = (uint64_t)FW_VER;
    if (g_obi.magic == MAGIC_OBI) {
        info.vid = g_obi.pi.vid;
        info.pid = g_obi.pi.pid;
        memcpy(info.pn, g_obi.pi.pn, sizeof(info.pn));
        memcpy(info.sn, g_obi.pi.sn, sizeof(info.sn));
        memcpy(info.cd, g_obi.pi.cd, sizeof(info.cd));
        info.fw_ver = g_obi.pi.fv;
        info.hw_ver = (uint8_t)ROTVER_GET_MAJOR(g_obi.pi.hv);
    }
    (void)rotcc_proto_reply(msg, &info, (uint16_t)sizeof(info));
}

static void _handle_sys_reboot(const rotcc_msg_t *msg)
{
    if (msg->payload_len != 0U) {
        _reply_status(msg, rotsta_invalid_argument);
        return;
    }
    _reply_and_reboot(msg, rotsta_success, "reboot requested");
}

static void _handle_sys_reset(const rotcc_msg_t *msg)
{
    uint32_t options;
    uint32_t adv_mask = 0U;
    rotsta_t state = rotsta_success;
    rotsta_t adv_state = rotsta_success;

    if (msg->payload_len != sizeof(uint32_t)) {
        _reply_status(msg, rotsta_invalid_argument);
        return;
    }

    options = rotutil_get_le32(msg->payload);
    if ((options & ROTCC_RESET_KC) != 0U) {
        state = keymap_reset();
        if (state == rotsta_success) {
            state = db_update(DB_ITEM_OBM, DB_SAVE_TY_NOW);
        }
    }

    /* 每个高级键类型一个 bit；bit2 沿用原 bit_adv_mt。 */
    if ((options & ROTCC_RESET_ADV_MT) != 0U) {
        adv_mask |= (1UL << ADV_MT);
    }
    if ((options & ROTCC_RESET_ADV_COMBO) != 0U) {
        adv_mask |= (1UL << ADV_COMBO);
    }
    if ((options & ROTCC_RESET_ADV_SHORTCUT) != 0U) {
        adv_mask |= (1UL << ADV_SHORTCUT);
    }
    if ((options & ROTCC_RESET_ADV_REPLACE) != 0U) {
        adv_mask |= (1UL << ADV_REPLACE);
    }
    if ((options & ROTCC_RESET_ADV_MACRO) != 0U) {
        adv_mask |= (1UL << ADV_MACRO);
    }
    if ((options & ROTCC_RESET_ADV_TGL) != 0U) {
        adv_mask |= (1UL << ADV_TGL);
    }
    if ((options & ROTCC_RESET_ADV_SOCD) != 0U) {
        adv_mask |= (1UL << ADV_SOCD);
    }
    if ((options & ROTCC_RESET_ADV_RS) != 0U) {
        adv_mask |= (1UL << ADV_RS);
    }
    if ((options & ROTCC_RESET_ADV_MPT) != 0U) {
        adv_mask |= (1UL << ADV_MPT);
    }
    if ((options & ROTCC_RESET_ADV_END) != 0U) {
        adv_mask |= (1UL << ADV_END);
    }
    if ((options & ROTCC_RESET_ADV_DKS) != 0U) {
        adv_mask |= (1UL << ADV_DKS);
    }

    if (options == ROTCC_RESET_ALL) {
        /* 0xFFFFFFFF：键盘/高级键全部恢复出厂；RGB 模块当前不存在。 */
        adv_state = _adv_factory_reset();
    }
    else if (adv_mask != 0U) {
        adv_state = _adv_reset_types(adv_mask);
    }
    if ((options & ROTCC_RESET_RGB) != 0U) {
        rotdt_printf(TAG "RGB reset ignored (module absent)\r\n");
    }

    if ((state == rotsta_success) && (adv_state != rotsta_success)) {
        state = adv_state;
    }
    if (state != rotsta_success) {
        rotdt_printf(TAG "reset failed: 0x%08x\r\n", (unsigned)state);
    }
    _reply_status(msg, state);
}

static void _upgrade_reset_session(bool abort_upgrade)
{
    if (abort_upgrade &&
        ((s_worker_state == WORKER_STATE_RECEIVING) || (s_worker_state == WORKER_STATE_VERIFIED))) {
        (void)upgrade_abort();
    }

    s_worker_state = WORKER_STATE_IDLE;
    s_fw_size = 0U;
    s_fw_crc32 = 0U;
    s_received_size = 0U;
}

static void _handle_upgrade_info(const rotcc_msg_t *msg)
{
    upgrade_info_t info;
    rotsta_t state;

    if (msg->payload_len != 0U) {
        _reply_status(msg, rotsta_invalid_argument);
        return;
    }

    state = upgrade_get_info(&info);
    if (state != rotsta_success) {
        _reply_status(msg, state);
        return;
    }

    (void)rotcc_proto_reply(msg, &info, (uint16_t)sizeof(info));
}

static void _handle_upgrade_start(const rotcc_msg_t *msg, uint32_t fw_size, uint32_t fw_crc32)
{
    rotsta_t state;

    // The previous START response may have been lost. Do not erase twice.
    if ((s_worker_state == WORKER_STATE_RECEIVING) && (s_fw_size == fw_size) && (s_fw_crc32 == fw_crc32) && (s_received_size == 0U)) {
        _reply_status(msg, rotsta_success);
        return;
    }

    _upgrade_reset_session(true);

    state = upgrade_start(fw_size, fw_crc32);
    if (state != rotsta_success) {
        rotdt_printf(TAG "upgrade start failed: 0x%08x\r\n", (unsigned)state);
        _upgrade_reset_session(true);
        _reply_status(msg, state);
        return;
    }

    s_fw_size = fw_size;
    s_fw_crc32 = fw_crc32;
    s_received_size = 0U;
    s_worker_state = WORKER_STATE_RECEIVING;

    rotdt_printf(TAG "upgrade start, size=%u, crc=0x%08x\r\n", (unsigned)s_fw_size, (unsigned)s_fw_crc32);
    _reply_status(msg, rotsta_success);
}

static void _handle_upgrade_finish(const rotcc_msg_t *msg, uint32_t fw_size, uint32_t fw_crc32)
{
    rotsta_t state;

    if (s_worker_state == WORKER_STATE_VERIFIED) {
        _reply_status(msg, rotsta_success);
        return;
    }
    if (s_worker_state != WORKER_STATE_RECEIVING) {
        _reply_status(msg, rotsta_upgrade_incomplete);
        return;
    }
    if ((s_received_size != s_fw_size) || (fw_size != s_fw_size) || (fw_crc32 != s_fw_crc32)) {
        _upgrade_reset_session(true);
        _reply_status(msg, rotsta_upgrade_incomplete);
        return;
    }

    state = upgrade_finish();
    if (state != rotsta_success) {
        rotdt_printf(TAG "finish failed: 0x%08x\r\n", (unsigned)state);
        _upgrade_reset_session(true);
        _reply_status(msg, state);
        return;
    }

    s_worker_state = WORKER_STATE_VERIFIED;
    rotdt_printf(TAG "verified %u bytes\r\n", (unsigned)s_received_size);
    _reply_and_reboot(msg, rotsta_success, "upgrade completed");
}

static void _handle_upgrade_request(const rotcc_msg_t *msg)
{
    uint32_t req_ty;
    uint32_t fw_size;
    uint32_t fw_crc32;

    if (msg->payload_len != ROTCC_UPGRADE_REQUEST_LEN) {
        _reply_status(msg, rotsta_invalid_argument);
        return;
    }

    req_ty = rotutil_get_le32(&msg->payload[0]);
    fw_size = rotutil_get_le32(&msg->payload[4]);
    fw_crc32 = rotutil_get_le32(&msg->payload[8]);

    switch (req_ty) {
        case ROTCC_UPGRADE_REQ_START:
            _handle_upgrade_start(msg, fw_size, fw_crc32);
            break;
        case ROTCC_UPGRADE_REQ_STOP:
            _upgrade_reset_session(true);
            rotdt_printf(TAG "upgrade stopped by host\r\n");
            _reply_status(msg, rotsta_success);
            break;
        case ROTCC_UPGRADE_REQ_FINISH:
            _handle_upgrade_finish(msg, fw_size, fw_crc32);
            break;
        default:
            _reply_status(msg, rotsta_invalid_argument);
            break;
    }
}

static void _handle_upgrade_data(const rotcc_msg_t *msg)
{
    rotsta_t state;

    if (msg->payload_len == 0U) {
        _reply_status(msg, rotsta_invalid_argument);
        return;
    }
    if (s_worker_state != WORKER_STATE_RECEIVING) {
        _reply_status(msg, rotsta_upgrade_incomplete);
        return;
    }
    if ((s_received_size >= s_fw_size) || (msg->payload_len > (s_fw_size - s_received_size))) {
        _upgrade_reset_session(true);
        _reply_status(msg, rotsta_invalid_argument);
        return;
    }

    state = upgrade_write(msg->payload, msg->payload_len);
    if (state != rotsta_success) {
        rotdt_printf(TAG "data failed at %u: 0x%08x\r\n", (unsigned)s_received_size, (unsigned)state);
        _upgrade_reset_session(true);
        _reply_status(msg, state);
        return;
    }

    s_received_size += msg->payload_len;
    if ((s_received_size & 0x3FFFU) < msg->payload_len) {
        rotdt_printf(TAG "rx %u/%u\r\n", (unsigned)s_received_size, (unsigned)s_fw_size);
    }
    _reply_status(msg, rotsta_success);
}

/* Query payload is {start, end, rsv, rsv}; every key in the range gets its own reply entry. */
static rotsta_t _key_query(const rotcc_msg_t *msg, uint16_t entry_len, uint8_t *start, uint8_t *end, uint32_t *count)
{
    if (msg->payload_len != ROTCC_KC_QUERY_LEN) {
        return rotsta_invalid_argument;
    }

    *start = msg->payload[0];
    *end = msg->payload[1];
    if ((*end < *start) || (*end >= KBD_KEY_MAX)) {
        return rotsta_invalid_argument;
    }

    *count = (uint32_t)(*end - *start) + 1U;
    /* A reply must fit in one CC frame; the host splits larger ranges itself. */
    if ((*count * (uint32_t)entry_len) > rotcc_proto_payload_max()) {
        return rotsta_invalid_argument;
    }
    return rotsta_success;
}

/* Set payload is {start, end, entry}; the one entry is applied to the whole range. */
static rotsta_t _key_set_range(const rotcc_msg_t *msg, uint16_t entry_len, uint8_t *start, uint8_t *end, uint32_t *count)
{
    if (msg->payload_len != (uint16_t)(ROTCC_KC_RANGE_HEADER_LEN + entry_len)) {
        return rotsta_invalid_argument;
    }

    *start = msg->payload[0];
    *end = msg->payload[1];
    if ((*end < *start) || (*end >= KBD_KEY_MAX)) {
        return rotsta_invalid_argument;
    }

    *count = (uint32_t)(*end - *start) + 1U;
    return rotsta_success;
}

static void _handle_kc_get(const rotcc_msg_t *msg)
{
    uint8_t layer = (uint8_t)(msg->reserve >> 8);
    uint8_t start;
    uint8_t end;
    uint32_t count;
    uint32_t offset = 0U;

    if ((layer >= KBD_MAP_MAX) ||
        (_key_query(msg, ROTCC_KC_CODE_LEN, &start, &end, &count) != rotsta_success)) {
        _reply_status(msg, rotsta_invalid_argument);
        return;
    }

    obm_t *p_obm = &g_obm;
    for (uint32_t i = 0U; i < count; i++) {
        rotutil_put_le32(&s_key_payload[offset], _keymap_get_lkc(p_obm, layer, (uint8_t)(start + i)));
        offset += ROTCC_KC_CODE_LEN;
    }
    (void)rotcc_proto_reply(msg, s_key_payload, (uint16_t)offset);
}

static void _handle_kc_set(const rotcc_msg_t *msg)
{
    uint8_t layer = (uint8_t)(msg->reserve >> 8);
    uint8_t start;
    uint8_t end;
    uint32_t count;
    uint32_t code;
    rotsta_t state = rotsta_success;

    if ((layer >= KBD_MAP_MAX) || (_key_set_range(msg, ROTCC_KC_CODE_LEN, &start, &end, &count) != rotsta_success)) {
        _reply_status(msg, rotsta_invalid_argument);
        return;
    }

    code = rotutil_get_le32(&msg->payload[ROTCC_KC_RANGE_HEADER_LEN]);
    for (uint32_t i = 0U; i < count; i++) {
        state = keymap_set_kc(layer, (uint8_t)(start + i), code);
        if (state != rotsta_success) {
            break;
        }
    }

    if (state == rotsta_success) {
        state = db_update(DB_ITEM_OBM, DB_SAVE_TY_D5S);
    }
    _reply_status(msg, state);
}

/* 高级键定义条目固定 32 B 上线；不同 ty 复用同一 32 B 容器，布局见协议文档。 */
static void _adv_put_kc(uint8_t *p, const rotkc_t *kc)
{
    rotutil_put_le32(p, kc->code);
}

static void _adv_get_kc(const uint8_t *p, rotkc_t *kc)
{
    kc->code = rotutil_get_le32(p);
}

static uint16_t _adv_wire_len(uint8_t ty)
{
    return (ty == ADV_DKS) ? ROTCC_ADV_DKS_WIRE_LEN : ROTCC_ADV_DEF_WIRE_LEN;
}

/* 把某个槽位编码成线定义条目（DKS 48 B，其余 32 B）。 */
static void _adv_slot_to_wire(uint8_t ty, uint8_t idx, uint8_t *wire)
{
    oba_t *p_oba = &g_oba;
    memset(wire, 0, _adv_wire_len(ty));
    wire[0] = ty;

    switch (ty) {
        case ADV_COMBO: {
            const kadv_combo_t *p = &p_oba->combo[idx];
            wire[1] = p->flags;
            wire[4] = p->n;
            for (uint8_t i = 0U; (i < ADV_COMBO_KEY_MAX) && (i < p->n); i++) {
                wire[5U + i] = p->keys[i];
            }
            wire[9] = p->out_n;
            for (uint8_t i = 0U; (i < ADV_CHORD_MAX) && (i < p->out_n); i++) {
                _adv_put_kc(&wire[12U + i * 4U], &p->out[i]);
            }
            break;
        }
        case ADV_SHORTCUT: {
            const kadv_shortcut_t *p = &p_oba->shortcut[idx];
            wire[1] = p->flags;
            wire[4] = p->n;
            for (uint8_t i = 0U; (i < ADV_CHORD_MAX) && (i < p->n); i++) {
                _adv_put_kc(&wire[8U + i * 4U], &p->key[i]);
            }
            break;
        }
        case ADV_REPLACE:
            wire[1] = p_oba->replace[idx].flags;
            _adv_put_kc(&wire[4], &p_oba->replace[idx].target);
            break;
        case ADV_MACRO:
            wire[1] = p_oba->macro[idx].flags;
            wire[4] = p_oba->macro[idx].n;
            break;
        case ADV_MT: {
            const kadv_mt_t *p = &p_oba->mt[idx];
            wire[1] = p->flags;
            rotutil_put_le16(&wire[2], p->tap_ms);
            _adv_put_kc(&wire[4], &p->tap_code);
            _adv_put_kc(&wire[8], &p->hold_code);
            break;
        }
        case ADV_TGL:
            rotutil_put_le16(&wire[2], p_oba->tgl[idx].tap_ms);
            _adv_put_kc(&wire[4], &p_oba->tgl[idx].code);
            break;
        case ADV_SOCD: {
            const kadv_socd_t *p = &p_oba->socd[idx];
            _adv_put_kc(&wire[4], &p->code[0]);
            _adv_put_kc(&wire[8], &p->code[1]);
            wire[12] = p->mode;
            break;
        }
        case ADV_RS: {
            const kadv_rs_t *p = &p_oba->rs[idx];
            _adv_put_kc(&wire[4], &p->code[0]);
            _adv_put_kc(&wire[8], &p->code[1]);
            wire[12] = p->mode;
            break;
        }
        case ADV_MPT: {
            const kadv_mpt_t *p = &p_oba->mpt[idx];
            for (uint8_t i = 0U; i < KBD_ADV_MPT_LEVELS; i++) {
                rotutil_put_le16(&wire[4U + i * 2U], p->depth[i]);
                _adv_put_kc(&wire[12U + i * 4U], &p->code[i]);
            }
            break;
        }
        case ADV_END:
            _adv_put_kc(&wire[4], &p_oba->end[idx].code);
            _adv_put_kc(&wire[8], &p_oba->end[idx].release_code);
            break;
        case ADV_DKS: {
            const kadv_dks_t *p = &p_oba->dks[idx];
            wire[1] = p->flags;
            rotutil_put_le16(&wire[4], p->top_depth);
            rotutil_put_le16(&wire[6], p->bot_depth);
            for (uint8_t i = 0U; i < KBD_ADV_DKS_KEY_MAX; i++) {
                _adv_put_kc(&wire[8U + i * 4U], &p->key_code[i]);
                wire[40U + i] = p->key_event[i].buffer;
            }
            break;
        }
        default:
            break;
    }
}

/* 把 32 B 上线条目解码写入指定槽位（同时清空未使用字节）。 */
static void _adv_wire_to_slot(uint8_t ty, uint8_t idx, const uint8_t *wire)
{
    oba_t *p_oba = &g_oba;
    switch (ty) {
        case ADV_COMBO: {
            kadv_combo_t *p = &p_oba->combo[idx];
            memset(p, 0, sizeof(*p));
            p->flags = wire[1];
            p->n = (wire[4] > ADV_COMBO_KEY_MAX) ? (uint8_t)ADV_COMBO_KEY_MAX : wire[4];
            for (uint8_t i = 0U; i < p->n; i++) {
                p->keys[i] = wire[5U + i];
            }
            p->out_n = (wire[9] > ADV_CHORD_MAX) ? (uint8_t)ADV_CHORD_MAX : wire[9];
            for (uint8_t i = 0U; i < p->out_n; i++) {
                _adv_get_kc(&wire[12U + i * 4U], &p->out[i]);
            }
            break;
        }
        case ADV_SHORTCUT: {
            kadv_shortcut_t *p = &p_oba->shortcut[idx];
            memset(p, 0, sizeof(*p));
            p->flags = wire[1];
            p->n = (wire[4] > ADV_CHORD_MAX) ? (uint8_t)ADV_CHORD_MAX : wire[4];
            for (uint8_t i = 0U; i < p->n; i++) {
                _adv_get_kc(&wire[8U + i * 4U], &p->key[i]);
            }
            break;
        }
        case ADV_REPLACE:
            memset(&p_oba->replace[idx], 0, sizeof(p_oba->replace[idx]));
            p_oba->replace[idx].flags = wire[1];
            _adv_get_kc(&wire[4], &p_oba->replace[idx].target);
            break;
        case ADV_MACRO:
            /* 保留该槽位已写入的步骤，只更新 flags/步数；删除槽位时才清步骤。 */
            p_oba->macro[idx].flags = wire[1];
            p_oba->macro[idx].n = (wire[4] > KBD_ADV_MACRO_STEP_MAX) ?
                                     (uint8_t)KBD_ADV_MACRO_STEP_MAX : wire[4];
            break;
        case ADV_MT: {
            kadv_mt_t *p = &p_oba->mt[idx];
            memset(p, 0, sizeof(*p));
            p->flags = wire[1];
            p->tap_ms = rotutil_get_le16(&wire[2]);
            _adv_get_kc(&wire[4], &p->tap_code);
            _adv_get_kc(&wire[8], &p->hold_code);
            break;
        }
        case ADV_TGL:
            memset(&p_oba->tgl[idx], 0, sizeof(p_oba->tgl[idx]));
            p_oba->tgl[idx].tap_ms = rotutil_get_le16(&wire[2]);
            _adv_get_kc(&wire[4], &p_oba->tgl[idx].code);
            break;
        case ADV_SOCD: {
            kadv_socd_t *p = &p_oba->socd[idx];
            memset(p, 0, sizeof(*p));
            _adv_get_kc(&wire[4], &p->code[0]);
            _adv_get_kc(&wire[8], &p->code[1]);
            p->mode = wire[12];
            break;
        }
        case ADV_RS: {
            kadv_rs_t *p = &p_oba->rs[idx];
            memset(p, 0, sizeof(*p));
            _adv_get_kc(&wire[4], &p->code[0]);
            _adv_get_kc(&wire[8], &p->code[1]);
            p->mode = wire[12];
            break;
        }
        case ADV_MPT: {
            kadv_mpt_t *p = &p_oba->mpt[idx];
            memset(p, 0, sizeof(*p));
            for (uint8_t i = 0U; i < KBD_ADV_MPT_LEVELS; i++) {
                p->depth[i] = rotutil_get_le16(&wire[4U + i * 2U]);
                _adv_get_kc(&wire[12U + i * 4U], &p->code[i]);
            }
            break;
        }
        case ADV_END:
            memset(&p_oba->end[idx], 0, sizeof(p_oba->end[idx]));
            _adv_get_kc(&wire[4], &p_oba->end[idx].code);
            _adv_get_kc(&wire[8], &p_oba->end[idx].release_code);
            break;
        case ADV_DKS: {
            kadv_dks_t *p = &p_oba->dks[idx];
            memset(p, 0, sizeof(*p));
            p->flags = wire[1];
            p->top_depth = rotutil_get_le16(&wire[4]);
            p->bot_depth = rotutil_get_le16(&wire[6]);
            for (uint8_t i = 0U; i < KBD_ADV_DKS_KEY_MAX; i++) {
                _adv_get_kc(&wire[8U + i * 4U], &p->key_code[i]);
                p->key_event[i].buffer = wire[40U + i];
            }
            break;
        }
        default:
            break;
    }
}

/* 清空某个类型的全部槽位和 used_mask。 */
static void _adv_type_clear(uint8_t ty)
{
    oba_t *p_oba = &g_oba;
    switch (ty) {
        case ADV_COMBO:    memset(p_oba->combo, 0, sizeof(p_oba->combo)); break;
        case ADV_SHORTCUT: memset(p_oba->shortcut, 0, sizeof(p_oba->shortcut)); break;
        case ADV_REPLACE:  memset(p_oba->replace, 0, sizeof(p_oba->replace)); break;
        case ADV_MACRO:    memset(p_oba->macro, 0, sizeof(p_oba->macro)); break;
        case ADV_MT:       memset(p_oba->mt, 0, sizeof(p_oba->mt)); break;
        case ADV_TGL:      memset(p_oba->tgl, 0, sizeof(p_oba->tgl)); break;
        case ADV_SOCD:     memset(p_oba->socd, 0, sizeof(p_oba->socd)); break;
        case ADV_RS:       memset(p_oba->rs, 0, sizeof(p_oba->rs)); break;
        case ADV_MPT:      memset(p_oba->mpt, 0, sizeof(p_oba->mpt)); break;
        case ADV_END:      memset(p_oba->end, 0, sizeof(p_oba->end)); break;
        case ADV_DKS:      memset(p_oba->dks, 0, sizeof(p_oba->dks)); break;
        default:           return;
    }
    p_oba->used_mask[ty] = 0U;
}

/* 删除/重置类型后清掉键位表中对应该槽位的 ADV 映射。 */
static bool _adv_map_clear_slot(uint8_t ty, uint8_t idx)
{
    bool changed = false;

    for (uint8_t sys = 0U; sys < KBD_SYS_MAX; sys++) {
        for (uint8_t layer = 0U; layer < KBD_MAP_MAX; layer++) {
            for (uint8_t ki = 0U; ki < KBD_KEY_MAX; ki++) {
                rotkc_t *pkc = (rotkc_t *)&_keymap_get_slkc(&g_obm, sys, layer, ki);

                if ((pkc->ty != KCT_ADV) || (pkc->adv.sy != ty)) {
                    continue;
                }
                if ((ty == ADV_SOCD) || (ty == ADV_RS)) {
                    if ((uint8_t)(pkc->adv.co >> 1) == idx) {
                        pkc->code = 0U;
                        changed = true;
                    }
                }
                else if (pkc->adv.co == idx) {
                    pkc->code = 0U;
                    changed = true;
                }
            }
        }
    }
    return changed;
}

/* 0x07/00：返回版本、槽位容量、全局参数和各类型 used_mask。 */
static void _handle_adv_info(const rotcc_msg_t *msg)
{
    oba_t *p_oba = &g_oba;
    uint8_t info[ROTCC_ADV_INFO_LEN] = {0};

    if (msg->payload_len != 0U) {
        _reply_status(msg, rotsta_invalid_argument);
        return;
    }
    rotutil_put_le16(&info[0], OBA_VER);
    info[2] = (uint8_t)ADV_SLOT_MAX;
    rotutil_put_le16(&info[4], (uint16_t)KBD_ADV_MACRO_STEP_MAX);
    rotutil_put_le16(&info[8], p_oba->combo_term_ms);
    rotutil_put_le16(&info[10], p_oba->tap_hold_ms);
    for (uint8_t ty = 0U; ty < ADV_MAX; ty++) {
        rotutil_put_le16(&info[12U + ty * 2U], p_oba->used_mask[ty]);
    }
    (void)rotcc_proto_reply(msg, info, sizeof(info));
}

/* 0x07/01：按类型+槽位读取一条定义（DKS 返回 48 B，其余 32 B）。 */
static void _handle_adv_def_get(const rotcc_msg_t *msg)
{
    uint8_t wire[ROTCC_ADV_DKS_WIRE_LEN];
    uint8_t ty;
    uint8_t idx;
    uint16_t len;

    if (msg->payload_len != 4U) {
        _reply_status(msg, rotsta_invalid_argument);
        return;
    }
    ty = msg->payload[0];
    idx = msg->payload[1];
    if ((ty >= ADV_MAX) || (idx >= keyadv_slot_max(ty))) {
        _reply_status(msg, rotsta_invalid_argument);
        return;
    }
    len = _adv_wire_len(ty);
    if (!keyadv_slot_used(ty, idx)) {
        memset(wire, 0, len);
        wire[0] = ty;
    }
    else {
        _adv_slot_to_wire(ty, idx, wire);
    }
    (void)rotcc_proto_reply(msg, wire, len);
}

/* 0x07/08：批量读取同一类型的槽位。 */
static void _handle_adv_def_list(const rotcc_msg_t *msg)
{
    uint8_t ty;
    uint8_t start;
    uint8_t count;
    uint16_t entry_len;
    uint32_t size;

    if (msg->payload_len != 4U) {
        _reply_status(msg, rotsta_invalid_argument);
        return;
    }
    ty = msg->payload[0];
    start = msg->payload[1];
    count = msg->payload[2];
    if ((ty >= ADV_MAX) || (count == 0U) ||
        ((uint32_t)start + count > keyadv_slot_max(ty))) {
        _reply_status(msg, rotsta_invalid_argument);
        return;
    }
    entry_len = _adv_wire_len(ty);
    size = (uint32_t)count * entry_len;
    if (size > sizeof(s_key_payload)) {
        _reply_status(msg, rotsta_invalid_argument);
        return;
    }
    for (uint8_t i = 0U; i < count; i++) {
        uint8_t idx = (uint8_t)(start + i);
        uint8_t *wire = &s_key_payload[(uint32_t)i * entry_len];

        if (keyadv_slot_used(ty, idx)) {
            _adv_slot_to_wire(ty, idx, wire);
        }
        else {
            memset(wire, 0, entry_len);
            wire[0] = ty;
        }
    }
    (void)rotcc_proto_reply(msg, s_key_payload, (uint16_t)size);
}

/* 0x07/02：写入一条定义并置 used_mask。 */
static void _handle_adv_def_set(const rotcc_msg_t *msg)
{
    oba_t *p_oba = &g_oba;
    uint8_t ty;
    uint8_t idx;
    rotsta_t state;

    if (msg->payload_len < 4U) {
        _reply_status(msg, rotsta_invalid_argument);
        return;
    }
    ty = msg->payload[0];
    if (ty >= ADV_MAX) {
        _reply_status(msg, rotsta_invalid_argument);
        return;
    }
    if (msg->payload_len != (uint16_t)(4U + _adv_wire_len(ty))) {
        _reply_status(msg, rotsta_invalid_argument);
        return;
    }
    idx = msg->payload[1];
    if (idx >= keyadv_slot_max(ty)) {
        _reply_status(msg, rotsta_invalid_argument);
        return;
    }

    keyadv_cfg_begin();
    _adv_wire_to_slot(ty, idx, &msg->payload[4]);
    p_oba->used_mask[ty] |= (uint16_t)(1U << idx);
    keyadv_cfg_end();
    keynom_update_trg();

    state = db_update(DB_ITEM_OBA, DB_SAVE_TY_D5S);
    if (state == rotsta_success) {
        keyadv_reload();
    }
    _reply_status(msg, state);
}

/* 0x07/09：删除某类型的一个槽位，并清掉映射到它的键位。 */
static void _handle_adv_def_del(const rotcc_msg_t *msg)
{
    oba_t *p_oba = &g_oba;
    uint8_t ty;
    uint8_t idx;
    uint8_t wire[ROTCC_ADV_DKS_WIRE_LEN];
    rotsta_t state;
    rotsta_t map_state = rotsta_success;
    bool map_changed;

    if (msg->payload_len != 4U) {
        _reply_status(msg, rotsta_invalid_argument);
        return;
    }
    ty = msg->payload[0];
    idx = msg->payload[1];
    if ((ty >= ADV_MAX) || (idx >= keyadv_slot_max(ty))) {
        _reply_status(msg, rotsta_invalid_argument);
        return;
    }

    memset(wire, 0, sizeof(wire));
    keyadv_cfg_begin();
    _adv_wire_to_slot(ty, idx, wire);
    if (ty == ADV_MACRO) {
        memset(&p_oba->macro[idx], 0, sizeof(p_oba->macro[idx]));
    }
    p_oba->used_mask[ty] &= (uint16_t)~(1U << idx);
    keyadv_cfg_end();

    map_changed = _adv_map_clear_slot(ty, idx);
    if (map_changed) {
        keynom_update_trg();
        map_state = db_update(DB_ITEM_OBM, DB_SAVE_TY_NOW);
    }
    state = db_update(DB_ITEM_OBA, DB_SAVE_TY_NOW);
    if ((state == rotsta_success) && (map_state != rotsta_success)) {
        state = map_state;
    }

    keyadv_reset_request();
    keyadv_reload();
    _reply_status(msg, state);
}

/* 按类型恢复出厂：清空该类型槽位/掩码，并清掉对应键位映射。 */
static rotsta_t _adv_reset_types(uint32_t mask)
{
    rotsta_t state;
    rotsta_t map_state = rotsta_success;
    bool map_changed = false;

    keyadv_cfg_begin();
    for (uint8_t ty = 0U; ty < ADV_MAX; ty++) {
        if ((mask & (1UL << ty)) != 0U) {
            _adv_type_clear(ty);
        }
    }
    keyadv_cfg_end();

    for (uint8_t sys = 0U; sys < KBD_SYS_MAX; sys++) {
        for (uint8_t layer = 0U; layer < KBD_MAP_MAX; layer++) {
            for (uint8_t ki = 0U; ki < KBD_KEY_MAX; ki++) {
                rotkc_t *pkc = (rotkc_t *)&_keymap_get_slkc(&g_obm, sys, layer, ki);

                if ((pkc->ty == KCT_ADV) && (pkc->adv.sy < ADV_MAX) &&
                    ((mask & (1UL << pkc->adv.sy)) != 0UL)) {
                    pkc->code = 0U;
                    map_changed = true;
                }
            }
        }
    }
    if (map_changed) {
        keynom_update_trg();
        map_state = db_update(DB_ITEM_OBM, DB_SAVE_TY_NOW);
    }
    state = db_update(DB_ITEM_OBA, DB_SAVE_TY_NOW);
    if ((state == rotsta_success) && (map_state != rotsta_success)) {
        state = map_state;
    }

    keyadv_reset_request();
    keyadv_reload();
    return state;
}

/* 全部高级键恢复出厂：清 g_oba、清所有 ADV 键位映射并落盘。 */
static rotsta_t _adv_factory_reset(void)
{
    rotsta_t state;
    rotsta_t map_state = rotsta_success;
    bool map_changed = false;

    keyadv_cfg_begin();
    keyadv_load_defaults();
    keyadv_cfg_end();

    for (uint8_t sys = 0U; sys < KBD_SYS_MAX; sys++) {
        for (uint8_t layer = 0U; layer < KBD_MAP_MAX; layer++) {
            for (uint8_t ki = 0U; ki < KBD_KEY_MAX; ki++) {
                rotkc_t *pkc = (rotkc_t *)&_keymap_get_slkc(&g_obm, sys, layer, ki);

                if (pkc->ty == KCT_ADV) {
                    pkc->code = 0U;
                    map_changed = true;
                }
            }
        }
    }
    if (map_changed) {
        keynom_update_trg();
        map_state = db_update(DB_ITEM_OBM, DB_SAVE_TY_NOW);
    }

    state = db_update(DB_ITEM_OBA, DB_SAVE_TY_NOW);
    if ((state == rotsta_success) && (map_state != rotsta_success)) {
        state = map_state;
    }
    keyadv_reset_request();
    keyadv_reload();
    return state;
}

/* 0x07/03：读取某个宏槽位的步骤；按帧大小分片。 */
static void _handle_adv_step_get(const rotcc_msg_t *msg)
{
    oba_t *p_oba = &g_oba;
    uint8_t slot;
    uint16_t start;
    uint16_t cnt;
    uint32_t size;

    if (msg->payload_len != 6U) {
        _reply_status(msg, rotsta_invalid_argument);
        return;
    }
    slot = msg->payload[0];
    start = rotutil_get_le16(&msg->payload[2]);
    cnt = rotutil_get_le16(&msg->payload[4]);
    if ((slot >= KBD_ADV_MACRO_MAX) || (cnt == 0U) ||
        ((uint32_t)start + cnt > KBD_ADV_MACRO_STEP_MAX)) {
        _reply_status(msg, rotsta_invalid_argument);
        return;
    }
    size = (uint32_t)cnt * sizeof(kadv_step_t);
    if (size > sizeof(s_key_payload)) {
        _reply_status(msg, rotsta_invalid_argument);
        return;
    }
    memcpy(s_key_payload, &p_oba->macro[slot].step[start], size);
    (void)rotcc_proto_reply(msg, s_key_payload, (uint16_t)size);
}

/* 0x07/04：写入某个宏槽位的步骤。 */
static void _handle_adv_step_set(const rotcc_msg_t *msg)
{
    oba_t *p_oba = &g_oba;
    uint8_t slot;
    uint16_t start;
    uint16_t cnt;
    uint32_t size;
    rotsta_t state;

    if (msg->payload_len < 6U) {
        _reply_status(msg, rotsta_invalid_argument);
        return;
    }
    slot = msg->payload[0];
    start = rotutil_get_le16(&msg->payload[2]);
    cnt = rotutil_get_le16(&msg->payload[4]);
    size = (uint32_t)cnt * sizeof(kadv_step_t);
    if ((slot >= KBD_ADV_MACRO_MAX) || (cnt == 0U) ||
        (size > sizeof(s_key_payload)) ||
        ((uint32_t)start + cnt > KBD_ADV_MACRO_STEP_MAX) ||
        (msg->payload_len != (6U + size))) {
        _reply_status(msg, rotsta_invalid_argument);
        return;
    }

    keyadv_cfg_begin();
    memcpy(&p_oba->macro[slot].step[start], &msg->payload[6], size);
    keyadv_cfg_end();

    state = db_update(DB_ITEM_OBA, DB_SAVE_TY_D5S);
    if (state == rotsta_success) {
        keyadv_reload();
    }
    _reply_status(msg, state);
}

/* 0x07/05：提交整表并做完整校验；失败时不落盘。 */
static void _handle_adv_commit(const rotcc_msg_t *msg)
{
    rotsta_t state;

    if (msg->payload_len != 0U) {
        _reply_status(msg, rotsta_invalid_argument);
        return;
    }
    if (!keyadv_table_valid()) {
        _reply_status(msg, rotsta_invalid_argument);
        return;
    }

    state = db_update(DB_ITEM_OBA, DB_SAVE_TY_NOW);
    if (state == rotsta_success) {
        keyadv_reload();
    }
    _reply_status(msg, state);
}

/* 0x07/06：全部高级键恢复默认。按类型恢复走系统 0x00/0x04 的 adv 位。 */
static void _handle_adv_reset(const rotcc_msg_t *msg)
{
    rotsta_t state;

    if (msg->payload_len != 0U) {
        _reply_status(msg, rotsta_invalid_argument);
        return;
    }

    state = _adv_factory_reset();
    _reply_status(msg, state);
}

/* 0x07/07：写全局参数（combo_term_ms / tap_hold_ms）。 */
static void _handle_adv_config_set(const rotcc_msg_t *msg)
{
    oba_t *p_oba = &g_oba;
    uint16_t combo_term;
    uint16_t tap_hold;
    rotsta_t state;

    if (msg->payload_len != 4U) {
        _reply_status(msg, rotsta_invalid_argument);
        return;
    }
    combo_term = rotutil_get_le16(&msg->payload[0]);
    tap_hold = rotutil_get_le16(&msg->payload[2]);

    if ((combo_term < 5U) || (combo_term > 200U) ||
        (tap_hold < 2U) || (tap_hold > 100U)) {
        _reply_status(msg, rotsta_invalid_argument);
        return;
    }

    keyadv_cfg_begin();
    p_oba->combo_term_ms = combo_term;
    p_oba->tap_hold_ms = tap_hold;
    keyadv_cfg_end();

    state = db_update(DB_ITEM_OBA, DB_SAVE_TY_D5S);
    if (state == rotsta_success) {
        keyadv_reload();
    }
    _reply_status(msg, state);
}

static void _handle_kc_layer_count(const rotcc_msg_t *msg)
{
    uint8_t count[sizeof(uint32_t)];

    if (msg->payload_len != 0U) {
        _reply_status(msg, rotsta_invalid_argument);
        return;
    }
    rotutil_put_le32(count, KBD_MAP_MAX);
    (void)rotcc_proto_reply(msg, count, sizeof(count));
}

static void _handle_kc_active_layer(const rotcc_msg_t *msg)
{
    uint8_t layer[sizeof(uint32_t)];

    if (msg->payload_len != 0U) {
        _reply_status(msg, rotsta_invalid_argument);
        return;
    }
    rotutil_put_le32(layer, keymap_get_active_layer());
    (void)rotcc_proto_reply(msg, layer, sizeof(layer));
}

static void _handle_kc_set_active_layer(const rotcc_msg_t *msg)
{
    uint32_t layer;
    rotsta_t state;

    if (msg->payload_len != sizeof(uint32_t)) {
        _reply_status(msg, rotsta_invalid_argument);
        return;
    }
    layer = rotutil_get_le32(msg->payload);
    state = keymap_set_active_layer((uint8_t)layer);
    if (state == rotsta_success) {
        state = db_update(DB_ITEM_OBM, DB_SAVE_TY_D5S);
    }
    _reply_status(msg, state);
}

static void _handle_kc_tick_get(const rotcc_msg_t *msg)
{
    uint8_t start;
    uint8_t end;
    uint32_t count;
    uint32_t offset = 0U;

    if (_key_query(msg, ROTCC_KC_TICK_LEN, &start, &end, &count) != rotsta_success) {
        _reply_status(msg, rotsta_invalid_argument);
        return;
    }

    for (uint32_t i = 0U; i < count; i++) {
        const keyattr_t *p_attr = &g_obkp.attr[start + i];

        rotutil_put_le16(&s_key_payload[offset + 0U], p_attr->act.sclt);
        rotutil_put_le16(&s_key_payload[offset + 2U], p_attr->act.sclto);
        rotutil_put_le16(&s_key_payload[offset + 4U], p_attr->act.dclt);
        rotutil_put_le16(&s_key_payload[offset + 6U], p_attr->act.dclto);
        offset += ROTCC_KC_TICK_LEN;
    }
    (void)rotcc_proto_reply(msg, s_key_payload, (uint16_t)offset);
}

static void _handle_kc_tick_set(const rotcc_msg_t *msg)
{
    uint8_t start;
    uint8_t end;
    uint32_t count;
    rotsta_t state;

    if (_key_set_range(msg, ROTCC_KC_TICK_LEN, &start, &end, &count) != rotsta_success) {
        _reply_status(msg, rotsta_invalid_argument);
        return;
    }

    for (uint32_t i = 0U; i < count; i++) {
        keyattr_t *p_attr = &g_obkp.attr[start + i];
        const uint8_t *entry = &msg->payload[ROTCC_KC_RANGE_HEADER_LEN];

        p_attr->act.sclt = rotutil_get_le16(&entry[0U]);
        p_attr->act.sclto = rotutil_get_le16(&entry[2U]);
        p_attr->act.dclt = rotutil_get_le16(&entry[4U]);
        p_attr->act.dclto = rotutil_get_le16(&entry[6U]);
    }

    state = db_update(DB_ITEM_OBKP, DB_SAVE_TY_D5S);
    _reply_status(msg, state);
}

static void _handle_kc_trg_get(const rotcc_msg_t *msg)
{
    uint8_t start;
    uint8_t end;
    uint32_t count;
    uint32_t offset = 0U;

    if (_key_query(msg, ROTCC_KC_TRG_LEN, &start, &end, &count) != rotsta_success) {
        _reply_status(msg, rotsta_invalid_argument);
        return;
    }

    for (uint32_t i = 0U; i < count; i++) {
        rotutil_put_le32(&s_key_payload[offset], (uint32_t)g_obkp.attr[start + i].trg_ty);
        offset += ROTCC_KC_TRG_LEN;
    }
    (void)rotcc_proto_reply(msg, s_key_payload, (uint16_t)offset);
}

static void _handle_kc_trg_set(const rotcc_msg_t *msg)
{
    uint8_t start;
    uint8_t end;
    uint32_t count;
    uint32_t trg_ty;
    rotsta_t state;

    if (_key_set_range(msg, ROTCC_KC_TRG_LEN, &start, &end, &count) != rotsta_success) {
        _reply_status(msg, rotsta_invalid_argument);
        return;
    }

    trg_ty = rotutil_get_le32(&msg->payload[ROTCC_KC_RANGE_HEADER_LEN]);
    if (trg_ty > (uint32_t)KTRG_TY_RT_CTN) {
        _reply_status(msg, rotsta_invalid_argument);
        return;
    }

    for (uint32_t i = 0U; i < count; i++) {
        keyattr_t *p_attr = &g_obkp.attr[start + i];

        if (p_attr->trg_ty != (ktrg_ty)trg_ty) {
            p_attr->trg_ty = (ktrg_ty)trg_ty;
            /* 触发模式变化时清掉旧的快速触发跟踪状态。 */
            keyrt_reset_force((uint8_t)(start + i));
        }
    }

    state = db_update(DB_ITEM_OBKP, DB_SAVE_TY_D5S);
    _reply_status(msg, state);
}

static void _handle_kc_dz_get(const rotcc_msg_t *msg)
{
    uint8_t start;
    uint8_t end;
    uint32_t count;
    uint32_t offset = 0U;

    if (_key_query(msg, ROTCC_KC_DZ_LEN, &start, &end, &count) != rotsta_success) {
        _reply_status(msg, rotsta_invalid_argument);
        return;
    }

    for (uint32_t i = 0U; i < count; i++) {
        const keyattr_t *p_attr = &g_obkp.attr[start + i];

        rotutil_put_le16(&s_key_payload[offset], p_attr->dz.dst_t);
        rotutil_put_le16(&s_key_payload[offset + 2U], p_attr->dz.dst_b);
        offset += ROTCC_KC_DZ_LEN;
    }
    (void)rotcc_proto_reply(msg, s_key_payload, (uint16_t)offset);
}

static void _handle_kc_dz_set(const rotcc_msg_t *msg)
{
    uint8_t start;
    uint8_t end;
    uint32_t count;
    rotsta_t state;

    if (_key_set_range(msg, ROTCC_KC_DZ_LEN, &start, &end, &count) != rotsta_success) {
        _reply_status(msg, rotsta_invalid_argument);
        return;
    }

    for (uint32_t i = 0U; i < count; i++) {
        keyattr_t *p_attr = &g_obkp.attr[start + i];
        const uint8_t *entry = &msg->payload[ROTCC_KC_RANGE_HEADER_LEN];

        p_attr->dz.dst_t = rotutil_get_le16(&entry[0U]);
        p_attr->dz.dst_b = rotutil_get_le16(&entry[2U]);
    }

    state = db_update(DB_ITEM_OBKP, DB_SAVE_TY_D5S);
    _reply_status(msg, state);
}

static void _handle_kc_nom_get(const rotcc_msg_t *msg)
{
    uint8_t start;
    uint8_t end;
    uint32_t count;
    uint32_t offset = 0U;

    if (_key_query(msg, ROTCC_KC_NOM_LEN, &start, &end, &count) != rotsta_success) {
        _reply_status(msg, rotsta_invalid_argument);
        return;
    }

    for (uint32_t i = 0U; i < count; i++) {
        const keyattr_t *p_attr = &g_obkp.attr[start + i];

        rotutil_put_le16(&s_key_payload[offset], p_attr->nom.dst_p);
        rotutil_put_le16(&s_key_payload[offset + 2U], p_attr->nom.dst_r);
        offset += ROTCC_KC_NOM_LEN;
    }
    (void)rotcc_proto_reply(msg, s_key_payload, (uint16_t)offset);
}

static void _handle_kc_nom_set(const rotcc_msg_t *msg)
{
    uint8_t start, end, is_valid = 0;
    uint16_t dst_p, dst_r;
    uint32_t count;
    rotsta_t state;

    if (_key_set_range(msg, ROTCC_KC_NOM_LEN, &start, &end, &count) != rotsta_success) {
        _reply_status(msg, rotsta_invalid_argument);
        return;
    }

    for (uint32_t i = 0U; i < count; i++) {
        keyattr_t *p_attr = &g_obkp.attr[start + i];
        const uint8_t *entry = &msg->payload[ROTCC_KC_RANGE_HEADER_LEN];

        dst_p = rotutil_get_le16(&entry[0U]);
        dst_r = rotutil_get_le16(&entry[2U]);
        if ((dst_p != 0) && (dst_p != p_attr->nom.dst_p)) {
            is_valid = 1;
            p_attr->nom.dst_p = dst_p;
        }
        if ((dst_r != 0) && (dst_r != p_attr->nom.dst_r)) {
            is_valid = 1;
            p_attr->nom.dst_r = dst_r;
        }
    }

    if (!is_valid) {
        _reply_status(msg, rotsta_fail);
        return;
    }

    keyevt_reload();
    state = db_update(DB_ITEM_OBKP, DB_SAVE_TY_D5S);
    _reply_status(msg, state);
}

static void _handle_kc_rt_get(const rotcc_msg_t *msg)
{
    uint8_t start;
    uint8_t end;
    uint32_t count;
    uint32_t offset = 0U;

    if (_key_query(msg, ROTCC_KC_RT_LEN, &start, &end, &count) != rotsta_success) {
        _reply_status(msg, rotsta_invalid_argument);
        return;
    }

    for (uint32_t i = 0U; i < count; i++) {
        const keyattr_t *p_attr = &g_obkp.attr[start + i];

        rotutil_put_le16(&s_key_payload[offset + 0U], p_attr->rt.dst_p);
        rotutil_put_le16(&s_key_payload[offset + 2U], p_attr->rt.dst_r);
        offset += ROTCC_KC_RT_LEN;
    }
    (void)rotcc_proto_reply(msg, s_key_payload, (uint16_t)offset);
}

static void _handle_kc_rt_set(const rotcc_msg_t *msg)
{
    uint8_t start, end, is_valid = 0;
    uint16_t dst_p, dst_r;
    uint32_t count;
    rotsta_t state;

    if (_key_set_range(msg, ROTCC_KC_RT_LEN, &start, &end, &count) != rotsta_success) {
        _reply_status(msg, rotsta_invalid_argument);
        return;
    }

    for (uint32_t i = 0U; i < count; i++) {
        keyattr_t *p_attr = &g_obkp.attr[start + i];
        const uint8_t *entry = &msg->payload[ROTCC_KC_RANGE_HEADER_LEN];

        dst_p = rotutil_get_le16(&entry[0U]);
        dst_r = rotutil_get_le16(&entry[2U]);
        if ((dst_p != 0) && (dst_p != p_attr->rt.dst_p)) {
            is_valid = 1;
            p_attr->rt.dst_p = dst_p;
        }
        if ((dst_r != 0) && (dst_r != p_attr->rt.dst_r)) {
            is_valid = 1;
            p_attr->rt.dst_r = dst_r;
        }
        keyrt_reload(start + i);
    }

    if (!is_valid) {
        _reply_status(msg, rotsta_fail);
        return;
    }

    state = db_update(DB_ITEM_OBKP, DB_SAVE_TY_D5S);
    _reply_status(msg, state);
}

static bool _axis_supported(uint8_t ty)
{
    for (uint32_t i = 0U; (i < (uint32_t)KAXIS_MAX) && ((uint8_t)g_kbd_axis_support[i] != (uint8_t)KAXIS_MAX); i++) {
        if ((uint8_t)g_kbd_axis_support[i] == ty) {
            return true;
        }
    }
    return false;
}

static void _handle_axis_list(const rotcc_msg_t *msg)
{
    uint32_t count = 0U;

    if (msg->payload_len != 0U) {
        _reply_status(msg, rotsta_invalid_argument);
        return;
    }

    while ((count < (uint32_t)KAXIS_MAX) && ((uint8_t)g_kbd_axis_support[count] != (uint8_t)KAXIS_MAX)) {
        s_key_payload[count] = (uint8_t)g_kbd_axis_support[count];
        count++;
    }
    (void)rotcc_proto_reply(msg, s_key_payload, (uint16_t)count);
}

static void _handle_axis_get(const rotcc_msg_t *msg)
{
    uint8_t start;
    uint8_t end;
    uint32_t count;
    uint32_t offset = 0U;

    if (_key_query(msg, ROTCC_KC_AXIS_LEN, &start, &end, &count) != rotsta_success) {
        _reply_status(msg, rotsta_invalid_argument);
        return;
    }

    for (uint32_t i = 0U; i < count; i++) {
        rotutil_put_le32(&s_key_payload[offset], (uint32_t)g_obkp.attr[start + i].axis.ty);
        offset += ROTCC_KC_AXIS_LEN;
    }
    (void)rotcc_proto_reply(msg, s_key_payload, (uint16_t)offset);
}

static void _handle_axis_set(const rotcc_msg_t *msg)
{
    uint8_t start, end, is_valid = 0;
    uint32_t count;
    uint32_t axis;
    rotsta_t state;

    if (_key_set_range(msg, ROTCC_KC_AXIS_LEN, &start, &end, &count) != rotsta_success) {
        _reply_status(msg, rotsta_invalid_argument);
        return;
    }

    axis = rotutil_get_le32(&msg->payload[ROTCC_KC_RANGE_HEADER_LEN]);
    if ((axis >= (uint32_t)KAXIS_MAX) || !_axis_supported((uint8_t)axis)) {
        _reply_status(msg, rotsta_invalid_argument);
        return;
    }

    for (uint32_t i = 0U; i < count; i++) {
        uint8_t ki = (uint8_t)(start + i);
        if (g_obkp.attr[ki].axis.ty != (kaxis_ty)axis) {
            is_valid = 1;
            g_obkp.attr[ki].axis.ty = (kaxis_ty)axis;
            keymag_update_factor(ki);
        }
    }

    if (!is_valid) {
        _reply_status(msg, rotsta_fail);
        return;
    }

    keyevt_reload();
    state = db_update(DB_ITEM_OBKP, DB_SAVE_TY_D5S);
    _reply_status(msg, state);
}

static void _handle_calib_status_get(const rotcc_msg_t *msg)
{
    uint8_t payload[2];

    if (msg->payload_len != 0U) {
        _reply_status(msg, rotsta_invalid_argument);
        return;
    }

    payload[0] = _keycal_get_state();
    payload[1] = 0U;
    (void)rotcc_proto_reply(msg, payload, sizeof(payload));
}

static void _handle_calib_status_set(const rotcc_msg_t *msg)
{
    rotsta_t state;

    if (msg->payload_len != 2U) {
        _reply_status(msg, rotsta_invalid_argument);
        return;
    }

    state = keycal_set_status(msg->payload[0]);
    rotdt_printf(TAG "calib set 0x%02x, result=0x%08x\r\n", (unsigned)msg->payload[0], (unsigned)state);
    _reply_status(msg, state);
}

static void _handle_calib_auto_get(const rotcc_msg_t *msg)
{
    uint8_t payload[2];

    if (msg->payload_len != 0U) {
        _reply_status(msg, rotsta_invalid_argument);
        return;
    }

    payload[0] = (g_obi.fs.auto_calib != 0U) ? 1U : 0U;
    payload[1] = 0U;
    (void)rotcc_proto_reply(msg, payload, sizeof(payload));
}

static void _handle_calib_auto_set(const rotcc_msg_t *msg)
{
    uint8_t prev;
    uint32_t value;
    rotsta_t state;

    if (msg->payload_len != 2U) {
        _reply_status(msg, rotsta_invalid_argument);
        return;
    }

    value = msg->payload[0];
    if (value > 1U) {
        _reply_status(msg, rotsta_invalid_argument);
        return;
    }
    if ((uint32_t)g_obi.fs.auto_calib == value) {
        _reply_status(msg, rotsta_success);
        return;
    }

    prev = g_obi.fs.auto_calib;
    g_obi.fs.auto_calib = (uint8_t)value;
    state = db_update(DB_ITEM_OBI, DB_SAVE_TY_NOW);
    if (state != rotsta_success) {
        g_obi.fs.auto_calib = prev;
        rotdt_printf(TAG "auto calib save failed: 0x%08x\r\n", (unsigned)state);
    }
    _reply_status(msg, state);
}

static void _handle_calib_sensor_rpt_set(const rotcc_msg_t *msg)
{
    rotsta_t state;

    if (msg->payload_len != ROTCC_SENSOR_RPT_LEN) {
        _reply_status(msg, rotsta_invalid_argument);
        return;
    }

    state = keycal_sensor_report_set(msg->payload[0], msg->payload[1]);
    rotdt_printf(TAG "sensor report set en=%u ty=%u, result=0x%08x\r\n", (unsigned)msg->payload[0], (unsigned)msg->payload[1], (unsigned)state);
    _reply_status(msg, state);
}

static void _handle_calib_sensor_freq_set(const rotcc_msg_t *msg)
{
    uint16_t freq;
    rotsta_t state;

    if (msg->payload_len != ROTCC_SENSOR_FREQ_LEN) {
        _reply_status(msg, rotsta_invalid_argument);
        return;
    }

    freq = rotutil_get_le16(&msg->payload[0]);
    state = keycal_sensor_freq_set(freq);
    rotdt_printf(TAG "sensor report freq=%u, result=0x%08x\r\n", (unsigned)freq, (unsigned)state);
    _reply_status(msg, state);
}

// External test hooks, only used when no built-in handler matches.
static rotcc_cmd_entry_t ext_cmd_table[ROTCC_EXT_CMD_MAX];
static const rotcc_cmd_entry_t cmd_table[] = {
    { ROTCC_CMD_SYS,     ROTCC_SYS_HANDSHAKE,       _handle_sys_handshake        },
    { ROTCC_CMD_SYS,     ROTCC_SYS_INFO,            _handle_sys_info             },
    { ROTCC_CMD_SYS,     ROTCC_SYS_REBOOT,          _handle_sys_reboot           },
    { ROTCC_CMD_SYS,     ROTCC_SYS_RESET,           _handle_sys_reset            },
    { ROTCC_CMD_SYS,     ROTCC_SYS_KEY_COUNT,       _handle_sys_key_count        },
    { ROTCC_CMD_SYS,     ROTCC_SYS_POPUP_SUPPORT,   _handle_sys_popup_support    },
    { ROTCC_CMD_SYS,     ROTCC_SYS_POPUP_GET,       _handle_sys_popup_get        },
    { ROTCC_CMD_SYS,     ROTCC_SYS_POPUP_SET,       _handle_sys_popup_set        },
    
    { ROTCC_CMD_KC,      ROTCC_KC_GET,              _handle_kc_get               },
    { ROTCC_CMD_KC,      ROTCC_KC_SET,              _handle_kc_set               },
    { ROTCC_CMD_KC,      ROTCC_KC_LAYER_COUNT,      _handle_kc_layer_count       },
    { ROTCC_CMD_KC,      ROTCC_KC_ACTIVE_LAYER,     _handle_kc_active_layer      },
    { ROTCC_CMD_KC,      ROTCC_KC_SET_ACTIVE_LAYER, _handle_kc_set_active_layer  },
    { ROTCC_CMD_KC,      ROTCC_KC_TICK_GET,         _handle_kc_tick_get          },
    { ROTCC_CMD_KC,      ROTCC_KC_TICK_SET,         _handle_kc_tick_set          },
    { ROTCC_CMD_KC,      ROTCC_KC_TRG_GET,          _handle_kc_trg_get           },
    { ROTCC_CMD_KC,      ROTCC_KC_TRG_SET,          _handle_kc_trg_set           },
    { ROTCC_CMD_KC,      ROTCC_KC_DZ_GET,           _handle_kc_dz_get            },
    { ROTCC_CMD_KC,      ROTCC_KC_DZ_SET,           _handle_kc_dz_set            },
    { ROTCC_CMD_KC,      ROTCC_KC_NOM_GET,          _handle_kc_nom_get           },
    { ROTCC_CMD_KC,      ROTCC_KC_NOM_SET,          _handle_kc_nom_set           },
    { ROTCC_CMD_KC,      ROTCC_KC_RT_GET,           _handle_kc_rt_get            },
    { ROTCC_CMD_KC,      ROTCC_KC_RT_SET,           _handle_kc_rt_set            },

    { ROTCC_CMD_AXIS,    ROTCC_AXIS_LIST,           _handle_axis_list            },
    { ROTCC_CMD_AXIS,    ROTCC_AXIS_GET,            _handle_axis_get             },
    { ROTCC_CMD_AXIS,    ROTCC_AXIS_SET,            _handle_axis_set             },

    { ROTCC_CMD_CALIB,   ROTCC_CALIB_STATUS_GET,    _handle_calib_status_get     },
    { ROTCC_CMD_CALIB,   ROTCC_CALIB_STATUS_SET,    _handle_calib_status_set     },
    { ROTCC_CMD_CALIB,   ROTCC_CALIB_AUTO_GET,      _handle_calib_auto_get       },
    { ROTCC_CMD_CALIB,   ROTCC_CALIB_AUTO_SET,      _handle_calib_auto_set       },
    { ROTCC_CMD_CALIB,   ROTCC_CALIB_SENSOR_RPT_SET,  _handle_calib_sensor_rpt_set  },
    { ROTCC_CMD_CALIB,   ROTCC_CALIB_SENSOR_FREQ_SET, _handle_calib_sensor_freq_set },

    { ROTCC_CMD_GP,      ROTCC_GP_MODE_GET,         _handle_gp_mode_get          },
    { ROTCC_CMD_GP,      ROTCC_GP_MODE_SET,         _handle_gp_mode_set          },

    { ROTCC_CMD_ADV,     ROTCC_ADV_INFO,            _handle_adv_info             },
    { ROTCC_CMD_ADV,     ROTCC_ADV_DEF_GET,         _handle_adv_def_get          },
    { ROTCC_CMD_ADV,     ROTCC_ADV_DEF_LIST,        _handle_adv_def_list         },
    { ROTCC_CMD_ADV,     ROTCC_ADV_DEF_SET,         _handle_adv_def_set          },
    { ROTCC_CMD_ADV,     ROTCC_ADV_DEF_DEL,         _handle_adv_def_del          },
    { ROTCC_CMD_ADV,     ROTCC_ADV_STEP_GET,        _handle_adv_step_get         },
    { ROTCC_CMD_ADV,     ROTCC_ADV_STEP_SET,        _handle_adv_step_set         },
    { ROTCC_CMD_ADV,     ROTCC_ADV_COMMIT,          _handle_adv_commit           },
    { ROTCC_CMD_ADV,     ROTCC_ADV_RESET,           _handle_adv_reset            },
    { ROTCC_CMD_ADV,     ROTCC_ADV_CONFIG_SET,      _handle_adv_config_set       },

    { ROTCC_CMD_UPGRADE, ROTCC_UPGRADE_INFO,        _handle_upgrade_info         },
    { ROTCC_CMD_UPGRADE, ROTCC_UPGRADE_REQUEST,     _handle_upgrade_request      },
    { ROTCC_CMD_UPGRADE, ROTCC_UPGRADE_DATA,        _handle_upgrade_data         },
};


static rotcc_cmd_handler_t _find_ext_cmd(uint8_t cmd, uint8_t subcmd)
{
    for (uint32_t i = 0U; i < ROTCC_EXT_CMD_MAX; i++) {
        if ((ext_cmd_table[i].cmd == cmd) && (ext_cmd_table[i].subcmd == subcmd) && (ext_cmd_table[i].handler != NULL)) {
            return ext_cmd_table[i].handler;
        }
    }
    return NULL;
}

static rotcc_cmd_handler_t _find_builtin_cmd(uint8_t cmd, uint8_t subcmd)
{
    for (uint32_t i = 0U; i < (sizeof(cmd_table) / sizeof(cmd_table[0])); i++) {
        if ((cmd_table[i].cmd == cmd) && (cmd_table[i].subcmd == subcmd)) {
            return cmd_table[i].handler;
        }
    }
    return NULL;
}

static void _handle_msg(const rotcc_msg_t *msg)
{
    rotcc_cmd_handler_t handler = _find_builtin_cmd(msg->cmd, msg->subcmd);

    if (handler == NULL) {
        handler = _find_ext_cmd(msg->cmd, msg->subcmd);
    }
    if (handler == NULL) {
        _reply_status(msg, rotsta_not_supported);
        return;
    }
    handler(msg);
}

rotsta_t rotcc_proto_register_cmd(uint8_t cmd, uint8_t subcmd, rotcc_cmd_handler_t handler)
{
    rotcc_cmd_entry_t *free_entry = NULL;

    if (handler == NULL) {
        return rotsta_invalid_argument;
    }
    // Built-in commands always win, so overriding them is not allowed.
    if (_find_builtin_cmd(cmd, subcmd) != NULL) {
        return rotsta_not_supported;
    }

    for (uint32_t i = 0U; i < ROTCC_EXT_CMD_MAX; i++) {
        if (ext_cmd_table[i].handler == NULL) {
            if (free_entry == NULL) {
                free_entry = &ext_cmd_table[i];
            }
        }
        else if ((ext_cmd_table[i].cmd == cmd) && (ext_cmd_table[i].subcmd == subcmd)) {
            ext_cmd_table[i].handler = handler;
            return rotsta_success;
        }
    }

    if (free_entry == NULL) {
        return rotsta_fail;
    }
    free_entry->cmd = cmd;
    free_entry->subcmd = subcmd;
    free_entry->handler = handler;
    return rotsta_success;
}

rotsta_t rotcc_proto_unregister_cmd(uint8_t cmd, uint8_t subcmd)
{
    for (uint32_t i = 0U; i < ROTCC_EXT_CMD_MAX; i++) {
        if ((ext_cmd_table[i].handler != NULL) && (ext_cmd_table[i].cmd == cmd) && (ext_cmd_table[i].subcmd == subcmd)) {
            ext_cmd_table[i].handler = NULL;
            return rotsta_success;
        }
    }
    return rotsta_not_found;
}

static void _on_frame(const rotgen_frame_t *frame, void *ctx)
{
    rotcc_msg_t msg;

    (void)ctx;

    if (((frame->options & ROTGEN_OPT_REQUEST) == 0U) || (frame->payload_len < ROTCC_MSG_HEADER_SIZE)) {
        return;
    }

    msg.cmd = frame->payload[0];
    msg.subcmd = frame->payload[1];
    msg.reserve = rotutil_get_le16(&frame->payload[2]);
    msg.payload_len = (uint16_t)(frame->payload_len - ROTCC_MSG_HEADER_SIZE);
    msg.payload = &frame->payload[ROTCC_MSG_HEADER_SIZE];

    _handle_msg(&msg);
}

rotsta_t rotcc_proto_init(void)
{
    if (s_initialized) {
        return rotsta_success;
    }

    s_worker_state = WORKER_STATE_IDLE;
    rotcc_register_frame_cb(_on_frame);
    s_initialized = true;
    return rotsta_success;
}
