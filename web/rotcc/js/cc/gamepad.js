'use strict';

/* ------------------------------------------------------------ 手柄命令 */

/* 手柄模式取值与固件 g_obi.fs.gp_mode 一致 */
const GP_MODE_NAMES = ['关闭', '经典手柄（HID）', 'Xbox 手柄'];

function gpModeName(mode) {
  return GP_MODE_NAMES[mode] ? t(GP_MODE_NAMES[mode]) : t('未知({mode})', { mode });
}

let gamepadKeyEls = new Map();
/* 最近一次读到/写入成功的模式，写失败时用于恢复控件 */
let gpModeCurrent = null;

/* 进入手柄页时自动读取当前配置。 */
function refreshGamepadSettings() {
  if (!device?.opened || links.length === 0 || sysBusy || kcBusy || isFirmwareActive()) {
    return;
  }
  queryGpMode({ silent: true }).catch(() => {});
}

/* 手柄页键盘：显示当前层每个键的映射，点击跳到按键映射页继续编辑。 */
function renderGamepadKeyboard() {
  gamepadKeyEls = buildKeyboard($gamepadKeyboard, gamepadSelectKey);
  syncKeycaps();
}

function gamepadSelectKey(index) {
  selectView('remap');
  kcSelected.clear();
  selectKey(index);
  const el = kcKeyEls.get(index);
  if (el) el.root.scrollIntoView({ block: 'center', behavior: 'smooth' });
}

async function queryGpMode({ silent = false } = {}) {
  sysBegin();
  try {
    const payload = await sysCall(client =>
      client.readPayload(CC.CMD_GP, CC.GP_MODE_GET, CC.GP_MODE_LEN, {
        label: t('手柄模式'),
        timeoutMs: 3000
      })
    );
    if (payload.length !== CC.GP_MODE_LEN) {
      if (payload.length === 4) {
        throw new Error(tfmt`手柄模式失败：${ccStatusText(readLe32(payload, 0))}`);
      }
      throw new Error(t('手柄模式响应长度异常'));
    }
    const mode = payload[0];
    gpModeCurrent = mode;
    $chkGpEnable.checked = mode !== 0;
    if (mode !== 0) $selGpMode.value = String(mode);
    $gpState.textContent = gpModeName(mode);
    $gpModeState.textContent = tfmt`当前配置：${gpModeName(mode)}。`;
    if (!silent) {
      appendLine(tfmt`[GP] 手柄模式：${gpModeName(mode)}`);
    }
    return mode;
  } catch (error) {
    $gpModeState.textContent = tfmt`读取手柄模式失败：${error.message || error}`;
    if (!silent) appendLine(tfmt`[GP] 读取手柄模式失败：${error.message || error}`, 'err');
    throw error;
  } finally {
    sysEnd();
  }
}

/* 手柄类型变化：未启用手柄模式时只保留预设，不下发任何数据 */
function onGpTypeChange() {
  if (!$chkGpEnable.checked) {
    $gpModeState.textContent = t('未启用手柄模式，手柄类型仅作为预设，不会下发。');
    return;
  }
  writeGpMode();
}

async function writeGpMode() {
  if (sysBusy || kcBusy || isFirmwareActive()) return;

  const mode = $chkGpEnable.checked ? Number($selGpMode.value) : 0;
  if (gpModeCurrent === mode) return;
  const payload = new Uint8Array(CC.GP_MODE_LEN);
  payload[0] = mode;

  sysBegin();
  try {
    await sysCall(client =>
      client.statusRequest(CC.CMD_GP, CC.GP_MODE_SET, {
        payload,
        label: t('设置手柄模式'),
        timeoutMs: 5000
      })
    );
    gpModeCurrent = mode;
    $gpState.textContent = gpModeName(mode);
    $gpModeState.textContent = tfmt`已保存：${gpModeName(mode)}，设备正在重启以应用新配置。`;
    appendLine(tfmt`[GP] 手柄模式设置为${gpModeName(mode)}，设备重启中`);
  } catch (error) {
    if (gpModeCurrent !== null) {
      $chkGpEnable.checked = gpModeCurrent !== 0;
      if (gpModeCurrent !== 0) $selGpMode.value = String(gpModeCurrent);
    }
    $gpModeState.textContent = tfmt`设置手柄模式失败：${error.message || error}`;
    appendLine(tfmt`[GP] 设置手柄模式失败：${error.message || error}`, 'err');
  } finally {
    sysEnd();
  }
}
