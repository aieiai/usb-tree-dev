'use strict';

/* ------------------------------------------------------------ 按键轴体 */

const AXIS_NAMES = {
  0: 'BB',
  1: 'GDL',
  2: 'TTC'
};

const AXIS_TABS = [
  { id: 'list', name: '轴体列表' },
  { id: 'set', name: '轴体设置' }
];

let axisSupport = [];
let axisKeyEls = new Map();
let axisTab = AXIS_TABS[0];
let axisWriting = false;
let axisWritePending = false;
let axisReadTimer = 0;
const axisSelected = new Set();
const axisValues = new Map();

function axisReady() {
  return !kcBusy && !sysBusy && ccQueryPromise === null &&
    !isFirmwareActive() && Boolean(device?.opened);
}

function axisLabel(type) {
  return AXIS_NAMES[type] || tfmt`轴体 ${type}`;
}

function setAxisState(text, className = '') {
  $axisState.textContent = text;
  $axisState.className = className ? `hint ${className}` : 'hint';
}

function applyAxisTab() {
  $axisListPanel.hidden = axisTab.id !== 'list';
  $axisSetPanel.hidden = axisTab.id !== 'set';
}

function renderAxisTabs() {
  $axisTabs.textContent = '';
  for (const tab of AXIS_TABS) {
    const btn = document.createElement('button');
    btn.type = 'button';
    btn.className = `picker-tab${tab.id === axisTab.id ? ' active' : ''}`;
    btn.textContent = t(tab.name);
    btn.addEventListener('click', () => {
      if (kcBusy || sysBusy || isFirmwareActive()) return;
      axisTab = tab;
      renderAxisTabs();
      refreshControls();
      if ((axisSupport.length === 0) && axisReady()) {
        readAxisSupportList();
      }
    });
    $axisTabs.appendChild(btn);
  }
  applyAxisTab();
}

function renderAxisOptions() {
  $axisValue.textContent = '';
  for (const type of axisSupport) {
    const option = document.createElement('option');
    option.value = String(type);
    option.textContent = axisLabel(type);
    $axisValue.appendChild(option);
  }
  const text = axisSupport.length
    ? t('支持 {list}', { list: axisSupport.map(axisLabel).join(' / ') })
    : t('支持列表 --');
  $axisSupport.textContent = text;
  $axisListText.textContent = text;
}

function renderAxisKeyboard() {
  axisKeyEls = buildKeyboard($axisKeyboard, toggleAxisKey);
  syncKeycaps();
  syncAxisSelection();
}

function syncAxisSelection() {
  for (const [index, el] of axisKeyEls) {
    el.root.classList.toggle('selected', axisSelected.has(index));
  }
  $axisSelection.textContent = t('已选择 {n} 个键位', { n: axisSelected.size });
  refreshControls();
}

function toggleAxisKey(index) {
  if (kcBusy || sysBusy || isFirmwareActive()) return;
  if (axisSelected.has(index)) axisSelected.delete(index);
  else axisSelected.add(index);
  syncAxisSelection();
  setAxisState(axisSelected.size
    ? tfmt`已选择 ${axisSelected.size} 个键位`
    : t('请选择要设置轴体的按键。'));

  if ((axisSelected.size > 0) && (axisSupport.length === 0) &&
      !kcBusy && axisReady()) {
    readAxisSupportList();
  }
  scheduleAxisTypeRead();
}

function selectAllAxisKeys() {
  if (kcBusy || sysBusy || isFirmwareActive()) return;
  axisSelected.clear();
  for (const index of axisKeyEls.keys()) axisSelected.add(index);
  syncAxisSelection();
  setAxisState(tfmt`已选择 ${axisSelected.size} 个键位`);
  scheduleAxisTypeRead();
}

function clearAxisSelection() {
  if (kcBusy || sysBusy || isFirmwareActive()) return;
  if (axisReadTimer) {
    clearTimeout(axisReadTimer);
    axisReadTimer = 0;
  }
  axisSelected.clear();
  syncAxisSelection();
  setAxisState(t('请选择要设置轴体的按键。'));
}

/* 选择变化后稍等再读，避免连续点选时反复占用 CC 通道。 */
function scheduleAxisTypeRead() {
  if (axisReadTimer) {
    clearTimeout(axisReadTimer);
    axisReadTimer = 0;
  }
  if (axisSelected.size === 0) return;
  axisReadTimer = setTimeout(() => {
    axisReadTimer = 0;
    if (axisSelected.size > 0 && axisReady()) readAxisTypes();
  }, 250);
}

async function fetchAxisSupport(client) {
  const payload = await client.readPayload(CC.CMD_AXIS, CC.AXIS_LIST, 1, {
    label: t('轴体支持列表'),
    timeoutMs: 3000
  });
  axisSupport = [...payload];
  renderAxisOptions();
  appendLine(tfmt`[AXIS] 支持 ${axisSupport.map(axisLabel).join(', ')}`);
}

async function readAxisSupportList() {
  if (!axisReady()) {
    setAxisState(t('请先连接设备。'), 'warn');
    return;
  }
  const target = findCcTarget();
  if (!target) {
    setAxisState(t('没有找到 CC IN/OUT 端点。'), 'err');
    return;
  }

  kcBusy = true;
  refreshControls();
  setAxisState(t('读取支持列表...'));
  try {
    await ccCall(target, client => fetchAxisSupport(client));
    setAxisState(t('支持列表已读取'));
    refreshControls();
  } catch (error) {
    setAxisState(tfmt`读取失败：${error.message || error}`, 'err');
    appendLine(tfmt`[AXIS] 支持列表读取失败：${error.message || error}`, 'err');
  } finally {
    kcBusy = false;
    refreshControls();
    if (axisSelected.size > 0) scheduleAxisTypeRead();
  }
}

/* 读取选中键所在连续区间的轴体类型：查询帧为 {start, end, rsv, rsv}，每键 4 字节。 */
async function readAxisTypes() {
  if (!axisReady()) {
    setAxisState(t('请先连接设备。'), 'warn');
    return;
  }
  if (axisSelected.size === 0) {
    setAxisState(t('请先在键盘上选择按键。'), 'warn');
    return;
  }
  const target = findCcTarget();
  if (!target) {
    setAxisState(t('没有找到 CC IN/OUT 端点。'), 'err');
    return;
  }

  const indices = [...axisSelected].sort((a, b) => a - b);
  const start = indices[0];
  const end = indices[indices.length - 1];

  kcBusy = true;
  refreshControls();
  setAxisState(t('读取轴体...'));
  try {
    await ccCall(target, async client => {
      const entrySize = 4;
      const step = ccMaxEntries(client.packetSize, entrySize);
      for (let first = start; first <= end; first += step) {
        const last = Math.min(first + step - 1, end);
        const count = last - first + 1;
        const payload = await client.readPayload(CC.CMD_AXIS, CC.AXIS_GET, count * entrySize, {
          payload: Uint8Array.of(first & 0xff, last & 0xff, 0, 0),
          label: tfmt`读取轴体 K${first}-${last}`,
          timeoutMs: 3000
        });
        for (let i = 0; i < count; i++) {
          axisValues.set(first + i, readLe32(payload, i * entrySize));
        }
      }
    });

    const text = indices
      .map(index => `K${index}=${axisLabel(axisValues.get(index))}`)
      .join(' · ');
    setAxisState(text);
    appendLine(`[AXIS] ${text}`);
  } catch (error) {
    setAxisState(tfmt`读取失败：${error.message || error}`, 'err');
    appendLine(tfmt`[AXIS] 轴体读取失败：${error.message || error}`, 'err');
  } finally {
    kcBusy = false;
    refreshControls();
  }
}

async function writeAxisToSelection() {
  if (axisWriting) {
    axisWritePending = true;
    return;
  }
  if (!axisReady()) {
    setAxisState(t('请先连接设备。'), 'warn');
    return;
  }
  if (axisSelected.size === 0) {
    setAxisState(t('请先在键盘上选择按键。'), 'warn');
    return;
  }
  if (axisSupport.length === 0) {
    setAxisState(t('请先读取支持列表。'), 'warn');
    return;
  }
  const target = findCcTarget();
  if (!target) {
    setAxisState(t('没有找到 CC IN/OUT 端点。'), 'err');
    return;
  }

  const axis = Number($axisValue.value);
  const indices = [...axisSelected].sort((a, b) => a - b);
  const runs = groupKeyRuns(indices);

  axisWriting = true;
  kcBusy = true;
  refreshControls();
  setAxisState(tfmt`写入${axisLabel(axis)}...`);
  try {
    await ccCall(target, async client => {
      for (const run of runs) {
        const payload = new Uint8Array(2 + 4);
        payload[0] = run.start;
        payload[1] = run.end;
        writeLe32(payload, 2, axis);
        await client.statusRequest(CC.CMD_AXIS, CC.AXIS_SET, {
          payload,
          label: tfmt`写入轴体 K${run.start}-${run.end}`,
          timeoutMs: 3000
        });
      }
      for (const index of indices) axisValues.set(index, axis);
    });

    setAxisState(tfmt`${axisLabel(axis)} 已写入 ${indices.length} 个键位`);
    appendLine(tfmt`[AXIS] ${axisLabel(axis)} 已写入 ${indices.length} 个键位`);
  } catch (error) {
    setAxisState(tfmt`写入失败：${error.message || error}`, 'err');
    appendLine(tfmt`[AXIS] 写入失败：${error.message || error}`, 'err');
  } finally {
    axisWriting = false;
    kcBusy = false;
    refreshControls();
    if (axisWritePending) {
      axisWritePending = false;
      writeAxisToSelection();
    }
  }
}
