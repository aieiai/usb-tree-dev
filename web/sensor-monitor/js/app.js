'use strict';

/* ------------------------------------------------------------ 键盘配列 */

/* 键盘配列：[键帽, keymap 索引, 键宽（U）]，索引与各 keyboards/map/<配列>/map.c 一致。 */
const KEY_ROWS_40 = [
  [['Esc', 0, 1], ['Q', 1, 1], ['W', 2, 1], ['E', 3, 1], ['R', 4, 1], ['T', 5, 1],
   ['Y', 6, 1], ['U', 7, 1], ['I', 8, 1], ['O', 9, 1], ['P', 10, 1], ['Bksp', 11, 1]],
  [['Tab', 12, 1.25], ['A', 13, 1], ['S', 14, 1], ['D', 15, 1], ['F', 16, 1], ['G', 17, 1],
   ['H', 18, 1], ['J', 19, 1], ['K', 20, 1], ['L', 21, 1], ['Enter', 22, 1.75]],
  [['Shift', 23, 1.75], ['Z', 24, 1], ['X', 25, 1], ['C', 26, 1], ['V', 27, 1], ['B', 28, 1],
   ['N', 29, 1], ['M', 30, 1], ['<', 31, 1], ['Del', 32, 1], ['Shift', 33, 1.25]],
  [['Ctrl', 34, 1.25], ['Win', 35, 1], ['Alt', 36, 1.25], ['Space', 37, 2.25], ['Fn', 38, 2.75],
   ['Ctrl', 39, 1.25], ['Win', 40, 1], ['Alt', 41, 1.25]],
];

const KEY_ROWS_68 = [
  [['Esc', 0, 1], ['1', 1, 1], ['2', 2, 1], ['3', 3, 1], ['4', 4, 1], ['5', 5, 1],
   ['6', 6, 1], ['7', 7, 1], ['8', 8, 1], ['9', 9, 1], ['0', 10, 1], ['-', 11, 1],
   ['=', 12, 1], ['Bksp', 13, 2], ['Home', 14, 1]],
  [['Tab', 15, 1.5], ['Q', 16, 1], ['W', 17, 1], ['E', 18, 1], ['R', 19, 1], ['T', 20, 1],
   ['Y', 21, 1], ['U', 22, 1], ['I', 23, 1], ['O', 24, 1], ['P', 25, 1], ['[', 26, 1],
   [']', 27, 1], ['\\', 28, 1.5], ['Del', 29, 1]],
  [['Caps', 30, 1.75], ['A', 31, 1], ['S', 32, 1], ['D', 33, 1], ['F', 34, 1], ['G', 35, 1],
   ['H', 36, 1], ['J', 37, 1], ['K', 38, 1], ['L', 39, 1], [';', 40, 1], ["'", 41, 1],
   ['Enter', 42, 2.25], ['PgUp', 43, 1]],
  [['Shift', 44, 2.25], ['Z', 45, 1], ['X', 46, 1], ['C', 47, 1], ['V', 48, 1], ['B', 49, 1],
   ['N', 50, 1], ['M', 51, 1], [',', 52, 1], ['.', 53, 1], ['/', 54, 1],
   ['Shift', 55, 1.75], ['Up', 56, 1], ['PgDn', 57, 1]],
  [['Ctrl', 58, 1.25], ['Win', 59, 1.25], ['Alt', 60, 1.25], ['Space', 61, 6.25],
   ['Alt', 62, 1], ['Fn', 63, 1], ['Ctrl', 64, 1], ['Left', 65, 1], ['Down', 66, 1],
   ['Right', 67, 1]],
];

const KEY_ROWS_80 = [
  [['Esc', 0, 1], [null, null, 0.5],
   ['F1', 1, 1], ['F2', 2, 1], ['F3', 3, 1], ['F4', 4, 1], [null, null, 0.5],
   ['F5', 5, 1], ['F6', 6, 1], ['F7', 7, 1], ['F8', 8, 1], [null, null, 0.5],
   ['F9', 9, 1], ['F10', 10, 1], ['F11', 11, 1], ['F12', 12, 1], [null, null, 0.5],
   ['Del', 13, 1]],
  [['`', 14, 1], ['1', 15, 1], ['2', 16, 1], ['3', 17, 1], ['4', 18, 1], ['5', 19, 1],
   ['6', 20, 1], ['7', 21, 1], ['8', 22, 1], ['9', 23, 1], ['0', 24, 1], ['-', 25, 1],
   ['=', 26, 1], ['Bksp', 27, 2], ['Ins', 28, 1]],
  [['Tab', 29, 1.5], ['Q', 30, 1], ['W', 31, 1], ['E', 32, 1], ['R', 33, 1], ['T', 34, 1],
   ['Y', 35, 1], ['U', 36, 1], ['I', 37, 1], ['O', 38, 1], ['P', 39, 1], ['[', 40, 1],
   [']', 41, 1], ['\\', 42, 1.5], ['PgUp', 43, 1]],
  [['Caps', 44, 1.75], ['A', 45, 1], ['S', 46, 1], ['D', 47, 1], ['F', 48, 1], ['G', 49, 1],
   ['H', 50, 1], ['J', 51, 1], ['K', 52, 1], ['L', 53, 1], [';', 54, 1], ["'", 55, 1],
   ['Enter', 56, 2.25], ['PgDn', 57, 1]],
  [['Shift', 58, 2.25], ['Z', 59, 1], ['X', 60, 1], ['C', 61, 1], ['V', 62, 1], ['B', 63, 1],
   ['N', 64, 1], ['M', 65, 1], [',', 66, 1], ['.', 67, 1], ['/', 68, 1],
   ['Shift', 69, 2.75], ['Up', 70, 1]],
  [['Ctrl', 71, 1.25], ['Win', 72, 1.25], ['Alt', 73, 1.25], ['Space', 74, 6.25],
   ['Alt', 75, 1.25], ['Fn', 76, 1.25], [null, null, 0.5],
   ['Left', 77, 1], ['Down', 78, 1], ['Right', 79, 1]],
];

/* firstRowGap：第一行与第二行之间的额外垂直间隙（U），默认 0。 */
const KEYBOARD_LAYOUTS = {
  42: { name: '40%', units: 12, rows: KEY_ROWS_40 },
  68: { name: '68%', units: 16, rows: KEY_ROWS_68 },
  80: { name: '80%', units: 16, rows: KEY_ROWS_80, firstRowGap: 0.25 },
};

let activeKeyboardLayout = null;
let keyboardUnit = 0;
const keyEls = new Map();

/* ------------------------------------------------------------ USB 连接 */

const VID = 0x7989;
const PID = 0x0001;
const CC_INTERFACE = 1;
const CC_ENDPOINT = 2;

const $status = document.getElementById('status');
const $layoutInfo = document.getElementById('layoutInfo');
const $keyboard = document.getElementById('keyboard');
const $keyboardEmpty = document.getElementById('keyboardEmpty');
const $log = document.getElementById('log');
const $chkSensorRpt = document.getElementById('chkSensorRpt');
const $numSensorFreq = document.getElementById('numSensorFreq');
const $btnSensorFreqWrite = document.getElementById('btnSensorFreqWrite');
const $calibStatus = document.getElementById('calibStatus');
const $calibState = document.getElementById('calibState');
const $btnCalibRead = document.getElementById('btnCalibRead');
const $btnCalibStart = document.getElementById('btnCalibStart');
const $btnCalibFinish = document.getElementById('btnCalibFinish');
const $btnCalibStop = document.getElementById('btnCalibStop');
const $chkAutoCalib = document.getElementById('chkAutoCalib');
const $btnCalibAutoRead = document.getElementById('btnCalibAutoRead');
const $btnCalibAutoWrite = document.getElementById('btnCalibAutoWrite');
const btnConnect = document.getElementById('btnConnect');
const btnDisconnect = document.getElementById('btnDisconnect');

let device = null;
let ccLink = null;
let ccClient = null;
let rxActive = false;
let opBusy = false;
let lastException = null;
let calibSta = null;

/*
 * 读取耗时分解，给状态栏显示用。
 *
 * 单次 transferIn 的耗时常在 100~500us，而 performance.now() 在普通页面里
 * 精度只有 100us 左右，逐次测量会失真。这里改成按 1 秒窗口累加再除以包数：
 * 单次误差是随机的，累加几千次后平均值仍然可靠。
 *
 *   wait  = await transferIn 的等待（USB 传输 + WebUSB IPC 往返）
 *   parse = client.receive 的同步解析（CRC + 80 键归并 + 曲线采样）
 */
const rxPerf = { wait: 0, parse: 0, count: 0, stamp: 0, waitAvg: 0, parseAvg: 0 };

function nowText() {
  return new Date().toLocaleTimeString('zh-CN', { hour12: false });
}

function log(text, className = '') {
  const line = document.createElement('span');
  if (className) line.className = className;
  line.textContent = `${nowText()} ${text}\n`;
  $log.appendChild(line);
  $log.scrollTop = $log.scrollHeight;
}

function setStatus(text, className = '') {
  $status.textContent = text;
  $status.className = className;
}

function endpointLimit(ep) {
  if (!ep || !['interrupt', 'bulk'].includes(ep.type)) {
    throw new Error(`CC 端点类型不受支持：${ep?.type || '未知'}`);
  }
  if (device?.speed === 'full' || device?.speed === 'low') {
    return 64;
  }
  if (device?.speed === 'high') {
    return ep.type === 'bulk' ? 512 : 1024;
  }
  return CC.MAX_FRAME_SIZE;
}

function validateEndpoint(ep) {
  if (!ep || !Number.isInteger(ep.packetSize) || ep.packetSize <= 0) {
    throw new Error('CC 端点描述符无效');
  }
  if (ep.packetSize < CC.MIN_FRAME_SIZE) {
    throw new Error(`CC 端点只有 ${ep.packetSize} 字节，无法容纳 64 字节帧`);
  }
  if ((ep.packetSize & (ep.packetSize - 1)) !== 0) {
    throw new Error(`CC 端点 packetSize=${ep.packetSize} 不是 2 的幂`);
  }
  if (ep.packetSize > CC.MAX_FRAME_SIZE) {
    throw new Error(`CC 端点 packetSize=${ep.packetSize} 超过协议上限`);
  }
  const limit = endpointLimit(ep);
  if (ep.packetSize > limit) {
    throw new Error(
      `CC 端点 packetSize=${ep.packetSize} 超过当前 USB 速度上限 ${limit}`
    );
  }
}

function refreshControls() {
  const connected = Boolean(device?.opened && ccLink && ccClient);
  btnConnect.disabled = connected || opBusy;
  btnDisconnect.disabled = !connected || opBusy;
  $chkSensorRpt.disabled = !connected || opBusy;
  $numSensorFreq.disabled = !connected || opBusy;
  $btnSensorFreqWrite.disabled = !connected || opBusy;
  refreshCalibControls();
  sensorUpdateControls();
}

function refreshCalibControls() {
  const connected = Boolean(device?.opened && ccLink && ccClient);
  const ready = connected && !opBusy;
  const known = calibSta !== null;
  const calibrating = calibSta === CC.CALIB_STA_START;

  $btnCalibRead.disabled = !ready;
  $btnCalibStart.disabled = !ready || (known && calibrating);
  $btnCalibFinish.disabled = !ready || (known && !calibrating);
  $btnCalibStop.disabled = !ready || (known && !calibrating);
  $btnCalibAutoRead.disabled = !ready;
  $btnCalibAutoWrite.disabled = !ready;
  $chkAutoCalib.disabled = !ready;
}

async function writeCcFrame(data, label) {
  if (!device || !device.opened || !ccLink) {
    throw new Error('设备未连接');
  }
  if (data.length > ccLink.packetSize) {
    throw new Error(`CC 帧超过端点 MPS ${ccLink.packetSize} 字节`);
  }
  const result = await device.transferOut(ccLink.epOut.endpointNumber, data);
  if (result.status !== 'ok') {
    throw new Error(`transferOut status=${result.status}`);
  }
  if (result.bytesWritten !== data.length) {
    throw new Error(
      `transferOut 只提交了 ${result.bytesWritten}/${data.length} 字节`
    );
  }
  log(`[TX ${data.length}B] ${label}`);
}

function handleCcNotification(msg) {
  if (msg.cmd !== CC.CMD_NOTIFY) return;

  if (msg.subcmd === CC.NOTIFY_CALIB_STA) {
    applyCalibStatusBitmap(msg.payload);
    return;
  }

  if (msg.subcmd === CC.NOTIFY_SENSOR) {
    sensorIngestPayload(msg.payload);
    return;
  }

  if (msg.subcmd === CC.NOTIFY_EXCEPTION && msg.payload.length >= 4) {
    const sta = readLe32(msg.payload, 0);
    if (sta === lastException) return;
    lastException = sta;
    log(`[CC 异常] 状态 0x${sta.toString(16).padStart(8, '0')}`, 'err');
  }
}

/*
 * USB 读取循环。
 *
 * 关键点：WebUSB 同一个端点同时只能挂一个 transferIn，所以无法像原生
 * WinUSB 那样预提交多个请求。但"等传输"和"处理数据"这两件事可以重叠：
 * 拿到上一包后立刻续上下一笔传输，然后再去解析。
 *
 * 改动前的写法是 await transferIn -> 同步解析 -> 再 await，把传输时间
 * 和解析时间（CRC + 80 键归并 + 曲线更新）串行相加。8kHz 下一帧只有
 * 125us，解析稍慢就直接把周期顶上去。现在周期是两者的较大值。
 */
async function readLoop(link, client) {
  const ep = link.epIn.endpointNumber;
  const size = link.packetSize;
  let pending = null;

  try {
    pending = device.transferIn(ep, size);
  } catch (error) {
    log(`[RX] 无法启动读取：${error.message || error}`, 'err');
    return;
  }

  while (rxActive && device && device.opened && ccLink === link) {
    let result;
    const tWait0 = performance.now();
    try {
      result = await pending;
    } catch (error) {
      if (rxActive && ccLink === link) {
        log(`[RX] 读取失败：${error.message || error}`, 'err');
      }
      break;
    }
    const tWait1 = performance.now();

    if (!rxActive || ccLink !== link) break;

    /* 先续上下一笔，再做解析 —— 解析期间下一包已经在端点上等着了 */
    try {
      pending = device.transferIn(ep, size);
    } catch (error) {
      log(`[RX] 续读失败：${error.message || error}`, 'err');
      break;
    }

    if (result.status === 'ok' && result.data && result.data.byteLength > 0) {
      client.receive(result.data);
      const tParse1 = performance.now();

      rxPerf.wait += tWait1 - tWait0;
      rxPerf.parse += tParse1 - tWait1;
      rxPerf.count++;
    }
  }

  /* 退出时把还挂着的传输吞掉，避免未处理的 Promise 拒绝 */
  if (pending) {
    pending.catch(() => {});
  }
}

async function runRequest(label, handler) {
  if (!ccClient || opBusy) return false;
  opBusy = true;
  refreshControls();
  try {
    await handler(ccClient);
    return true;
  } catch (error) {
    log(`[${label}] 失败：${error.message || error}`, 'err');
    return false;
  } finally {
    opBusy = false;
    refreshControls();
  }
}

async function queryKeyCount() {
  return await runRequest('读取按键数量', async client => {
    const payload = await client.readPayload(
      CC.CMD_SYS, CC.SYS_KEY_COUNT, 4,
      { label: '按键数量', timeoutMs: 3000 }
    );
    const count = readLe32(payload, 0);
    if (count === 0) throw new Error('设备返回按键数量 0');
    applyKeyboardLayout(count);
    log(`[SYS] 设备按键数量 ${count}`);
  });
}

async function onSensorReportToggle() {
  if (!ccClient) {
    $chkSensorRpt.checked = false;
    return;
  }
  const enabled = $chkSensorRpt.checked;
  const ok = await runRequest(
    enabled ? '开启 sensor 上报' : '关闭 sensor 上报',
    async client => {
      await client.statusRequest(CC.CMD_CALIB, CC.CALIB_SENSOR_RPT_SET, {
        payload: Uint8Array.of(enabled ? 1 : 0, sensorDataTy),
        label: enabled ? '开启 sensor 上报' : '关闭 sensor 上报',
        timeoutMs: 5000
      });
    }
  );
  if (!ok) {
    $chkSensorRpt.checked = !enabled;
    return;
  }
  sensorSetEnabled(enabled);
  const format = SENSOR_DAT_TY_LABELS[sensorDataTy];
  log(`[CALIB] sensor 上报已${enabled ? `开启（${format}）` : '关闭'}`);
}

async function applySensorFreq() {
  if (!ccClient) return;
  const freq = Number.parseInt($numSensorFreq.value, 10);
  if (!Number.isInteger(freq) || freq < 1 || freq > 8000) {
    log('sensor 上报频率需在 1~8000 Hz 之间。', 'err');
    return;
  }
  const payload = new Uint8Array(4);
  writeLe16(payload, 0, freq);
  writeLe16(payload, 2, 0);
  const ok = await runRequest('设置 sensor 上报频率', async client => {
    await client.statusRequest(CC.CMD_CALIB, CC.CALIB_SENSOR_FREQ_SET, {
      payload,
      label: '设置 sensor 上报频率',
      timeoutMs: 5000
    });
  });
  if (ok) {
    sensorSetFreq(freq);
    log(`[CALIB] sensor 上报频率已设为 ${freq} Hz`);
  }
}

/* ------------------------------------------------------------ 校准命令 */

const CALIB_ACTION_LABELS = {
  [CC.CALIB_STA_START]: '开始校准',
  [CC.CALIB_STA_DONE]: '完成校准',
  [CC.CALIB_STA_STOP]: '停止校准'
};

function calibStatusLabel(sta) {
  switch (sta) {
    case CC.CALIB_STA_START:
      return '校准中';
    case CC.CALIB_STA_DONE:
      return '校准完成';
    case CC.CALIB_STA_STOP:
      return '已停止';
    default:
      return `未知状态 0x${Number(sta).toString(16)}`;
  }
}

function setCalibHint(text, className = '') {
  $calibState.textContent = text;
  $calibState.className = className ? `hint ${className}` : 'hint';
}

/* 设备上报的校准完成位图，每个按键对应一位；仅在手动校准会话中有效。 */
function applyCalibStatusBitmap(payload) {
  if (calibSta !== CC.CALIB_STA_START) return;

  let done = 0;
  for (const [index, el] of keyEls) {
    const bit = (index < payload.length * 8) &&
      ((payload[index >> 3] & (1 << (index & 7))) !== 0);
    el.root.classList.toggle('calibrated', bit);
    if (bit) done++;
  }
  log(`[CALIB] 按键校准进度：${done}/${keyEls.size}`);
}

function clearCalibStatusMarks() {
  for (const el of keyEls.values()) {
    el.root.classList.remove('calibrated');
  }
}

function updateCalibStatus() {
  $calibStatus.textContent = calibSta === null
    ? '校准 --'
    : `校准 ${calibStatusLabel(calibSta)}`;
}

function resetCalibUi() {
  calibSta = null;
  $chkAutoCalib.checked = false;
  updateCalibStatus();
  setCalibHint('连接后可读取校准状态。');
}

async function queryCalibStatus({ silent = false } = {}) {
  const ok = await runRequest('读取校准状态', async client => {
    const payload = await client.readPayload(
      CC.CMD_CALIB, CC.CALIB_STATUS_GET, 2,
      { label: '校准状态', timeoutMs: 3000 }
    );
    calibSta = payload[0];
    updateCalibStatus();
    log(`[CALIB] 状态：${calibStatusLabel(calibSta)}（0x${calibSta.toString(16)}）`);
  });
  if (!ok) {
    if (!silent) setCalibHint('读取校准状态失败，详见日志。', 'err');
    return false;
  }
  if (!silent) {
    setCalibHint(`校准状态：${calibStatusLabel(calibSta)}。`);
  }
  return true;
}

async function writeCalibStatus(sta) {
  const label = CALIB_ACTION_LABELS[sta] || '校准操作';
  const ok = await runRequest(label, async client => {
    await client.statusRequest(CC.CMD_CALIB, CC.CALIB_STATUS_SET, {
      payload: Uint8Array.of(sta, 0),
      label,
      timeoutMs: 5000
    });
    const payload = await client.readPayload(
      CC.CMD_CALIB, CC.CALIB_STATUS_GET, 2,
      { label: '校准状态', timeoutMs: 3000 }
    );
    calibSta = payload[0];
    updateCalibStatus();
  });
  if (!ok) {
    setCalibHint(`${label}失败，详见日志。`, 'err');
    return;
  }
  /* 完成标记只表示本次会话的进度，开始/完成/停止后都清空。 */
  clearCalibStatusMarks();
  if (sta === CC.CALIB_STA_START) {
    setCalibHint('校准已开始，请把每个按键按压/松开到底，然后点击“完成校准”。');
  } else if (sta === CC.CALIB_STA_DONE) {
    setCalibHint(`校准已完成：${calibStatusLabel(calibSta)}。`);
  } else {
    setCalibHint('已停止校准，本次采样未保存。');
  }
  log(`[CALIB] ${label}，状态：${calibStatusLabel(calibSta)}`);
}

async function queryAutoCalib() {
  const ok = await runRequest('读取自校准', async client => {
    const payload = await client.readPayload(
      CC.CMD_CALIB, CC.CALIB_AUTO_GET, 2,
      { label: '自校准状态', timeoutMs: 3000 }
    );
    $chkAutoCalib.checked = payload[0] !== 0;
  });
  if (!ok) {
    setCalibHint('读取自校准失败，详见日志。', 'err');
    return;
  }
  const enabled = $chkAutoCalib.checked;
  setCalibHint(`自校准当前${enabled ? '开启' : '关闭'}。`);
  log(`[CALIB] 自校准：${enabled ? '开启' : '关闭'}`);
}

async function writeAutoCalib() {
  const enabled = $chkAutoCalib.checked;
  const ok = await runRequest('设置自校准', async client => {
    await client.statusRequest(CC.CMD_CALIB, CC.CALIB_AUTO_SET, {
      payload: Uint8Array.of(enabled ? 1 : 0, 0),
      label: '设置自校准',
      timeoutMs: 5000
    });
  });
  if (!ok) {
    setCalibHint('设置自校准失败，详见日志。', 'err');
    return;
  }
  setCalibHint(`自校准已${enabled ? '开启' : '关闭'}。`);
  log(`[CALIB] 自校准设置为${enabled ? '开启' : '关闭'}`);
}

/* ------------------------------------------------------------ 连接流程 */

async function connect() {
  if (!navigator.usb) {
    log('当前浏览器不支持 WebUSB，请使用 localhost 或 HTTPS 下的 Chrome/Edge。', 'err');
    return;
  }
  if (device) await disconnect();

  try {
    device = await navigator.usb.requestDevice({
      filters: [{ vendorId: VID, productId: PID }]
    });
    await device.open();
    if (device.configuration === null) await device.selectConfiguration(1);

    const interfaces = device.configuration.interfaces.map(item => ({
      number: item.interfaceNumber,
      alt: item.alternate
    }));
    const link = interfaces.find(item => item.number === CC_INTERFACE) ||
      interfaces.find(item => item.alt.endpoints.some(
        ep => ep.endpointNumber === CC_ENDPOINT
      ));
    if (!link) throw new Error('未找到 CC 调试接口');

    const epOut = link.alt.endpoints.find(
      ep => ep.direction === 'out' && ep.endpointNumber === CC_ENDPOINT
    );
    const epIn = link.alt.endpoints.find(
      ep => ep.direction === 'in' && ep.endpointNumber === CC_ENDPOINT
    );
    if (!epOut || !epIn) {
      throw new Error('CC 接口缺少 IN 0x82 / OUT 0x02 端点');
    }
    validateEndpoint(epOut);
    validateEndpoint(epIn);

    await device.claimInterface(link.number);

    const packetSize = Math.min(epIn.packetSize, epOut.packetSize);
    ccLink = { number: link.number, epIn, epOut, packetSize };
    ccClient = new CcClient({
      packetSize,
      write: writeCcFrame,
      log: (text, className) => log(`[CC] ${text}`, className),
      onNotification: handleCcNotification
    });
    rxActive = true;
    lastException = null;
    readLoop(ccLink, ccClient);

    const speed = device.speed === 'high'
      ? 'HS'
      : (device.speed === 'full' ? 'FS' : (device.speed || '速率未知'));
    const name = device.productName || '未知设备';
    setStatus(`已连接：${name} · ${speed} · IF${link.number} · CC MPS ${packetSize} B`, 'ok');
    log(`设备已连接：${device.manufacturer || ''} ${name}`, '');
    log(`CC 接口 IF${link.number} · IN ${epIn.packetSize} B / OUT ${epOut.packetSize} B`);

    refreshControls();
    clearKeyboard('正在读取设备按键数量…');
    if (!await queryKeyCount()) {
      clearKeyboard('未获取到设备按键数量');
    }
    await queryCalibStatus({ silent: true });
  } catch (error) {
    log(`连接失败：${error.message || error}`, 'err');
    setStatus('连接失败。', 'err');
    await cleanupConnection();
  }
}

async function cleanupConnection() {
  rxActive = false;
  if (ccClient) ccClient.cancel();
  const opened = Boolean(device?.opened);
  if (opened) {
    if (ccLink) {
      await device.releaseInterface(ccLink.number).catch(() => {});
    }
    await device.close().catch(() => {});
  }
  device = null;
  ccLink = null;
  ccClient = null;
  opBusy = false;
  sensorReset();
  clearKeyboard();
  resetCalibUi();
  $chkSensorRpt.checked = false;
  $numSensorFreq.value = '50';
  refreshControls();
}

async function disconnect() {
  btnConnect.disabled = true;
  btnDisconnect.disabled = true;
  await cleanupConnection();
  setStatus('已断开。', '');
  log('已断开设备。');
  refreshControls();
}

/* ------------------------------------------------------------ 键盘选择 */

function makeGenericLayout(count) {
  const perRow = Math.min(10, Math.max(1, count));
  const rows = [];
  for (let first = 0; first < count; first += perRow) {
    const row = [];
    const end = Math.min(first + perRow, count);
    for (let index = first; index < end; index++) {
      row.push([`K${index}`, index, 1]);
    }
    rows.push(row);
  }
  return { name: `${count} 键`, units: perRow, rows };
}

function clearKeyboard(message = '连接设备后显示按键布局') {
  activeKeyboardLayout = null;
  keyboardUnit = 0;
  keyEls.clear();
  $keyboard.textContent = '';
  $keyboard.hidden = true;
  $keyboardEmpty.textContent = message;
  $keyboardEmpty.hidden = false;
  $layoutInfo.textContent = '配列 --';
  sensorSetKeyElements(keyEls);
}

function applyKeyboardLayout(count) {
  const layout = KEYBOARD_LAYOUTS[count] || makeGenericLayout(count);
  const changed = layout !== activeKeyboardLayout;
  activeKeyboardLayout = layout;
  keyboardUnit = 0;
  $layoutInfo.textContent = `配列 ${layout.name} · ${count} 键`;
  $keyboardEmpty.hidden = true;
  $keyboard.hidden = false;
  renderKeyboard();
  sensorSetKeyElements(keyEls);
  if (changed) sensorClearSelection();
  fitKeyboardSize();
}

function renderKeyboard() {
  keyEls.clear();
  $keyboard.textContent = '';
  const layout = activeKeyboardLayout;
  $keyboard.style.gridTemplateColumns =
    `repeat(${layout.units * 4}, calc(var(--u) / 4))`;
  const rowGap = (layout.rows.length > 1) ? (layout.firstRowGap || 0) : 0;
  $keyboard.style.gridTemplateRows = (rowGap > 0)
    ? `var(--u) calc(var(--u) * ${rowGap}) repeat(${layout.rows.length - 1}, var(--u))`
    : `repeat(${layout.rows.length}, var(--u))`;

  for (let rowIndex = 0; rowIndex < layout.rows.length; rowIndex++) {
    let column = 0;
    const gridRow = rowIndex + 1 + ((rowIndex > 0 && rowGap > 0) ? 1 : 0);
    for (const [label, index, width] of layout.rows[rowIndex]) {
      const span = Math.round(width * 4);
      if (index === null) {
        column += span;
        continue;
      }
      const keyEl = document.createElement('button');
      keyEl.type = 'button';
      keyEl.className = 'keycap';
      keyEl.dataset.index = String(index);
      keyEl.dataset.label = label;
      keyEl.setAttribute('aria-label', label);
      keyEl.style.gridRow = String(gridRow);
      keyEl.style.gridColumn = `${1 + column} / span ${span}`;

      const valueEl = document.createElement('span');
      valueEl.className = 'kc-value';
      valueEl.textContent = label;

      keyEl.appendChild(valueEl);
      keyEl.addEventListener('click', () => sensorSelectKey(index));

      $keyboard.appendChild(keyEl);
      keyEls.set(index, { root: keyEl, value: valueEl });
      column += span;
    }
  }
}

function fitKeyboardSize() {
  const wrap = $keyboard.parentElement;
  if (!wrap) return;
  const style = getComputedStyle(wrap);
  const width = wrap.clientWidth -
    parseFloat(style.paddingLeft) - parseFloat(style.paddingRight);
  const height = wrap.clientHeight -
    parseFloat(style.paddingTop) - parseFloat(style.paddingBottom);
  if (width <= 0 || height <= 0) return;

  const layout = activeKeyboardLayout;
  if (!layout || layout.rows.length === 0 || layout.units === 0) return;
  const rowUnits = layout.rows.length + (layout.firstRowGap || 0);
  const unit = Math.min(55, Math.max(18,
    Math.floor(Math.min(width / layout.units, height / rowUnits))));
  if (keyboardUnit === unit) return;
  keyboardUnit = unit;
  $keyboard.style.setProperty('--u', `${unit}px`);
}

/* ------------------------------------------------------------ 事件绑定 */

btnConnect.addEventListener('click', connect);
btnDisconnect.addEventListener('click', disconnect);
$chkSensorRpt.addEventListener('change', onSensorReportToggle);
$btnSensorFreqWrite.addEventListener('click', applySensorFreq);
$numSensorFreq.addEventListener('keydown', event => {
  if (event.key === 'Enter') applySensorFreq();
});
$btnCalibRead.addEventListener('click', () => queryCalibStatus());
$btnCalibStart.addEventListener('click', () => writeCalibStatus(CC.CALIB_STA_START));
$btnCalibFinish.addEventListener('click', () => writeCalibStatus(CC.CALIB_STA_DONE));
$btnCalibStop.addEventListener('click', () => writeCalibStatus(CC.CALIB_STA_STOP));
$btnCalibAutoRead.addEventListener('click', queryAutoCalib);
$btnCalibAutoWrite.addEventListener('click', writeAutoCalib);
document.getElementById('btnClearLog').addEventListener('click', () => {
  $log.textContent = '';
});

navigator.usb?.addEventListener('disconnect', event => {
  if (device && event.device === device) {
    log('设备已拔出。', 'err');
    setStatus('设备已拔出。', 'err');
    disconnect();
  }
});

if (globalThis.ResizeObserver) {
  new ResizeObserver(fitKeyboardSize).observe($keyboard.parentElement);
}
window.addEventListener('resize', fitKeyboardSize);

clearKeyboard();
resetCalibUi();
refreshControls();
