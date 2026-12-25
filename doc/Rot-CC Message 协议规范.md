# Rot\-CC Message 协议规范

# 背景

---

# 修订说明

|撰写人|协议版本|更新时间|修改内容|说明|
|---|---|---|---|---|
|rot|0x01|2026/11/15|初始定义|基于 [Rot\-Gen 协议规范](https://icnoerdzc2ph.feishu.cn/docx/E0GldSw7KowwbzxeGvrc3QP6nzc) 定义与每个产品的通信协议|
||||||

---

# 数据结构定义

|cmd|subcmd|reserve|payload|explain|
|---|---|---|---|---|
|1 byte|1 byte|2 byte|||

---

# 系统信息

### 设备握手

|cmd|subcmd|reserve|payload|explain|
|---|---|---|---|---|
|0x00|0x01|0x0000||0\-3 byte: Rot\-CC 协议版本|
|0x00|0x01|0x0000|0\-3 byte|0x00: succeed|

### 获取设备信息

|cmd|subcmd|reserve|payload|explain|
|---|---|---|---|---|
|0x00|0x02|0x0000|||
|0x00|0x02|0x0000|0\-60 byte|<br>```C++<br>struct {<br>    uint16_t vid;<br>    uint16_t pid;<br>    uint8_t  pn[16];<br>    uint8_t  sn[16];<br>    uint64_t fw_ver;<br>    uint8_t  hw_ver;<br>    uint8_t  cd[16]; // 构建时间 YYYYMMDDHHMMSS<br>};<br>```|

### 重启

|cmd|subcmd|reserve|payload|explain|
|---|---|---|---|---|
|0x00|0x03|0x0000|||
|0x00|0x03|0x0000|0\-3 byte|0x00: succeed|

### 重置

|cmd|subcmd|reserve|payload|explain|
|---|---|---|---|---|
|0x00|0x04|0x0000|0\-3 byte|注：每个位都可单独恢复相应模块；0xFFFFFFFF则全局恢复出厂：<br>```C++<br>union {<br>    uint32_t options;<br>    struct {<br>        uint32_t bit_kc : 1;<br>        uint32_t bit_rgb : 1;<br>        uint32_t bit_adv_mt : 1;<br>        uint32_t bit_adv_combo : 1;<br>        uint32_t bit_adv_shortcut : 1;<br>        uint32_t bit_adv_replace : 1;<br>        uint32_t bit_adv_macro : 1;<br>        uint32_t bit_adv_tgl : 1;<br>        uint32_t bit_adv_socd : 1;<br>        uint32_t bit_adv_rs : 1;<br>        uint32_t bit_adv_dks : 1;<br>    };<br>};<br>```|
|0x00|0x04|0x0000|0\-3 byte|0x00: succeed|

### 获取按键数量

|cmd|subcmd|reserve|payload|explain|
|---|---|---|---|---|
|0x00|0x05|0x0000|||
|0x00|0x05|0x0000|0\-3 byte|返回实际键盘的按键数量|

### 获取是否支持驱动弹窗

|cmd|subcmd|reserve|payload|explain|
|---|---|---|---|---|
|0x00|0x06|0x0000|||
|0x00|0x06|0x0000|0\-3 byte|返回是否支持驱动弹窗|

### 获取驱动弹窗

|cmd|subcmd|reserve|payload|explain|
|---|---|---|---|---|
|0x00|0x07|0x0000|||
|0x00|0x07|0x0000|0\-3 byte|获取驱动弹窗状态|

### 设置驱动弹窗

|cmd|subcmd|reserve|payload|explain|
|---|---|---|---|---|
|0x00|0x08|0x0000|0\-3 byte|设置驱动弹窗|
|0x00|0x08|0x0000|0\-3 byte|0x00: succeed|



---

# 升级  

### 升级信息

|cmd|subcmd|reserve|payload|explain|
|---|---|---|---|---|
|0x01|0x00|0x0000|||
|0x01|0x00|0x0000||```C++<br>struct {<br>    uint8_t  slot_act;          // 运行槽<br>    uint8_t  slot_tag;          // 下次升级目标槽<br>    uint8_t  slot_cnt;          // 槽数量<br>    uint8_t  encrypted;         // OTP EXIP<br>    uint8_t  remap_enabled;     // ROM remap<br>    uint8_t  boot_ota_enabled;  // OTP SEC_IMG_OFFSET 已烧录<br>    uint8_t  otp_address_match; // OTP 地址匹配 APP2<br>    uint8_t  otp_length_match;  // OTP 长度覆盖一个槽<br>    uint8_t  slot_valid[2];     // 槽内 Boot Header 有效<br>    uint8_t  slot_retired[2];   // SW_VERSION 已清 0<br>    uint16_t slot_version[2];   // 每槽 Boot SW_VERSION<br>    uint32_t slot_size;         // 槽大小<br>    uint32_t image_base_offset; // 镜像在槽内的起点<br>    uint32_t file_boot_offset;  // Boot Header 在镜像内的偏移<br>    uint32_t otp_offset;        // OTP 地址，字节<br>    uint32_t otp_size;          // OTP 长度，字节<br>    uint16_t otp_sec_img_offset;// OTP word25[15:0]<br>    uint16_t otp_max_img_len;   // OTP word25[31:16]<br>    uint64_t firmware_version;  // 当前运行固件版本<br>};<br>```|

### 请求升级

|cmd|subcmd|reserve|payload|explain|
|---|---|---|---|---|
|0x01<br>|0x01<br>|0x0000||```C++<br>struct {<br>    uint32_t req_ty;   // 升级请求类型，1：开始，2：停止，3：完成<br>    uint32_t fw_size;  // 固件大小<br>    uint32_t fw_crc32; // 固件包crc32校验<br>    uint8_t  src_addr; // 源地址<br>    uint8_t  dst_addr; // 目的地址<br>};<br>```|
|0x01|0x01|0x0000|0\-3 byte|0x00: succeed|

### 传输数据

|cmd|subcmd|reserve|payload|explain|
|---|---|---|---|---|
|0x01|0x02|0x0000|||
|0x01|0x02|0x0000||固件数据传输|

---

# 键码

### 获取键码

|cmd|subcmd|reserve|payload|explain|
|---|---|---|---|---|
|0x02|0x00|0x0000|0\-3 byte|byte0: start key id<br>byte1: end key id<br>byte2: rsv<br>byte3: rsv|
|0x02|0x00|0x0000|`kc_t` byte|各类键码结构定义，由4字节组成：<br>```C++<br>// key code type<br>enum { KCT_KBD = 0x00, KCT_SYS, KCT_CSM, KCT_ADV, KCT_MS, KCT_GP, KCT_FN, KCT_MAX };<br>// function customization type<br>enum { FN_UT = 0x00, FN_RGB, FN_BT, FN_RADIO, FN_DISP, FN_SHCT, FN_MAX };<br>// key code<br>union __attribute__((aligned(4))) {<br>    uint32_t code;<br>    struct __attribute__((packed)) {<br>        uint32_t lk: 1; // Lock<br>        uint32_t ty: 6; // Easy to search/query<br>        uint32_t rv: 25;<br>    };<br>    struct __attribute__((packed)) { uint32_t lk: 1; uint32_t ty: 5; uint32_t rv: 18; uint32_t co: 8;  } kbd; // Keyboard<br>    struct __attribute__((packed)) { uint32_t lk: 1; uint32_t ty: 5; uint32_t rv: 18; uint32_t co: 8;  } sys; // System<br>    struct __attribute__((packed)) { uint32_t lk: 1; uint32_t ty: 5; uint32_t rv: 10; uint32_t co: 16; } csm; // Consumer<br>    struct __attribute__((packed)) { uint32_t lk: 1; uint32_t ty: 5; uint32_t sy: 5;  uint32_t rv: 5; uint32_t co: 16; } adv; // Advanced（co 为 bit16..31 的 16 位下标）<br>    struct __attribute__((packed)) { uint32_t lk: 1; uint32_t ty: 5; uint32_t sy: 5;  uint32_t rv: 5;  uint32_t co: 16; } ms;  // Mouse<br>    struct __attribute__((packed)) { uint32_t lk: 1; uint32_t ty: 5; uint32_t sy: 5;  uint32_t rv: 5;  uint32_t co: 16; } gp;  // Gamepad<br>    struct __attribute__((packed)) { uint32_t lk: 1; uint32_t ty: 5; uint32_t sy: 5;  uint32_t fy: 5;  uint32_t co: 16; } fn;  // Function customization<br>};<br>```<br>|

### 设置键码

|cmd|subcmd|reserve|payload|explain|
|---|---|---|---|---|
|0x02|0x01|0x0000||byte0: start key id<br>byte1: end key id<br>byte2: 按键参数 `kc_t` |
|0x02|0x01|0x0000|0\-3 byte|0x00: succeed|

### 获取映射层数

|cmd|subcmd|reserve|payload|explain|
|---|---|---|---|---|
|0x02|0x02|0x0000|||
|0x02|0x02|0x0000|0\-3 byte|返回最大支持的映射层数|

### 获取活动映射层

|cmd|subcmd|reserve|payload|explain|
|---|---|---|---|---|
|0x02|0x03|0x0000|||
|0x02|0x03|0x0000|0\-3 byte|返回当前活动层|

### 设置活动映射层

|cmd|subcmd|reserve|payload|explain|
|---|---|---|---|---|
|0x02|0x04|0x0000|0\-3 byte|当前活动层|
|0x02|0x04|0x0000|0\-3 byte|0x00: succeed|

### 获取按键tick参数

|cmd|subcmd|reserve|payload|explain|
|---|---|---|---|---|
|0x02|0x05|0x0000|0\-3 byte|byte0: start key id<br>byte1: end key id<br>byte2: rsv<br>byte3: rsv|
|0x02|0x05|0x0000|0\-7 byte|```C++<br>struct {<br>    uint16_t sclt;<br>    uint16_t sclto;<br>    uint16_t dclt;<br>    uint16_t dclto;<br>} act_t; // unit: ms<br>```|

### 设置按键tick参数

|cmd|subcmd|reserve|payload|explain|
|---|---|---|---|---|
|0x02|0x06|0x0000||byte0: start key id<br>byte1: end key id<br>byte2: 按键参数 `act_t`|
|0x02|0x06|0x0000|0\-7 byte||

### 获取触发模式

|cmd|subcmd|reserve|payload|explain|
|---|---|---|---|---|
|0x02|0x07|0x0000|0\-3 byte|byte0: start key id<br>byte1: end key id<br>byte2: rsv<br>byte3: rsv|
|0x02|0x07|0x0000|0\-3 byte|```C++<br>typedef enum {<br>    KTRG_TY_NOM = 0,<br>    KTRG_TY_RT,<br>    KTRG_TY_RT_CTN,<br>} ktrg_ty;<br>```|

### 设置触发模式

|cmd|subcmd|reserve|payload|explain|
|---|---|---|---|---|
|0x02|0x08|0x0000||byte0: start key id<br>byte1: end key id<br>byte2: 按键参数 `ktrg_ty`|
|0x02|0x08|0x0000|0\-3 byte|0x00: succeed|

### 获取死区参数

|cmd|subcmd|reserve|payload|explain|
|---|---|---|---|---|
|0x02|0x09|0x0000|0\-3 byte|byte0: start key id<br>byte1: end key id<br>byte2: rsv<br>byte3: rsv|
|0x02|0x09|0x0000|0\-3 byte|```C++<br>struct {<br>    uint16_t dst_t;     /* top dead zero dist */<br>    uint16_t dst_b;     /* bot dead zero dist */<br>} dz_t;<br>```|

### 设置死区参数

|cmd|subcmd|reserve|payload|explain|
|---|---|---|---|---|
|0x02|0x0a|0x0000||byte0: start key id<br>byte1: end key id<br>byte2: 按键参数 `dz_t`|
|0x02|0x0a|0x0000|0\-3 byte|0x00: succeed|

### 获取常规触发参数

|cmd|subcmd|reserve|payload|explain|
|---|---|---|---|---|
|0x02|0x0b|0x0000|0\-3 byte|byte0: start key id<br>byte1: end key id<br>byte2: rsv<br>byte3: rsv|
|0x02|0x0b|0x0000|0\-3 byte|```C++<br>struct {<br>    uint16_t dst_p;      /* normal press dist */<br>    uint16_t dst_r;      /* normal raise dist */<br>} nom_t;<br>```|

### 设置常规触发参数

|cmd|subcmd|reserve|payload|explain|
|---|---|---|---|---|
|0x02|0x0c|0x0000||byte0: start key id<br>byte1: end key id<br>byte2: 按键参数 `nom_t`|
|0x02|0x0c|0x0000|0\-3 byte|0x00: succeed|

### 获取快速触发参数

|cmd|subcmd|reserve|payload|explain|
|---|---|---|---|---|
|0x02|0x0d|0x0000|0\-3 byte|byte0: start key id<br>byte1: end key id<br>byte2: rsv<br>byte3: rsv|
|0x02|0x0d|0x0000|0\-5 byte|```C++<br>struct __attribute__((packed)) {<br>    uint16_t dst_p;     /* rapid trigger sensitivity press dist */<br>    uint16_t dst_r;     /* rapid trigger sensitivity raise dist */<br>} rt_t;<br>```|

### 设置快速触发参数

|cmd|subcmd|reserve|payload|explain|
|---|---|---|---|---|
|0x02|0x0e|0x0000||byte0: start key id<br>byte1: end key id<br>byte2: 按键参数 `rt_t`|
|0x02|0x0e|0x0000|0\-3 byte|0x00: succeed|



---

# 轴体

### 获取键盘支持的轴体

|cmd|subcmd|reserve|payload|explain|
|---|---|---|---|---|
|0x03|0x00|0x0000|||
|0x03|0x00|0x0000|n byte|返回键盘所支持的轴体（每个轴体占1byte）|

### 获取按键轴体类型

|cmd|subcmd|reserve|payload|explain|
|---|---|---|---|---|
|0x03|0x01|0x0000|0\-3 byte|byte0: start key id<br>byte1: end key id<br>byte2: rsv<br>byte3: rsv|
|0x03|0x01|0x0000|0\-3 byte|```C++<br>typedef enum {<br>    KAXIS_BB = 0,<br>    KAXIS_GDL,<br>    KAXIS_TTC,<br>    KAXIS_MAX,<br>} axis_ty;<br>```|

### 设置按键轴体类型

|cmd|subcmd|reserve|payload|explain|
|---|---|---|---|---|
|0x03|0x02|0x0000||byte0: start key id<br>byte1: end key id<br>byte2: 按键参数 `axis_ty`|
|0x03|0x02|0x0000|0\-3 byte|0x00: succeed|



---

# 校准

### 获取校准状态

|cmd|subcmd|reserve|payload|explain|
|---|---|---|---|---|
|0x04|0x00|0x0000|||
|0x04|0x00|0x0000||```C++<br>typedef struct {<br>    /** 0x80：停止校准<br>     *  0x81：开始校准<br>     *  0x82：校准完成 <br>     */<br>    uint8_t cali_sta;<br>    uint8_t rsv;<br>} calib_t;<br>```|

### 设置校准状态

|cmd|subcmd|reserve|payload|explain|
|---|---|---|---|---|
|0x04|0x01|0x0000||设置校准状态 `calib_t`|
|0x04|0x01|0x0000|0\-3 byte|0x00: succeed|

### 获取自校准

|cmd|subcmd|reserve|payload|explain|
|---|---|---|---|---|
|0x04|0x02|0x0000|||
|0x04|0x02|0x0000||```C++<br>typedef struct {<br>    // 0：关闭自校准； 1：打开自校准<br>    uint8_t auto_calib;<br>    uint8_t rsv;<br>} auto_calib_t;<br>```|

### 设置自校准

|cmd|subcmd|reserve|payload|explain|
|---|---|---|---|---|
|0x04|0x03|0x0000||设置自校准 `auto_calib_t`|
|0x04|0x03|0x0000|0\-3 byte|0x00: succeed|

### 设置上传sensor数据

|cmd|subcmd|reserve|payload|explain|
|---|---|---|---|---|
|0x04|0x04|0x0000|0\-1 byte|```C++<br>typedef struct {<br>    uint8_t en; // 0：关闭sensor数据； 1：打开sensor数据<br>    uint8_t ty; // 上报数据类型<br>} sensor_data_rpt_t;<br>```|
|0x04|0x04|0x0000|0\-3 byte|0x00: succeed，Note: 打开后设备会以固定周期上报，详细见|

### 设置sensor数据上传频率

|cmd|subcmd|reserve|payload|explain|
|---|---|---|---|---|
|0x04|0x05|0x0000|0\-3 byte|```C++<br>typedef struct {<br>    // unit: Hz<br>    uint16_t freq;<br>    uint16_t rsv;<br>} sensor_freq_t;<br>```|
|0x04|0x05|0x0000|0\-3 byte|0x00: succeed，Note: 打开后，设备会以固定周期上报通知目标，详细见**通知指令**|



---

# 通知

设备主动上报，无需应答

### 异常状态

|cmd|subcmd|reserve|payload|explain|
|---|---|---|---|---|
|0x05|0x00|0x0000|0\-3 byte|```C++<br>typedef struct {<br>    uint32_t sta; // 每bit代表一种异常状态<br>} exception_staa_t;<br>```|

### sensor数据

|cmd|subcmd|reserve|payload|explain|
|---|---|---|---|---|
|0x05|0x01|0x0000|0\-MAX byte<br>|```C++<br>typedef struct {<br>    uint8_t ki; // id<br>    uint8_t trg_sta:1; //触发状态，1：按下，0：释放<br>    uint8_t dat_ty:2;<br>    uint8_t rsv:5;<br>    union {<br>        uint32_t buf;<br>        struct {<br>            uint16_t v1;<br>            uint16_t v2;<br>        } cmp_val;<br>        struct {<br>            int16_t d1;<br>            int16_t d2; // um<br>        } cmp_dst;<br>        struct {<br>            uint16_t val;<br>            uint16_t rsv;<br>        } val;<br>        struct {<br>            int16_t dst;<br>            int16_t rsv;<br>        } dst;<br>    };<br>} sensor_data_t;<br>```<br>//每周期会上传 : pack\_num = payload MAX byte / sizeof\(sensor\_data\_t\) 包输出，一包装不下的话，下一包会继续上传剩余的数据，每个周期必须传完所有需要上传的sensor<br>sensor\_data\_t data\[pack\_num\];|

### sensor校准状态

手动校准开始后，任一按键采样量程达到校准要求时上报一次，payload 为全部按键的校准完成位图。

|cmd|subcmd|reserve|payload|explain|
|---|---|---|---|---|
|0x05|0x02<br>|0x0000|n byte|```C++<br>typedef struct {<br>    uint8_t finish_bit[(KBD_KEY_MAX + 7) / 8]; /* 每 bit 表示对应按键是否已经校准完成 */<br>} sensor_calib_sta_t;<br>```|

---

# 手柄

### 获取手柄模式

|cmd|subcmd|reserve|payload|explain|
|---|---|---|---|---|
|0x06|0x00|0x0000|||
|0x06|0x00|0x0000||```C++<br>typedef struct {<br>    /** 0x00：close controller<br>     *  0x01：classic controller<br>     *  0x02：xbox controller<br>     */<br>    uint8_t gp_mode;<br>    uint8_t rsv;<br>} gp_mode_t;<br>```|

### 设置手柄模式

|cmd|subcmd|reserve|payload|explain|
|---|---|---|---|---|
|0x06|0x01|0x0000||设置手柄 `gp_mode_t`|
|0x06|0x01|0x0000|0\-3 byte|0x00: succeed|



---

# 高级键

参数区 `g_oba`：格式版本 6（`OBA_VER=6`），所有类型共用同一块 0x1000 字节空间，不设每类型/每槽位数量上限。
32 字节头部 + 4064 字节记录区（`oba_t`）：头部 `{u32 magic='KABD'; u16 version; u16 rsv0; u16 used; u16 rsv1; u8 name[16]; u8 rsv[4]}`，
`used` 为记录区已用字节数。每条记录 8 字节头 `{u8 sty; u8 rsv; u16 idx; u16 len; u16 rsv2}` + `len` 字节规范载荷（4 字节对齐），
记录按类型只占实际载荷长度（COMBO 28 / SHORTCUT 20 / REPLACE 8 / MACRO 8 / MT 16 / TGL 8 / SOCD 12 / RS 12 / MPT 20 / END 12 / DKS 44）。
单类型可占满全部空闲空间；`idx` 为 16 位下标（`ADV_IDX_MAX=0x7FFF`），删除记录后后续记录前移压缩。宏步骤仍存于独立 8 KB 宏数据区（`DB_ITEM_OBMA`）。
键位映射通过 `rotkc.adv.sy`（类型）和 `rotkc.adv.idx`（16 位下标）引用：`adv` 位域为 `lk:1; ty:5; sy:5; rv:5; idx:16`，下标位于 bit16..31。
类型枚举：0 COMBO / 1 SHORTCUT / 2 REPLACE / 3 MACRO / 4 MT / 5 TGL / 6 SOCD / 7 RS / 8 MPT / 9 END / 10 DKS。

各类型自带时间参数（单位为 ms，字段值 0 表示使用类型默认值，非 0 需落于有效范围）：

|类型|字段|有效范围|默认值|
|---|---|---|---|
|COMBO|`term_ms` 判定窗口|5~200|30|
|COMBO|`tap_hold_ms` 最短保持/回退 tap 保持|2~100|10|
|MT|`tap_ms` 判定时长|10~1000|200|
|MT / MACRO / END|`tap_hold_ms` 最小保持/步骤间隔|2~100|10|
|TGL|`tap_ms` 判定时长|10~1000|200|

|cmd|subcmd|reserve|payload|response|
|---|---|---|---|---|
|0x07|0x00|0x0000||36 byte 信息（布局见下）|
|0x07|0x03|0x0000|`{u16 slot; u16 start; u16 cnt}`|`cnt * 8` byte 宏步骤（slot 为宏下标，每槽最多 100 步；单帧受 CC 端点帧长限制，超过时需分片读写）|
|0x07|0x04|0x0000|`{u16 slot; u16 start; u16 cnt; cnt * 8 byte 宏步骤}`|0x00: succeed（写入步骤；写满该宏声明步数后整表校验并落盘）|
|0x07|0x0A|0x0000|8 byte 头 + 定义条目|8 byte：`{u16 idx; u8 ty; u8 ki0; u8 ki1; u8 rsv[3]}`（一步绑定：固件分配/复用 idx，写定义并映射物理键）|
|0x07|0x0B|0x0000|`{u8 layer; u8 ki}`|8 byte 头 + 定义条目（未绑定仅返回 8 byte 头，`ty=0xFF`）|
|0x07|0x0C|0x0000|`{u8 layer; u8 ki}`|0x00: succeed（解除该键高级键并恢复默认映射；SOCD/RS 同时解开配对键；定义无人引用时删除）|

INFO 36 byte：`{u16 version(=6); u16 total_bytes(=4096); u16 used_bytes(=32+记录区已用); u16 free_bytes(=total-used); u16 macro_step_max(=100); u16 idx_max(0x7FFF); u16 counts[11]; u16 rsv}`。
`counts[ty]` 为该类型当前有效记录数。

定义条目小端：普通类型 32 byte，DKS 为 46 byte（`u16 idx` + 44 byte 载荷，无 flags/保留字节）。普通类型公共前缀为 `u16 idx @0`、`u8 flags @2`，
其余字段按类型布局如下：

|偏移|字段|
|---|---|
|0|`u16 idx`（记录下标）|
|2|`u8 flags`（普通类型：combo bit0=one-shot；MT bit0=permissive hold；macro bit0=stop-on-release）|

|类型|布局（相对条目偏移）|
|---|---|
|COMBO|`u8 n` @3；`u8 keys[4]` @4；`u8 out_n` @8；`u8 rsv` @9；`u16 term_ms` @10；`u16 tap_hold_ms` @12；`u16 rsv` @14；`rotkc_t out[4]` @16|
|SHORTCUT|`u8 n` @3；`u8 rsv[4]` @4；`rotkc_t key[4]` @8|
|REPLACE|`u8 rsv` @3；`rotkc_t target` @4|
|MACRO|`u8 n`（步骤数 1..100）@3；`u16 tap_hold_ms` @4；`u8 rsv[26]` @6；步骤经 0x07/03/04 读写|
|MT|`u8 rsv` @3；`u16 tap_ms` @4；`u16 tap_hold_ms` @6；`rotkc_t tap_code` @8；`rotkc_t hold_code` @12|
|TGL|`u8 rsv` @3；`u16 tap_ms` @4；`u8 rsv[2]` @6；`rotkc_t code` @8|
|SOCD|`u8 rsv` @3；`rotkc_t code[2]` @4（A 侧 / B 侧输出）；`u8 mode` @12（0 关闭 / 1 后输入优先 / 2 A 优先 / 3 B 优先 / 4 中立）|
|RS|同 SOCD：`rotkc_t code[2]` @4；`u8 mode` @12 |
|MPT|`u8 rsv` @3；`u16 depth[3]` @4（µm，0 表示该级不启用）；`u8 rsv[2]` @10；`rotkc_t code[3]` @12（每级输出）|
|END|`u8 rsv` @3；`u16 tap_hold_ms` @4；`u8 rsv[2]` @6；`rotkc_t code` @8（按住输出）；`rotkc_t release_code` @12（松开点按）|
|DKS（46 byte）|`u16 top_depth` @2（起始/完全释放深度，µm，≥100）；`u16 bot_depth` @4（触底/抬起深度，µm，≤4000 且 ≥top_depth+100）；`rotkc_t key_code[8]` @6（完整键码 8×4B，code==0 为空槽）；`u8 key_event[8]` @38（每键 8 bit 事件：`buffer` 或按位 `act0_u2d/act0_d2u/.../act3_u2d`，bit(2a)=阶段a按下，bit(2a+1)=阶段a抬起；阶段0按下初段/1按下触底/2抬起初段/3完全释放，阶段3按下为点按）|

宏步骤固定 8 byte：`{rotkc_t code; u16 delay; u8 op; u8 rsv}`（code @0、delay @4、op @6、rsv @7）。`op`：0 TAP、1 DOWN、2 UP。每槽独立保存，最大 100 步；步骤存于独立宏数据区（`DB_ITEM_OBMA`，8 KB arena），记录区中的宏条目只保存 `id`（等于宏下标）、`tap_hold_ms`、步数与 flags。

一步绑定（上位机主路径）：

- `BIND 0x07/0x0A` 请求：`{u8 layer; u8 ty; u8 ki0; u8 ki1; u8 flags; u8 rsv[3]; 定义条目}`。普通类型 32 byte 条目，DKS 46 byte。新建时条目内 `idx` 填 `0xFFFF`；编辑已有绑定时固件按物理键复用原下标，否则分配该类型最小空闲下标。COMBO 只要参与键已属于某条组合，就复用该组合下标，不会因为 `idx=0` 覆盖第一条。
- 单键类型使用 `ki0`，`ki1=0xFF`。SOCD/RS 必须提供两个不同物理键。COMBO 的参与键写在条目 `keys[]`，`ki0/ki1` 可填 `0xFF`。
- 固件在同一命令内写入定义、映射物理键并落盘。宏步骤仍经 `0x07/0x03/0x04` 读写，上位机在一次“完成”里先 BIND 再写步骤；`STEP_SET` 在写满声明步数后自行校验并落盘。
- `GET_KEY 0x07/0x0B` 响应头：`{u8 ty; u8 side; u16 idx; u8 ki; u8 layer; u8 rsv[2]}`。`ty=0xFF` 表示未绑定。COMBO 即使键位仍是普通键码，只要出现在某条 COMBO 的 `keys[]` 中也视为已绑定。
- `UNBIND 0x07/0x0C` 把该键（及 SOCD/RS 配对键）恢复为出厂默认键码；若定义不再被任何键位或 COMBO 引用则删除记录。
- 上位机枚举已绑定高级键时，对当前层每个物理键发 `GET_KEY`，按 `ty+idx` 去重。
- 恢复全部或某一类型高级键走系统复位 `0x00/0x04`，不再提供独立的 `0x07` 复位命令。

映射说明：

- MT/TGL/MPT/END/DKS/SHORTCUT/REPLACE/MACRO 等通过映射键的 `adv.sy=ty`、`adv.idx=下标`（16 位）触发。
- DKS 行为参考量产 `sk_dks.c`：阶段 0（按下过 top_depth）、阶段 1（按下过 bot_depth）、阶段 2（从触底回升过 bot_depth）、阶段 3（完全释放，回升过 top_depth-100µm）；阶段 1/2/3 会自动抬起之前按下且未配置抬起的键码，阶段 3 的按下事件为点按；输出事件入队后按 5ms（不同键）/8ms（同键）间隔派发；运行时按轴体实际行程钳制阈值。
- SOCD/RS 每个下标组需要两个物理键分别映射到 A/B 侧：`adv.idx = (idx << 1) | side`（side 0=A，1=B，idx 为 16 位），输出码取自该组 `code[2]`。
- COMBO 的参与键由定义中的物理键索引 `keys[]` 决定，core 按下时抑制这些普通键并交给高级键线程判定；也可以额外映射 `ADV_COMBO(idx)`。
- `UNBIND` 在定义不再被引用时释放该记录（记录区后续记录前移压缩）；删除宏下标时一并清除其独立步骤记录。一步绑定路径下 `idx` 由固件分配并可复用。
- `STEP_SET` 在写满该宏声明步数后校验整表（头部、`used` 边界/对齐、记录头 `len` 与类型规范载荷一致、下标范围、同类型无重复 idx、所有记录参数与各类型时间参数，以及宏步骤）；校验失败返回参数错误。
- 系统复位 0x00/0x04 的高级键位：bit2 MT、bit3 COMBO、bit4 SHORTCUT、bit5 REPLACE、bit6 MACRO、bit7 TGL、bit8 SOCD、bit9 RS、bit10 MPT、bit11 END、bit12 DKS。

---

# 灯光

---

# 工厂

---

# 调试

---



