'use strict';

/* ------------------------------------------------------------ 高级键参数（按类型独立槽位） */

const ADV_TYPES = [
  { ty: 0, name: 'COMBO 组合键', short: 'COMBO', max: 16 },
  { ty: 1, name: 'SHORTCUT 快捷键', short: 'SHORTCUT', max: 16 },
  { ty: 2, name: 'REPLACE 替换', short: 'REPLACE', max: 16 },
  { ty: 3, name: 'MACRO 宏', short: 'MACRO', max: 16 },
  { ty: 4, name: 'MT 长按点按', short: 'MT', max: 16 },
  { ty: 5, name: 'TGL 切换', short: 'TGL', max: 16 },
  { ty: 6, name: 'SOCD 方向净化', short: 'SOCD', max: 16 },
  { ty: 7, name: 'RS 快速切换', short: 'RS', max: 16 },
  { ty: 8, name: 'MPT 多段触发', short: 'MPT', max: 16 },
  { ty: 9, name: 'END 松手附加键', short: 'END', max: 16 },
];

const ADV_TYPE_NAMES = ADV_TYPES.map(item => item.name);
const ADV_SHORT_NAMES = ADV_TYPES.map(item => item.short);
const ADV_SLOT_MAX = 16;
const ADV_MACRO_STEP_MAX = 16;

/* SOCD/RS 模式顺序与固件 ADV_SOCD_MODE_* 一致。 */
const ADV_SOCD_MODE_NAMES = ['关闭', '后输入优先', 'A 优先', 'B 优先', '中立'];

/* 系统复位 0x00/0x04 的高级键类型位：索引为 ty。 */
const ADV_RESET_OPTIONS = [0x8, 0x10, 0x20, 0x40, 0x4, 0x80, 0x100, 0x200, 0x400, 0x800];
const ADV_RESET_ALL_OPTIONS = 0xffc;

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

function advHex(text) {
  const raw = String(text || '').trim();
  if (!raw) return 0;
  const value = Number.parseInt(raw.replace(/^0x/i, ''), 16);
  return Number.isFinite(value) ? value : 0;
}

/* 输出键码格式：默认 KBD usage；S:/C:/B:/X: 分别表示系统/多媒体/鼠标按键/鼠标轴。 */
function advParseOutput(text) {
  const raw = String(text || '').trim();
  if (!raw) throw new Error('键码不能为空');
  if (/^s:/i.test(raw)) {
    const v = advHex(raw.slice(2)) & 0xff;
    if (v === 0) throw new Error(`系统键码无效：${raw}`);
    return KC_BUILDERS.SYS(v);
  }
  if (/^c:/i.test(raw)) {
    const v = advHex(raw.slice(2)) & 0xffff;
    if (v === 0) throw new Error(`多媒体键码无效：${raw}`);
    return KC_BUILDERS.CSM(v);
  }
  if (/^b:/i.test(raw)) {
    const v = advHex(raw.slice(2)) & 0xff;
    if (v === 0) throw new Error(`鼠标按键掩码无效：${raw}`);
    return KC_BUILDERS.MS_BTN(v);
  }
  if (/^x:/i.test(raw)) {
    const v = advNumber(raw.slice(2), 5, 10, 5);
    return KC_BUILDERS.MS(v);
  }
  const usage = advHex(raw) & 0xff;
  if (usage === 0) throw new Error(`键盘键码无效：${raw}`);
  return KC_BUILDERS.KBD(usage);
}

function advFormatKc(code) {
  const value = (code >>> 0);
  if (value === 0) return '0';
  const ty = (value >>> 1) & 0x1f;
  if (ty === 0) {
    return `0x${((value >>> 24) & 0xff).toString(16).padStart(2, '0')}`;
  }
  if (ty === 1) {
    return `S:0x${((value >>> 24) & 0xff).toString(16).padStart(2, '0')}`;
  }
  if (ty === 2) {
    return `C:0x${((value >>> 16) & 0xffff).toString(16).padStart(4, '0')}`;
  }
  if (ty === 4) {
    const sy = (value >>> 6) & 0x1f;
    if (sy === 0) return `B:0x${((value >>> 16) & 0xffff).toString(16).padStart(2, '0')}`;
    return `X:${sy}`;
  }
  return `0x${value.toString(16).padStart(8, '0')}`;
}

function advParseOutputList(text, min, max) {
  const parts = String(text || '').split(/[\s,;]+/).filter(Boolean);
  if (parts.length < min || parts.length > max) {
    throw new Error(`需要 ${min}~${max} 个键码，当前 ${parts.length} 个`);
  }
  return parts.map(advParseOutput);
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

function advParseNumList(text, min, max) {
  const parts = String(text || '').split(/[\s,;]+/).filter(Boolean);
  if (parts.length < min || parts.length > max) {
    throw new Error(`需要 ${min}~${max} 个数值，当前 ${parts.length} 个`);
  }
  return parts.map(part => {
    const value = Number(part);
    if (!Number.isFinite(value) || value < 0) {
      throw new Error(`数值无效：${part}`);
    }
    return Math.round(value);
  });
}

/* 32 B 上线条目：不同 ty 复用同一容器，偏移与固件 rotcc_proto.c 一致。 */
function advDecodeEntry(ty, buf) {
  const item = {
    ty,
    flags: buf[1],
    term: readLe16(buf, 2),
  };

  if (ty === 0) {
    const n = Math.min(buf[4], 4);
    const outN = Math.min(buf[9], 4);
    item.keys = [];
    item.out = [];
    for (let i = 0; i < n; i++) item.keys.push(buf[5 + i]);
    for (let i = 0; i < outN; i++) item.out.push(readLe32(buf, 12 + i * 4));
  } else if (ty === 1) {
    const n = Math.min(buf[4], 4);
    item.keys = [];
    for (let i = 0; i < n; i++) item.keys.push(readLe32(buf, 8 + i * 4));
  } else if (ty === 2) {
    item.target = readLe32(buf, 4);
  } else if (ty === 3) {
    item.n = Math.min(buf[4], ADV_MACRO_STEP_MAX);
  } else if (ty === 4) {
    item.tap = readLe32(buf, 4);
    item.hold = readLe32(buf, 8);
  } else if (ty === 5) {
    item.code = readLe32(buf, 4);
  } else if (ty === 6 || ty === 7) {
    item.code1 = readLe32(buf, 4);
    item.code2 = readLe32(buf, 8);
    item.mode = buf[12];
  } else if (ty === 8) {
    item.depths = [readLe16(buf, 4), readLe16(buf, 6), readLe16(buf, 8)];
    item.codes = [readLe32(buf, 12), readLe32(buf, 16), readLe32(buf, 20)];
  } else if (ty === 9) {
    item.code = readLe32(buf, 4);
    item.releaseCode = readLe32(buf, 8);
  }
  return item;
}

function advEncodeEntry(item) {
  const buf = new Uint8Array(CC.ADV_DEF_WIRE_LEN);
  buf[0] = item.ty;
  buf[1] = item.flags & 0xff;
  writeLe16(buf, 2, item.term & 0xffff);

  if (item.ty === 0) {
    buf[4] = item.keys.length;
    for (let i = 0; i < item.keys.length; i++) buf[5 + i] = item.keys[i];
    buf[9] = item.out.length;
    for (let i = 0; i < item.out.length; i++) writeLe32(buf, 12 + i * 4, item.out[i]);
  } else if (item.ty === 1) {
    buf[4] = item.keys.length;
    for (let i = 0; i < item.keys.length; i++) writeLe32(buf, 8 + i * 4, item.keys[i]);
  } else if (item.ty === 2) {
    writeLe32(buf, 4, item.target);
  } else if (item.ty === 3) {
    buf[4] = item.n;
  } else if (item.ty === 4) {
    writeLe32(buf, 4, item.tap);
    writeLe32(buf, 8, item.hold);
  } else if (item.ty === 5) {
    writeLe32(buf, 4, item.code);
  } else if (item.ty === 6 || item.ty === 7) {
    writeLe32(buf, 4, item.code1);
    writeLe32(buf, 8, item.code2);
    buf[12] = item.mode & 0xff;
  } else if (item.ty === 8) {
    for (let i = 0; i < 3; i++) writeLe16(buf, 4 + i * 2, item.depths[i]);
    for (let i = 0; i < 3; i++) writeLe32(buf, 12 + i * 4, item.codes[i]);
  } else if (item.ty === 9) {
    writeLe32(buf, 4, item.code);
    writeLe32(buf, 8, item.releaseCode);
  }
  return buf;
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
      return `${item.n || 0} 步`;
    case 4:
      return `${advFormatKc(item.tap || 0)} / ${advFormatKc(item.hold || 0)} · ${item.term || 200}ms`;
    case 5:
      return `${advFormatKc(item.code || 0)} · ${item.term || 200}ms`;
    case 6:
    case 7:
      return `${advFormatKc(item.code1 || 0)} / ${advFormatKc(item.code2 || 0)} · ${ADV_SOCD_MODE_NAMES[item.mode] || item.mode}`;
    case 8:
      return `深度 ${(item.depths || []).join('/')} → ${(item.codes || []).map(advFormatKc).join('/')}`;
    case 9:
      return `${advFormatKc(item.code || 0)} → 松手 ${advFormatKc(item.releaseCode || 0)}`;
    default:
      return '';
  }
}

function advUpdateSlotLabel() {
  if (!advInfoCache) {
    $advSlotLabel.textContent = '未选择';
    return;
  }
  const ty = Number($advType.value);
  const slot = Number($advIdx.value);
  const item = advDefsCache.find(entry => entry.ty === ty && entry.slot === slot);
  const label = `${ADV_SHORT_NAMES[ty] || 'ADV'}${slot}`;
  if (item) {
    $advSlotLabel.textContent = `当前：${label}（${ADV_TYPE_NAMES[ty]}）`;
  } else if ((advInfoCache.usedMask[ty] & (1 << slot)) === 0) {
    $advSlotLabel.textContent = `空白槽位：${label}`;
  } else {
    $advSlotLabel.textContent = `当前：${label}`;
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

  const curTy = Number($advType.value);
  const curSlot = Number($advIdx.value);
  for (const item of advDefsCache) {
    const btn = document.createElement('button');
    btn.type = 'button';
    btn.className = `adv-item${(item.ty === curTy && item.slot === curSlot) ? ' selected' : ''}`;
    btn.textContent = `${item.label}  ${advDefSummary(item)}`;
    btn.title = `${ADV_TYPE_NAMES[item.ty] || 'ADV'} · 槽位 ${item.slot}`;
    btn.addEventListener('click', () => advSelectSlot(item.ty, item.slot));
    $advList.appendChild(btn);
  }
}

function advSelectSlot(ty, slot) {
  if (advBusy) return;
  $advType.value = String(ty);
  $advIdx.value = String(slot);
  const item = advDefsCache.find(entry => entry.ty === ty && entry.slot === slot);
  if (item) {
    advApplyDef(item);
  } else {
    advReadDef();
  }
  advUpdateSlotLabel();
  advRenderList();
}

function advRenderFields() {
  const type = advNumber($advType.value, 0, ADV_TYPE_NAMES.length - 1, 0);
  for (const row of $advFields.querySelectorAll('[data-adv]')) {
    const types = row.dataset.adv.split(',').map(Number);
    row.style.display = types.includes(type) ? '' : 'none';
  }
}

function advNewDefaults(ty) {
  $advFlags.value = '0';
  $advTerm.value = String((ty === 4 || ty === 5) ? 200 : 0);
  document.getElementById('advComboKeys').value = '1,2';
  document.getElementById('advComboOut').value = '0x29';
  document.getElementById('advChord').value = '0xE0,0x06';
  document.getElementById('advReplace').value = '0x05';
  document.getElementById('advMacroN').value = '1';
  document.getElementById('advMtTap').value = '0x04';
  document.getElementById('advMtHold').value = '0xE1';
  document.getElementById('advTglCode').value = '0x04';
  document.getElementById('advSocdCode1').value = '0x04';
  document.getElementById('advSocdCode2').value = '0x07';
  document.getElementById('advSocdMd').value = '1';
  document.getElementById('advRsCode1').value = '0x04';
  document.getElementById('advRsCode2').value = '0x07';
  document.getElementById('advRsMd').value = '1';
  document.getElementById('advMptDepth').value = '500,1500,2500';
  document.getElementById('advMptCode').value = '0x06,0x07,0x08';
  document.getElementById('advEndCode').value = '0x09';
  document.getElementById('advEndRelease').value = '0x0A';
}

function advApplyDef(item) {
  $advType.value = String(item.ty);
  $advIdx.value = String(item.slot);
  $advFlags.value = String(item.flags || 0);
  $advTerm.value = String(item.term || 0);

  if (item.ty === 0) {
    document.getElementById('advComboKeys').value = (item.keys || []).join(',');
    document.getElementById('advComboOut').value = (item.out || []).map(advFormatKc).join(',');
  } else if (item.ty === 1) {
    document.getElementById('advChord').value = (item.keys || []).map(advFormatKc).join(',');
  } else if (item.ty === 2) {
    document.getElementById('advReplace').value = advFormatKc(item.target || 0);
  } else if (item.ty === 3) {
    document.getElementById('advMacroN').value = String(item.n || 1);
  } else if (item.ty === 4) {
    document.getElementById('advMtTap').value = advFormatKc(item.tap || 0);
    document.getElementById('advMtHold').value = advFormatKc(item.hold || 0);
  } else if (item.ty === 5) {
    document.getElementById('advTglCode').value = advFormatKc(item.code || 0);
  } else if (item.ty === 6) {
    document.getElementById('advSocdCode1').value = advFormatKc(item.code1 || 0);
    document.getElementById('advSocdCode2').value = advFormatKc(item.code2 || 0);
    document.getElementById('advSocdMd').value = String(item.mode || 0);
  } else if (item.ty === 7) {
    document.getElementById('advRsCode1').value = advFormatKc(item.code1 || 0);
    document.getElementById('advRsCode2').value = advFormatKc(item.code2 || 0);
    document.getElementById('advRsMd').value = String(item.mode || 0);
  } else if (item.ty === 8) {
    document.getElementById('advMptDepth').value = (item.depths || [0, 0, 0]).join(',');
    document.getElementById('advMptCode').value = (item.codes || [0, 0, 0]).map(advFormatKc).join(',');
  } else if (item.ty === 9) {
    document.getElementById('advEndCode').value = advFormatKc(item.code || 0);
    document.getElementById('advEndRelease').value = advFormatKc(item.releaseCode || 0);
  }
  advRenderFields();
  advUpdateSlotLabel();
  advRenderList();
}

function advSerializeDef() {
  const ty = advNumber($advType.value, 0, ADV_TYPE_NAMES.length - 1, 0);
  const item = {
    ty,
    flags: advNumber($advFlags.value, 0, 255, 0),
    term: advNumber($advTerm.value, 0, 1000, 0),
  };

  if (ty === 0) {
    item.keys = advParseKeyList(document.getElementById('advComboKeys').value, 2, 4);
    item.out = advParseOutputList(document.getElementById('advComboOut').value, 1, 4);
    if (new Set(item.keys).size !== item.keys.length) throw new Error('物理键索引不能重复');
  } else if (ty === 1) {
    item.keys = advParseOutputList(document.getElementById('advChord').value, 1, 4);
  } else if (ty === 2) {
    item.target = advParseOutput(document.getElementById('advReplace').value);
  } else if (ty === 3) {
    item.n = advNumber(document.getElementById('advMacroN').value, 1, ADV_MACRO_STEP_MAX, 1);
  } else if (ty === 4) {
    item.tap = advParseOutput(document.getElementById('advMtTap').value);
    item.hold = advParseOutput(document.getElementById('advMtHold').value);
  } else if (ty === 5) {
    item.code = advParseOutput(document.getElementById('advTglCode').value);
  } else if (ty === 6) {
    item.code1 = advParseOutput(document.getElementById('advSocdCode1').value);
    item.code2 = advParseOutput(document.getElementById('advSocdCode2').value);
    item.mode = advNumber(document.getElementById('advSocdMd').value, 0, ADV_SOCD_MODE_NAMES.length - 1, 1);
  } else if (ty === 7) {
    item.code1 = advParseOutput(document.getElementById('advRsCode1').value);
    item.code2 = advParseOutput(document.getElementById('advRsCode2').value);
    item.mode = advNumber(document.getElementById('advRsMd').value, 0, ADV_SOCD_MODE_NAMES.length - 1, 1);
  } else if (ty === 8) {
    item.depths = advParseNumList(document.getElementById('advMptDepth').value, 3, 3).map(v => Math.min(10000, v));
    item.codes = advParseOutputList(document.getElementById('advMptCode').value, 3, 3);
  } else if (ty === 9) {
    item.code = advParseOutput(document.getElementById('advEndCode').value);
    item.releaseCode = advParseOutput(document.getElementById('advEndRelease').value);
  }
  return advEncodeEntry(item);
}

async function advReadInfo(force = false) {
  if (advBusy && !force) return;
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
    const usedMask = [];
    for (let ty = 0; ty < ADV_TYPES.length; ty++) {
      usedMask.push(readLe16(data, 12 + ty * 2));
    }
    advInfoCache = {
      version: readLe16(data, 0),
      slotMax: data[2],
      macroStepMax: readLe16(data, 4),
      comboTerm: readLe16(data, 8),
      tapHold: readLe16(data, 10),
      usedMask,
    };
    $advInfo.textContent =
      `v${advInfoCache.version} · 每类 ${advInfoCache.slotMax} 槽位` +
      ` · 宏每槽 ${advInfoCache.macroStepMax} 步`;
    const counts = [];
    for (let ty = 0; ty < ADV_TYPES.length; ty++) {
      let n = 0;
      for (let i = 0; i < ADV_SLOT_MAX; i++) {
        if (usedMask[ty] & (1 << i)) n++;
      }
      if (n > 0) counts.push(`${ADV_SHORT_NAMES[ty]}×${n}`);
    }
    $advGlobalInfo.textContent = counts.length > 0 ? counts.join(' · ') : '暂无定义';
    $advComboTerm.value = String(advInfoCache.comboTerm);
    $advTapHold.value = String(advInfoCache.tapHold);
    advSetState('信息已读取；可新建或点击列表修改已有高级键。');
  } catch (error) {
    advSetState(`读取失败：${error.message || error}`, 'err');
  } finally {
    advBusy = false;
    advRefreshControls();
  }
}

async function advLoadDefs() {
  if (advDefsLoading || advBusy) return;
  if (!advInfoCache) {
    await advReadInfo();
  }
  if (!advInfoCache) return;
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
    const defs = [];
    await ccCall(target, async client => {
      for (let ty = 0; ty < ADV_TYPES.length; ty++) {
        const mask = advInfoCache.usedMask[ty] || 0;
        if (mask === 0) continue;
        const slotMax = Math.min(ADV_SLOT_MAX, advInfoCache.slotMax || ADV_SLOT_MAX);
        const chunk = 12;
        for (let start = 0; start < slotMax; start += chunk) {
          const n = Math.min(chunk, slotMax - start);
          let any = false;
          for (let i = 0; i < n; i++) {
            if (mask & (1 << (start + i))) { any = true; break; }
          }
          if (!any) continue;
          const payload = new Uint8Array(4);
          payload[0] = ty;
          payload[1] = start;
          payload[2] = n;
          const data = await client.readPayload(
            CC.CMD_ADV, CC.ADV_DEF_LIST, n * CC.ADV_DEF_WIRE_LEN,
            { payload, label: `读取 ${ADV_SHORT_NAMES[ty]} ${start}..${start + n - 1}` }
          );
          for (let i = 0; i < n; i++) {
            const slot = start + i;
            if ((mask & (1 << slot)) === 0) continue;
            const item = advDecodeEntry(ty, data.subarray(
              i * CC.ADV_DEF_WIRE_LEN,
              (i + 1) * CC.ADV_DEF_WIRE_LEN
            ));
            item.ty = ty;
            item.slot = slot;
            item.label = `${ADV_SHORT_NAMES[ty]}${slot}`;
            defs.push(item);
          }
        }
      }
    });
    defs.sort((a, b) => (a.ty - b.ty) || (a.slot - b.slot));
    advDefsCache = defs;
    advDefsLoaded = true;
    advRenderList();
    advUpdateSlotLabel();
    if (typeof renderPicker === 'function') renderPicker();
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
  if (advInfoCache) await advLoadDefs();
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
    if (!device?.opened) hint.textContent = '连接设备后显示已创建的高级键';
    else if (advDefsLoaded) hint.textContent = '尚未创建高级键，请到“高级键”页新建';
    else hint.textContent = '正在读取高级键...';
    wrap.appendChild(hint);
    if (device?.opened && !advDefsLoaded && !advDefsLoading && !advBusy) advLoadDefs();
    return;
  }

  for (const item of advDefsCache) {
    if (item.ty === 6 || item.ty === 7) {
      /* SOCD/RS 每槽位需要映射 A/B 两侧物理键。 */
      const base = item.slot << 1;
      for (const [side, suffix] of [[0, 'A'], [1, 'B']]) {
        const btn = document.createElement('button');
        btn.className = 'pick-key';
        btn.textContent = `${item.label}-${suffix}`;
        btn.title = `${item.label}-${suffix} · ${advDefSummary(item)}`;
        btn.addEventListener('click', () => {
          assignKeycode(KC_BUILDERS.ADV(item.ty, base | side), `${item.label}-${suffix}`);
        });
        wrap.appendChild(btn);
      }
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
  const ty = advNumber($advType.value, 0, ADV_TYPES.length - 1, 0);
  const idx = advNumber($advIdx.value, 0, ADV_SLOT_MAX - 1, 0);
  const payload = new Uint8Array(4);
  payload[0] = ty;
  payload[1] = idx;

  advBusy = true;
  advRefreshControls();
  advSetState(`正在读取 ${ADV_SHORT_NAMES[ty]}${idx}...`);
  try {
    const data = await ccCall(target, client => client.readPayload(
      CC.CMD_ADV, CC.ADV_DEF_GET, CC.ADV_DEF_WIRE_LEN,
      { payload, label: `读取 ${ADV_SHORT_NAMES[ty]}${idx}` }
    ));
    const item = advDecodeEntry(ty, data);
    item.ty = ty;
    item.slot = idx;
    item.label = `${ADV_SHORT_NAMES[ty]}${idx}`;
    advApplyDef(item);
    advSetState(`${item.label} 已读取，可直接修改后保存。`);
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
  const ty = advNumber($advType.value, 0, ADV_TYPES.length - 1, 0);
  const idx = advNumber($advIdx.value, 0, ADV_SLOT_MAX - 1, 0);
  let def;
  try {
    def = advSerializeDef();
  } catch (error) {
    advSetState(error.message || String(error), 'err');
    return;
  }
  const payload = new Uint8Array(4 + CC.ADV_DEF_WIRE_LEN);
  payload[0] = ty;
  payload[1] = idx;
  payload.set(def, 4);

  advBusy = true;
  advRefreshControls();
  advSetState(`正在保存 ${ADV_SHORT_NAMES[ty]}${idx} 并提交...`);
  try {
    await ccCall(target, async client => {
      await client.statusRequest(CC.CMD_ADV, CC.ADV_DEF_SET, {
        payload,
        label: `保存 ${ADV_SHORT_NAMES[ty]}${idx}`,
      });
      await client.statusRequest(CC.CMD_ADV, CC.ADV_COMMIT, {
        label: '提交高级键参数',
      });
    });
    advSetState(`${ADV_SHORT_NAMES[ty]}${idx} 已保存并提交。`);
    await advRefreshAfterWrite();
  } catch (error) {
    advSetState(`保存失败：${error.message || error}`, 'err');
  } finally {
    advBusy = false;
    advRefreshControls();
  }
}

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
  const ty = Number($advType.value);
  const slot = Number($advIdx.value);
  const item = advDefsCache.find(entry => entry.ty === ty && entry.slot === slot);
  if (!item) {
    advSetState('请先在列表中选择要删除的高级键。', 'err');
    return;
  }
  if (!window.confirm(`删除 ${item.label}？映射到它的按键会被清空。`)) return;

  const payload = new Uint8Array(4);
  payload[0] = ty;
  payload[1] = slot;
  advBusy = true;
  advRefreshControls();
  advSetState(`正在删除 ${item.label}...`);
  try {
    await ccCall(target, client => client.statusRequest(
      CC.CMD_ADV, CC.ADV_DEF_DEL,
      { payload, label: `删除 ${item.label}` }
    ));
    advBusy = false;
    await advRefreshAll();
    advInvalidateKeymap();
    advSetState(`已删除 ${item.label}。`);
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
  if (!window.confirm('恢复全部高级键会释放所有高级键输出并清空全部槽位/映射，继续？')) return;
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
  if (!window.confirm(`恢复 ${label} 出厂设置？该类型全部槽位和映射会被清空，其他类型保留。`)) return;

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
  if (!advInfoCache) {
    advSetState('请先读取高级键信息，再保存全局参数。', 'err');
    return;
  }
  const payload = new Uint8Array(4);
  writeLe16(payload, 0, advNumber($advComboTerm.value, 5, 200, 30));
  writeLe16(payload, 2, advNumber($advTapHold.value, 2, 100, 10));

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
    lines.push(`${delay} ${op} ${advFormatKc(readLe32(data, offset + 4))}`);
  }
  return lines.join('\n');
}

async function advReadSteps() {
  const target = findCcTarget();
  if (!target) {
    advSetState('没有找到 CC IN/OUT 端点。', 'err');
    return;
  }
  const ty = Number($advType.value);
  if (ty !== 3) {
    advSetState('请先选择 MACRO 类型并选中一个宏槽位。', 'warn');
    return;
  }
  const slot = advNumber($advIdx.value, 0, ADV_SLOT_MAX - 1, 0);
  const start = advNumber($advStepStart.value, 0, ADV_MACRO_STEP_MAX - 1, 0);
  const count = advNumber($advStepCount.value, 1, ADV_MACRO_STEP_MAX, 1);
  if (start + count > ADV_MACRO_STEP_MAX) {
    advSetState('步骤范围超出 16 步上限。', 'err');
    return;
  }
  const payload = new Uint8Array(6);
  payload[0] = slot;
  writeLe16(payload, 2, start);
  writeLe16(payload, 4, count);

  advBusy = true;
  advRefreshControls();
  advSetState(`正在读取 MACRO${slot} 步骤 ${start}..${start + count - 1}...`);
  try {
    const data = await ccCall(target, client => client.readPayload(
      CC.CMD_ADV, CC.ADV_STEP_GET, count * 8,
      { payload, label: '读取宏步骤' }
    ));
    $advSteps.value = advFormatSteps(data, count);
    $advStepInfo.textContent = `MACRO${slot} · ${start}..${start + count - 1}`;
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
  const ty = Number($advType.value);
  if (ty !== 3) {
    advSetState('请先选择 MACRO 类型并选中一个宏槽位。', 'warn');
    return;
  }
  const slot = advNumber($advIdx.value, 0, ADV_SLOT_MAX - 1, 0);
  const start = advNumber($advStepStart.value, 0, ADV_MACRO_STEP_MAX - 1, 0);
  const lines = $advSteps.value.split(/\r?\n/).map(line => line.trim()).filter(Boolean);
  if (lines.length === 0 || start + lines.length > ADV_MACRO_STEP_MAX) {
    advSetState('步骤数必须为 1~16 行，且不能超过 16 步上限。', 'err');
    return;
  }
  const payload = new Uint8Array(6 + lines.length * 8);
  payload[0] = slot;
  writeLe16(payload, 2, start);
  writeLe16(payload, 4, lines.length);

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
      const offset = 6 + index * 8;
      writeLe16(payload, offset, delay);
      payload[offset + 2] = op;
      writeLe32(payload, offset + 4, advParseOutput(parts[2]));
    });
  } catch (error) {
    advSetState(error.message || String(error), 'err');
    return;
  }

  advBusy = true;
  advRefreshControls();
  advSetState(`正在保存 MACRO${slot} 步骤并提交...`);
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

function advNewDef() {
  if (advBusy) return;
  if (!advInfoCache) {
    advSetState('请先读取高级键信息。', 'err');
    return;
  }
  const ty = Number($advType.value);
  const mask = advInfoCache.usedMask[ty] || 0;
  let slot = -1;
  for (let i = 0; i < ADV_SLOT_MAX; i++) {
    if ((mask & (1 << i)) === 0) { slot = i; break; }
  }
  if (slot < 0) {
    advSetState(`${ADV_TYPE_NAMES[ty]} 的 16 个槽位已用完。`, 'err');
    return;
  }
  $advIdx.value = String(slot);
  advNewDefaults(ty);
  advRenderFields();
  advUpdateSlotLabel();
  advRenderList();
  advSetState(`已新建 ${ADV_SHORT_NAMES[ty]}${slot}，编辑后点“保存并提交”。`);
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
      if (typeof renderPicker === 'function') renderPicker();
    }
  }

  for (const button of [
    $btnAdvNew, $btnAdvDelete, $btnAdvInfo, $btnAdvRead, $btnAdvSave, $btnAdvCommit, $btnAdvReset,
    $btnAdvResetType, $btnAdvConfigSave, $btnAdvStepsRead, $btnAdvStepsSave,
  ]) {
    if (button) button.disabled = busy || !ready;
  }
  for (const input of [
    $advIdx, $advType, $advFlags, $advTerm, $advComboTerm, $advTapHold,
    $advResetType, $advSteps, $advStepStart, $advStepCount,
    document.getElementById('advComboKeys'), document.getElementById('advComboOut'),
    document.getElementById('advChord'), document.getElementById('advReplace'),
    document.getElementById('advMacroN'), document.getElementById('advMtTap'),
    document.getElementById('advMtHold'), document.getElementById('advTglCode'),
    document.getElementById('advSocdCode1'), document.getElementById('advSocdCode2'),
    document.getElementById('advSocdMd'), document.getElementById('advRsCode1'),
    document.getElementById('advRsCode2'), document.getElementById('advRsMd'),
    document.getElementById('advMptDepth'), document.getElementById('advMptCode'),
    document.getElementById('advEndCode'), document.getElementById('advEndRelease'),
  ]) {
    if (input) input.disabled = busy || !ready;
  }
  if ($btnAdvNew) {
    $btnAdvNew.disabled = busy || !ready || !advInfoCache;
  }
  if ($btnAdvDelete) {
    const ty = Number($advType.value);
    const slot = Number($advIdx.value);
    const hasSelection = advDefsCache.some(item => item.ty === ty && item.slot === slot);
    $btnAdvDelete.disabled = busy || !ready || !hasSelection;
  }
}

function advInit() {
  advRenderFields();
  advRenderList();
  advRefreshControls();
  advSetState('连接设备后点击“读取信息”。');
}

$advType.addEventListener('change', () => {
  advRenderFields();
  advUpdateSlotLabel();
  advRenderList();
});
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

advInit();
