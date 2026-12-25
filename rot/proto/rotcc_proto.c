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

/* 高级键恢复：按类型删除 / 全部恢复；由系统 0x00/0x04 调用。 */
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

/* 把某个槽位编码成线定义条目（DKS 46 B，其余 32 B）。 */
static void _adv_slot_to_wire(uint8_t ty, uint16_t idx, uint8_t *wire)
{
    kadv_payload_t pay;

    memset(wire, 0, _adv_wire_len(ty));
    rotutil_put_le16(&wire[0], idx);
    memset(&pay, 0, sizeof(pay));
    if (!keyadv_slot_read(ty, idx, &pay)) {
        return;
    }

    switch (ty) {
        case ADV_COMBO: {
            const kadv_combo_t *p = &pay.combo;
            wire[2] = p->flags;
            wire[3] = p->n;
            for (uint8_t i = 0U; (i < ADV_COMBO_KEY_MAX) && (i < p->n); i++) {
                wire[4U + i] = p->keys[i];
            }
            wire[8] = p->out_n;
            rotutil_put_le16(&wire[10], p->term_ms);
            rotutil_put_le16(&wire[12], p->tap_hold_ms);
            for (uint8_t i = 0U; (i < ADV_CHORD_MAX) && (i < p->out_n); i++) {
                _adv_put_kc(&wire[16U + i * 4U], &p->out[i]);
            }
            break;
        }
        case ADV_SHORTCUT: {
            const kadv_shortcut_t *p = &pay.shortcut;
            wire[2] = p->flags;
            wire[3] = p->n;
            for (uint8_t i = 0U; (i < ADV_CHORD_MAX) && (i < p->n); i++) {
                _adv_put_kc(&wire[8U + i * 4U], &p->key[i]);
            }
            break;
        }
        case ADV_REPLACE:
            wire[2] = pay.replace.flags;
            _adv_put_kc(&wire[4], &pay.replace.target);
            break;
        case ADV_MACRO:
            wire[2] = pay.macro.flags;
            wire[3] = pay.macro.n;
            rotutil_put_le16(&wire[4], pay.macro.tap_hold_ms);
            break;
        case ADV_MT: {
            const kadv_mt_t *p = &pay.mt;
            wire[2] = p->flags;
            rotutil_put_le16(&wire[4], p->tap_ms);
            rotutil_put_le16(&wire[6], p->tap_hold_ms);
            _adv_put_kc(&wire[8], &p->tap_code);
            _adv_put_kc(&wire[12], &p->hold_code);
            break;
        }
        case ADV_TGL:
            rotutil_put_le16(&wire[4], pay.tgl.tap_ms);
            _adv_put_kc(&wire[8], &pay.tgl.code);
            break;
        case ADV_SOCD: {
            const kadv_socd_t *p = &pay.socd;
            _adv_put_kc(&wire[4], &p->code[0]);
            _adv_put_kc(&wire[8], &p->code[1]);
            wire[12] = p->mode;
            break;
        }
        case ADV_RS: {
            const kadv_rs_t *p = &pay.rs;
            _adv_put_kc(&wire[4], &p->code[0]);
            _adv_put_kc(&wire[8], &p->code[1]);
            wire[12] = p->mode;
            break;
        }
        case ADV_MPT: {
            const kadv_mpt_t *p = &pay.mpt;
            for (uint8_t i = 0U; i < KBD_ADV_MPT_LEVELS; i++) {
                rotutil_put_le16(&wire[4U + i * 2U], p->depth[i]);
                _adv_put_kc(&wire[12U + i * 4U], &p->code[i]);
            }
            break;
        }
        case ADV_END:
            rotutil_put_le16(&wire[4], pay.end.tap_hold_ms);
            _adv_put_kc(&wire[8], &pay.end.code);
            _adv_put_kc(&wire[12], &pay.end.release_code);
            break;
        case ADV_DKS: {
            const kadv_dks_t *p = &pay.dks;
            rotutil_put_le16(&wire[2], p->top_depth);
            rotutil_put_le16(&wire[4], p->bot_depth);
            for (uint8_t i = 0U; i < KBD_ADV_DKS_KEY_MAX; i++) {
                _adv_put_kc(&wire[6U + i * 4U], &p->key_code[i]);
                wire[38U + i] = p->key_event[i].buffer;
            }
            break;
        }
        default:
            break;
    }
}

/* 把 32/46 B 上线条目解码写入共享记录区（不存在则追加记录）。 */
static bool _adv_wire_to_item(uint8_t ty, uint16_t idx, const uint8_t *wire)
{
    kadv_payload_t *p_pay = keyadv_item_ensure(ty, idx);

    if (p_pay == NULL) {
        return false;
    }
    switch (ty) {
        case ADV_COMBO: {
            kadv_combo_t *p = &p_pay->combo;
            memset(p, 0, sizeof(*p));
            p->flags = wire[2];
            p->n = (wire[3] > ADV_COMBO_KEY_MAX) ? (uint8_t)ADV_COMBO_KEY_MAX : wire[3];
            for (uint8_t i = 0U; i < p->n; i++) {
                p->keys[i] = wire[4U + i];
            }
            p->out_n = (wire[8] > ADV_CHORD_MAX) ? (uint8_t)ADV_CHORD_MAX : wire[8];
            p->term_ms = rotutil_get_le16(&wire[10]);
            p->tap_hold_ms = rotutil_get_le16(&wire[12]);
            for (uint8_t i = 0U; i < p->out_n; i++) {
                _adv_get_kc(&wire[16U + i * 4U], &p->out[i]);
            }
            break;
        }
        case ADV_SHORTCUT: {
            kadv_shortcut_t *p = &p_pay->shortcut;
            memset(p, 0, sizeof(*p));
            p->flags = wire[2];
            p->n = (wire[3] > ADV_CHORD_MAX) ? (uint8_t)ADV_CHORD_MAX : wire[3];
            for (uint8_t i = 0U; i < p->n; i++) {
                _adv_get_kc(&wire[8U + i * 4U], &p->key[i]);
            }
            break;
        }
        case ADV_REPLACE: {
            kadv_replace_t *p = &p_pay->replace;
            memset(p, 0, sizeof(*p));
            p->flags = wire[2];
            _adv_get_kc(&wire[4], &p->target);
            break;
        }
        case ADV_MACRO: {
            /* 步骤在独立宏数据区，这里只更新 id/tap_hold/flags/步数。 */
            kadv_macro_t *p = &p_pay->macro;
            memset(p, 0, sizeof(*p));
            p->id = idx;
            p->tap_hold_ms = rotutil_get_le16(&wire[4]);
            p->flags = wire[2];
            p->n = (wire[3] > KBD_ADV_MACRO_STEP_MAX) ?
                       (uint8_t)KBD_ADV_MACRO_STEP_MAX : wire[3];
            break;
        }
        case ADV_MT: {
            kadv_mt_t *p = &p_pay->mt;
            memset(p, 0, sizeof(*p));
            p->flags = wire[2];
            p->tap_ms = rotutil_get_le16(&wire[4]);
            p->tap_hold_ms = rotutil_get_le16(&wire[6]);
            _adv_get_kc(&wire[8], &p->tap_code);
            _adv_get_kc(&wire[12], &p->hold_code);
            break;
        }
        case ADV_TGL: {
            kadv_tgl_t *p = &p_pay->tgl;
            memset(p, 0, sizeof(*p));
            p->tap_ms = rotutil_get_le16(&wire[4]);
            _adv_get_kc(&wire[8], &p->code);
            break;
        }
        case ADV_SOCD: {
            kadv_socd_t *p = &p_pay->socd;
            memset(p, 0, sizeof(*p));
            _adv_get_kc(&wire[4], &p->code[0]);
            _adv_get_kc(&wire[8], &p->code[1]);
            p->mode = wire[12];
            break;
        }
        case ADV_RS: {
            kadv_rs_t *p = &p_pay->rs;
            memset(p, 0, sizeof(*p));
            _adv_get_kc(&wire[4], &p->code[0]);
            _adv_get_kc(&wire[8], &p->code[1]);
            p->mode = wire[12];
            break;
        }
        case ADV_MPT: {
            kadv_mpt_t *p = &p_pay->mpt;
            memset(p, 0, sizeof(*p));
            for (uint8_t i = 0U; i < KBD_ADV_MPT_LEVELS; i++) {
                p->depth[i] = rotutil_get_le16(&wire[4U + i * 2U]);
                _adv_get_kc(&wire[12U + i * 4U], &p->code[i]);
            }
            break;
        }
        case ADV_END: {
            kadv_end_t *p = &p_pay->end;
            memset(p, 0, sizeof(*p));
            p->tap_hold_ms = rotutil_get_le16(&wire[4]);
            _adv_get_kc(&wire[8], &p->code);
            _adv_get_kc(&wire[12], &p->release_code);
            break;
        }
        case ADV_DKS: {
            kadv_dks_t *p = &p_pay->dks;
            memset(p, 0, sizeof(*p));
            p->top_depth = rotutil_get_le16(&wire[2]);
            p->bot_depth = rotutil_get_le16(&wire[4]);
            for (uint8_t i = 0U; i < KBD_ADV_DKS_KEY_MAX; i++) {
                _adv_get_kc(&wire[6U + i * 4U], &p->key_code[i]);
                p->key_event[i].buffer = wire[38U + i];
            }
            break;
        }
        default:
            return false;
    }
    return true;
}

/* 清空某个类型的全部记录。 */
static void _adv_type_clear(uint8_t ty)
{
    if (ty >= ADV_MAX) {
        return;
    }
    keyadv_item_remove_type(ty);
}

static uint32_t _adv_default_code(uint8_t sys, uint8_t layer, uint8_t ki)
{
    const uint32_t *p_def = keymap_get_default(sys, layer);

    if ((p_def == NULL) || (ki >= KBD_KEY_MAX)) {
        return 0U;
    }
    return p_def[ki];
}

static uint32_t _adv_make_code(uint8_t ty, uint16_t idx, uint8_t side)
{
    rotkc_t kc;
    uint16_t raw = idx;

    memset(&kc, 0, sizeof(kc));
    kc.ty = KCT_ADV;
    kc.adv.sy = ty;
    if ((ty == ADV_SOCD) || (ty == ADV_RS)) {
        raw = (uint16_t)((idx << 1) | (side & 1U));
    }
    kc.adv.idx = raw;
    return kc.code;
}

static uint16_t _adv_slot_from_map(uint8_t ty, uint16_t raw)
{
    if ((ty == ADV_SOCD) || (ty == ADV_RS)) {
        return (uint16_t)(raw >> 1);
    }
    return raw;
}

static bool _adv_map_matches(const rotkc_t *pkc, uint8_t ty, uint16_t idx)
{
    if ((pkc->ty != KCT_ADV) || (pkc->adv.sy != ty)) {
        return false;
    }
    return _adv_slot_from_map(ty, pkc->adv.idx) == idx;
}

/* 编辑换键时只恢复当前层上仍指向该下标的键，避免误清其他层。 */
static bool _adv_map_clear_slot_layer(uint8_t layer, uint8_t ty, uint16_t idx)
{
    bool changed = false;
    uint8_t sys = g_obm.sys_cur;

    if ((layer >= KBD_MAP_MAX) || (sys >= KBD_SYS_MAX)) {
        return false;
    }
    for (uint8_t ki = 0U; ki < KBD_KEY_MAX; ki++) {
        rotkc_t *pkc = (rotkc_t *)&_keymap_get_slkc(&g_obm, sys, layer, ki);

        if (_adv_map_matches(pkc, ty, idx)) {
            pkc->code = _adv_default_code(sys, layer, ki);
            changed = true;
        }
    }
    return changed;
}

/* 删除/重置类型后把映射到该槽位的键恢复为默认键码。 */
static bool _adv_map_clear_slot(uint8_t ty, uint16_t idx)
{
    bool changed = false;

    for (uint8_t sys = 0U; sys < KBD_SYS_MAX; sys++) {
        for (uint8_t layer = 0U; layer < KBD_MAP_MAX; layer++) {
            for (uint8_t ki = 0U; ki < KBD_KEY_MAX; ki++) {
                rotkc_t *pkc = (rotkc_t *)&_keymap_get_slkc(&g_obm, sys, layer, ki);

                if (_adv_map_matches(pkc, ty, idx)) {
                    pkc->code = _adv_default_code(sys, layer, ki);
                    changed = true;
                }
            }
        }
    }
    return changed;
}

static bool _adv_slot_mapped(uint8_t ty, uint16_t idx)
{
    for (uint8_t sys = 0U; sys < KBD_SYS_MAX; sys++) {
        for (uint8_t layer = 0U; layer < KBD_MAP_MAX; layer++) {
            for (uint8_t ki = 0U; ki < KBD_KEY_MAX; ki++) {
                const rotkc_t *pkc = (const rotkc_t *)&_keymap_get_slkc(&g_obm, sys, layer, ki);

                if (_adv_map_matches(pkc, ty, idx)) {
                    return true;
                }
            }
        }
    }
    return false;
}

static uint16_t _adv_alloc_idx(uint8_t ty)
{
    uint16_t idx = 0U;

    while (idx <= (uint16_t)ADV_IDX_MAX) {
        uint16_t found;

        if (!keyadv_slot_next_ge(ty, idx, &found, NULL) || (found != idx)) {
            return idx;
        }
        if (idx >= (uint16_t)ADV_IDX_MAX) {
            break;
        }
        idx++;
    }
    return 0xFFFFU;
}

static bool _adv_combo_owns_key(uint8_t ki, uint16_t *p_idx)
{
    return keyadv_combo_owner(ki, p_idx);
}

static void _adv_remove_slot(uint8_t ty, uint16_t idx)
{
    (void)keyadv_item_remove(ty, idx);
    if (ty == ADV_MACRO) {
        (void)keyadv_macro_store_remove(idx);
    }
}

/* 解除当前系统指定层上某个物理键的高级键；SOCD/RS 同时解开配对键。 */
static bool _adv_unbind_key(uint8_t layer, uint8_t ki)
{
    uint8_t sys = g_obm.sys_cur;
    rotkc_t *pkc;
    uint8_t ty;
    uint16_t idx;
    uint16_t combo_idx;
    bool changed = false;

    if ((layer >= KBD_MAP_MAX) || (ki >= KBD_KEY_MAX) || (sys >= KBD_SYS_MAX)) {
        return false;
    }

    pkc = (rotkc_t *)&_keymap_get_slkc(&g_obm, sys, layer, ki);
    if (pkc->ty == KCT_ADV) {
        ty = (uint8_t)pkc->adv.sy;
        idx = _adv_slot_from_map(ty, pkc->adv.idx);
        pkc->code = _adv_default_code(sys, layer, ki);
        changed = true;
        if ((ty == ADV_SOCD) || (ty == ADV_RS)) {
            for (uint8_t other = 0U; other < KBD_KEY_MAX; other++) {
                rotkc_t *peer = (rotkc_t *)&_keymap_get_slkc(&g_obm, sys, layer, other);

                if ((other != ki) && _adv_map_matches(peer, ty, idx)) {
                    peer->code = _adv_default_code(sys, layer, other);
                }
            }
        }
        if (!_adv_slot_mapped(ty, idx)) {
            _adv_remove_slot(ty, idx);
        }
        return changed;
    }

    if (_adv_combo_owns_key(ki, &combo_idx)) {
        _adv_remove_slot(ADV_COMBO, combo_idx);
        (void)_adv_map_clear_slot(ADV_COMBO, combo_idx);
        return true;
    }
    return false;
}

/* 0x07/00：返回版本、共享区容量/已用字节、各类型记录数与宏步骤上限。 */
static void _handle_adv_info(const rotcc_msg_t *msg)
{
    uint8_t info[ROTCC_ADV_INFO_LEN] = {0};
    uint16_t counts[ADV_MAX];
    uint16_t total = keyadv_total_bytes();
    uint16_t used = (uint16_t)(OBA_HDR_SIZ + keyadv_used_bytes());

    if (msg->payload_len != 0U) {
        _reply_status(msg, rotsta_invalid_argument);
        return;
    }
    keyadv_slot_counts(counts);
    rotutil_put_le16(&info[0], OBA_VER);
    rotutil_put_le16(&info[2], total);
    rotutil_put_le16(&info[4], used);
    rotutil_put_le16(&info[6], (uint16_t)(total - used));
    rotutil_put_le16(&info[8], (uint16_t)KBD_ADV_MACRO_STEP_MAX);
    rotutil_put_le16(&info[10], (uint16_t)ADV_IDX_MAX);
    for (uint8_t ty = 0U; ty < ADV_MAX; ty++) {
        rotutil_put_le16(&info[12U + ty * 2U], counts[ty]);
    }
    (void)rotcc_proto_reply(msg, info, sizeof(info));
}

/* 按类型恢复出厂：清空该类型记录，并清掉对应键位映射。 */
static rotsta_t _adv_reset_types(uint32_t mask)
{
    rotsta_t state;
    rotsta_t map_state = rotsta_success;
    bool map_changed = false;
    bool macro_cleared = (mask & (1UL << ADV_MACRO)) != 0UL;

    keyadv_cfg_begin();
    for (uint8_t ty = 0U; ty < ADV_MAX; ty++) {
        if ((mask & (1UL << ty)) != 0U) {
            _adv_type_clear(ty);
        }
    }
    if (macro_cleared) {
        keyadv_macro_store_reset();
    }
    keyadv_cfg_end();

    for (uint8_t sys = 0U; sys < KBD_SYS_MAX; sys++) {
        for (uint8_t layer = 0U; layer < KBD_MAP_MAX; layer++) {
            for (uint8_t ki = 0U; ki < KBD_KEY_MAX; ki++) {
                rotkc_t *pkc = (rotkc_t *)&_keymap_get_slkc(&g_obm, sys, layer, ki);

                if ((pkc->ty == KCT_ADV) && (pkc->adv.sy < ADV_MAX) &&
                    ((mask & (1UL << pkc->adv.sy)) != 0UL)) {
                    pkc->code = _adv_default_code(sys, layer, ki);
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
    if ((state == rotsta_success) && macro_cleared) {
        state = db_update(DB_ITEM_OBMA, DB_SAVE_TY_NOW);
    }
    if ((state == rotsta_success) && (map_state != rotsta_success)) {
        state = map_state;
    }

    keyadv_reset_request();
    keyadv_reload();
    return state;
}

/* 全部高级键恢复出厂：清共享区/宏步骤区、清所有 ADV 键位映射并落盘。 */
static rotsta_t _adv_factory_reset(void)
{
    rotsta_t state;
    rotsta_t map_state = rotsta_success;
    bool map_changed = false;

    keyadv_cfg_begin();
    keyadv_load_defaults();
    keyadv_macro_store_reset();
    keyadv_cfg_end();

    for (uint8_t sys = 0U; sys < KBD_SYS_MAX; sys++) {
        for (uint8_t layer = 0U; layer < KBD_MAP_MAX; layer++) {
            for (uint8_t ki = 0U; ki < KBD_KEY_MAX; ki++) {
                rotkc_t *pkc = (rotkc_t *)&_keymap_get_slkc(&g_obm, sys, layer, ki);

                if (pkc->ty == KCT_ADV) {
                    pkc->code = _adv_default_code(sys, layer, ki);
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
    if (state == rotsta_success) {
        state = db_update(DB_ITEM_OBMA, DB_SAVE_TY_NOW);
    }
    if ((state == rotsta_success) && (map_state != rotsta_success)) {
        state = map_state;
    }
    keyadv_reset_request();
    keyadv_reload();
    return state;
}

/* 0x07/03：读取某个宏槽位的步骤；请求 {u16 slot, u16 start, u16 cnt}。 */
static void _handle_adv_step_get(const rotcc_msg_t *msg)
{
    uint16_t slot;
    uint16_t start;
    uint16_t cnt;
    uint32_t size;

    if (msg->payload_len != 6U) {
        _reply_status(msg, rotsta_invalid_argument);
        return;
    }
    slot = rotutil_get_le16(&msg->payload[0]);
    start = rotutil_get_le16(&msg->payload[2]);
    cnt = rotutil_get_le16(&msg->payload[4]);
    if ((slot > (uint16_t)ADV_IDX_MAX) || (cnt == 0U) ||
        ((uint32_t)start + cnt > KBD_ADV_MACRO_STEP_MAX)) {
        _reply_status(msg, rotsta_invalid_argument);
        return;
    }
    size = (uint32_t)cnt * sizeof(kadv_step_t);
    if (size > sizeof(s_key_payload)) {
        _reply_status(msg, rotsta_invalid_argument);
        return;
    }
    memset(s_key_payload, 0, size);
    /* 尚无步骤记录时返回全 0 步骤，便于上位机继续编辑；有记录则返回实际步骤。 */
    (void)keyadv_macro_steps_read(slot, start, (kadv_step_t *)s_key_payload, cnt);
    (void)rotcc_proto_reply(msg, s_key_payload, (uint16_t)size);
}

/* 0x07/04：写入某个宏槽位的步骤（独立宏数据区）。 */
static void _handle_adv_step_set(const rotcc_msg_t *msg)
{
    kadv_step_t steps[sizeof(s_key_payload) / sizeof(kadv_step_t)];
    uint16_t slot;
    uint16_t start;
    uint16_t cnt;
    uint32_t size;
    rotsta_t state;
    bool ok;

    if (msg->payload_len < 6U) {
        _reply_status(msg, rotsta_invalid_argument);
        return;
    }
    slot = rotutil_get_le16(&msg->payload[0]);
    start = rotutil_get_le16(&msg->payload[2]);
    cnt = rotutil_get_le16(&msg->payload[4]);
    size = (uint32_t)cnt * sizeof(kadv_step_t);
    if ((slot > (uint16_t)ADV_IDX_MAX) || (cnt == 0U) ||
        (size > sizeof(s_key_payload)) ||
        ((uint32_t)start + cnt > KBD_ADV_MACRO_STEP_MAX) ||
        ((uint32_t)msg->payload_len != (6U + size))) {
        _reply_status(msg, rotsta_invalid_argument);
        return;
    }
    memset(steps, 0, sizeof(steps));
    memcpy(steps, &msg->payload[6], size);

    keyadv_cfg_begin();
    ok = keyadv_macro_steps_patch(slot, start, steps, cnt);
    keyadv_cfg_end();
    if (!ok) {
        _reply_status(msg, rotsta_fail);
        return;
    }

    /* 分片写到声明步数后，整表校验并立即落盘，不再单独 COMMIT。 */
    if (keyadv_slot_used(ADV_MACRO, slot)) {
        kadv_macro_t macro;

        if (keyadv_slot_read(ADV_MACRO, slot, &macro) &&
            (((uint32_t)start + cnt) >= macro.n) &&
            !keyadv_table_valid()) {
            _reply_status(msg, rotsta_invalid_argument);
            return;
        }
    }

    state = db_update(DB_ITEM_OBMA, DB_SAVE_TY_NOW);
    if ((state == rotsta_success) && keyadv_table_valid()) {
        state = db_update(DB_ITEM_OBA, DB_SAVE_TY_NOW);
    }
    if (state == rotsta_success) {
        keyadv_reload();
    }
    _reply_status(msg, state);
}

static bool _adv_key_ok(uint8_t ki)
{
    return (ki < KBD_KEY_MAX);
}

static uint32_t _adv_live_or_default(uint8_t layer, uint8_t ki)
{
    uint8_t sys = g_obm.sys_cur;
    const rotkc_t *pkc = (const rotkc_t *)&_keymap_get_slkc(&g_obm, sys, layer, ki);

    if ((pkc->ty != KCT_ADV) && (pkc->code != 0U)) {
        return pkc->code;
    }
    return _adv_default_code(sys, layer, ki);
}

/* 0x07/0A：一步绑定。请求 8B 头 + 线定义；固件分配/复用 idx，写定义并映射物理键。 */
static void _handle_adv_bind(const rotcc_msg_t *msg)
{
    uint8_t layer;
    uint8_t ty;
    uint8_t ki0;
    uint8_t ki1;
    uint16_t idx;
    uint16_t wire_idx;
    uint16_t wire_len;
    uint8_t wire[ROTCC_ADV_DKS_WIRE_LEN];
    uint8_t rsp[ROTCC_ADV_BIND_RSP_LEN] = {0};
    rotsta_t state;
    bool ok;
    bool map_changed = false;
    kadv_payload_t pay;

    if (msg->payload_len < ROTCC_ADV_BIND_HDR_LEN) {
        _reply_status(msg, rotsta_invalid_argument);
        return;
    }
    layer = msg->payload[0];
    ty = msg->payload[1];
    ki0 = msg->payload[2];
    ki1 = msg->payload[3];
    if ((layer >= KBD_MAP_MAX) || (ty >= ADV_MAX)) {
        _reply_status(msg, rotsta_invalid_argument);
        return;
    }
    wire_len = _adv_wire_len(ty);
    if (msg->payload_len != (uint16_t)(ROTCC_ADV_BIND_HDR_LEN + wire_len)) {
        _reply_status(msg, rotsta_invalid_argument);
        return;
    }
    memcpy(wire, &msg->payload[ROTCC_ADV_BIND_HDR_LEN], wire_len);
    wire_idx = rotutil_get_le16(&wire[0]);

    if (ty == ADV_COMBO) {
        uint8_t n = wire[3];

        if ((n < 2U) || (n > ADV_COMBO_KEY_MAX)) {
            _reply_status(msg, rotsta_invalid_argument);
            return;
        }
        for (uint8_t i = 0U; i < n; i++) {
            if (!_adv_key_ok(wire[4U + i])) {
                _reply_status(msg, rotsta_invalid_argument);
                return;
            }
        }
        ki0 = wire[4];
        ki1 = ROTCC_ADV_KEY_NONE;
    }
    else if ((ty == ADV_SOCD) || (ty == ADV_RS)) {
        if (!_adv_key_ok(ki0) || !_adv_key_ok(ki1) || (ki0 == ki1)) {
            _reply_status(msg, rotsta_invalid_argument);
            return;
        }
    }
    else if (!_adv_key_ok(ki0)) {
        _reply_status(msg, rotsta_invalid_argument);
        return;
    }

    /* 编辑复用上位机给出的已有下标；新建时按物理键复用，否则分配空闲下标。 */
    idx = 0xFFFFU;
    if ((wire_idx <= (uint16_t)ADV_IDX_MAX) && keyadv_slot_used(ty, wire_idx)) {
        idx = wire_idx;
    }
    if (ty == ADV_COMBO) {
        uint8_t n = wire[3];

        for (uint8_t i = 0U; i < n; i++) {
            uint16_t owned = 0U;

            if (!_adv_combo_owns_key(wire[4U + i], &owned)) {
                continue;
            }
            if ((idx != 0xFFFFU) && (idx != owned)) {
                _reply_status(msg, rotsta_invalid_argument);
                return;
            }
            idx = owned;
        }
    }
    else if ((idx == 0xFFFFU) && _adv_key_ok(ki0)) {
        const rotkc_t *pkc = (const rotkc_t *)&_keymap_get_lkc(&g_obm, layer, ki0);

        if ((pkc->ty == KCT_ADV) && (pkc->adv.sy == ty)) {
            idx = _adv_slot_from_map(ty, pkc->adv.idx);
        }
    }
    if (idx == 0xFFFFU) {
        idx = _adv_alloc_idx(ty);
    }
    if (idx > (uint16_t)ADV_IDX_MAX) {
        _reply_status(msg, rotsta_fail);
        return;
    }
    rotutil_put_le16(&wire[0], idx);

    /* SOCD/RS 未填输出时，沿用当前/默认键码。 */
    if ((ty == ADV_SOCD) || (ty == ADV_RS)) {
        if (rotutil_get_le32(&wire[4]) == 0U) {
            rotutil_put_le32(&wire[4], _adv_live_or_default(layer, ki0));
        }
        if (rotutil_get_le32(&wire[8]) == 0U) {
            rotutil_put_le32(&wire[8], _adv_live_or_default(layer, ki1));
        }
    }

    keyadv_cfg_begin();
    if (ty == ADV_COMBO) {
        uint8_t n = wire[3];

        for (uint8_t i = 0U; i < n; i++) {
            uint16_t owned = 0U;
            uint8_t combo_ki = wire[4U + i];
            const rotkc_t *pkc = (const rotkc_t *)&_keymap_get_lkc(&g_obm, layer, combo_ki);

            if (_adv_combo_owns_key(combo_ki, &owned) && (owned != idx)) {
                keyadv_cfg_end();
                _reply_status(msg, rotsta_invalid_argument);
                return;
            }
            /* 只解开该键上的其他高级键，保留正在编辑的这条 COMBO。 */
            if ((pkc->ty == KCT_ADV) && _adv_unbind_key(layer, combo_ki)) {
                map_changed = true;
            }
        }
    }
    else {
        const rotkc_t *pkc0 = (const rotkc_t *)&_keymap_get_lkc(&g_obm, layer, ki0);

        if (!_adv_map_matches(pkc0, ty, idx) && _adv_unbind_key(layer, ki0)) {
            map_changed = true;
        }
        if ((ty == ADV_SOCD) || (ty == ADV_RS)) {
            const rotkc_t *pkc1 = (const rotkc_t *)&_keymap_get_lkc(&g_obm, layer, ki1);

            if (!_adv_map_matches(pkc1, ty, idx) && _adv_unbind_key(layer, ki1)) {
                map_changed = true;
            }
        }
        /* 换键编辑时先恢复该下标原来占用的键位，避免旧键继续指向它。 */
        if (_adv_map_clear_slot_layer(layer, ty, idx)) {
            map_changed = true;
        }
    }

    ok = _adv_wire_to_item(ty, idx, wire);
    keyadv_cfg_end();
    if (!ok) {
        _reply_status(msg, rotsta_fail);
        return;
    }

    if (ty != ADV_COMBO) {
        if (keymap_set_kc(layer, ki0, _adv_make_code(ty, idx, 0U)) != rotsta_success) {
            _reply_status(msg, rotsta_invalid_argument);
            return;
        }
        map_changed = true;
        if ((ty == ADV_SOCD) || (ty == ADV_RS)) {
            if (keymap_set_kc(layer, ki1, _adv_make_code(ty, idx, 1U)) != rotsta_success) {
                _reply_status(msg, rotsta_invalid_argument);
                return;
            }
        }
    }

    /* 宏步骤随后由 STEP_SET 写入；写满声明步数后再做整表校验。 */
    if ((ty != ADV_MACRO) && !keyadv_table_valid()) {
        _reply_status(msg, rotsta_invalid_argument);
        return;
    }
    if ((ty == ADV_MACRO) && keyadv_slot_read(ty, idx, &pay) && (pay.macro.n == 0U)) {
        _reply_status(msg, rotsta_invalid_argument);
        return;
    }

    keynom_update_trg();
    state = db_update(DB_ITEM_OBA, DB_SAVE_TY_NOW);
    if ((state == rotsta_success) && map_changed) {
        state = db_update(DB_ITEM_OBM, DB_SAVE_TY_NOW);
    }
    if (state == rotsta_success) {
        keyadv_reload();
    }

    rotutil_put_le16(&rsp[0], idx);
    rsp[2] = ty;
    rsp[3] = ki0;
    rsp[4] = ki1;
    if (state != rotsta_success) {
        _reply_status(msg, state);
        return;
    }
    (void)rotcc_proto_reply(msg, rsp, sizeof(rsp));
}

/* 0x07/0B：按物理键读取绑定。未绑定返回 ty=0xFF 的 8B 头。 */
static void _handle_adv_get_key(const rotcc_msg_t *msg)
{
    uint8_t layer;
    uint8_t ki;
    uint8_t ty = ROTCC_ADV_KEY_NONE;
    uint8_t side = 0U;
    uint16_t idx = 0U;
    uint16_t combo_idx = 0U;
    uint16_t wire_len = 0U;
    uint8_t out[ROTCC_ADV_GET_KEY_HDR + ROTCC_ADV_DKS_WIRE_LEN];
    const rotkc_t *pkc;

    if (msg->payload_len != 2U) {
        _reply_status(msg, rotsta_invalid_argument);
        return;
    }
    layer = msg->payload[0];
    ki = msg->payload[1];
    if ((layer >= KBD_MAP_MAX) || !_adv_key_ok(ki)) {
        _reply_status(msg, rotsta_invalid_argument);
        return;
    }

    memset(out, 0, sizeof(out));
    pkc = (const rotkc_t *)&_keymap_get_lkc(&g_obm, layer, ki);
    if ((pkc->ty == KCT_ADV) && (pkc->adv.sy < ADV_MAX)) {
        ty = (uint8_t)pkc->adv.sy;
        idx = _adv_slot_from_map(ty, pkc->adv.idx);
        if ((ty == ADV_SOCD) || (ty == ADV_RS)) {
            side = (uint8_t)(pkc->adv.idx & 1U);
        }
    }
    else if (_adv_combo_owns_key(ki, &combo_idx)) {
        ty = ADV_COMBO;
        idx = combo_idx;
    }

    out[0] = ty;
    out[1] = side;
    rotutil_put_le16(&out[2], idx);
    out[4] = ki;
    out[5] = layer;
    if (ty != ROTCC_ADV_KEY_NONE) {
        wire_len = _adv_wire_len(ty);
        _adv_slot_to_wire(ty, idx, &out[ROTCC_ADV_GET_KEY_HDR]);
    }
    (void)rotcc_proto_reply(msg, out, (uint16_t)(ROTCC_ADV_GET_KEY_HDR + wire_len));
}

/* 0x07/0C：解除物理键上的高级键，恢复默认映射；定义无人引用时一并删除。 */
static void _handle_adv_unbind(const rotcc_msg_t *msg)
{
    uint8_t layer;
    uint8_t ki;
    rotsta_t state = rotsta_success;
    bool changed;

    if (msg->payload_len != 2U) {
        _reply_status(msg, rotsta_invalid_argument);
        return;
    }
    layer = msg->payload[0];
    ki = msg->payload[1];
    if ((layer >= KBD_MAP_MAX) || !_adv_key_ok(ki)) {
        _reply_status(msg, rotsta_invalid_argument);
        return;
    }

    keyadv_cfg_begin();
    changed = _adv_unbind_key(layer, ki);
    keyadv_cfg_end();
    if (!changed) {
        _reply_status(msg, rotsta_success);
        return;
    }

    keynom_update_trg();
    state = db_update(DB_ITEM_OBA, DB_SAVE_TY_NOW);
    if (state == rotsta_success) {
        state = db_update(DB_ITEM_OBM, DB_SAVE_TY_NOW);
    }
    if (state == rotsta_success) {
        state = db_update(DB_ITEM_OBMA, DB_SAVE_TY_NOW);
    }
    keyadv_reset_request();
    keyadv_reload();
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
    { ROTCC_CMD_ADV,     ROTCC_ADV_STEP_GET,        _handle_adv_step_get         },
    { ROTCC_CMD_ADV,     ROTCC_ADV_STEP_SET,        _handle_adv_step_set         },
    { ROTCC_CMD_ADV,     ROTCC_ADV_BIND,            _handle_adv_bind             },
    { ROTCC_CMD_ADV,     ROTCC_ADV_GET_KEY,         _handle_adv_get_key          },
    { ROTCC_CMD_ADV,     ROTCC_ADV_UNBIND,          _handle_adv_unbind           },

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
