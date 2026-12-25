'use strict';


function kcCacheKey(layer, index) {
  return `${layer}:${index}`;
}


let keyboardEmptyText = '连接设备后显示按键布局';

function translateKeyboardEmpty(text) {
  const match = /^未定义 (\d+) 键配列$/.exec(text);
  if (match) return t('未定义 {count} 键配列', { count: match[1] });
  return t(text);
}
const keyboardEmptyEls = new Map();

function keyboardEmptyElement(container) {
  let el = keyboardEmptyEls.get(container);
  if (!el) {
    el = container.parentElement?.querySelector('.keyboard-empty') || null;
    if (el) keyboardEmptyEls.set(container, el);
  }
  return el;
}

/* 按当前配列渲染键盘，返回 key index -> { root, value }。 */
function buildKeyboard(container, onKeyClick) {
  const layout = activeKeyboardLayout;
  container.textContent = '';
  const empty = keyboardEmptyElement(container);
  if (!layout) {
    container.hidden = true;
    if (empty) {
      empty.textContent = translateKeyboardEmpty(keyboardEmptyText);
      empty.hidden = false;
    }
    return new Map();
  }
  container.hidden = false;
  if (empty) empty.hidden = true;

  container.style.gridTemplateColumns =
    `repeat(${layout.units * 4}, calc(var(--u) / 4))`;
  const rowGap = (layout.rows.length > 1) ? (layout.firstRowGap || 0) : 0;
  container.style.gridTemplateRows = (rowGap > 0)
    ? `var(--u) calc(var(--u) * ${rowGap}) repeat(${layout.rows.length - 1}, var(--u))`
    : `repeat(${layout.rows.length}, var(--u))`;
  const keyEls = new Map();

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
      valueEl.textContent = '--';

      keyEl.appendChild(valueEl);
      if (onKeyClick) {
        keyEl.addEventListener('click', () => onKeyClick(index));
      }

      container.appendChild(keyEl);
      keyEls.set(index, { root: keyEl, value: valueEl });
      column += span;
    }
  }
  return keyEls;
}

function renderKeyboard() {
  kcKeyEls.clear();
  for (const [index, el] of buildKeyboard($keyboard, selectKey)) {
    kcKeyEls.set(index, el);
  }
  if (typeof renderAdvKeyboard === 'function') renderAdvKeyboard();
  syncKeycaps();
  syncKeycapSize();
}

/* 1U 取正方形，按当前配列的总宽/行数和卡片可用宽高收敛。 */
const keyboardUnits = new WeakMap();

function fitKeyboardSize(container) {
  const panel = container.parentElement;
  if (!panel) return;
  const style = getComputedStyle(panel);
  let width = panel.clientWidth -
    parseFloat(style.paddingLeft) - parseFloat(style.paddingRight);
  let height = panel.clientHeight -
    parseFloat(style.paddingTop) - parseFloat(style.paddingBottom);
  const gap = parseFloat(style.rowGap || style.gap) || 0;
  for (const child of panel.children) {
    if (child === container || child.hidden) continue;
    const childStyle = getComputedStyle(child);
    if (childStyle.display === 'none') continue;
    height -= child.offsetHeight;
    height -= parseFloat(childStyle.marginTop) || 0;
    height -= parseFloat(childStyle.marginBottom) || 0;
    height -= gap;
  }
  if (width <= 0 || height <= 0) return;

  const layout = activeKeyboardLayout;
  if (!layout || layout.rows.length === 0) return;
  const rowUnits = layout.rows.length + (layout.firstRowGap || 0);
  /* 键盘底色向外扩 0.5U，四周共预留 1U，避免键帽画出卡片。 */
  const unit = Math.min(55, Math.max(16,
    Math.floor(Math.min(width / (layout.units + 1), height / (rowUnits + 1)))));
  if (keyboardUnits.get(container) === unit) return;
  keyboardUnits.set(container, unit);
  container.style.setProperty('--u', `${unit}px`);
}

/* 未连接或无法确定配列时不显示键盘，只保留占位提示。 */
function clearKeyboards(message = '连接设备后显示按键布局') {
  keyboardEmptyText = message;
  activeKeyboardLayout = null;
  kcValues.clear();
  kcSelected.clear();
  paramSelected.clear();
  axisSelected.clear();
  renderKeyboard();
  renderParamKeyboard();
  renderAxisKeyboard();
  renderCalibKeyboard();
  renderGamepadKeyboard();
  if (typeof renderAdvKeyboard === 'function') renderAdvKeyboard();
}

/* 按设备上报的按键数量切换 40%/68%/80% 配列。 */
function applyKeyboardLayout(keyCount) {
  const layout = KEYBOARD_LAYOUTS[keyCount];
  if (!layout) {
    appendLine(tfmt`[KC] 未定义 ${keyCount} 键配列，不显示键盘`, 'warn');
    clearKeyboards(`未定义 ${keyCount} 键配列`);
    return false;
  }
  if (layout === activeKeyboardLayout) return false;

  activeKeyboardLayout = layout;
  kcValues.clear();
  kcSelected.clear();
  paramSelected.clear();
  axisSelected.clear();

  renderKeyboard();
  renderParamKeyboard();
  renderAxisKeyboard();
  renderCalibKeyboard();
  renderGamepadKeyboard();
  if (typeof renderAdvKeyboard === 'function') renderAdvKeyboard();
  appendLine(tfmt`[KC] 键盘配列：${layout.name}（${keyCount} 键）`);
  return true;
}

function syncKeycapSize() {
  for (const keyboard of [$keyboard, $paramKeyboard, $axisKeyboard, $calibKeyboard, $gamepadKeyboard, $advKeyboard]) {
    if (keyboard) fitKeyboardSize(keyboard);
  }
}

/* ------------------------------------------------------------ 快捷多选 */

const KC_QUICK_GROUPS = [
  { name: 'WASD', labels: ['W', 'A', 'S', 'D'] },
  { name: 'QWER', labels: ['Q', 'W', 'E', 'R'] },
  { name: 'ZXCV', labels: ['Z', 'X', 'C', 'V'] },
  { name: '全选', all: true },
  { name: '清空', clear: true }
];

function labelIndices(label) {
  const indices = [];
  if (!activeKeyboardLayout) return indices;
  for (const row of activeKeyboardLayout.rows) {
    for (const [name, index] of row) {
      if ((index !== null) && (name === label)) indices.push(index);
    }
  }
  return indices;
}

function renderQuickSelect() {
  $kcQuickSelect.textContent = '';

  for (const group of KC_QUICK_GROUPS) {
    const btn = document.createElement('button');
    btn.type = 'button';
    btn.className = 'kc-layer';
    btn.textContent = t(group.name);
    btn.addEventListener('click', () => applyQuickGroup(group));
    $kcQuickSelect.appendChild(btn);
  }
}

/* 再次点击同一快捷组可整组取消选择；索引按当前配列实时计算。 */
function applyQuickGroup(group) {
  if (kcBusy || sysBusy || isFirmwareActive()) return;
  if (!activeKeyboardLayout) return;

  if (group.clear) {
    kcSelected.clear();
    syncKeycaps();
    return;
  }

  const indices = group.all
    ? [...kcKeyEls.keys()]
    : group.labels.flatMap(labelIndices);
  const allSelected = indices.length > 0 &&
    indices.every(index => kcSelected.has(index));
  const added = [];
  for (const index of indices) {
    if (allSelected) {
      kcSelected.delete(index);
    } else if (!kcSelected.has(index)) {
      kcSelected.add(index);
      added.push(index);
    }
  }
  syncKeycaps();

  const uncached = added.filter(
    index => !kcValues.has(kcCacheKey(kcLayerIndex, index))
  );
  if (uncached.length > 0) readKeycodes(uncached);
}

/* 参数/轴体页的键盘与按键映射共用同一份当前层键码。 */
function syncSharedKeyboardValues(keyEls) {
  const layer = kcLayerIndex;

  for (const [index, el] of keyEls) {
    const code = kcValues.get(kcCacheKey(layer, index));
    const label = el.root.dataset.label;
    el.value.textContent = code === undefined ? label : kcDescribe(code);
    el.value.classList.add('set');
    el.root.title = code === undefined
      ? tfmt`${label} · 索引 ${index}`
      : tfmt`${label} · 索引 ${index} · 0x${(code >>> 0).toString(16).padStart(8, '0')} · ${kcDescribe(code)}`;
  }
}

function syncKeycaps() {
  const layer = kcLayerIndex;

  for (const [index, el] of kcKeyEls) {
    const code = kcValues.get(kcCacheKey(layer, index));
    const label = el.root.dataset.label;
    const selected = kcSelected.has(index);
    const bound = (typeof advBoundOnKey === 'function') ? advBoundOnKey(index) : null;
    const shown = bound
      ? ((typeof ADV_SHORT_NAMES !== 'undefined' && ADV_SHORT_NAMES[bound.ty]) || 'ADV')
      : (code === undefined ? '--' : kcDescribe(code));
    el.value.textContent = shown;
    el.value.classList.toggle('set', code !== undefined || Boolean(bound));
    el.root.classList.toggle('selected', selected);
    el.root.classList.toggle('adv-bound', Boolean(bound));
    const base = code === undefined
      ? tfmt`${label} · 索引 ${index}（未读取）`
      : tfmt`${label} · 索引 ${index} · 0x${(code >>> 0).toString(16).padStart(8, '0')} · ${kcDescribe(code)}`;
    el.root.title = selected ? tfmt`${base} · 再次点击取消选择` : (bound ? tfmt`${base} · 高级键` : base);
  }

  syncSharedKeyboardValues(paramKeyEls);
  syncSharedKeyboardValues(axisKeyEls);
  syncSharedKeyboardValues(gamepadKeyEls);
  if (typeof advSyncKeyboard === 'function') advSyncKeyboard();
}

function selectKey(index) {
  /* 多选：点击切换选中状态，再次点击已选中的键取消选择。 */
  if (kcSelected.has(index)) {
    kcSelected.delete(index);
    syncKeycaps();
    return;
  }
  kcSelected.add(index);
  syncKeycaps();
  readKeycode(index);
}

/* 按设备协议读取 [start, end] 范围内的键码：查询帧为 {start, end, rsv, rsv}。
   端点较小时按单帧可容纳的条目数自动分片。 */
async function readKeycodeRange(client, layer, start, end) {
  const entrySize = 4;
  const step = ccMaxEntries(client.packetSize, entrySize);

  for (let first = start; first <= end; first += step) {
    const last = Math.min(first + step - 1, end);
    const count = last - first + 1;
    const query = Uint8Array.of(first & 0xff, last & 0xff, 0, 0);

    const payload = await client.readPayload(CC.CMD_KC, CC.KC_GET, count * entrySize, {
      reserve: (layer & 0xff) << 8,
      payload: query,
      label: tfmt`读取键码 Fn${layer} K${first}-${last}`,
      timeoutMs: 3000
    });

    for (let i = 0; i < count; i++) {
      kcValues.set(kcCacheKey(layer, first + i), readLe32(payload, i * entrySize));
    }
  }
}

async function readKeycodes(indices) {
  const unique = [...new Set(indices)].sort((a, b) => a - b);
  if ((unique.length === 0) || kcBusy || sysBusy || isFirmwareActive()) return;
  const layer = kcLayerIndex;
  const target = findCcTarget();
  if (!target) {
    appendLine(t('[KC] 没有找到 CC IN/OUT 端点'), 'err');
    return;
  }

  kcBusy = true;
  refreshControls();
  try {
    await ccCall(target, async client => {
      const start = unique[0];
      const end = unique[unique.length - 1];

      await readKeycodeRange(client, layer, start, end);
      for (const index of unique) {
        const code = kcValues.get(kcCacheKey(layer, index));
        appendLine(
          `[KC] Fn${layer} K${index} = 0x${code.toString(16).padStart(8, '0')} ` +
          `(${kcDescribe(code)})`
        );
      }
      syncKeycaps();
    });
  } catch (error) {
    appendLine(tfmt`[KC] 读取失败：${error.message || error}`, 'err');
  } finally {
    kcBusy = false;
    syncKeycaps();
    refreshControls();
  }
}

function readKeycode(index) {
  return readKeycodes([index]);
}

async function readKeycodeLayer() {
  if (kcBusy || sysBusy || isFirmwareActive()) return;
  const layer = kcLayerIndex;
  const target = findCcTarget();
  if (!target) {
    appendLine(t('[KC] 没有找到 CC IN/OUT 端点'), 'err');
    return;
  }

  const indices = [...kcKeyEls.keys()];
  if (indices.length === 0) return;
  const start = Math.min(...indices);
  const end = Math.max(...indices);

  kcBusy = true;
  refreshControls();
  try {
    await ccCall(target, async client => {
      await readKeycodeRange(client, layer, start, end);
      syncKeycaps();
    });
    appendLine(tfmt`[KC] 已读取 Fn${layer} 全部键码`);
  } catch (error) {
    appendLine(tfmt`[KC] 读取本层失败：${error.message || error}`, 'err');
  } finally {
    kcBusy = false;
    syncKeycaps();
    refreshControls();
  }
}

/* 连接后自动读取当前层的全部键码，已缓存则跳过。 */
function autoReadKeymap() {
  if (!device?.opened || !links.length || sysBusy || isFirmwareActive()) return;
  const layer = kcLayerIndex;
  if (kcValues.has(kcCacheKey(layer, 0))) return;
  readKeycodeLayer();
}

/* 设置帧为 {start, end, kc_t}，同一个键码应用到整个范围。 */
async function writeKeycodeRange(client, layer, start, end, code) {
  const payload = new Uint8Array(2 + 4);
  payload[0] = start & 0xff;
  payload[1] = end & 0xff;
  writeLe32(payload, 2, code);

  await client.statusRequest(CC.CMD_KC, CC.KC_SET, {
    reserve: (layer & 0xff) << 8,
    payload,
    label: tfmt`写入键码 Fn${layer} K${start}-${end}`,
    timeoutMs: 3000
  });
}

/* 把选中的键码写到当前所有选中的按键上。 */
async function assignKeycode(code, label) {
  if (kcBusy || sysBusy || isFirmwareActive()) return;
  const layer = kcLayerIndex;
  const indices = [...kcSelected].sort((a, b) => a - b);
  if (indices.length === 0) {
    appendLine(t('[KC] 请先在键盘上点选按键（可多选），再选择键码'), 'warn');
    return;
  }

  /* 连续按键合并成一帧，未选中的按键不会被覆盖。 */
  const runs = [];
  for (const index of indices) {
    const last = runs[runs.length - 1];
    if (last && (last.end + 1 === index)) last.end = index;
    else runs.push({ start: index, end: index });
  }

  kcBusy = true;
  refreshControls();
  try {
    const target = findCcTarget();
    if (!target) throw new Error(t('没有找到 CC IN/OUT 端点'));

    await ccCall(target, async client => {
      for (const run of runs) {
        await writeKeycodeRange(client, layer, run.start, run.end, code);
      }
      for (const index of indices) {
        kcValues.set(kcCacheKey(layer, index), code);
      }
    });

    appendLine(
      tfmt`[KC] ${indices.length} 个按键 <= ${label} 0x` +
      `${code.toString(16).padStart(8, '0')} (${kcDescribe(code)})`
    );
  } catch (error) {
    appendLine(tfmt`[KC] 写入失败：${error.message || error}`, 'err');
  } finally {
    kcBusy = false;
    syncKeycaps();
    refreshControls();
  }
}

