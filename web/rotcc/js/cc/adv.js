'use strict';

/* ------------------------------------------------------------ 高级键参数 */

const ADV_TYPE_NAMES = [
  'COMBO 组合键', 'SHORTCUT 快捷键', 'REPLACE 替换',
  'MACRO 宏', 'MT 长按点按', 'TGL 切换',
  'SOCD 方向净化', 'RS 快速切换', 'DKS 动态按键',
];

const ADV_SHORT_NAMES = ['COMBO', 'SHORTCUT', 'REPLACE', 'MACRO', 'MT', 'TGL', 'SOCD', 'RS', 'DKS'];

/* SOCD/RS 双键判定模式，顺序与固件 ADV_SOCD_MD_* 一致。 */
const ADV_SOCD_MODE_NAMES = ['后输入优先', '按键1优先', '按键2优先', '中立'];

/* 系统复位 0x00/0x04 的高级键类型位：顺序对应 ADV_COMBO..ADV_DKS。
 * MT 使用原有的 bit_adv_mt (0x4)，其余类型从 bit3 开始。 */
const ADV_RESET_OPTIONS = [0x8, 0x10, 0x20, 0x40, 0x4, 0x80, 0x100, 0x200, 0x400];
const ADV_RESET_ALL_OPTIONS = 0x7fc; /* bit_adv_mt + bit3..bit10 */

const $advList = document.getElementById('advList');
const $advListInfo = document.getElementById('advListInfo');
const $advSlotLabel = document.getElementById('advSlotLabel');
const $btnAdvNew = document.getElementById('btnAdvNew');
const $btnAdvDelete = document.getElementById('btnAdvDelete');
const $advInfo = document.getElementById('advInfo');
const $advGlobalInfo = document.getElementById('advGlobalInfo');
const $advIdx = document.getElementById('advIdx');
const $advType = document.getElementById('advType');
const $advFlags = document.getElementById('advFlags');
const $advTerm = document.getElementById('advTerm');
const $advFields = document.getElementById('advFields');
const $advState = document.getElementById('advState');
const $advMask = document.getElementById('advMask');
const $advComboTerm = document.getElementById('advComboTerm');
const $advTapHold = document.getElementById('advTapHold');
const $advSteps = document.getElementById('advSteps');
const $advResetType = document.getElementById('advResetType');
const $btnAdvResetType = document.getElementById('btnAdvResetType');
const $advStepInfo = document.getElementById('advStepInfo');
const $advStepStart = document.getElementById('advStepStart');
const $advStepCount = document.getElementById('advStepCount');
const $btnAdvInfo = document.getElementById('btnAdvInfo');
const $btnAdvRead = document.getElementById('btnAdvRead');
const $btnAdvSave = document.getElementById('btnAdvSave');
const $btnAdvCommit = document.getElementById('btnAdvCommit');
const $btnAdvReset = document.getElementById('btnAdvReset');
const $btnAdvMtDemo = document.getElementById('btnAdvMtDemo');
const $btnAdvComboDemo = document.getElementById('btnAdvComboDemo');
const $btnAdvConfigSave = document.getElementById('btnAdvConfigSave');
const $btnAdvStepsRead = document.getElementById('btnAdvStepsRead');
const $btnAdvStepsSave = document.getElementById('btnAdvStepsSave');

let advBusy = false;
let advInfoCache = null;
let advDefsCache = [];
let advDefsLoading = false;
let advDefsLoaded = false;

function advSetState(text, className = '') {
  if (!$advState) return;
  $advState.textContent = text;
  $advState.className = className ? `hint ${className}` : 'hint';
}

function advNumber(value, min, max, fallback = 0) {
  const parsed = Number(value);
  if (!Number.isFinite(parsed)) return fallback;
  return Math.min(max, Math.max(min, Math.round(parsed)));
}

function advParseUsage(text) {
  const raw = String(text || '').trim();
  if (!raw) return 0;
  const value = raw.toLowerCase().startsWith('0x')
    ? Number.parseInt(raw.slice(2), 16)
    : Number.parseInt(raw, 16);
  return Number.isFinite(value) ? (value & 0xff) : 0;
}

function advKc(usage) {
  return ((usage & 0xff) << 24) >>> 0;
}

function advFormatKc(code) {
  return `0x${(((code >>> 24) & 0xff)).toString(16).padStart(2, '0')}`;
}

function advDecodeDef(buf) {
  const item = {
    ty: buf[0],
    flags: buf[1],
    term: readLe16(buf, 2),
  };

  if (item.ty === 0) {
    const n = Math.min(buf[4], 4);
    const outN = Math.min(buf[9], 4);
    item.keys = [];
    item.out = [];
    for (let i = 0; i < n; i++) item.keys.push(buf[5 + i]);
    for (let i = 0; i < outN; i++) item.out.push(readLe32(buf, 12 + i * 4));
  } else if (item.ty === 1) {
    const n = Math.min(buf[4], 4);
    item.keys = [];
    for (let i = 0; i < n; i++) item.keys.push(readLe32(buf, 8 + i * 4));
  } else if (item.ty === 2) {
    item.target = readLe32(buf, 4);
  } else if (item.ty === 3) {
    item.off = readLe16(buf, 4);
    item.n = readLe16(buf, 6);
  } else if (item.ty === 4) {
    item.tap = readLe32(buf, 4);
    item.hold = readLe32(buf, 8);
  } else if (item.ty === 5) {
    item.code = readLe32(buf, 4);
  } else if (item.ty === 6 || item.ty === 7) {
    const n = Math.min(buf[4], 2);
    item.keys = [];
    for (let i = 0; i < n; i++) item.keys.push(buf[5 + i]);
    item.md = buf[7];
  }
  return item;
}

function advDefSummary(item) {
  switch (item.ty) {
    case 0:
      return `${(item.keys || []).join('+')} → ${(item.out || []).map(advFormatKc).join('+')}`;
    case 1:
      return (item.keys || []).map(advFormatKc).join('+');
    case 2:
      return `→ ${advFormatKc(item.target || 0)}`;
    case 3:
      return `步骤 ${item.off}..${item.off + item.n - 1}`;
    case 4:
      return `${advFormatKc(item.tap || 0)} / ${advFormatKc(item.hold || 0)}`;
    case 5:
      return advFormatKc(item.code || 0);
    case 6:
    case 7:
      return `${(item.keys || []).join('+')} · ${ADV_SOCD_MODE_NAMES[item.md] || item.md}`;
    default:
      return '未实现';
  }
}

function advBuildLabels() {
  const counters = new Array(ADV_SHORT_NAMES.length).fill(0);
  for (const item of advDefsCache) {
    const ordinal = counters[item.ty] || 0;
    counters[item.ty] = ordinal + 1;
    item.label = `${ADV_SHORT_NAMES[item.ty] || 'ADV'}${ordinal}`;
  }
}

function advUpdateSlotLabel() {
  if (!advInfoCache || advInfoCache.defCnt === 0) {
    $advSlotLabel.textContent = '未选择';
    return;
  }
  const slot = Number($advIdx.value);
  const item = advDefsCache.find(entry => entry.slot === slot);
  if (item) {
    $advSlotLabel.textContent = `当前：${item.label}（槽位 ${slot}）`;
  } else if (advInfoCache && slot >= advInfoCache.defCnt) {
    $advSlotLabel.textContent = `新建：槽位 ${slot}（未保存）`;
  } else {
    $advSlotLabel.textContent = `当前：槽位 ${slot}`;
  }
}

function advRenderList() {
  if (!$advList) return;
  $advList.textContent = '';
  $advListInfo.textContent = `${advDefsCache.length} 个`;

  if (advDefsCache.length === 0) {
    const hint = document.createElement('div');
    hint.className = 'hint';
    if (!device?.opened) hint.textContent = '连接设备后读取已创建的高级键。';
    else if (advDefsLoading) hint.textContent = '正在读取...';
    else if (advDefsLoaded) hint.textContent = '尚未创建高级键，点“新建高级键”开始。';
    else hint.textContent = '正在读取...';
    $advList.appendChild(hint);
    return;
  }

  const current = Number($advIdx.value);
  for (const item of advDefsCache) {
    const btn = document.createElement('button');
    btn.type = 'button';
    btn.className = `adv-item${item.slot === current ? ' selected' : ''}`;
    btn.textContent = `${item.label}  ${advDefSummary(item)}`;
    btn.title = `槽位 ${item.slot} · ${ADV_TYPE_NAMES[item.ty] || 'ADV'}`;
    btn.addEventListener('click', () => advSelectSlot(item.slot));
    $advList.appendChild(btn);
  }
}

function advSelectSlot(slot) {
  if (advBusy) return;
  $advIdx.value = String(slot);
  advUpdateSlotLabel();
  advRenderList();
  advReadDef();
}

function advNewDef() {
  if (advBusy) return;
  if (!advInfoCache) {
    advSetState('请先读取高级键信息。', 'err');
    return;
  }
  const slot = advInfoCache.defCnt;
  if (slot >= advInfoCache.defMax) {
    advSetState('高级键槽位已用完。', 'err');
    return;
  }

  $advIdx.value = String(slot);
  $advType.value = '0';
  $advFlags.value = '0';
  $advTerm.value = '0';
  document.getElementById('advComboKeys').value = '1,2';
  document.getElementById('advComboOut').value = '0x29';
  document.getElementById('advChord').value = '0xE0,0x06';
  document.getElementById('advReplace').value = '0x05';
  document.getElementById('advMacroOff').value = '0';
  document.getElementById('advMacroN').value = '1';
  document.getElementById('advMtTap').value = '0x04';
  document.getElementById('advMtHold').value = '0xE1';
  document.getElementById('advTglCode').value = '0x04';
  document.getElementById('advSocdK1').value = '0';
  document.getElementById('advSocdK2').value = '1';
  document.getElementById('advSocdMd').value = '0';
  document.getElementById('advRsK1').value = '0';
  document.getElementById('advRsK2').value = '1';
  document.getElementById('advRsMd').value = '0';
  advRenderFields();
  advUpdateSlotLabel();
  $advSlotLabel.textContent = `新建：槽位 ${slot}（未保存）`;
  advRenderList();
  advSetState(`已新建槽位 ${slot}，编辑后点“保存并提交”。`);
  advRefreshControls();
}

function advParseKcList(text, min, max) {
  const parts = String(text || '').split(/[\s,;]+/).filter(Boolean);
  if (parts.length < min || parts.length > max) {
    throw new Error(`需要 ${min}~${max} 个键码，当前 ${parts.length} 个`);
  }
  return parts.map(advParseUsage);
}

function advParseKeyList(text, min, max) {
  const parts = String(text || '').split(/[\s,;]+/).filter(Boolean);
  if (parts.length < min || parts.length > max) {
    throw new Error(`需要 ${min}~${max} 个物理键索引，当前 ${parts.length} 个`);
  }
  return parts.map(part => {
    const value = Number.parseInt(part, 10);
    if (!Number.isFinite(value) || value < 0 || value > 255) {
      throw new Error(`物理键索引无效：${part}`);
    }
    return value;
  });
}

function advRenderFields() {
  const type = advNumber($advType.value, 0, ADV_TYPE_NAMES.length - 1, 0);
  for (const row of $advFields.querySelectorAll('[data-adv]')) {
    const types = row.dataset.adv.split(',').map(Number);
    row.style.display = types.includes(type) ? '' : 'none';
  }
}

function advRenderMask(mask) {
  $advMask.textContent = '';
  for (let index = 0; index < ADV_TYPE_NAMES.length; index++) {
    const label = document.createElement('label');
    const input = document.createElement('input');
    input.type = 'checkbox';
    input.dataset.advMask = String(index);
    input.checked = (mask & (1 << index)) !== 0;
    label.appendChild(input);
    label.append(` ${ADV_TYPE_NAMES[index]}`);
    $advMask.appendChild(label);
  }
}

function advSerializeDef() {
  const type = advNumber($advType.value, 0, ADV_TYPE_NAMES.length - 1, 0);
  if (type > 7) {
    throw new Error('DKS 尚未实现，请选择 COMBO/SHORTCUT/REPLACE/MACRO/MT/TGL/SOCD/RS');
  }
  const flags = advNumber($advFlags.value, 0, 255, 0);
  const term = advNumber($advTerm.value, 0, 1000, 0);
  const buf = new Uint8Array(CC.ADV_DEF_WIRE_LEN);
  buf[0] = type;
  buf[1] = flags;
  writeLe16(buf, 2, term);

  if (type === 0) {
    const keys = advParseKeyList(document.getElementById('advComboKeys').value, 2, 4);
    const out = advParseKcList(document.getElementById('advComboOut').value, 1, 4);
    buf[4] = keys.length;
    for (let i = 0; i < keys.length; i++) buf[5 + i] = keys[i];
    buf[9] = out.length;
    for (let i = 0; i < out.length; i++) writeLe32(buf, 12 + i * 4, advKc(out[i]));
  } else if (type === 1) {
    const keys = advParseKcList(document.getElementById('advChord').value, 1, 4);
    buf[4] = keys.length;
    for (let i = 0; i < keys.length; i++) writeLe32(buf, 8 + i * 4, advKc(keys[i]));
  } else if (type === 2) {
    const target = advParseKcList(document.getElementById('advReplace').value, 1, 1)[0];
    writeLe32(buf, 4, advKc(target));
  } else if (type === 3) {
    const off = advNumber(document.getElementById('advMacroOff').value, 0, 255, 0);
    const count = advNumber(document.getElementById('advMacroN').value, 1, 256, 1);
    writeLe16(buf, 4, off);
    writeLe16(buf, 6, count);
  } else if (type === 4) {
    const tap = advParseKcList(document.getElementById('advMtTap').value, 1, 1)[0];
    const hold = advParseKcList(document.getElementById('advMtHold').value, 1, 1)[0];
    writeLe32(buf, 4, advKc(tap));
    writeLe32(buf, 8, advKc(hold));
  } else if (type === 5) {
    const code = advParseKcList(document.getElementById('advTglCode').value, 1, 1)[0];
    writeLe32(buf, 4, advKc(code));
  } else if (type === 6 || type === 7) {
    const k1 = advNumber(document.getElementById(type === 6 ? 'advSocdK1' : 'advRsK1').value, 0, 255, 0);
    const k2 = advNumber(document.getElementById(type === 6 ? 'advSocdK2' : 'advRsK2').value, 0, 255, 1);
    const md = advNumber(document.getElementById(type === 6 ? 'advSocdMd' : 'advRsMd').value, 0, 3, 0);
    if (k1 === k2) {
      throw new Error('两个物理键索引不能相同');
    }
    buf[4] = 2;
    buf[5] = k1;
    buf[6] = k2;
    buf[7] = md;
  }
  return buf;
}

function advApplyDef(idx, buf) {
  const type = buf[0];
  $advIdx.value = String(idx);
  $advType.value = String(type);
  $advFlags.value = String(buf[1]);
  $advTerm.value = String(readLe16(buf, 2));

  if (type === 0) {
    const n = buf[4];
    const keys = [];
    for (let i = 0; i < n && i < 4; i++) keys.push(String(buf[5 + i]));
    const outN = buf[9];
    const out = [];
    for (let i = 0; i < outN && i < 4; i++) out.push(advFormatKc(readLe32(buf, 12 + i * 4)));
    document.getElementById('advComboKeys').value = keys.join(',');
    document.getElementById('advComboOut').value = out.join(',');
  } else if (type === 1) {
    const n = buf[4];
    const keys = [];
    for (let i = 0; i < n && i < 4; i++) keys.push(advFormatKc(readLe32(buf, 8 + i * 4)));
    document.getElementById('advChord').value = keys.join(',');
  } else if (type === 2) {
    document.getElementById('advReplace').value = advFormatKc(readLe32(buf, 4));
  } else if (type === 3) {
    document.getElementById('advMacroOff').value = String(readLe16(buf, 4));
    document.getElementById('advMacroN').value = String(readLe16(buf, 6));
  } else if (type === 4) {
    document.getElementById('advMtTap').value = advFormatKc(readLe32(buf, 4));
    document.getElementById('advMtHold').value = advFormatKc(readLe32(buf, 8));
  } else if (type === 5) {
    document.getElementById('advTglCode').value = advFormatKc(readLe32(buf, 4));
  } else if (type === 6 || type === 7) {
    document.getElementById(type === 6 ? 'advSocdK1' : 'advRsK1').value = String(buf[5]);
    document.getElementById(type === 6 ? 'advSocdK2' : 'advRsK2').value = String(buf[6]);
    document.getElementById(type === 6 ? 'advSocdMd' : 'advRsMd').value = String(buf[7]);
  }
  advRenderFields();
  advUpdateSlotLabel();
  advRenderList();
}

async function advReadInfo(force = false) {
  if (advBusy && !force) {
    return;
  }
  const target = findCcTarget();
  if (!target) {
    advSetState('没有找到 CC IN/OUT 端点。', 'err');
    return;
  }
  advBusy = true;
  advRefreshControls();
  advSetState('正在读取高级键信息...');
  try {
    const data = await ccCall(target, client => client.readPayload(
      CC.CMD_ADV, CC.ADV_INFO, CC.ADV_INFO_LEN, { label: '高级键信息' }
    ));
    advInfoCache = {
      version: readLe16(data, 0),
      defMax: data[2],
      defCnt: data[3],
      stepMax: readLe16(data, 4),
      stepCnt: readLe16(data, 6),
      mask: readLe32(data, 8),
      comboTerm: readLe16(data, 12),
      tapHold: readLe16(data, 14),
    };
    $advInfo.textContent =
      `v${advInfoCache.version} · 定义 ${advInfoCache.defCnt}/${advInfoCache.defMax}` +
      ` · 步骤 ${advInfoCache.stepCnt}/${advInfoCache.stepMax}`;
    $advGlobalInfo.textContent =
      `mask=0x${advInfoCache.mask.toString(16).padStart(2, '0')}`;
    $advIdx.max = String(Math.max(0, advInfoCache.defMax - 1));
    $advStepStart.max = String(Math.max(0, advInfoCache.stepMax - 1));
    $advComboTerm.value = String(advInfoCache.comboTerm);
    $advTapHold.value = String(advInfoCache.tapHold);
    advRenderMask(advInfoCache.mask);
    advSetState('信息已读取；可新建或点击列表修改已有高级键。');
  } catch (error) {
    advSetState(`读取失败：${error.message || error}`, 'err');
  } finally {
    advBusy = false;
    advRefreshControls();
  }
}

async function advLoadDefs() {
  if (advDefsLoading || advBusy) {
    return;
  }
  if (!advInfoCache) {
    await advReadInfo();
  }
  if (!advInfoCache) {
    return;
  }
  const target = findCcTarget();
  if (!target) {
    advSetState('没有找到 CC IN/OUT 端点。', 'err');
    return;
  }

  advDefsLoading = true;
  advBusy = true;
  advRefreshControls();
  advSetState('正在读取已创建的高级键...');
  try {
    const count = advInfoCache.defCnt;
    const defs = [];
    if (count > 0) {
      await ccCall(target, async client => {
        const chunk = 12;
        for (let start = 0; start < count; start += chunk) {
          const n = Math.min(chunk, count - start);
          const payload = new Uint8Array(4);
          payload[0] = start;
          payload[1] = n;
          const data = await client.readPayload(
            CC.CMD_ADV, CC.ADV_DEF_LIST, n * CC.ADV_DEF_WIRE_LEN,
            { payload, label: `读取高级键 ${start}..${start + n - 1}` }
          );
          for (let i = 0; i < n; i++) {
            const item = advDecodeDef(data.subarray(
              i * CC.ADV_DEF_WIRE_LEN,
              (i + 1) * CC.ADV_DEF_WIRE_LEN
            ));
            item.slot = start + i;
            defs.push(item);
          }
        }
      });
    }
    advDefsCache = defs;
    advBuildLabels();
    advDefsLoaded = true;
    advRenderList();
    advUpdateSlotLabel();
    if (typeof renderPicker === 'function') {
      renderPicker();
    }
    advSetState(`已读取 ${defs.length} 个高级键。可点击列表修改。`);
  } catch (error) {
    advDefsCache = [];
    advDefsLoaded = false;
    advRenderList();
    advSetState(`读取高级键列表失败：${error.message || error}`, 'err');
  } finally {
    advDefsLoading = false;
    advBusy = false;
    advRefreshControls();
  }
}

async function advRefreshAll() {
  await advReadInfo();
  if (advInfoCache) {
    await advLoadDefs();
  }
}

async function advRefreshAfterWrite() {
  advBusy = false;
  await advRefreshAll();
}

function renderAdvPicker(wrap) {
  wrap.textContent = '';
  if (advDefsCache.length === 0) {
    const hint = document.createElement('span');
    hint.className = 'muted';
    if (!device?.opened) {
      hint.textContent = '连接设备后显示已创建的高级键';
    } else if (advDefsLoaded) {
      hint.textContent = '尚未创建高级键，请到“高级键”页新建';
    } else {
      hint.textContent = '正在读取高级键...';
    }
    wrap.appendChild(hint);
    if (device?.opened && !advDefsLoaded && !advDefsLoading && !advBusy) {
      advLoadDefs();
    }
    return;
  }

  for (const item of advDefsCache) {
    if (item.ty >= 6) {
      /* SOCD/RS 由定义里的两个物理键直接生效，DKS 尚未实现，均不能作为键码映射。 */
      continue;
    }
    const btn = document.createElement('button');
    btn.className = 'pick-key';
    btn.textContent = item.label;
    btn.title = `${item.label} · ${advDefSummary(item)} · 槽位 ${item.slot}`;
    btn.addEventListener('click', () => {
      assignKeycode(KC_BUILDERS.ADV(item.ty, item.slot), item.label);
    });
    wrap.appendChild(btn);
  }
}

async function advReadDef() {
  const target = findCcTarget();
  if (!target) {
    advSetState('没有找到 CC IN/OUT 端点。', 'err');
    return;
  }
  const idx = advNumber($advIdx.value, 0, (advInfoCache?.defMax ?? 64) - 1, 0);
  const payload = new Uint8Array(4);
  payload[0] = idx;

  advBusy = true;
  advRefreshControls();
  advSetState(`正在读取槽位 ${idx}...`);
  try {
    const data = await ccCall(target, client => client.readPayload(
      CC.CMD_ADV, CC.ADV_DEF_GET, CC.ADV_DEF_WIRE_LEN,
      { payload, label: `读取高级键槽位 ${idx}` }
    ));
    advApplyDef(idx, data);
    advSetState(`槽位 ${idx} 已读取，可直接修改后保存。`);
  } catch (error) {
    advSetState(`读取槽位失败：${error.message || error}`, 'err');
  } finally {
    advBusy = false;
    advRefreshControls();
  }
}

async function advSaveDef() {
  const target = findCcTarget();
  if (!target) {
    advSetState('没有找到 CC IN/OUT 端点。', 'err');
    return;
  }
  const idx = advNumber($advIdx.value, 0, (advInfoCache?.defMax ?? 64) - 1, 0);
  let def;
  try {
    def = advSerializeDef();
  } catch (error) {
    advSetState(error.message || String(error), 'err');
    return;
  }
  const payload = new Uint8Array(4 + CC.ADV_DEF_WIRE_LEN);
  payload[0] = idx;
  payload.set(def, 4);

  advBusy = true;
  advRefreshControls();
  advSetState(`正在保存槽位 ${idx} 并提交...`);
  try {
    await ccCall(target, async client => {
      await client.statusRequest(CC.CMD_ADV, CC.ADV_DEF_SET, {
        payload,
        label: `保存高级键槽位 ${idx}`,
      });
      await client.statusRequest(CC.CMD_ADV, CC.ADV_COMMIT, {
        label: '提交高级键参数',
      });
    });
    advSetState(`槽位 ${idx} 已保存并提交。`);
    await advRefreshAfterWrite();
  } catch (error) {
    advSetState(`保存失败：${error.message || error}`, 'err');
  } finally {
    advBusy = false;
    advRefreshControls();
  }
}

/* 类型恢复会改键位映射，清当前层缓存并重读。 */
function advInvalidateKeymap() {
  if (typeof kcValues !== 'undefined' && typeof autoReadKeymap === 'function') {
    kcValues.clear();
    if (typeof syncKeycaps === 'function') syncKeycaps();
    autoReadKeymap();
  }
}

async function advDeleteDef() {
  if (advBusy) return;
  const target = findCcTarget();
  if (!target) {
    advSetState('没有找到 CC IN/OUT 端点。', 'err');
    return;
  }
  const slot = Number($advIdx.value);
  const item = advDefsCache.find(entry => entry.slot === slot);
  if (!item) {
    advSetState('请先在列表中选择要删除的高级键。', 'err');
    return;
  }
  if (!window.confirm(
    `删除 ${item.label}？\n映射到它的按键会被清空，后面的高级键和映射会自动前移。`
  )) {
    return;
  }

  const payload = new Uint8Array(4);
  payload[0] = slot;
  advBusy = true;
  advRefreshControls();
  advSetState(`正在删除 ${item.label}...`);
  try {
    await ccCall(target, client => client.statusRequest(
      CC.CMD_ADV, CC.ADV_DEF_DEL,
      { payload, label: `删除高级键 ${item.label}` }
    ));

    const newCount = Math.max(0, (advInfoCache?.defCnt ?? 1) - 1);
    if (slot >= newCount) {
      $advIdx.value = String(Math.max(0, newCount - 1));
    }
    advBusy = false;
    await advRefreshAll();

    /* 删除会同时改键位映射，清掉前端键码缓存并重读当前层。 */
    advInvalidateKeymap();
    advSetState(`已删除 ${item.label}；后面的高级键和映射已前移。`);
  } catch (error) {
    advSetState(`删除失败：${error.message || error}`, 'err');
  } finally {
    advBusy = false;
    advRefreshControls();
  }
}

async function advCommit() {
  const target = findCcTarget();
  if (!target) {
    advSetState('没有找到 CC IN/OUT 端点。', 'err');
    return;
  }
  advBusy = true;
  advRefreshControls();
  advSetState('正在提交整表...');
  try {
    await ccCall(target, client => client.statusRequest(CC.CMD_ADV, CC.ADV_COMMIT, {
      label: '提交高级键参数',
    }));
    advSetState('整表已提交。');
    await advRefreshAfterWrite();
  } catch (error) {
    advSetState(`提交失败：${error.message || error}`, 'err');
  } finally {
    advBusy = false;
    advRefreshControls();
  }
}

async function advReset() {
  const target = findCcTarget();
  if (!target) {
    advSetState('没有找到 CC IN/OUT 端点。', 'err');
    return;
  }
  if (!window.confirm('恢复全部高级键会释放所有高级键输出并清空全部定义/宏步骤，继续？')) {
    return;
  }
  advBusy = true;
  advRefreshControls();
  advSetState('正在恢复默认...');
  try {
    const payload = new Uint8Array(4);
    writeLe32(payload, 0, ADV_RESET_ALL_OPTIONS);
    await ccCall(target, client => client.statusRequest(CC.CMD_SYS, CC.SYS_RESET, {
      payload,
      label: '恢复全部高级键',
      timeoutMs: 5000,
    }));
    advSetState('已恢复默认值。');
    await advRefreshAfterWrite();
    $advSteps.value = '';
    $advStepCount.value = '1';
    $advStepInfo.textContent = '--';
    advInvalidateKeymap();
  } catch (error) {
    advSetState(`恢复失败：${error.message || error}`, 'err');
  } finally {
    advBusy = false;
    advRefreshControls();
  }
}

async function advResetType() {
  const target = findCcTarget();
  if (!target) {
    advSetState('没有找到 CC IN/OUT 端点。', 'err');
    return;
  }
  const ty = Number($advResetType.value);
  const label = ADV_TYPE_NAMES[ty] || `类型 ${ty}`;
  if (!window.confirm(
    `恢复 ${label} 出厂设置？\n该类型的定义会全部删除，映射到它的键会被清空，其他类型保留。`
  )) {
    return;
  }

  const payload = new Uint8Array(4);
  writeLe32(payload, 0, ADV_RESET_OPTIONS[ty] >>> 0);

  advBusy = true;
  advRefreshControls();
  advSetState(`正在恢复 ${label}...`);
  try {
    await ccCall(target, client => client.statusRequest(CC.CMD_SYS, CC.SYS_RESET, {
      payload,
      label: `恢复 ${label} 出厂设置`,
      timeoutMs: 5000,
    }));
    advBusy = false;
    await advRefreshAll();
    if (ty === 3) {
      $advSteps.value = '';
      $advStepCount.value = '1';
      $advStepInfo.textContent = '--';
    }
    advInvalidateKeymap();
    advSetState(`已恢复 ${label} 出厂设置，其他类型保留。`);
  } catch (error) {
    advSetState(`恢复失败：${error.message || error}`, 'err');
  } finally {
    advBusy = false;
    advRefreshControls();
  }
}

async function advSaveConfig() {
  const target = findCcTarget();
  if (!target) {
    advSetState('没有找到 CC IN/OUT 端点。', 'err');
    return;
  }
  if (!$advMask.querySelector('input[data-adv-mask]')) {
    advSetState('请先读取高级键信息，再保存全局参数。', 'err');
    return;
  }
  let mask = 0;
  for (const input of $advMask.querySelectorAll('input[data-adv-mask]')) {
    if (input.checked) mask |= (1 << Number(input.dataset.advMask));
  }
  const payload = new Uint8Array(8);
  writeLe32(payload, 0, mask >>> 0);
  writeLe16(payload, 4, advNumber($advComboTerm.value, 5, 200, 30));
  writeLe16(payload, 6, advNumber($advTapHold.value, 2, 100, 10));

  advBusy = true;
  advRefreshControls();
  advSetState('正在保存全局参数...');
  try {
    await ccCall(target, client => client.statusRequest(
      CC.CMD_ADV, CC.ADV_CONFIG_SET,
      { payload, label: '保存高级键全局参数' }
    ));
    advSetState('全局参数已保存。');
    await advRefreshAfterWrite();
  } catch (error) {
    advSetState(`保存全局失败：${error.message || error}`, 'err');
  } finally {
    advBusy = false;
    advRefreshControls();
  }
}

function advFormatSteps(data, count) {
  const lines = [];
  for (let i = 0; i < count; i++) {
    const offset = i * 8;
    const delay = readLe16(data, offset);
    const op = data[offset + 2];
    const code = advFormatKc(readLe32(data, offset + 4));
    lines.push(`${delay} ${op} ${code}`);
  }
  return lines.join('\n');
}

async function advReadSteps() {
  const target = findCcTarget();
  if (!target) {
    advSetState('没有找到 CC IN/OUT 端点。', 'err');
    return;
  }
  const start = advNumber($advStepStart.value, 0, (advInfoCache?.stepMax ?? 256) - 1, 0);
  const count = advNumber($advStepCount.value, 1, 61, 1);
  const payload = new Uint8Array(4);
  writeLe16(payload, 0, start);
  writeLe16(payload, 2, count);

  advBusy = true;
  advRefreshControls();
  advSetState(`正在读取步骤 ${start}..${start + count - 1}...`);
  try {
    const data = await ccCall(target, client => client.readPayload(
      CC.CMD_ADV, CC.ADV_STEP_GET, count * 8,
      { payload, label: '读取宏步骤' }
    ));
    $advSteps.value = advFormatSteps(data, count);
    $advStepInfo.textContent = `已读取 ${start}..${start + count - 1}`;
    advSetState('宏步骤已读取。');
  } catch (error) {
    advSetState(`读取步骤失败：${error.message || error}`, 'err');
  } finally {
    advBusy = false;
    advRefreshControls();
  }
}

async function advSaveSteps() {
  const target = findCcTarget();
  if (!target) {
    advSetState('没有找到 CC IN/OUT 端点。', 'err');
    return;
  }
  const lines = $advSteps.value.split(/\r?\n/).map(line => line.trim()).filter(Boolean);
  if (lines.length === 0 || lines.length > 61) {
    advSetState('步骤数量必须是 1~61 行（单帧上限）。', 'err');
    return;
  }
  const start = advNumber($advStepStart.value, 0, (advInfoCache?.stepMax ?? 256) - 1, 0);
  const payload = new Uint8Array(4 + lines.length * 8);
  writeLe16(payload, 0, start);
  writeLe16(payload, 2, lines.length);

  try {
    lines.forEach((line, index) => {
      const parts = line.split(/\s+/);
      if (parts.length !== 3) throw new Error(`第 ${index + 1} 行格式应为：delay op code`);
      const delay = Number(parts[0]);
      const op = Number(parts[1]);
      if (!Number.isFinite(delay) || delay < 0 || delay > 60000) {
        throw new Error(`第 ${index + 1} 行 delay 无效`);
      }
      if (!Number.isFinite(op) || op < 0 || op > 2) {
        throw new Error(`第 ${index + 1} 行 op 必须是 0/1/2`);
      }
      const offset = 4 + index * 8;
      writeLe16(payload, offset, delay);
      payload[offset + 2] = op;
      writeLe32(payload, offset + 4, advKc(advParseUsage(parts[2])));
    });
  } catch (error) {
    advSetState(error.message || String(error), 'err');
    return;
  }

  advBusy = true;
  advRefreshControls();
  advSetState('正在保存宏步骤并提交...');
  $advStepCount.value = String(lines.length);
  try {
    await ccCall(target, async client => {
      await client.statusRequest(CC.CMD_ADV, CC.ADV_STEP_SET, {
        payload,
        label: '保存宏步骤',
      });
      await client.statusRequest(CC.CMD_ADV, CC.ADV_COMMIT, {
        label: '提交宏步骤',
      });
    });
    advSetState('宏步骤已保存并提交。');
    await advRefreshAfterWrite();
  } catch (error) {
    advSetState(`保存步骤失败：${error.message || error}`, 'err');
  } finally {
    advBusy = false;
    advRefreshControls();
  }
}

function advFillMtDemo() {
  const nextSlot = Math.min(
    (advInfoCache?.defMax ?? 64) - 1,
    advInfoCache?.defCnt ?? 0
  );
  $advIdx.value = String(Math.max(0, nextSlot));
  $advType.value = '4';
  $advFlags.value = '0';
  $advTerm.value = '200';
  document.getElementById('advMtTap').value = '0x04';
  document.getElementById('advMtHold').value = '0xE1';
  advRenderFields();
  advUpdateSlotLabel();
  advRenderList();
  advSetState('已填入 MT 示例：tap=A，hold=左Shift，term=200ms。保存后在映射页选择新出现的 MT 项。');
  advRefreshControls();
}

function advFillComboDemo() {
  const nextSlot = Math.min(
    (advInfoCache?.defMax ?? 64) - 1,
    advInfoCache?.defCnt ?? 0
  );
  $advIdx.value = String(Math.max(0, nextSlot));
  $advType.value = '0';
  $advFlags.value = '0';
  $advTerm.value = '30';
  document.getElementById('advComboKeys').value = '1,2';
  document.getElementById('advComboOut').value = '0x29';
  advRenderFields();
  advUpdateSlotLabel();
  advRenderList();
  advSetState(`已填入 Combo 示例：槽位 ${$advIdx.value}，物理键 1+2 → Esc。物理键索引见按键映射页悬停提示。`);
  advRefreshControls();
}

function advRefreshControls() {
  const busy = advBusy || isFirmwareActive() || kcBusy || sysBusy || ccQueryPromise !== null;
  const ready = Boolean(device?.opened) && links.length > 0 && findCcTarget() !== null;

  if (!ready) {
    advInfoCache = null;
    if (advDefsCache.length > 0) {
      advDefsCache = [];
      advDefsLoaded = false;
      advRenderList();
      advUpdateSlotLabel();
      if (typeof renderPicker === 'function') {
        renderPicker();
      }
    }
  }

  for (const button of [
    $btnAdvNew, $btnAdvDelete, $btnAdvInfo, $btnAdvRead, $btnAdvSave, $btnAdvCommit, $btnAdvReset,
    $btnAdvResetType, $btnAdvMtDemo, $btnAdvComboDemo, $btnAdvConfigSave,
    $btnAdvStepsRead, $btnAdvStepsSave,
  ]) {
    if (button) button.disabled = busy || !ready;
  }
  for (const input of [$advIdx, $advType, $advFlags, $advTerm, $advComboTerm, $advTapHold,
                       $advResetType, $advSteps, $advStepStart, $advStepCount]) {
    if (input) input.disabled = busy || !ready;
  }
  for (const input of $advMask.querySelectorAll('input')) {
    input.disabled = busy || !ready;
  }
  if ($btnAdvNew) {
    $btnAdvNew.disabled = busy || !ready || !advInfoCache;
  }
  if ($btnAdvDelete) {
    const selectedSlot = Number($advIdx.value);
    const hasSelection = advDefsCache.some(item => item.slot === selectedSlot);
    $btnAdvDelete.disabled = busy || !ready || !hasSelection;
  }
}

function advInit() {
  advRenderFields();
  advRenderList();
  advRefreshControls();
  advSetState('连接设备后点击“读取信息”。');
}

$advType.addEventListener('change', advRenderFields);
$btnAdvNew.addEventListener('click', () => advNewDef());
$btnAdvDelete.addEventListener('click', () => advDeleteDef());
$btnAdvInfo.addEventListener('click', () => advRefreshAll());
$btnAdvRead.addEventListener('click', () => advReadDef());
$btnAdvSave.addEventListener('click', () => advSaveDef());
$btnAdvCommit.addEventListener('click', () => advCommit());
$btnAdvReset.addEventListener('click', () => advReset());
$btnAdvResetType.addEventListener('click', () => advResetType());
$btnAdvConfigSave.addEventListener('click', () => advSaveConfig());
$btnAdvStepsRead.addEventListener('click', () => advReadSteps());
$btnAdvStepsSave.addEventListener('click', () => advSaveSteps());
$btnAdvMtDemo.addEventListener('click', advFillMtDemo);
$btnAdvComboDemo.addEventListener('click', advFillComboDemo);

advInit();
