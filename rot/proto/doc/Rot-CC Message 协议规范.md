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
|0x02|0x00|0x0000|`kc_t` byte|各类键码结构定义，由4字节组成：<br>```C++<br>// key code type<br>enum { KCT_KBD = 0x00, KCT_SYS, KCT_CSM, KCT_ADV, KCT_MS, KCT_GP, KCT_FN, KCT_MAX };<br>// function customization type<br>enum { FN_UT = 0x00, FN_RGB, FN_BT, FN_RADIO, FN_DISP, FN_SHCT, FN_MAX };<br>// key code<br>union __attribute__((aligned(4))) {<br>    uint32_t code;<br>    struct __attribute__((packed)) {<br>        uint32_t lk: 1; // Lock<br>        uint32_t ty: 6; // Easy to search/query<br>        uint32_t rv: 25;<br>    };<br>    struct __attribute__((packed)) { uint32_t lk: 1; uint32_t ty: 5; uint32_t rv: 18; uint32_t co: 8;  } kbd; // Keyboard<br>    struct __attribute__((packed)) { uint32_t lk: 1; uint32_t ty: 5; uint32_t rv: 18; uint32_t co: 8;  } sys; // System<br>    struct __attribute__((packed)) { uint32_t lk: 1; uint32_t ty: 5; uint32_t rv: 10; uint32_t co: 16; } csm; // Consumer<br>    struct __attribute__((packed)) { uint32_t lk: 1; uint32_t ty: 5; uint32_t sy: 5;  uint32_t rv: 13; uint32_t co: 8;  } adv; // Advanced<br>    struct __attribute__((packed)) { uint32_t lk: 1; uint32_t ty: 5; uint32_t sy: 5;  uint32_t rv: 5;  uint32_t co: 16; } ms;  // Mouse<br>    struct __attribute__((packed)) { uint32_t lk: 1; uint32_t ty: 5; uint32_t sy: 5;  uint32_t rv: 5;  uint32_t co: 16; } gp;  // Gamepad<br>    struct __attribute__((packed)) { uint32_t lk: 1; uint32_t ty: 5; uint32_t sy: 5;  uint32_t fy: 5;  uint32_t co: 16; } fn;  // Function customization<br>};<br>```<br>|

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

参数区 `g_oba`：版本 2，最多 `ADV_DEF_MAX=64` 个定义槽位、`ADV_MACRO_STEP_MAX=256` 个宏步骤。
键位映射使用 `rotkc.adv.sy`（类型）和 `rotkc.adv.co`（槽位下标），定义内容通过下列命令读写。

|cmd|subcmd|reserve|payload|response|
|---|---|---|---|---|
|0x07|0x00|0x0000||16 byte 信息：`{u16 version; u8 def_max; u8 def_cnt; u16 step_max; u16 step_cnt; u32 feature_mask; u16 combo_term_ms; u16 tap_hold_ms}`|
|0x07|0x01|0x0000|`{u8 idx; u8 rsv[3]}`|32 byte 定义条目（布局见下）|
|0x07|0x08|0x0000|`{u8 start; u8 count; u8 rsv[2]}`|`count * 32` byte 定义条目（单帧最多 15 条）|
|0x07|0x09|0x0000|`{u8 idx; u8 rsv[3]}`|删除定义；后续定义前移，键位映射同步更新|
|0x07|0x06|0x0000||0x00: succeed（恢复全部高级键默认值，破坏性）|
|0x07|0x02|0x0000|`{u8 idx; u8 rsv[3]; 32 byte 定义条目}`|0x00: succeed|
|0x07|0x03|0x0000|`{u16 start; u16 cnt}`|`cnt * 8` byte 宏步骤|
|0x07|0x04|0x0000|`{u16 start; u16 cnt; cnt * 8 byte 宏步骤}`|0x00: succeed|
|0x07|0x05|0x0000||0x00: succeed（整表校验 + 落盘）|
|0x07|0x07|0x0000|`{u32 feature_mask; u16 combo_term_ms; u16 tap_hold_ms}`|0x00: succeed|

定义条目固定 32 byte，前 28 byte 为 `kadv_def_t`，其余填 0（小端）：

|偏移|字段|
|---|---|
|0|`u8 ty`：0 COMBO / 1 SHORTCUT / 2 REPLACE / 3 MACRO / 4 MT / 5 TGL / 6 SOCD / 7 RS / 8 DKS|
|1|`u8 flags`（按类型解释：combo bit0 one-shot；mt bit0 permissive hold；macro bit0 stop-on-release）|
|2|`u16 term_ms`（MT/TGL 判定时长，0 用默认值）|
|4|union，24 byte|

union 布局：

|类型|内容|
|---|---|
|COMBO|`u8 n` @4；`u8 keys[4]` @5；`u8 out_n` @9；pad @10；`rotkc_t out[4]` @12|
|SHORTCUT|`u8 n` @4；pad @5；`rotkc_t key[4]` @8|
|REPLACE|`rotkc_t target` @4|
|MACRO|`u16 off` @4；`u16 n` @6|
|MT|`rotkc_t tap` @4；`rotkc_t hold` @8|
|TGL|`rotkc_t code` @4|
|SOCD|`u8 n` @4（固定 2）；`u8 keys[2]` @5（两个物理键索引）；`u8 md` @7（0 后输入优先 / 1 按键1优先 / 2 按键2优先 / 3 中立）|
|RS|`u8 n` @4（固定 2）；`u8 keys[2]` @5（两个物理键索引）；`u8 md` @7（深度相同时的判定，取值同 SOCD）|

宏步骤固定 8 byte：`{u16 delay_ms; u8 op; u8 rsv; rotkc_t code}`。
`op`：0 TAP（按下后自动抬起）、1 DOWN、2 UP；`code` 为 0 表示纯延时。

说明：

- `SET_DEF` / `SET_STEP` 只做边界检查并写入 `g_oba`，不立即做整表语义校验；`COMMIT` 才校验整表（类型、键数、宏偏移、时间范围等）。建议上位机按“SET 宏步骤 → SET 定义 → COMMIT”的顺序写入。
- `SET_DEF` 会自动把 `feature_mask` 中对应类型的位置 1；`0x07/0x07` 可以显式覆盖 `feature_mask`、combo 窗口和最小保持时间。
- SOCD/RS 通过定义里的两个物理键直接生效，不需要把键位映射成该高级键；同一个物理键不能出现在多条 SOCD/RS 规则里，也不能同时作为 COMBO 参与键，`COMMIT` 会拒绝这种配置。
- `SET_DEF` 写 `idx >= def_cnt` 时会自动把 `def_cnt` 扩到 `idx+1`，因此前面不能留空槽。
- `RESET` 会释放所有高级键输出并恢复默认参数，建议在没有按键时执行。
- 设备启动时如果 `g_oba` 校验失败，会自动恢复默认值并落盘。

---

# 灯光

---

# 工厂

---

# 调试

---



