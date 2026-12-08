'use strict';

/* ------------------------------------------------------- sensor 实时曲线 */

const SENSOR_FREQ_DEFAULT = 50;
const SENSOR_RENDER_MS = 100;
/* 曲线窗口上限与历史保留时长：120s。 */
const SENSOR_HISTORY_MS = 120000;
/* 默认显示窗口仍为 10s，可通过缩放查看最长 120s。 */
const SENSOR_VIEW_DFT_MS = 10000;
/* 历史采样点数上限：200k 点约覆盖 2kHz 下的 120s；
 * 更高上报率会截断更早的数据，限制内存和每帧扫描量。 */
const SENSOR_HISTORY_MAX = 240000;
/* 独立录制缓冲上限；8kHz 约 62s、1kHz 约 8min，避免长时间录制耗尽内存。 */
const SENSOR_RECORD_MAX = 500000;
const SENSOR_Y_MAX_UM = 4000;
const SENSOR_PRESSED_COLOR = '#4c9aff';
const SENSOR_RELEASED_COLOR = '#ff7ab6';
const SENSOR_TRANSITION_PRESS_COLOR = '#48bb78';
const SENSOR_TRANSITION_RELEASE_COLOR = '#e53e3e';
/* 滤波前数据用独立的细线颜色，避免与滤波后的按下/释放配色混淆。 */
const SENSOR_RAW_COLOR = '#b794f4';
const SENSOR_ZOOM_MIN_MS = 10;
/* val 轴自动缩放时希望保持的网格刻度数量。 */
const SENSOR_Y_TICKS = 6;
const SENSOR_PAD_L = 46;
const SENSOR_PAD_R = 12;
const SENSOR_PAD_T = 16;
const SENSOR_PAD_B = 20;

const $sensorChart = document.getElementById('sensorChart');
const $sensorChartTitle = document.getElementById('sensorChartTitle');
const $sensorChartValue = document.getElementById('sensorChartValue');
const $selSensorMetric = document.getElementById('selSensorMetric');
const $chkSensorShowRaw = document.getElementById('chkSensorShowRaw');
const $chkSensorShowFiltered = document.getElementById('chkSensorShowFiltered');
const $chkSensorExtrema = document.getElementById('chkSensorExtrema');
const $btnSensorPause = document.getElementById('btnSensorPause');
const $btnSensorZoomIn = document.getElementById('btnSensorZoomIn');
const $btnSensorZoomOut = document.getElementById('btnSensorZoomOut');
const $btnSensorReset = document.getElementById('btnSensorReset');
const $btnSensorRecord = document.getElementById('btnSensorRecord');
const $btnSensorRecordClear = document.getElementById('btnSensorRecordClear');
const $sensorRecordState = document.getElementById('sensorRecordState');
const $btnSensorExport = document.getElementById('btnSensorExport');
const $sensorZoomState = document.getElementById('sensorZoomState');
const $sensorState = document.getElementById('sensorState');

let sensorRptEnabled = false;
let sensorFreqHz = SENSOR_FREQ_DEFAULT;
let sensorRenderTimer = 0;
let sensorPacketCount = 0;
let sensorNotifyCount = 0;
let sensorRateCount = 0;
let sensorRateStamp = 0;
let sensorRateHz = 0;
let sensorSelectedKey = null;
/* 上报格式（sensor_data_rpt_t.data_ty），决定设备只上报单值还是滤波前后对比值。 */
const SENSOR_DAT_TY_LABELS = {
  [CC.SENSOR_DAT_VAL]: '传感器值 val',
  [CC.SENSOR_DAT_DIST]: '行程 dist',
  [CC.SENSOR_DAT_CMP_VAL]: '传感器值 val 对比',
  [CC.SENSOR_DAT_CMP_DIST]: '行程 dist 对比'
};
let sensorDataTy = Number($selSensorMetric.value);
/* 当前格式对应的曲线指标，以及是否包含滤波前数据。 */
let sensorMetric = ((sensorDataTy === CC.SENSOR_DAT_VAL) ||
  (sensorDataTy === CC.SENSOR_DAT_CMP_VAL)) ? 'val' : 'dist';
let sensorCompare = (sensorDataTy >= CC.SENSOR_DAT_CMP_VAL);
/* 是否绘制滤波前/滤波后曲线，以及当前可见窗口内的极值（供标题栏显示）。 */
let sensorShowRaw = $chkSensorShowRaw.checked;
let sensorShowFiltered = $chkSensorShowFiltered.checked;
let sensorVisibleExtrema = null;
/* 是否在可见窗口内标注最大值/最小值横线。 */
let sensorShowExtrema = $chkSensorExtrema.checked;
/* 独立录制缓冲：不随 10s 曲线窗口裁剪，停止后保留供导出。 */
let sensorRecording = false;
let sensorRecordKey = null;
let sensorRecordLabel = '';
let sensorRecordDataTy = sensorDataTy;
let sensorRecordSamples = [];
let sensorHistory = [];
let sensorChartRaf = 0;
let sensorPaused = false;
let sensorPausedAtMs = 0;
let sensorViewSpanMs = SENSOR_VIEW_DFT_MS;
let sensorViewEndMs = 0;
let sensorHover = null;
let sensorChartEdges = [];
let sensorDrag = null;
let sensorViewCache = null;
const sensorValues = new Map();
/* 一个通知包内按 key 归并记录，保证每个按键每包只产生一个采样。 */
const sensorPacketValues = new Map();
const sensorPacketKeys = [];
let sensorKeyEls = new Map();

/* 键盘由 app.js 按设备按键数量渲染，这里只负责值显示和选中态。 */
function sensorSetKeyElements(keyEls) {
  sensorKeyEls = keyEls;
  sensorSyncSelection();
  sensorRenderKeycaps();
  sensorUpdateChartTitle();
  sensorUpdateControls();
}

function sensorSetFreq(freq) {
  sensorFreqHz = freq;
  updateSensorState();
}

function sensorSetDataTy(ty) {
  sensorDataTy = ty;
  sensorMetric = ((ty === CC.SENSOR_DAT_VAL) ||
    (ty === CC.SENSOR_DAT_CMP_VAL)) ? 'val' : 'dist';
  sensorCompare = (ty >= CC.SENSOR_DAT_CMP_VAL);
}

/* 切换上报格式：清空旧格式的历史，并在上报中时立即下发到设备。 */
async function applySensorDataTy() {
  const ty = Number($selSensorMetric.value);
  if (SENSOR_DAT_TY_LABELS[ty] === undefined) return;

  sensorSetDataTy(ty);
  if (sensorRecording) sensorRecordStop('切换上报格式');
  sensorValues.clear();
  sensorHistory = [];
  sensorHover = null;
  sensorChartEdges = [];
  resetSensorViewState();
  sensorUpdateChartTitle();
  drawSensorChart();

  if (!sensorRptEnabled || !ccClient) {
    sensorLog(`[sensor] 上报格式：${SENSOR_DAT_TY_LABELS[ty]}（开启上报后生效）`);
    return;
  }

  const label = SENSOR_DAT_TY_LABELS[ty];
  const ok = await runRequest('切换 sensor 上报格式', async client => {
    await client.statusRequest(CC.CMD_CALIB, CC.CALIB_SENSOR_RPT_SET, {
      payload: Uint8Array.of(1, ty),
      label: '切换 sensor 上报格式',
      timeoutMs: 5000
    });
  });
  if (ok) sensorLog(`[sensor] 上报格式已切换为 ${label}`);
}

function updateSensorState(text, className = 'muted') {
  if (text === undefined) {
    if (sensorRptEnabled) {
      text = `上报 ${sensorFreqHz} Hz · ${SENSOR_DAT_TY_LABELS[sensorDataTy]} · ` +
        `实测 ${Math.round(sensorRateHz)} Hz · 已接收 ${sensorPacketCount} 条`;
      /*
       * 传输/解析分项耗时。判读：
       *   传输远大于解析 -> 卡在 WebUSB 往返（IPC + 主机调度），改 JS 无用
       *   解析接近或超过传输 -> 还能继续优化 JS（CRC 已查表，剩下是归并和采样）
       */
      if (rxPerf.waitAvg > 0 || rxPerf.parseAvg > 0) {
        text += ` · 传输 ${rxPerf.waitAvg.toFixed(0)}µs / 解析 ${rxPerf.parseAvg.toFixed(0)}µs`;
      }
      className = 'ok';
    } else {
      text = 'sensor 上报未开启';
      className = 'muted';
    }
  }
  $sensorState.textContent = text;
  $sensorState.className = className;
}

function sensorRenderKeycaps() {
  for (const [index, el] of sensorKeyEls) {
    const label = el.root.dataset.label;
    const data = sensorRptEnabled ? sensorValues.get(index) : null;
    if (!data) {
      el.value.textContent = label;
      el.value.classList.remove('set');
      el.root.classList.remove('pressed');
      el.root.title = `${label} · 索引 ${index}`;
      continue;
    }
    /* 按当前上报格式显示：dist 用 mm（3 位小数即 1um），val 直接显示数值。 */
    el.value.textContent = (sensorMetric === 'val')
      ? String(data.fltVal)
      : (data.fltDist / 1000).toFixed(3);
    el.value.classList.add('set');
    el.root.classList.toggle('pressed', data.trg);
    const valueText = sensorCompare
      ? `val ${data.rawVal}→${data.fltVal} · dist ${data.rawDist}→${data.fltDist} um`
      : ((sensorMetric === 'val') ? `val ${data.fltVal}` : `dist ${data.fltDist} um`);
    el.root.title = `${label} · 索引 ${index} · ${data.trg ? 'press' : 'release'} · ${valueText}`;
  }
}

/* 通知频率可能很高，DOM 只在固定间隔刷新。 */
function renderSensorValues() {
  if (!sensorRptEnabled) return;

  const now = performance.now();
  const elapsed = now - sensorRateStamp;
  if (elapsed >= 100) {
    /* 实测按收到的通知包数统计，单位即“包/秒”。 */
    sensorRateHz = ((sensorNotifyCount - sensorRateCount) * 1000) / elapsed;
    sensorRateCount = sensorNotifyCount;
    sensorRateStamp = now;

    /* 同一窗口结算读取耗时（ms -> us），单次抖动靠平均抹平 */
    if (rxPerf.count > 0) {
      rxPerf.waitAvg = (rxPerf.wait / rxPerf.count) * 1000;
      rxPerf.parseAvg = (rxPerf.parse / rxPerf.count) * 1000;
    }
    rxPerf.wait = 0;
    rxPerf.parse = 0;
    rxPerf.count = 0;
  }

  sensorRenderKeycaps();
  updateSensorState();
  sensorUpdateChartTitle();
  sensorUpdateRecordState();
  /* 曲线/录制有数据后需要及时放开导出按钮。 */
  sensorUpdateControls();
}

function sensorIngestPayload(payload) {
  if (!sensorRptEnabled) return;

  /* 每次调用对应一个 sensor 通知包；一个包可携带多条 sensor_data_t。 */
  sensorNotifyCount++;

  const count = Math.floor(payload.length / CC.SENSOR_DATA_LEN);
  if (count === 0) return;
  const now = performance.now();

  /* 同一包内按 ki 归并记录，保证一个按键每包只产生一个完整采样。 */
  sensorPacketKeys.length = 0;
  sensorPacketValues.clear();
  for (let i = 0; i < count; i++) {
    const offset = i * CC.SENSOR_DATA_LEN;
    const ki = payload[offset];
    const flags = payload[offset + 1];
    const datTy = (flags >> 1) & 0x03;
    const trg = (flags & 0x01) !== 0;
    /* 设备切换格式期间可能还有旧格式的包在途，丢弃与当前格式不符的记录，
     * 避免另一路数据以 0 混入曲线。 */
    if (datTy !== sensorDataTy) continue;
    const v1 = readLe16(payload, offset + 2);
    const v2 = readLe16(payload, offset + 4);
    let entry = sensorPacketValues.get(ki);

    if (!entry) {
      entry = { rawVal: null, fltVal: null, rawDist: null, fltDist: null, trg };
      sensorPacketValues.set(ki, entry);
      sensorPacketKeys.push(ki);
    }
    entry.trg = trg;

    if (datTy === CC.SENSOR_DAT_CMP_VAL) {
      entry.rawVal = v1;
      entry.fltVal = v2;
    } else if (datTy === CC.SENSOR_DAT_CMP_DIST) {
      entry.rawDist = readLe16Signed(payload, offset + 2);
      entry.fltDist = readLe16Signed(payload, offset + 4);
    } else if (datTy === CC.SENSOR_DAT_VAL) {
      entry.rawVal = v1;
      entry.fltVal = v1;
    } else {
      entry.rawDist = readLe16Signed(payload, offset + 2);
      entry.fltDist = entry.rawDist;
    }
  }

  for (const ki of sensorPacketKeys) {
    const data = sensorPacketValues.get(ki);
    const prev = sensorValues.get(ki);
    if (data.rawVal === null) {
      data.rawVal = prev ? prev.rawVal : 0;
      data.fltVal = prev ? prev.fltVal : 0;
    }
    if (data.rawDist === null) {
      data.rawDist = prev ? prev.rawDist : 0;
      data.fltDist = prev ? prev.fltDist : 0;
    }
    sensorValues.set(ki, data);

    if (ki === sensorSelectedKey) pushSensorSample(data, now);
    if (sensorRecording && (ki === sensorRecordKey)) {
      if (sensorRecordSamples.length >= SENSOR_RECORD_MAX) {
        sensorRecording = false;
        sensorUpdateRecordState();
        sensorUpdateControls();
        sensorLog(`[sensor] 录制达到上限 ${SENSOR_RECORD_MAX} 条，已自动停止`, 'warn');
      } else {
        sensorRecordSamples.push({
          t: now,
          rawVal: data.rawVal,
          fltVal: data.fltVal,
          rawDist: data.rawDist,
          fltDist: data.fltDist,
          trg: data.trg
        });
      }
    }
  }
  sensorPacketCount += count;
}

function sensorSelectKey(index) {
  if (sensorRecording) sensorRecordStop('切换按键');
  sensorSelectedKey = (sensorSelectedKey === index) ? null : index;
  sensorHistory = [];
  sensorHover = null;
  if (sensorSelectedKey !== null) {
    sensorPaused = false;
    sensorPausedAtMs = 0;
    sensorViewSpanMs = SENSOR_VIEW_DFT_MS;
    sensorViewEndMs = performance.now();
  }
  const current = (sensorSelectedKey === null)
    ? null
    : sensorValues.get(sensorSelectedKey);
  if (sensorRptEnabled && current) {
    pushSensorSample(current);
  }
  sensorSyncSelection();
  sensorUpdateChartTitle();
  sensorUpdateControls();
  if (sensorRptEnabled && !sensorPaused) startSensorChart();
  drawSensorChart();
}

function sensorSyncSelection() {
  for (const [index, el] of sensorKeyEls) {
    const selected = (index === sensorSelectedKey);
    el.root.classList.toggle('selected', selected);
    if (selected) {
      el.root.title = `${el.root.dataset.label} · 索引 ${index} · 已选中`;
    }
  }
}

function sensorClearSelection() {
  if (sensorRecording) sensorRecordStop('取消选择');
  sensorSelectedKey = null;
  sensorHistory = [];
  sensorHover = null;
  sensorSyncSelection();
  sensorUpdateChartTitle();
  sensorUpdateControls();
  drawSensorChart();
}

/* 固定宽度的数值文本：显式符号 + 固定小数位，避免数值变化时标题文字左右跳动。 */
function sensorFmtValue(value) {
  const num = (sensorMetric === 'val')
    ? String(Math.round(value))
    : (value / 1000).toFixed(3);

  return (((value >= 0) ? '+' : '') + num).padStart(6, '\u00a0');
}

/* 峰峰值只有大小没有正负，不显示符号，仍按固定宽度对齐。 */
function sensorFmtUnsigned(value) {
  const num = (sensorMetric === 'val')
    ? String(Math.round(Math.max(0, value)))
    : (Math.max(0, value) / 1000).toFixed(3);

  return num.padStart(5, '\u00a0');
}

function sensorUpdateChartTitle() {
  const el = (sensorSelectedKey === null)
    ? null
    : sensorKeyEls.get(sensorSelectedKey);
  if (!el) {
    $sensorChartTitle.textContent = 'sensor 曲线';
    $sensorChartValue.textContent = sensorRptEnabled
      ? '点击上方键盘选择按键'
      : '选择按键查看曲线';
    return;
  }

  $sensorChartTitle.textContent =
    `sensor 曲线 · K${sensorSelectedKey} ${el.root.dataset.label}`;
  const data = sensorValues.get(sensorSelectedKey);
  if (!data) {
    $sensorChartValue.textContent = '等待数据...';
    return;
  }

  const unit = (sensorMetric === 'val') ? '' : ' mm';
  const rawNow = sensorSampleRaw(data);
  const fltNow = sensorSampleFiltered(data);
  const ext = sensorVisibleExtrema;
  const rawExt = (ext && ext.raw) ? ` (max ${sensorFmtValue(ext.raw.max)} min ${sensorFmtValue(ext.raw.min)} ` + `pp ${sensorFmtUnsigned(ext.raw.max - ext.raw.min)})` : '';
  const fltExt = (ext && ext.flt) ? ` (max ${sensorFmtValue(ext.flt.max)} min ${sensorFmtValue(ext.flt.min)} ` + `pp ${sensorFmtUnsigned(ext.flt.max - ext.flt.min)})` : '';
  const state = data.trg ? 'press' : 'release';

  /* 状态、raw、flt 分三行；单值格式两行。 */
  $sensorChartValue.textContent = sensorCompare
    ? `${state}\nraw ${sensorFmtValue(rawNow)}${rawExt}${unit}\n` +
      `flt ${sensorFmtValue(fltNow)}${fltExt}${unit}`
    : `${state}\n${sensorFmtValue(fltNow)}${fltExt}${unit}`;
}

function sensorLog(text, className = '') {
  if (typeof log === 'function') log(text, className);
}

/* 刷新录制状态文案；录制中与已停止展示不同的颜色。 */
function sensorUpdateRecordState() {
  const count = sensorRecordSamples.length;
  if (count === 0) {
    $sensorRecordState.textContent = '未录制';
    $sensorRecordState.className = 'muted';
    return;
  }
  const spanMs = Math.round(sensorRecordSamples[count - 1].t - sensorRecordSamples[0].t);
  const keyText = `K${sensorRecordKey}`;
  if (sensorRecording) {
    $sensorRecordState.textContent = `录制中 ${keyText} · ${count} 条 · ${spanMs} ms`;
    $sensorRecordState.className = 'rec';
  } else {
    $sensorRecordState.textContent = `已录制 ${keyText} · ${count} 条 · ${spanMs} ms`;
    $sensorRecordState.className = 'muted';
  }
}

/* 开始录制当前选中按键，新录制会丢弃上一次的缓冲。 */
function sensorRecordStart() {
  if (!sensorRptEnabled || (sensorSelectedKey === null)) return;
  const keyEl = sensorKeyEls.get(sensorSelectedKey);
  sensorRecordKey = sensorSelectedKey;
  sensorRecordLabel = keyEl ? keyEl.root.dataset.label : `K${sensorSelectedKey}`;
  sensorRecordDataTy = sensorDataTy;
  sensorRecordSamples = [];
  sensorRecording = true;
  sensorUpdateRecordState();
  sensorUpdateControls();
  sensorLog(`[sensor] 开始录制 K${sensorRecordKey} ${sensorRecordLabel}` +
    `（${SENSOR_DAT_TY_LABELS[sensorRecordDataTy]}）`);
}

function sensorRecordStop(reason = '') {
  if (!sensorRecording) return;
  sensorRecording = false;
  sensorUpdateRecordState();
  sensorUpdateControls();
  sensorLog(`[sensor] 停止录制 K${sensorRecordKey}，共 ${sensorRecordSamples.length} 条` +
    (reason ? `（${reason}）` : ''));
}

function sensorRecordClear() {
  const had = sensorRecordSamples.length > 0;
  sensorRecording = false;
  sensorRecordKey = null;
  sensorRecordLabel = '';
  sensorRecordDataTy = sensorDataTy;
  sensorRecordSamples = [];
  sensorUpdateRecordState();
  sensorUpdateControls();
  if (had) sensorLog('[sensor] 已清除录制数据');
}

function sensorToggleRecord() {
  if (sensorRecording) {
    sensorRecordStop('手动停止');
  } else {
    sensorRecordStart();
  }
}

/* 导出优先使用独立录制缓冲；没有录制数据时导出当前按键最近一个窗口。 */
function sensorExportExcel() {
  const useRecord = sensorRecordSamples.length > 0;
  const source = useRecord ? sensorRecordSamples : sensorHistory;
  const keyIndex = useRecord ? sensorRecordKey : sensorSelectedKey;
  if ((source.length === 0) || (keyIndex === null)) {
    sensorLog('[sensor] 暂无可导出的数据', 'warn');
    return;
  }

  let label;
  if (useRecord) {
    label = sensorRecordLabel || `K${keyIndex}`;
  } else {
    const keyEl = sensorKeyEls.get(keyIndex);
    label = keyEl ? keyEl.root.dataset.label : `K${keyIndex}`;
  }
  const dataTy = useRecord ? sensorRecordDataTy : sensorDataTy;
  const isVal = (dataTy === CC.SENSOR_DAT_VAL) || (dataTy === CC.SENSOR_DAT_CMP_VAL);
  const isCmp = (dataTy === CC.SENSOR_DAT_CMP_VAL) || (dataTy === CC.SENSOR_DAT_CMP_DIST);
  const base = source[0].t;
  const rows = new Array(source.length);
  const headers = ['时间(ms)'];
  const widths = [14];

  if (isCmp) {
    headers.push(isVal ? 'val(raw)' : 'dist(raw,um)',
                 isVal ? 'val(flt)' : 'dist(flt,um)');
    widths.push(16, 16);
    if (!isVal) {
      headers.push('dist(flt,mm)');
      widths.push(16);
    }
  } else {
    headers.push(isVal ? 'val' : 'dist(um)');
    widths.push(16);
    if (!isVal) {
      headers.push('dist(mm)');
      widths.push(16);
    }
  }
  headers.push('状态(1=press)');
  widths.push(14);

  for (let i = 0; i < source.length; i++) {
    const sample = source[i];
    const row = [Number((sample.t - base).toFixed(3))];
    if (isCmp) {
      if (isVal) {
        row.push(sample.rawVal, sample.fltVal);
      } else {
        row.push(sample.rawDist, sample.fltDist,
                 Number((sample.fltDist / 1000).toFixed(3)));
      }
    } else if (isVal) {
      row.push(sample.fltVal);
    } else {
      row.push(sample.fltDist, Number((sample.fltDist / 1000).toFixed(3)));
    }
    row.push(sample.trg ? 1 : 0);
    rows[i] = row;
  }

  const blob = xlsxBuild('sensor', headers, rows, widths);

  const now = new Date();
  const pad2 = (v) => String(v).padStart(2, '0');
  const stamp = `${now.getFullYear()}${pad2(now.getMonth() + 1)}${pad2(now.getDate())}` +
    `-${pad2(now.getHours())}${pad2(now.getMinutes())}${pad2(now.getSeconds())}`;
  const safeLabel = label.replace(/[\\/:*?"<>|\s]+/g, '_');
  const url = URL.createObjectURL(blob);
  const link = document.createElement('a');
  link.href = url;
  link.download = `${useRecord ? 'sensor_rec' : 'sensor'}_K${keyIndex}_${safeLabel}_${stamp}.xlsx`;
  link.click();
  setTimeout(() => URL.revokeObjectURL(url), 10000);

  sensorLog(`[sensor] 已导出${useRecord ? '录制' : '曲线'}数据 ` +
    `K${keyIndex} ${label}（${SENSOR_DAT_TY_LABELS[dataTy]}）共 ${rows.length} 条`);
}

function pushSensorSample(data, t = performance.now()) {
  if (sensorPaused) return;
  sensorHistory.push({
    t,
    rawVal: data.rawVal,
    fltVal: data.fltVal,
    rawDist: data.rawDist,
    fltDist: data.fltDist,
    trg: data.trg
  });
}

function trimSensorHistory(now) {
  const cutoff = now - SENSOR_HISTORY_MS;
  let drop = 0;
  while ((drop < sensorHistory.length) && (sensorHistory[drop].t < cutoff)) drop++;
  if (drop > 0) sensorHistory.splice(0, drop);
  if (sensorHistory.length > SENSOR_HISTORY_MAX) {
    sensorHistory.splice(0, sensorHistory.length - SENSOR_HISTORY_MAX);
  }
}

function drawChartMessage(ctx, width, height, text) {
  ctx.fillStyle = '#8b98a5';
  ctx.font = '12px Consolas, monospace';
  ctx.textAlign = 'center';
  ctx.textBaseline = 'middle';
  ctx.fillText(text, width / 2, height / 2);
}

function formatSensorSpan(ms) {
  return `${Math.round(ms)} ms`;
}

function formatSensorOffset(ms) {
  const abs = Math.abs(ms);
  if (abs >= 100) return `${Math.round(ms)} ms`;
  if (abs >= 10) return `${ms.toFixed(1)} ms`;
  return `${ms.toFixed(2)} ms`;
}

/* 点位提示需要看到 0.125ms 级的采样间隔。 */
function formatSensorPointOffset(ms) {
  return `${ms.toFixed(3)} ms`;
}

function sensorUpdateControls() {
  const ready = sensorRptEnabled && (sensorSelectedKey !== null);
  const recordCount = sensorRecordSamples.length;
  if ($sensorZoomState) {
    $sensorZoomState.textContent =
      `${sensorPaused ? '已暂停' : '实时'} · 窗口 ${formatSensorSpan(sensorViewSpanMs)}` +
      ' · 滚轮缩放 / 拖动平移';
  }
  $btnSensorPause.textContent = sensorPaused ? '继续' : '暂停';
  $btnSensorPause.disabled = !ready;
  $btnSensorZoomIn.disabled = !ready || (sensorViewSpanMs <= SENSOR_ZOOM_MIN_MS);
  $btnSensorZoomOut.disabled = !ready || (sensorViewSpanMs >= SENSOR_HISTORY_MS);
  $btnSensorReset.disabled = !ready;
  $btnSensorRecord.disabled = !ready;
  $btnSensorRecord.textContent = sensorRecording ? '停止录制' : '开始录制';
  $btnSensorRecordClear.hidden = (recordCount === 0);
  $btnSensorRecordClear.disabled = sensorRecording;
  $chkSensorShowRaw.disabled = !sensorCompare;
  $btnSensorExport.disabled = !(recordCount > 0 || (ready && sensorHistory.length > 0));
  $btnSensorExport.title = (recordCount > 0)
    ? `导出录制数据（K${sensorRecordKey} · ${recordCount} 条）为 Excel`
    : '导出当前按键最近 10s 的曲线数据（Excel）';
  $selSensorMetric.disabled = false;
}

function resetSensorViewState() {
  sensorPaused = false;
  sensorPausedAtMs = 0;
  sensorViewSpanMs = SENSOR_VIEW_DFT_MS;
  sensorViewEndMs = performance.now();
  sensorHover = null;
  sensorDrag = null;
  sensorViewCache = null;
  sensorUpdateControls();
}

function setSensorPaused(paused) {
  if (paused === sensorPaused) return;
  sensorPaused = paused;
  sensorHover = null;
  if (paused) {
    sensorPausedAtMs = sensorHistory.length
      ? sensorHistory[sensorHistory.length - 1].t
      : performance.now();
    sensorViewEndMs = sensorPausedAtMs;
  } else {
    sensorPausedAtMs = 0;
    sensorHistory = [];
    sensorViewEndMs = performance.now();
    startSensorChart();
  }
  sensorUpdateControls();
  drawSensorChart();
}

function zoomSensorView(factor, anchorX) {
  if (!sensorRptEnabled || (sensorSelectedKey === null)) return;
  const next = Math.min(Math.max(sensorViewSpanMs * factor, SENSOR_ZOOM_MIN_MS),
                        SENSOR_HISTORY_MS);
  if (next === sensorViewSpanMs) return;

  let ratio = 1;
  if ((anchorX !== undefined) && sensorViewCache) {
    ratio = Math.min(Math.max((anchorX - SENSOR_PAD_L) / sensorViewCache.plotW, 0), 1);
  }
  const anchorT = sensorViewEndMs - sensorViewSpanMs + ratio * sensorViewSpanMs;
  sensorViewSpanMs = next;
  /* 实时模式下缩放后继续跟随最新数据；需要冻结视图时手动暂停或拖动。 */
  sensorViewEndMs = sensorPaused
    ? (anchorT + (1 - ratio) * sensorViewSpanMs)
    : performance.now();
  sensorHover = null;
  sensorUpdateControls();
  drawSensorChart();
}

function resetSensorView() {
  if (!sensorRptEnabled || (sensorSelectedKey === null)) return;
  resetSensorViewState();
  startSensorChart();
  drawSensorChart();
}

function sensorChartLayout() {
  const cssW = $sensorChart.clientWidth;
  const cssH = $sensorChart.clientHeight;
  return {
    padL: SENSOR_PAD_L,
    padT: SENSOR_PAD_T,
    plotW: Math.max(1, cssW - SENSOR_PAD_L - SENSOR_PAD_R),
    plotH: Math.max(1, cssH - SENSOR_PAD_T - SENSOR_PAD_B)
  };
}

/* 取 1/2/5×10^n 的整齐步长，避免自动缩放时刻度数量忽多忽少。 */
function niceSensorStep(range, targetTicks) {
  const raw = range / targetTicks;
  const mag = Math.pow(10, Math.floor(Math.log10(raw)));
  const norm = raw / mag;
  let step = 1;
  if (norm > 5) step = 10;
  else if (norm > 2) step = 5;
  else if (norm > 1) step = 2;
  return step * mag;
}

/* 当前曲线指标的取值：滤波前 / 滤波后；dist 单位 um，val 为传感器值。 */
function sensorSampleRaw(sample) {
  return (sensorMetric === 'val') ? sample.rawVal : sample.rawDist;
}

function sensorSampleFiltered(sample) {
  return (sensorMetric === 'val') ? sample.fltVal : sample.fltDist;
}

/* 当前曲线指标的纵轴范围：按可见采样动态缩放。
 * 上下各留一段余量并取整到刻度，保证最大值/最小值横线不会贴在
 * 绘图区边界上与坐标轴重合。 */
function sensorYDomain(startIdx, endIdx) {
  const isVal = (sensorMetric === 'val');
  const fmtInt = (v) => String(Math.round(v));

  let min = Infinity;
  let max = -Infinity;
  for (let i = startIdx; i <= endIdx; i++) {
    const sample = sensorHistory[i];
    const values = [];
    if (sensorShowFiltered) values.push(sensorSampleFiltered(sample));
    if (sensorCompare && sensorShowRaw) values.push(sensorSampleRaw(sample));
    for (const v of values) {
      if (v < min) min = v;
      if (v > max) max = v;
    }
  }
  if (!Number.isFinite(min)) {
    /* 还没有采样时给一个稳定的量程。 */
    return isVal
      ? { min: 0, max: 65536, step: 8192, unit: 'val', label: fmtInt }
      : { min: 0, max: SENSOR_Y_MAX_UM, step: 500, unit: 'mm',
          label: (v) => (v / 1000).toFixed(1) };
  }
  if (max === min) max = min + (isVal ? 1 : 10);

  /* 8% 余量至少保证极值线离边界一个刻度。 */
  const margin = Math.max((max - min) * 0.08, isVal ? 1 : 5);
  const step = Math.max(1, niceSensorStep(max - min + margin * 2, SENSOR_Y_TICKS));
  const yMin = Math.floor((min - margin) / step) * step;
  const yMax = Math.ceil((max + margin) / step) * step;

  if (isVal) {
    return { min: yMin, max: yMax, step, unit: 'val', label: fmtInt };
  }
  /* dist 单位为 um，刻度小数位随步长变化，避免相邻刻度显示成同一个值。 */
  const decimals = (step >= 100) ? 1 : ((step >= 10) ? 2 : 3);
  return {
    min: yMin,
    max: yMax,
    step,
    unit: 'mm',
    label: (v) => (v / 1000).toFixed(decimals)
  };
}

function findSensorHover(x, y) {
  const cache = sensorViewCache;
  if (!cache || (sensorHistory.length === 0) || !sensorPaused) return null;
  if ((x < cache.padL) || (x > cache.padL + cache.plotW) ||
      (y < cache.padT) || (y > cache.padT + cache.plotH)) {
    return null;
  }

  /* 优先吸附按下/释放切换点，保证绿点/红点也能定位查看数据。 */
  let edgeBest = null;
  let edgeDist = 49;
  for (const edge of sensorChartEdges) {
    const dx = x - edge.x;
    const dy = y - edge.y;
    const d = (dx * dx) + (dy * dy);
    if (d <= edgeDist) {
      edgeDist = d;
      edgeBest = edge;
    }
  }
  const ySpan = cache.yMax - cache.yMin;
  const yOf = (value) => cache.padT + cache.plotH -
    ((Math.min(Math.max(value, cache.yMin), cache.yMax) - cache.yMin) / ySpan) * cache.plotH;

  if (edgeBest) {
    const sample = {
      t: edgeBest.t,
      rawVal: edgeBest.rawVal,
      fltVal: edgeBest.fltVal,
      rawDist: edgeBest.rawDist,
      fltDist: edgeBest.fltDist,
      trg: edgeBest.trg
    };
    return {
      edge: true,
      index: edgeBest.index,
      sample,
      x: edgeBest.x,
      y: sensorShowFiltered ? edgeBest.y : yOf(sensorSampleRaw(sample)),
      yRaw: yOf(sensorSampleRaw(sample))
    };
  }

  const t = cache.viewStart + ((x - cache.padL) / cache.plotW) * cache.span;
  let lo = 0;
  let hi = sensorHistory.length - 1;
  while (lo < hi) {
    const mid = (lo + hi) >> 1;
    if (sensorHistory[mid].t < t) lo = mid + 1;
    else hi = mid;
  }
  let best = lo;
  if ((lo > 0) &&
      (Math.abs(sensorHistory[lo - 1].t - t) < Math.abs(sensorHistory[lo].t - t))) {
    best = lo - 1;
  }
  const sample = sensorHistory[best];
  const px = cache.padL + ((sample.t - cache.viewStart) / cache.span) * cache.plotW;
  return {
    edge: false,
    index: best,
    sample,
    x: px,
    y: yOf(sensorShowFiltered
      ? sensorSampleFiltered(sample)
      : sensorSampleRaw(sample)),
    yRaw: yOf(sensorSampleRaw(sample))
  };
}

function updateSensorHover(x, y) {
  const hover = findSensorHover(x, y);
  const same = ((hover === null) && (sensorHover === null)) ||
    (hover && sensorHover &&
     (hover.edge === sensorHover.edge) &&
     (hover.index === sensorHover.index));
  if (same) return;
  sensorHover = hover;
  drawSensorChart();
}

function sensorCanvasPoint(ev) {
  const rect = $sensorChart.getBoundingClientRect();
  return { x: ev.clientX - rect.left, y: ev.clientY - rect.top };
}

function onSensorChartWheel(ev) {
  if (!sensorRptEnabled || (sensorSelectedKey === null)) return;
  ev.preventDefault();
  const { x } = sensorCanvasPoint(ev);
  zoomSensorView(ev.deltaY > 0 ? 1.25 : 0.8, x);
}

function onSensorChartPointerDown(ev) {
  if (!sensorRptEnabled || (sensorSelectedKey === null)) return;
  if (!sensorPaused) setSensorPaused(true);
  sensorDrag = { pointerId: ev.pointerId, x: sensorCanvasPoint(ev).x };
  $sensorChart.setPointerCapture(ev.pointerId);
  $sensorChart.style.cursor = 'grabbing';
}

function onSensorChartPointerMove(ev) {
  const { x, y } = sensorCanvasPoint(ev);
  if (sensorDrag && (ev.pointerId === sensorDrag.pointerId)) {
    const cache = sensorViewCache;
    if (cache) {
      const dt = ((x - sensorDrag.x) / cache.plotW) * sensorViewSpanMs;
      sensorViewEndMs -= dt;
      sensorDrag.x = x;
      sensorHover = null;
      drawSensorChart();
    }
    return;
  }
  updateSensorHover(x, y);
}

function onSensorChartPointerUp(ev) {
  if (!sensorDrag || (ev.pointerId !== sensorDrag.pointerId)) return;
  sensorDrag = null;
  try {
    $sensorChart.releasePointerCapture(ev.pointerId);
  } catch (error) {
    /* 指针已释放时忽略 */
  }
  $sensorChart.style.cursor = '';
}

function onSensorChartPointerLeave() {
  if (sensorDrag || !sensorHover) return;
  sensorHover = null;
  drawSensorChart();
}

function drawSensorHover(ctx, cache, cssW, cssH) {
  const hover = sensorHover;
  const sample = hover.sample;

  ctx.strokeStyle = '#5a6b7b';
  ctx.lineWidth = 1;
  ctx.setLineDash([3, 3]);
  ctx.beginPath();
  ctx.moveTo(hover.x, cache.padT);
  ctx.lineTo(hover.x, cache.padT + cache.plotH);
  ctx.stroke();
  ctx.setLineDash([]);

  if (sensorCompare && sensorShowRaw && Number.isFinite(hover.yRaw)) {
    ctx.fillStyle = SENSOR_RAW_COLOR;
    ctx.beginPath();
    ctx.arc(hover.x, hover.yRaw, 2.6, 0, Math.PI * 2);
    ctx.fill();
  }

  ctx.fillStyle = sensorShowFiltered
    ? (sample.trg ? SENSOR_PRESSED_COLOR : SENSOR_RELEASED_COLOR)
    : SENSOR_RAW_COLOR;
  ctx.beginPath();
  ctx.arc(hover.x, hover.y, 3.2, 0, Math.PI * 2);
  ctx.fill();
  ctx.strokeStyle = '#e6fffb';
  ctx.stroke();

  const lines = [
    `#${hover.index + 1}${hover.edge ? ' 切换点' : ''}  ${formatSensorPointOffset(sample.t - sensorViewEndMs)}`
  ];
  if (sensorCompare) {
    lines.push(`raw val ${sample.rawVal} / dist ${(sample.rawDist / 1000).toFixed(3)} mm`);
    lines.push(`flt val ${sample.fltVal} / dist ${(sample.fltDist / 1000).toFixed(3)} mm`);
  } else if (sensorMetric === 'val') {
    lines.push(`val ${sample.fltVal}`);
  } else {
    lines.push(`dist ${(sample.fltDist / 1000).toFixed(3)} mm`);
  }
  lines.push(hover.edge
    ? (sample.trg ? 'press event' : 'release event')
    : (sample.trg ? 'press' : 'release'));
  ctx.font = '11px Consolas, monospace';
  let textW = 0;
  for (const line of lines) textW = Math.max(textW, ctx.measureText(line).width);
  const boxW = Math.ceil(textW) + 12;
  const boxH = lines.length * 14 + 8;
  let bx = hover.x + 8;
  if (bx + boxW > cssW - 4) bx = hover.x - boxW - 8;
  let by = hover.y - boxH - 8;
  if (by < 4) by = hover.y + 8;
  by = Math.min(Math.max(by, 4), Math.max(4, cssH - boxH - 4));
  bx = Math.min(Math.max(bx, 4), Math.max(4, cssW - boxW - 4));

  ctx.fillStyle = 'rgba(10, 16, 22, 0.94)';
  ctx.fillRect(bx, by, boxW, boxH);
  ctx.strokeStyle = '#2c3a47';
  ctx.strokeRect(bx + 0.5, by + 0.5, boxW - 1, boxH - 1);
  ctx.textAlign = 'left';
  ctx.textBaseline = 'top';
  for (let i = 0; i < lines.length; i++) {
    ctx.fillStyle = i === 0 ? '#e6fffb' : '#a7b4c2';
    ctx.fillText(lines[i], bx + 6, by + 4 + i * 14);
  }
}

/* 极值横线：半透明虚线 + 右侧数值标签，标签优先放线上方/下方并限制在绘图区内。 */
/* 极值横线：半透明虚线 + 数值标签。labelsRight=false 时标签放绘图区左侧，
 * 用于同时显示滤波前/后两套极值线时避免标签重叠。 */
function drawSensorExtremaLine(ctx, padL, padT, plotW, plotH, y, color, text, above, labelsRight = true) {
  /* 线与文字使用相同的颜色/透明度，保证两者可见度一致。 */
  ctx.globalAlpha = 0.9;
  ctx.strokeStyle = color;
  ctx.lineWidth = 1;
  ctx.setLineDash([4, 8]);
  ctx.beginPath();
  ctx.moveTo(padL, y);
  ctx.lineTo(padL + plotW, y);
  ctx.stroke();
  ctx.setLineDash([]);

  ctx.font = '11px Consolas, monospace';
  const boxW = Math.ceil(ctx.measureText(text).width) + 10;
  const boxH = 15;
  let boxY = above ? (y - boxH - 2) : (y + 2);
  if (boxY < padT) boxY = y + 2;
  if (boxY + boxH > padT + plotH) boxY = y - boxH - 2;
  boxY = Math.min(Math.max(boxY, padT), padT + plotH - boxH);
  const boxX = labelsRight ? (padL + plotW - boxW - 2) : (padL + 2);

  ctx.fillStyle = 'rgba(10, 14, 18, 0.8)';
  ctx.fillRect(boxX, boxY, boxW, boxH);
  ctx.fillStyle = color;
  ctx.textAlign = labelsRight ? 'right' : 'left';
  ctx.textBaseline = 'middle';
  ctx.fillText(text, labelsRight ? (boxX + boxW - 5) : (boxX + 5), boxY + boxH / 2);
  ctx.globalAlpha = 1;
}
/*
 * 滤波前曲线：细线画在滤波后曲线下面。高密度时同样按时间桶抽稀，
 * 并用竖线保留桶内尖峰，避免原始毛刺被抽稀丢掉。
 */
function drawSensorRawSeries(ctx, opts) {
  const { startIdx, endIdx, xScale, yOf, padL, viewStart, span, plotW } = opts;
  const visibleCount = endIdx - startIdx + 1;

  ctx.save();
  ctx.strokeStyle = SENSOR_RAW_COLOR;
  ctx.lineWidth = 1;
  ctx.globalAlpha = 0.9;

  if (visibleCount > plotW * 2) {
    const bucketMs = span / (plotW * 2);
    const envelope = [];
    let bucket = -1;
    let repT = 0;
    let repM = 0;
    let haveRep = false;
    let envLo = Infinity;
    let envHi = -Infinity;
    let pathOpen = false;

    const flushRep = () => {
      if (!haveRep) return;
      const x = padL + (repT - viewStart) * xScale;
      const y = yOf(repM);
      if (pathOpen) {
        ctx.lineTo(x, y);
      } else {
        ctx.moveTo(x, y);
        pathOpen = true;
      }
      envelope.push({ x, lo: envLo, hi: envHi });
      haveRep = false;
    };

    ctx.beginPath();
    for (let i = startIdx; i <= endIdx; i++) {
      const sample = sensorHistory[i];
      const b = Math.floor(sample.t / bucketMs);
      if (b !== bucket) {
        flushRep();
        bucket = b;
        envLo = Infinity;
        envHi = -Infinity;
      }
      const m = sensorSampleRaw(sample);
      if (m < envLo) envLo = m;
      if (m > envHi) envHi = m;
      repT = sample.t;
      repM = m;
      haveRep = true;
    }
    flushRep();
    ctx.stroke();

    ctx.globalAlpha = 0.5;
    ctx.beginPath();
    for (const item of envelope) {
      if (item.hi > item.lo) {
        ctx.moveTo(item.x, yOf(item.hi));
        ctx.lineTo(item.x, yOf(item.lo));
      }
    }
    ctx.stroke();
  } else {
    ctx.beginPath();
    ctx.moveTo(padL + (sensorHistory[startIdx].t - viewStart) * xScale,
      yOf(sensorSampleRaw(sensorHistory[startIdx])));
    for (let i = startIdx + 1; i <= endIdx; i++) {
      const sample = sensorHistory[i];
      ctx.lineTo(padL + (sample.t - viewStart) * xScale, yOf(sensorSampleRaw(sample)));
    }
    ctx.stroke();
  }
  ctx.restore();
}


/* 选中按键后绘制可见窗口内的 dist 曲线；暂停后支持滚轮缩放、拖动平移、悬停查看点位。 */
function drawSensorChart() {
  const canvas = $sensorChart;
  if (!canvas) return;
  sensorChartEdges = [];
  sensorVisibleExtrema = null;
  const ctx = canvas.getContext('2d');
  if (!ctx) return;

  const cssW = canvas.clientWidth;
  const cssH = canvas.clientHeight;
  if ((cssW <= 0) || (cssH <= 0)) return;

  const dpr = globalThis.devicePixelRatio || 1;
  const pxW = Math.round(cssW * dpr);
  const pxH = Math.round(cssH * dpr);
  if ((canvas.width !== pxW) || (canvas.height !== pxH)) {
    canvas.width = pxW;
    canvas.height = pxH;
  }
  ctx.setTransform(dpr, 0, 0, dpr, 0, 0);

  ctx.fillStyle = '#0a0e12';
  ctx.fillRect(0, 0, cssW, cssH);
  ctx.font = '11px Consolas, monospace';

  if (sensorSelectedKey === null) {
    drawChartMessage(ctx, cssW, cssH, '点击上方键盘选择要观察的按键');
    return;
  }
  if (!sensorRptEnabled) {
    drawChartMessage(ctx, cssW, cssH,
      `K${sensorSelectedKey} 已选中，开启 sensor 上报后显示曲线`);
    return;
  }

  const now = sensorPaused ? (sensorPausedAtMs || performance.now()) : performance.now();
  if (!sensorPaused) {
    /* 窗口按墙钟匀速滚动：如果改成跟随最新采样时间，USB 到达抖动会让整条曲线
     * 一顿一顿地跳，看起来同样像闪频。 */
    trimSensorHistory(now);
    sensorViewEndMs = now;
  } else if (sensorHistory.length > 0) {
    const firstT = sensorHistory[0].t;
    const lastT = sensorHistory[sensorHistory.length - 1].t;
    const minEnd = firstT + sensorViewSpanMs;
    const maxEnd = Math.max(sensorPausedAtMs || now, lastT);
    sensorViewEndMs = Math.min(Math.max(sensorViewEndMs, minEnd), maxEnd);
  }

  const layout = sensorChartLayout();
  const padL = layout.padL;
  const padT = layout.padT;
  const plotW = layout.plotW;
  const plotH = layout.plotH;
  const span = sensorViewSpanMs;
  const viewStart = sensorViewEndMs - span;

  /* 二分定位可见窗口 [startIdx, endIdx]，缩放后只处理可见采样点。
   * val 轴要按可见数据缩放，所以先定位窗口再画刻度。 */
  let startIdx = 0;
  let endIdx = -1;
  if (sensorHistory.length > 0) {
    let lo = 0;
    let hi = sensorHistory.length;
    while (lo < hi) {
      const mid = (lo + hi) >> 1;
      if (sensorHistory[mid].t < viewStart) lo = mid + 1;
      else hi = mid;
    }
    startIdx = Math.max(0, lo - 1);

    let loEnd = lo;
    let hiEnd = sensorHistory.length;
    while (loEnd < hiEnd) {
      const mid = (loEnd + hiEnd) >> 1;
      if (sensorHistory[mid].t <= sensorViewEndMs) loEnd = mid + 1;
      else hiEnd = mid;
    }
    endIdx = Math.min(sensorHistory.length - 1, Math.max(startIdx, loEnd - 1));
  }

  const domain = sensorYDomain(startIdx, endIdx);
  sensorViewCache = {
    padL, padT, plotW, plotH, span, viewStart,
    metric: sensorMetric,
    yMin: domain.min,
    yMax: domain.max
  };

  ctx.lineWidth = 1;
  ctx.textAlign = 'right';
  ctx.textBaseline = 'middle';
  const yTickCount = Math.round((domain.max - domain.min) / domain.step);
  for (let i = 0; i <= yTickCount; i++) {
    const v = domain.min + i * domain.step;
    const py = padT + plotH - ((v - domain.min) / (domain.max - domain.min)) * plotH;
    ctx.strokeStyle = (i === 0) ? '#3a4754' : '#1d2630';
    ctx.beginPath();
    ctx.moveTo(padL, py);
    ctx.lineTo(padL + plotW, py);
    ctx.stroke();
    ctx.fillStyle = '#8b98a5';
    ctx.fillText(domain.label(v), padL - 6, py);
  }

  ctx.textAlign = 'center';
  ctx.textBaseline = 'top';
  const tickCount = 4;
  for (let i = 0; i <= tickCount; i++) {
    const ratio = i / tickCount;
    const px = padL + ratio * plotW;
    const t = viewStart + ratio * span;
    ctx.strokeStyle = '#1d2630';
    ctx.beginPath();
    ctx.moveTo(px, padT);
    ctx.lineTo(px, padT + plotH);
    ctx.stroke();
    ctx.fillStyle = '#8b98a5';
    const label = (i === tickCount)
      ? (sensorPaused ? '暂停' : '现在')
      : formatSensorOffset(t - sensorViewEndMs);
    ctx.fillText(label, px, padT + plotH + 5);
  }

  /* 曲线、事件点与极值线严格裁剪在绘图区内：平移/缩放后窗口外
   * 的前置采样点不会画到 Y 轴刻度或坐标区外。 */
  ctx.save();
  ctx.beginPath();
  ctx.rect(padL, padT, plotW, plotH);
  ctx.clip();

  if (endIdx >= startIdx) {
    const xScale = plotW / span;
    const yScale = plotH / (domain.max - domain.min);
    /* 当前指标取值与映射：dist 单位 um，val 为传感器值。 */
    const sampleValue = sensorSampleFiltered;
    const yOf = (value) => padT + plotH -
      (Math.min(Math.max(value, domain.min), domain.max) - domain.min) * yScale;
    const visibleCount = endIdx - startIdx + 1;

    /* 当前可见窗口内两条曲线各自的极值；startIdx 可能包含窗口左侧
     * 一个用于连线的前置点，这里排除掉。 */
    {
      const firstVisible = (sensorHistory[startIdx].t < viewStart) ? (startIdx + 1) : startIdx;
      let rawLo = Infinity;
      let rawHi = -Infinity;
      let fltLo = Infinity;
      let fltHi = -Infinity;

      for (let i = firstVisible; i <= endIdx; i++) {
        const sample = sensorHistory[i];
        const rv = sensorSampleRaw(sample);
        const fv = sensorSampleFiltered(sample);

        if (rv < rawLo) rawLo = rv;
        if (rv > rawHi) rawHi = rv;
        if (fv < fltLo) fltLo = fv;
        if (fv > fltHi) fltHi = fv;
      }
      sensorVisibleExtrema = {
        raw: Number.isFinite(rawLo) ? { min: rawLo, max: rawHi } : null,
        flt: Number.isFinite(fltLo) ? { min: fltLo, max: fltHi } : null
      };
    }

    /* 先画滤波前细线，滤波后曲线覆盖在上面。 */
    if (sensorCompare && sensorShowRaw) {
      drawSensorRawSeries(ctx, { startIdx, endIdx, xScale, yOf, padL, viewStart, span, plotW });
    }

    ctx.lineWidth = 1;

    if (sensorShowFiltered) {
    if (visibleCount > plotW * 2) {
      /*
       * 高密度：按绝对时间桶取每桶最后一个采样。桶边界只由时间决定，与窗口
       * 滚动位置无关，代表点不会在相邻采样间换人，因此滚动时曲线不会闪；
       * 绘制量也从每像素几十个点降到约 2 个点。
       */
      const bucketMs = span / (plotW * 2);
      const transitions = [];
      /* 每个时间桶额外记录 min/max 并画成竖线。只取桶末采样会丢掉
       * 桶内尖峰，导致极值横线对不上可见曲线的最高/最低点。 */
      const envelope = [];
      let envLo = Infinity;
      let envHi = -Infinity;
      let bucket = -1;
      let repT = 0;
      let repM = 0;
      let repTrg = false;
      let haveRep = false;
      let prevT = sensorHistory[startIdx].t;
      let prevD = sensorHistory[startIdx].fltDist;
      let prevVal = sensorHistory[startIdx].fltVal;
      let prevTrg = sensorHistory[startIdx].trg;
      let px = 0;
      let py = 0;
      let pTrg = false;
      let pathOpen = false;
      let edgeT = 0;
      let edgeD = 0;
      let edgeM = 0;
      let edgeTrg = false;
      let edgeVal = 0;
      let edgeIdx = 0;
      let hasEdge = false;

      const flushRep = () => {
        if (!haveRep) {
          return;
        }
        const x = padL + (repT - viewStart) * xScale;
        const y = yOf(repM);
        if (!pathOpen) {
          ctx.strokeStyle = repTrg ? SENSOR_PRESSED_COLOR : SENSOR_RELEASED_COLOR;
          ctx.beginPath();
          ctx.moveTo(x, y);
          pathOpen = true;
        } else {
          if (repTrg !== pTrg) {
            /* 切换点本身就是代表点：先用旧颜色画到它，再从这里开始用新颜色，
             * 避免切换点之前的线段提前变色。 */
            ctx.lineTo(x, y);
            ctx.stroke();
            ctx.beginPath();
            ctx.moveTo(x, y);
            ctx.strokeStyle = repTrg ? SENSOR_PRESSED_COLOR : SENSOR_RELEASED_COLOR;
          } else {
            ctx.lineTo(x, y);
          }
        }
        px = x;
        py = y;
        pTrg = repTrg;
        haveRep = false;
      };

      for (let i = startIdx; i <= endIdx; i++) {
        const sample = sensorHistory[i];
        const b = Math.floor(sample.t / bucketMs);
        if (b !== bucket) {
          if (haveRep && (envHi >= envLo) && !hasEdge) {
            envelope.push({
              x: padL + (repT - viewStart) * xScale,
              lo: envLo,
              hi: envHi,
              trg: repTrg
            });
          }
          flushRep();
          bucket = b;
          hasEdge = false;
          envLo = Infinity;
          envHi = -Infinity;
        }

        const m = sampleValue(sample);
        if (m < envLo) envLo = m;
        if (m > envHi) envHi = m;

        if (sample.trg !== prevTrg) {
          edgeT = (prevT + sample.t) / 2;
          edgeD = (prevD + sample.fltDist) / 2;
          edgeM = (sensorMetric === 'val')
            ? ((prevVal + sample.fltVal) / 2)
            : edgeD;
          edgeTrg = sample.trg;
          edgeVal = sample.fltVal;
          edgeIdx = i;
          hasEdge = true;
          transitions.push({
            x: padL + (edgeT - viewStart) * xScale,
            y: yOf(edgeM),
            t: edgeT,
            rawVal: sample.rawVal,
            fltVal: edgeVal,
            rawDist: sample.rawDist,
            fltDist: edgeD,
            trg: edgeTrg,
            index: edgeIdx
          });
        }
        prevT = sample.t;
        prevD = sample.fltDist;
        prevVal = sample.fltVal;
        prevTrg = sample.trg;

        if (hasEdge) {
          repT = edgeT;
          repM = edgeM;
          repTrg = edgeTrg;
        } else {
          repT = sample.t;
          repM = m;
          repTrg = sample.trg;
        }
        haveRep = true;
      }
      if (haveRep && (envHi >= envLo) && !hasEdge) {
        envelope.push({
          x: padL + (repT - viewStart) * xScale,
          lo: envLo,
          hi: envHi,
          trg: repTrg
        });
      }
      flushRep();
      if (pathOpen) {
        ctx.stroke();
      }

      /* 极值包络：每桶 min~max 的竖线，保证抽样后尖峰仍然可见，
       * 极值横线正好落在包络的最高/最低点上。 */
      for (const pressed of [true, false]) {
        ctx.strokeStyle = pressed ? SENSOR_PRESSED_COLOR : SENSOR_RELEASED_COLOR;
        ctx.beginPath();
        for (const item of envelope) {
          if ((item.trg === pressed) && (item.hi > item.lo)) {
            ctx.moveTo(item.x, yOf(item.hi));
            ctx.lineTo(item.x, yOf(item.lo));
          }
        }
        ctx.stroke();
      }

      for (const dot of transitions) {
        ctx.fillStyle = dot.trg
          ? SENSOR_TRANSITION_PRESS_COLOR
          : SENSOR_TRANSITION_RELEASE_COLOR;
        ctx.beginPath();
        ctx.arc(dot.x, dot.y, 1.8, 0, Math.PI * 2);
        ctx.fill();
      }
      sensorChartEdges = transitions;
    } else {
      /* 低密度：每个采样点都画，状态切换在中点分段并打点。 */
      const edges = [];
      let px = padL + (sensorHistory[startIdx].t - viewStart) * xScale;
      let py = yOf(sampleValue(sensorHistory[startIdx]));
      let pTrg = sensorHistory[startIdx].trg;

      ctx.strokeStyle = pTrg ? SENSOR_PRESSED_COLOR : SENSOR_RELEASED_COLOR;
      ctx.beginPath();
      ctx.moveTo(px, py);

      for (let i = startIdx + 1; i <= endIdx; i++) {
        const sample = sensorHistory[i];
        const x = padL + (sample.t - viewStart) * xScale;
        const y = yOf(sampleValue(sample));

        if (sample.trg === pTrg) {
          ctx.lineTo(x, y);
        } else {
          const prevSample = sensorHistory[i - 1];
          const mx = (px + x) / 2;
          const my = (py + y) / 2;

          edges.push({
            x: mx,
            y: my,
            t: (prevSample.t + sample.t) / 2,
            rawVal: sample.rawVal,
            fltVal: sample.fltVal,
            rawDist: sample.rawDist,
            fltDist: (prevSample.fltDist + sample.fltDist) / 2,
            trg: sample.trg,
            index: i
          });

          ctx.lineTo(mx, my);
          ctx.stroke();

          ctx.fillStyle = sample.trg
            ? SENSOR_TRANSITION_PRESS_COLOR
            : SENSOR_TRANSITION_RELEASE_COLOR;
          ctx.beginPath();
          ctx.arc(mx, my, 1.8, 0, Math.PI * 2);
          ctx.fill();

          ctx.strokeStyle = sample.trg ? SENSOR_PRESSED_COLOR : SENSOR_RELEASED_COLOR;
          ctx.beginPath();
          ctx.moveTo(mx, my);
          ctx.lineTo(x, y);
          pTrg = sample.trg;
        }
        px = x;
        py = y;
      }
      ctx.stroke();

      /* 放大到采样点分得开时，补画每个采样点。 */
      let lastDotX = -Infinity;
      for (let i = startIdx; i <= endIdx; i++) {
        const sample = sensorHistory[i];
        const x = padL + (sample.t - viewStart) * xScale;
        if (x - lastDotX < 3) {
          continue;
        }
        lastDotX = x;
        const y = yOf(sampleValue(sample));
        ctx.fillStyle = sample.trg ? SENSOR_PRESSED_COLOR : SENSOR_RELEASED_COLOR;
        ctx.beginPath();
        ctx.arc(x, y, 1.6, 0, Math.PI * 2);
        ctx.fill();
      }
      sensorChartEdges = edges;
    }
    }

    if (sensorShowExtrema && sensorVisibleExtrema) {
      const isVal = (sensorMetric === 'val');
      const fmt = isVal
        ? (v) => String(Math.round(v))
        : (v) => (v / 1000).toFixed(3);
      const unit = isVal ? '' : ' mm';
      const ext = sensorVisibleExtrema;

      /* 极值线标签不再区分前/后，靠数值和颜色区分两条曲线。 */
      if (sensorShowFiltered && ext.flt) {
        drawSensorExtremaLine(ctx, padL, padT, plotW, plotH, yOf(ext.flt.max),
          '#f6ad55', `max ${fmt(ext.flt.max)}${unit}`, true, true);
        drawSensorExtremaLine(ctx, padL, padT, plotW, plotH, yOf(ext.flt.min),
          '#4fd1c5', `min ${fmt(ext.flt.min)}${unit}`, false, true);
      }
      if (sensorCompare && sensorShowRaw && ext.raw) {
        drawSensorExtremaLine(ctx, padL, padT, plotW, plotH, yOf(ext.raw.max),
          '#d6bcfa', `max ${fmt(ext.raw.max)}${unit}`, true, false);
        drawSensorExtremaLine(ctx, padL, padT, plotW, plotH, yOf(ext.raw.min),
          '#805ad5', `min ${fmt(ext.raw.min)}${unit}`, false, false);
      }
    }
  }
  ctx.restore();

  if (sensorHover) {
    drawSensorHover(ctx, sensorViewCache, cssW, cssH);
  }

  ctx.font = '11px Consolas, monospace';
  ctx.textAlign = 'right';
  ctx.textBaseline = 'top';
  /* 从右往左排，文本变长也不会重叠。 */
  let legendX = cssW - 8;
  const legend = [];
  if (sensorShowFiltered) {
    legend.push(
      ['● release event', SENSOR_TRANSITION_RELEASE_COLOR],
      ['● press event', SENSOR_TRANSITION_PRESS_COLOR],
      [`■ release${sensorCompare ? '(flt)' : ''}`, SENSOR_RELEASED_COLOR],
      [`■ press${sensorCompare ? '(flt)' : ''}`, SENSOR_PRESSED_COLOR]
    );
  }
  if (sensorCompare && sensorShowRaw) {
    legend.push(['— raw', SENSOR_RAW_COLOR]);
  }
  for (const [text, color] of legend) {
    ctx.fillStyle = color;
    ctx.fillText(text, legendX, 4);
    legendX -= ctx.measureText(text).width + 14;
  }

  ctx.fillStyle = '#8b98a5';
  ctx.textAlign = 'left';
  ctx.fillText(domain.unit, 6, 4);
}

function sensorChartLoop() {
  /* 每帧都重绘：按 30fps 节流会让窗口一次跳 5~10px，看起来像闪频。
     10s 窗口在 8kHz 下最多 80000 点，分桶后绘制量仍约为 2 点/像素，
     每帧只多出一次线性扫描，60fps 仍可承受。 */
  drawSensorChart();
  sensorChartRaf = (sensorRptEnabled && !sensorPaused)
    ? requestAnimationFrame(sensorChartLoop)
    : 0;
}

function startSensorChart() {
  if (!sensorChartRaf && sensorRptEnabled && !sensorPaused) {
    sensorChartRaf = requestAnimationFrame(sensorChartLoop);
  }
}

function stopSensorChart() {
  if (sensorChartRaf) {
    cancelAnimationFrame(sensorChartRaf);
    sensorChartRaf = 0;
  }
  drawSensorChart();
}

function startSensorMonitor() {
  sensorValues.clear();
  sensorPacketCount = 0;
  sensorNotifyCount = 0;
  sensorRateCount = 0;
  sensorRateStamp = performance.now();
  sensorRateHz = 0;
  sensorHistory = [];
  resetSensorViewState();
  if (sensorRenderTimer) clearInterval(sensorRenderTimer);
  sensorRenderTimer = setInterval(renderSensorValues, SENSOR_RENDER_MS);

  renderSensorValues();
  startSensorChart();
  sensorUpdateChartTitle();
  sensorUpdateControls();
}

function stopSensorMonitor() {
  if (sensorRecording) sensorRecordStop('上报停止');
  if (sensorRenderTimer) {
    clearInterval(sensorRenderTimer);
    sensorRenderTimer = 0;
  }
  sensorValues.clear();
  sensorHistory = [];
  sensorNotifyCount = 0;
  sensorRateHz = 0;
  resetSensorViewState();
  sensorRenderKeycaps();
  stopSensorChart();
  updateSensorState();
  sensorUpdateChartTitle();
  sensorUpdateControls();
}

function sensorSetEnabled(enabled) {
  if (sensorRptEnabled === enabled) {
    sensorUpdateControls();
    return;
  }
  sensorRptEnabled = enabled;
  if (enabled) {
    startSensorMonitor();
  } else {
    stopSensorMonitor();
  }
  sensorUpdateControls();
}

/* 断开连接时清空本地状态；不向设备发送任何命令。 */
function sensorReset() {
  if (sensorRecording) sensorRecordStop('连接断开');
  sensorRptEnabled = false;
  sensorFreqHz = SENSOR_FREQ_DEFAULT;
  sensorSelectedKey = null;
  if (sensorRenderTimer) {
    clearInterval(sensorRenderTimer);
    sensorRenderTimer = 0;
  }
  sensorValues.clear();
  sensorPacketCount = 0;
  sensorNotifyCount = 0;
  sensorRateCount = 0;
  sensorRateHz = 0;
  sensorHistory = [];
  resetSensorViewState();
  sensorRenderKeycaps();
  sensorSyncSelection();
  stopSensorChart();
  updateSensorState();
  sensorUpdateChartTitle();
  sensorUpdateRecordState();
  sensorUpdateControls();
}

$btnSensorPause.addEventListener('click', () => setSensorPaused(!sensorPaused));
$btnSensorZoomIn.addEventListener('click', () => zoomSensorView(0.5));
$btnSensorZoomOut.addEventListener('click', () => zoomSensorView(2));
$btnSensorReset.addEventListener('click', resetSensorView);
$btnSensorRecord.addEventListener('click', sensorToggleRecord);
$btnSensorRecordClear.addEventListener('click', sensorRecordClear);
$btnSensorExport.addEventListener('click', sensorExportExcel);
$selSensorMetric.addEventListener('change', applySensorDataTy);
$chkSensorExtrema.addEventListener('change', () => {
  sensorShowExtrema = $chkSensorExtrema.checked;
  drawSensorChart();
});
$chkSensorShowRaw.addEventListener('change', () => {
  sensorShowRaw = $chkSensorShowRaw.checked;
  drawSensorChart();
});
$chkSensorShowFiltered.addEventListener('change', () => {
  sensorShowFiltered = $chkSensorShowFiltered.checked;
  drawSensorChart();
});
$sensorChart.addEventListener('wheel', onSensorChartWheel, { passive: false });
$sensorChart.addEventListener('pointerdown', onSensorChartPointerDown);
$sensorChart.addEventListener('pointermove', onSensorChartPointerMove);
$sensorChart.addEventListener('pointerup', onSensorChartPointerUp);
$sensorChart.addEventListener('pointercancel', onSensorChartPointerUp);
$sensorChart.addEventListener('pointerleave', onSensorChartPointerLeave);
$sensorChart.addEventListener('dblclick', resetSensorView);
window.addEventListener('resize', drawSensorChart);
if (globalThis.ResizeObserver) {
  new ResizeObserver(() => drawSensorChart()).observe($sensorChart.parentElement);
}

updateSensorState();
sensorUpdateChartTitle();
sensorUpdateRecordState();
sensorUpdateControls();
drawSensorChart();
