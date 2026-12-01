'use strict';

/* ------------------------------------------------------- sensor 实时曲线 */

const SENSOR_FREQ_DEFAULT = 50;
const SENSOR_RENDER_MS = 100;
const SENSOR_HISTORY_MS = 10000;
/* 8kHz 上报下保留完整 10s 窗口需要 80000 个采样点。 */
const SENSOR_HISTORY_MAX = 80000;
/* 独立录制缓冲上限；8kHz 约 62s、1kHz 约 8min，避免长时间录制耗尽内存。 */
const SENSOR_RECORD_MAX = 500000;
const SENSOR_Y_MAX_UM = 4000;
const SENSOR_PRESSED_COLOR = '#4c9aff';
const SENSOR_RELEASED_COLOR = '#ff7ab6';
const SENSOR_TRANSITION_PRESS_COLOR = '#48bb78';
const SENSOR_TRANSITION_RELEASE_COLOR = '#e53e3e';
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
/* 曲线指标：dist（行程，mm）或 val（传感器原始值）。 */
let sensorMetric = 'dist';
/* 是否在可见窗口内标注最大值/最小值横线。 */
let sensorShowExtrema = $chkSensorExtrema.checked;
/* 独立录制缓冲：不随 10s 曲线窗口裁剪，停止后保留供导出。 */
let sensorRecording = false;
let sensorRecordKey = null;
let sensorRecordLabel = '';
let sensorRecordSamples = [];
let sensorHistory = [];
let sensorChartRaf = 0;
let sensorPaused = false;
let sensorPausedAtMs = 0;
let sensorViewSpanMs = SENSOR_HISTORY_MS;
let sensorViewEndMs = 0;
let sensorHover = null;
let sensorChartEdges = [];
let sensorDrag = null;
let sensorViewCache = null;
const sensorValues = new Map();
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

function updateSensorState(text, className = 'muted') {
  if (text === undefined) {
    if (sensorRptEnabled) {
      text = `上报 ${sensorFreqHz} Hz · 实测 ${Math.round(sensorRateHz)} Hz · ` +
        `已接收 ${sensorPacketCount} 条`;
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
    /* 键帽按 mm 显示，3 位小数即 1um 精度。 */
    el.value.textContent = (data.dist / 1000).toFixed(3);
    el.value.classList.add('set');
    el.root.classList.toggle('pressed', data.trg);
    el.root.title = `${label} · 索引 ${index} · ${data.trg ? '按下' : '释放'} · ` +
      `val=${data.val} · dist=${data.dist} um`;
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
  const now = performance.now();
  for (let i = 0; i < count; i++) {
    const offset = i * CC.SENSOR_DATA_LEN;
    const ki = payload[offset];
    const trg = payload[offset + 1] !== 0;
    const val = readLe16(payload, offset + 2);
    const dist = readLe16Signed(payload, offset + 4);
    sensorValues.set(ki, { val, dist, trg });
    if (ki === sensorSelectedKey) pushSensorSample(dist, trg, val);
    if (sensorRecording && (ki === sensorRecordKey)) {
      if (sensorRecordSamples.length >= SENSOR_RECORD_MAX) {
        sensorRecording = false;
        sensorUpdateRecordState();
        sensorUpdateControls();
        sensorLog(`[sensor] 录制达到上限 ${SENSOR_RECORD_MAX} 条，已自动停止`, 'warn');
      } else {
        sensorRecordSamples.push({ t: now, dist, trg, val });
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
    sensorViewSpanMs = SENSOR_HISTORY_MS;
    sensorViewEndMs = performance.now();
  }
  const current = (sensorSelectedKey === null)
    ? null
    : sensorValues.get(sensorSelectedKey);
  if (sensorRptEnabled && current) {
    pushSensorSample(current.dist, current.trg, current.val);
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
  const distText = `dist ${(data.dist / 1000).toFixed(3)} mm`;
  const valText = `val ${data.val}`;
  $sensorChartValue.textContent =
    `${data.trg ? '按下' : '释放'} · ` +
    ((sensorMetric === 'val') ? `${valText} · ${distText}` : `${distText} · ${valText}`);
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
  const spanS = ((sensorRecordSamples[count - 1].t - sensorRecordSamples[0].t) / 1000).toFixed(2);
  const keyText = `K${sensorRecordKey}`;
  if (sensorRecording) {
    $sensorRecordState.textContent = `录制中 ${keyText} · ${count} 条 · ${spanS} s`;
    $sensorRecordState.className = 'rec';
  } else {
    $sensorRecordState.textContent = `已录制 ${keyText} · ${count} 条 · ${spanS} s`;
    $sensorRecordState.className = 'muted';
  }
}

/* 开始录制当前选中按键，新录制会丢弃上一次的缓冲。 */
function sensorRecordStart() {
  if (!sensorRptEnabled || (sensorSelectedKey === null)) return;
  const keyEl = sensorKeyEls.get(sensorSelectedKey);
  sensorRecordKey = sensorSelectedKey;
  sensorRecordLabel = keyEl ? keyEl.root.dataset.label : `K${sensorSelectedKey}`;
  sensorRecordSamples = [];
  sensorRecording = true;
  sensorUpdateRecordState();
  sensorUpdateControls();
  sensorLog(`[sensor] 开始录制 K${sensorRecordKey} ${sensorRecordLabel}`);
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
  const base = source[0].t;
  const rows = new Array(source.length);
  for (let i = 0; i < source.length; i++) {
    const sample = source[i];
    rows[i] = [
      Number(((sample.t - base) / 1000).toFixed(6)),
      sample.val,
      sample.dist,
      Number((sample.dist / 1000).toFixed(3)),
      sample.trg ? 1 : 0
    ];
  }

  const blob = xlsxBuild(
    'sensor',
    ['时间(s)', 'val', 'dist(um)', 'dist(mm)', '状态(1=按下)'],
    rows,
    [14, 12, 12, 14, 14]
  );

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
    `K${keyIndex} ${label} 共 ${rows.length} 条`);
}

function pushSensorSample(dist, trg, val) {
  if (sensorPaused) return;
  sensorHistory.push({ t: performance.now(), dist, trg, val });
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
  return ms >= 1000 ? `${(ms / 1000).toFixed(2)} s` : `${Math.round(ms)} ms`;
}

function formatSensorOffset(ms) {
  const abs = Math.abs(ms);
  if (abs >= 1000) return `${(ms / 1000).toFixed(2)} s`;
  if (abs >= 10) return `${Math.round(ms)} ms`;
  return `${ms.toFixed(2)} ms`;
}

/* 点位提示需要看到 0.125ms 级的采样间隔。 */
function formatSensorPointOffset(ms) {
  return Math.abs(ms) >= 1000
    ? `${(ms / 1000).toFixed(3)} s`
    : `${ms.toFixed(3)} ms`;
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
  $btnSensorExport.disabled = !(recordCount > 0 || (ready && sensorHistory.length > 0));
  $btnSensorExport.title = (recordCount > 0)
    ? `导出录制数据（K${sensorRecordKey} · ${recordCount} 条）为 Excel`
    : '导出当前按键最近 10s 的曲线数据（Excel）';
  $selSensorMetric.disabled = !ready;
}

function resetSensorViewState() {
  sensorPaused = false;
  sensorPausedAtMs = 0;
  sensorViewSpanMs = SENSOR_HISTORY_MS;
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
  if (!sensorPaused) setSensorPaused(true);

  let ratio = 1;
  if ((anchorX !== undefined) && sensorViewCache) {
    ratio = Math.min(Math.max((anchorX - SENSOR_PAD_L) / sensorViewCache.plotW, 0), 1);
  }
  const anchorT = sensorViewEndMs - sensorViewSpanMs + ratio * sensorViewSpanMs;
  sensorViewSpanMs = next;
  sensorViewEndMs = anchorT + (1 - ratio) * sensorViewSpanMs;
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

/* 当前曲线指标的纵轴范围：按可见采样动态缩放。
 * 上下各留一段余量并取整到刻度，保证最大值/最小值横线不会贴在
 * 绘图区边界上与坐标轴重合。 */
function sensorYDomain(startIdx, endIdx) {
  const isVal = (sensorMetric === 'val');
  const sampleValue = (sample) => (isVal ? sample.val : sample.dist);
  const fmtInt = (v) => String(Math.round(v));

  let min = Infinity;
  let max = -Infinity;
  for (let i = startIdx; i <= endIdx; i++) {
    const v = sampleValue(sensorHistory[i]);
    if (v < min) min = v;
    if (v > max) max = v;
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
  if (edgeBest) {
    return {
      edge: true,
      index: edgeBest.index,
      sample: {
        t: edgeBest.t,
        dist: edgeBest.dist,
        val: edgeBest.val,
        trg: edgeBest.trg
      },
      x: edgeBest.x,
      y: edgeBest.y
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
  const value = (cache.metric === 'val') ? sample.val : sample.dist;
  const ySpan = cache.yMax - cache.yMin;
  return {
    edge: false,
    index: best,
    sample,
    x: px,
    y: cache.padT + cache.plotH -
      ((Math.min(Math.max(value, cache.yMin), cache.yMax) - cache.yMin) / ySpan) * cache.plotH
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

  ctx.fillStyle = sample.trg ? SENSOR_PRESSED_COLOR : SENSOR_RELEASED_COLOR;
  ctx.beginPath();
  ctx.arc(hover.x, hover.y, 3.2, 0, Math.PI * 2);
  ctx.fill();
  ctx.strokeStyle = '#e6fffb';
  ctx.stroke();

  const lines = [
    `#${hover.index + 1}${hover.edge ? ' 切换点' : ''}  ${formatSensorPointOffset(sample.t - sensorViewEndMs)}`,
    `dist ${(sample.dist / 1000).toFixed(3)} mm`,
    `val ${sample.val}`,
    sample.trg ? '按下' : '释放'
  ];
  if (hover.edge) {
    lines[3] = sample.trg ? '按下事件' : '释放事件';
  }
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
function drawSensorExtremaLine(ctx, padL, padT, plotW, plotH, y, color, text, above) {
  ctx.globalAlpha = 0.8;
  ctx.strokeStyle = color;
  ctx.lineWidth = 0.4;
  ctx.setLineDash([4, 10]);
  ctx.beginPath();
  ctx.moveTo(padL, y);
  ctx.lineTo(padL + plotW, y);
  ctx.stroke();
  ctx.setLineDash([]);
  ctx.globalAlpha = 1;

  ctx.font = '11px Consolas, monospace';
  const boxW = Math.ceil(ctx.measureText(text).width) + 10;
  const boxH = 15;
  let boxY = above ? (y - boxH - 2) : (y + 2);
  if (boxY < padT) boxY = y + 2;
  if (boxY + boxH > padT + plotH) boxY = y - boxH - 2;
  boxY = Math.min(Math.max(boxY, padT), padT + plotH - boxH);
  const boxX = padL + plotW - boxW - 2;

  ctx.fillStyle = 'rgba(10, 14, 18, 0.86)';
  ctx.fillRect(boxX, boxY, boxW, boxH);
  ctx.fillStyle = color;
  ctx.textAlign = 'right';
  ctx.textBaseline = 'middle';
  ctx.fillText(text, boxX + boxW - 5, boxY + boxH / 2);
}


/* 选中按键后绘制可见窗口内的 dist 曲线；暂停后支持滚轮缩放、拖动平移、悬停查看点位。 */
function drawSensorChart() {
  const canvas = $sensorChart;
  if (!canvas) return;
  sensorChartEdges = [];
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
    /* 当前指标取值与映射：dist 单位 um，val 为原始值。 */
    const sampleValue = (sample) => ((sensorMetric === 'val') ? sample.val : sample.dist);
    const yOf = (value) => padT + plotH -
      (Math.min(Math.max(value, domain.min), domain.max) - domain.min) * yScale;
    const visibleCount = endIdx - startIdx + 1;

    ctx.lineWidth = 1;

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
      let prevD = sensorHistory[startIdx].dist;
      let prevVal = sensorHistory[startIdx].val;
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
          edgeD = (prevD + sample.dist) / 2;
          edgeM = (sensorMetric === 'val')
            ? ((prevVal + sample.val) / 2)
            : edgeD;
          edgeTrg = sample.trg;
          edgeVal = sample.val;
          edgeIdx = i;
          hasEdge = true;
          transitions.push({
            x: padL + (edgeT - viewStart) * xScale,
            y: yOf(edgeM),
            t: edgeT,
            dist: edgeD,
            val: edgeVal,
            trg: edgeTrg,
            index: edgeIdx
          });
        }
        prevT = sample.t;
        prevD = sample.dist;
        prevVal = sample.val;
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
            dist: (prevSample.dist + sample.dist) / 2,
            val: sample.val,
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

    if (sensorShowExtrema) {
      /* 只统计当前可见时间窗口内的真实采样点；startIdx 可能包含窗口左侧
       * 一个用于连线的前置点，这里排除掉。 */
      const firstVisible = (sensorHistory[startIdx].t < viewStart) ? (startIdx + 1) : startIdx;
      let minV = Infinity;
      let maxV = -Infinity;
      for (let i = firstVisible; i <= endIdx; i++) {
        const v = sampleValue(sensorHistory[i]);
        if (v < minV) minV = v;
        if (v > maxV) maxV = v;
      }
      if (Number.isFinite(minV)) {
        const isVal = (sensorMetric === 'val');
        const fmt = isVal
          ? (v) => String(Math.round(v))
          : (v) => (v / 1000).toFixed(3);
        const unit = isVal ? '' : ' mm';
        drawSensorExtremaLine(ctx, padL, padT, plotW, plotH, yOf(maxV),
          '#f6ad55', `max ${fmt(maxV)}${unit}`, true);
        drawSensorExtremaLine(ctx, padL, padT, plotW, plotH, yOf(minV),
          '#4fd1c5', `min ${fmt(minV)}${unit}`, false);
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
  const legend = [
    ['● 释放事件', SENSOR_TRANSITION_RELEASE_COLOR],
    ['● 按下事件', SENSOR_TRANSITION_PRESS_COLOR],
    ['■ 释放', SENSOR_RELEASED_COLOR],
    ['■ 按下', SENSOR_PRESSED_COLOR]
  ];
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
$selSensorMetric.addEventListener('change', () => {
  sensorMetric = ($selSensorMetric.value === 'val') ? 'val' : 'dist';
  sensorHover = null;
  sensorUpdateChartTitle();
  drawSensorChart();
});
$chkSensorExtrema.addEventListener('change', () => {
  sensorShowExtrema = $chkSensorExtrema.checked;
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
