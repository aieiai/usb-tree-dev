'use strict';

/* ------------------------------------------------------------ 按键校准 */

let calibKeyEls = new Map();

/* 校准页键盘用于选择要观察实时曲线的按键。 */
function renderCalibKeyboard() {
  calibKeyEls = buildKeyboard($calibKeyboard, sensorSelectKey);
  for (const el of calibKeyEls.values()) {
    el.value.textContent = el.root.dataset.label;
    el.value.classList.add('set');
    el.root.title = tfmt`${el.root.dataset.label} · 索引 ${el.root.dataset.index}`;
  }
  syncCalibSelection();
  syncKeycapSize();
}

const CALIB_ACTION_LABELS = {
  [CC.CALIB_STA_START]: '开始校准',
  [CC.CALIB_STA_DONE]: '完成校准',
  [CC.CALIB_STA_STOP]: '停止校准'
};

function calibStatusLabel(sta) {
  switch (sta) {
    case CC.CALIB_STA_START:
      return t('校准中');
    case CC.CALIB_STA_DONE:
      return t('校准完成');
    case CC.CALIB_STA_STOP:
      return t('已停止');
    default:
      return tfmt`未知状态 0x${Number(sta).toString(16)}`;
  }
}

function setCalibState(text, className = '') {
  $calibState.textContent = text;
  $calibState.className = className ? `hint ${className}` : 'hint';
}

/* 设备上报的校准完成位图，每个按键对应一位；仅在手动校准会话中有效。 */
function applyCalibStatusBitmap(payload) {
  if (ccCalibSta !== CC.CALIB_STA_START) return;

  let done = 0;
  for (const [index, el] of calibKeyEls) {
    const bit = (index < payload.length * 8) &&
      ((payload[index >> 3] & (1 << (index & 7))) !== 0);
    el.root.classList.toggle('calibrated', bit);
    if (bit) done++;
  }
  appendLine(tfmt`[CALIB] 按键校准进度：${done}/${calibKeyEls.size}`);
}

function clearCalibStatusMarks() {
  for (const el of calibKeyEls.values()) {
    el.root.classList.remove('calibrated');
  }
}

async function readCalibStatus(client) {
  const payload = await client.readPayload(CC.CMD_CALIB, CC.CALIB_STATUS_GET, 2, {
    label: t('校准状态'),
    timeoutMs: 3000
  });
  return payload[0];
}

async function queryCalibStatus({ silent = false } = {}) {
  sysBegin();
  try {
    const sta = await sysCall(client => readCalibStatus(client));
    ccCalibSta = sta;
    $calibStatus.textContent = tfmt`校准 ${calibStatusLabel(sta)}`;
    setCalibState(tfmt`校准状态：${calibStatusLabel(sta)}。`);
    appendLine(tfmt`[CALIB] 状态：${calibStatusLabel(sta)}（0x${sta.toString(16)}）`);
    return sta;
  } catch (error) {
    if (!silent) setCalibState(tfmt`读取校准状态失败：${error.message || error}`, 'err');
    throw error;
  } finally {
    sysEnd();
  }
}

async function writeCalibStatus(sta) {
  if (sysBusy || kcBusy || isFirmwareActive()) return;

  const label = t(CALIB_ACTION_LABELS[sta] || '校准操作');
  let current = sta;

  sysBegin();
  try {
    await sysCall(async client => {
      await client.statusRequest(CC.CMD_CALIB, CC.CALIB_STATUS_SET, {
        payload: Uint8Array.of(sta, 0),
        label,
        timeoutMs: 5000
      });
      current = await readCalibStatus(client);
    });

    ccCalibSta = current;
    $calibStatus.textContent = tfmt`校准 ${calibStatusLabel(current)}`;
    /* 完成标记只表示本次会话的进度，开始/完成/停止后都清空。 */
    clearCalibStatusMarks();
    if (sta === CC.CALIB_STA_START) {
      setCalibState(t('校准已开始，请把每个按键按压/松开到底，然后点击“完成校准”。'));
    } else if (sta === CC.CALIB_STA_DONE) {
      setCalibState(tfmt`校准已完成：${calibStatusLabel(current)}。`);
    } else {
      setCalibState(t('已停止校准，本次采样未保存。'));
    }
    appendLine(tfmt`[CALIB] ${label}，状态：${calibStatusLabel(current)}`);
    return current;
  } catch (error) {
    setCalibState(tfmt`${label}失败：${error.message || error}`, 'err');
    throw error;
  } finally {
    sysEnd();
  }
}

async function queryAutoCalib() {
  sysBegin();
  try {
    const payload = await sysCall(client =>
      client.readPayload(CC.CMD_CALIB, CC.CALIB_AUTO_GET, 2, {
        label: t('自校准状态'),
        timeoutMs: 3000
      })
    );
    const enabled = payload[0] !== 0;
    $chkAutoCalib.checked = enabled;
    setCalibState(tfmt`自校准当前${enabled ? t('开启') : t('关闭')}。`);
    appendLine(tfmt`[CALIB] 自校准：${enabled ? t('开启') : t('关闭')}`);
    return enabled;
  } catch (error) {
    setCalibState(tfmt`读取自校准失败：${error.message || error}`, 'err');
    throw error;
  } finally {
    sysEnd();
  }
}

async function writeAutoCalib() {
  if (sysBusy || kcBusy || isFirmwareActive()) return;

  const enabled = $chkAutoCalib.checked;
  sysBegin();
  try {
    await sysCall(client =>
      client.statusRequest(CC.CMD_CALIB, CC.CALIB_AUTO_SET, {
        payload: Uint8Array.of(enabled ? 1 : 0, 0),
        label: t('设置自校准'),
        timeoutMs: 5000
      })
    );
    setCalibState(tfmt`自校准已${enabled ? t('开启') : t('关闭')}。`);
    appendLine(tfmt`[CALIB] 自校准设置为${enabled ? t('开启') : t('关闭')}`);
  } catch (error) {
    $chkAutoCalib.checked = !enabled;
    setCalibState(tfmt`设置自校准失败：${error.message || error}`, 'err');
  } finally {
    sysEnd();
  }
}

/* 进入校准页时自动读取校准状态与自校准配置。 */
async function refreshCalibSettings() {
  if (!device?.opened || links.length === 0 || sysBusy || kcBusy || isFirmwareActive()) {
    return;
  }
  try {
    await queryCalibStatus({ silent: true });
  } catch (error) {
    /* 状态读取失败不影响后续自校准读取 */
  }
  try {
    await queryAutoCalib();
  } catch (error) {
    /* 自校准读取失败已在状态栏提示 */
  }
}
