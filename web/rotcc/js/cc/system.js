'use strict';

/* ------------------------------------------------------------ 系统命令 */

const SYS_RESET_KC = 0x1;
const SYS_RESET_RGB = 0x2;
const SYS_RESET_ADV_MT = 0x4;
const SYS_RESET_ADV_COMBO = 0x8;
const SYS_RESET_ADV_SHORTCUT = 0x10;
const SYS_RESET_ADV_REPLACE = 0x20;
const SYS_RESET_ADV_MACRO = 0x40;
const SYS_RESET_ADV_TGL = 0x80;
const SYS_RESET_ADV_SOCD = 0x100;
const SYS_RESET_ADV_RS = 0x200;
const SYS_RESET_ADV_MPT = 0x400;
const SYS_RESET_ADV_END = 0x800;
const SYS_RESET_ADV_DKS = 0x1000;
const SYS_RESET_ADV_ALL =
  SYS_RESET_ADV_MT | SYS_RESET_ADV_COMBO | SYS_RESET_ADV_SHORTCUT |
  SYS_RESET_ADV_REPLACE | SYS_RESET_ADV_MACRO | SYS_RESET_ADV_TGL |
  SYS_RESET_ADV_SOCD | SYS_RESET_ADV_RS | SYS_RESET_ADV_MPT | SYS_RESET_ADV_END |
  SYS_RESET_ADV_DKS;
const SYS_RESET_ALL = 0xffffffff;

function setSysState(text, className = '') {
  $sysState.textContent = text;
  $sysState.className = className ? `hint ${className}` : 'hint';
}

function sysBegin() {
  sysBusy = true;
  refreshControls();
}

function sysEnd() {
  sysBusy = false;
  refreshControls();
}

function sysCall(handler) {
  const target = findCcTarget();
  if (!target) {
    throw new Error(t('没有找到 CC IN/OUT 端点'));
  }
  return ccCall(target, handler);
}

async function queryHandshake({ silent = false } = {}) {
  sysBegin();
  try {
    const payload = await sysCall(client =>
      client.readPayload(CC.CMD_SYS, CC.SYS_HANDSHAKE, 4, {
        label: t('握手'),
        timeoutMs: 3000
      })
    );
    const version = readLe32(payload, 0);
    $sysProtocol.textContent = t('协议版本 v{version}', { version });
    setSysState(t('握手成功，协议版本 v{version}。', { version }));
    appendLine(tfmt`[SYS] 握手成功，Rot-CC 协议版本 v${version}`);
    return version;
  } catch (error) {
    if (!silent) setSysState(tfmt`握手失败：${error.message || error}`, 'err');
    throw error;
  } finally {
    sysEnd();
  }
}

async function queryKeyCount({ silent = false } = {}) {
  sysBegin();
  try {
    const payload = await sysCall(client =>
      client.readPayload(CC.CMD_SYS, CC.SYS_KEY_COUNT, 4, {
        label: t('按键数量'),
        timeoutMs: 3000
      })
    );
    const count = readLe32(payload, 0);
    applyKeyboardLayout(count);
    const uiCount = kcKeyEls.size;
    $sysKeyCount.textContent = t('按键数量 {count}', { count });
    appendLine(tfmt`[SYS] 设备按键数量 ${count}`);
    if (uiCount > 0 && count !== uiCount) {
      appendLine(
        tfmt`[SYS] 按键数量与界面不一致（设备 ${count} / 界面 ${uiCount}）`,
        'warn'
      );
    }
    return count;
  } catch (error) {
    if (!silent) setSysState(tfmt`读取按键数量失败：${error.message || error}`, 'err');
    throw error;
  } finally {
    sysEnd();
  }
}

async function queryPopupSupport() {
  sysBegin();
  try {
    const payload = await sysCall(client =>
      client.readPayload(CC.CMD_SYS, CC.SYS_POPUP_SUPPORT, 4, {
        label: t('驱动弹窗支持'),
        timeoutMs: 3000
      })
    );
    const supported = readLe32(payload, 0) !== 0;
    ccPopupSupported = supported;
    $sysPopup.textContent = supported ? t('驱动弹窗 支持') : t('驱动弹窗 不支持');
    setSysState(supported ? t('设备支持驱动弹窗。') : t('设备不支持驱动弹窗。'),
      supported ? '' : 'warn');
    appendLine(tfmt`[SYS] 驱动弹窗支持：${supported ? t('是') : t('否')}`,
      supported ? '' : 'warn');
    return supported;
  } catch (error) {
    ccPopupSupported = null;
    $sysPopup.textContent = t('驱动弹窗 --');
    setSysState(tfmt`查询驱动弹窗支持失败：${error.message || error}`, 'err');
    throw error;
  } finally {
    sysEnd();
  }
}

async function queryPopupState() {
  sysBegin();
  try {
    const payload = await sysCall(client =>
      client.readPayload(CC.CMD_SYS, CC.SYS_POPUP_GET, 4, {
        label: t('驱动弹窗状态'),
        timeoutMs: 3000
      })
    );
    const enabled = readLe32(payload, 0) !== 0;
    $chkPopup.checked = enabled;
    $sysPopup.textContent = tfmt`驱动弹窗 ${enabled ? t('开启') : t('关闭')}`;
    setSysState(tfmt`驱动弹窗当前${enabled ? t('开启') : t('关闭')}。`);
    appendLine(tfmt`[SYS] 驱动弹窗状态：${enabled ? t('开启') : t('关闭')}`);
    return enabled;
  } catch (error) {
    setSysState(tfmt`读取驱动弹窗失败：${error.message || error}`, 'err');
    throw error;
  } finally {
    sysEnd();
  }
}

async function writePopupState() {
  if (sysBusy || kcBusy || isFirmwareActive()) return;

  if (ccPopupSupported !== true) {
    setSysState(t('请先检查设备是否支持驱动弹窗。'), 'warn');
    return;
  }

  const enabled = $chkPopup.checked;
  const payload = new Uint8Array(4);
  writeLe32(payload, 0, enabled ? 1 : 0);

  sysBegin();
  try {
    await sysCall(client =>
      client.statusRequest(CC.CMD_SYS, CC.SYS_POPUP_SET, {
        payload,
        label: t('设置驱动弹窗'),
        timeoutMs: 5000
      })
    );
    $sysPopup.textContent = tfmt`驱动弹窗 ${enabled ? t('开启') : t('关闭')}`;
    setSysState(
      tfmt`驱动弹窗已${enabled ? t('开启') : t('关闭')}，重新枚举后生效。`
    );
    appendLine(tfmt`[SYS] 驱动弹窗设置为${enabled ? t('开启') : t('关闭')}`);
  } catch (error) {
    $chkPopup.checked = !enabled;
    setSysState(tfmt`设置驱动弹窗失败：${error.message || error}`, 'err');
  } finally {
    sysEnd();
  }
}

/* 进入系统页时自动读取弹窗支持与当前状态。 */
async function refreshSystemSettings() {
  if (!device?.opened || links.length === 0 || sysBusy || kcBusy || isFirmwareActive()) {
    return;
  }
  try {
    await queryPopupSupport();
  } catch (error) {
    return;
  }
  if (ccPopupSupported !== true) return;
  try {
    await queryPopupState();
  } catch (error) {
    /* 支持状态已读到，状态读取失败时保留上次值 */
  }
}

async function rebootDevice() {
  if (sysBusy || kcBusy || isFirmwareActive()) return;

  sysBegin();
  try {
    await sysCall(client =>
      client.statusRequest(CC.CMD_SYS, CC.SYS_REBOOT, {
        label: t('重启设备'),
        timeoutMs: 3000
      })
    );
    setSysState(t('设备已接受重启命令，正在复位...'));
    appendLine(t('[SYS] 重启命令已发送'));
  } catch (error) {
    setSysState(tfmt`重启失败：${error.message || error}`, 'err');
  } finally {
    sysEnd();
  }
}

async function resetDevice(options, label) {
  if (sysBusy || kcBusy || isFirmwareActive()) return;

  const payload = new Uint8Array(4);
  writeLe32(payload, 0, options >>> 0);

  let ok = false;
  sysBegin();
  try {
    await sysCall(client =>
      client.statusRequest(CC.CMD_SYS, CC.SYS_RESET, {
        payload,
        label,
        timeoutMs: 5000
      })
    );
    ok = true;
    setSysState(tfmt`${label}完成。`);
    appendLine(tfmt`[SYS] ${label}完成（options=0x${(options >>> 0).toString(16)}）`);
  } catch (error) {
    setSysState(tfmt`${label}失败：${error.message || error}`, 'err');
  } finally {
    sysEnd();
  }

  if (ok && (options & (SYS_RESET_KC | SYS_RESET_ADV_ALL)) !== 0) {
    kcValues.clear();
    kcSelected.clear();
    syncKeycaps();
    if ((options & SYS_RESET_KC) !== 0) {
      await queryKeymapInfo();
    }
    autoReadKeymap();
  }
}
