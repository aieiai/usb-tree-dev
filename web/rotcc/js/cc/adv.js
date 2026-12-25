'use strict';

/* ------------------------------------------------------------ 高级键参数（所有类型共享 OBA 记录区） */

const ADV_TYPES = [
  { ty: 0, name: 'COMBO 组合键', short: 'COMBO' },
  { ty: 1, name: 'SHORTCUT 快捷键', short: 'SHORTCUT' },
  { ty: 2, name: 'REPLACE 替换', short: 'REPLACE' },
  { ty: 3, name: 'MACRO 宏', short: 'MACRO' },
  { ty: 4, name: 'MT 长按点按', short: 'MT' },
  { ty: 5, name: 'TGL 切换', short: 'TGL' },
  { ty: 6, name: 'SOCD 方向净化', short: 'SOCD' },
  { ty: 7, name: 'RS 快速切换', short: 'RS' },
  { ty: 8, name: 'MPT 多段触发', short: 'MPT' },
  { ty: 9, name: 'END 松手附加键', short: 'END' },
  { ty: 10, name: 'DKS 动态键程', short: 'DKS' },
];

const ADV_TYPE_NAMES = ADV_TYPES.map(item => item.name);
function advTypeName(ty) {
  return t(ADV_TYPE_NAMES[ty] || 'ADV');
}
const ADV_SHORT_NAMES = ADV_TYPES.map(item => item.short);
const ADV_IDX_MAX_DFT = 0x7fff;
const ADV_MACRO_STEP_MAX = 100; /* 默认上限；读取 INFO 后以设备返回的 macroStepMax 为准 */

/* SOCD/RS 模式顺序与固件 ADV_SOCD_MODE_* 一致。 */
const ADV_SOCD_MODE_NAMES = ['关闭', '后输入优先', 'A 优先', 'B 优先', '中立'];

/* 系统复位 0x00/0x04 的高级键类型位：索引为 ty。 */
const ADV_RESET_OPTIONS = [0x8, 0x10, 0x20, 0x40, 0x4, 0x80, 0x100, 0x200, 0x400, 0x800, 0x1000];
const ADV_RESET_ALL_OPTIONS = 0x1ffc;

const $advList = document.getElementById('advList');
const $advListInfo = document.getElementById('advListInfo');
const $advSlotLabel = document.getElementById('advSlotLabel');
const $btnAdvNew = document.getElementById('btnAdvNew');
const $btnAdvDelete = document.getElementById('btnAdvDelete');
const $btnAdvCancel = document.getElementById('btnAdvCancel');
const $advTypeList = document.getElementById('advTypeList');
const $advLayers = document.getElementById('advLayers');
const $advBindHint = document.getElementById('advBindHint');
const $advWizardTitle = document.getElementById('advWizardTitle');
const $advSelectedKeys = document.getElementById('advSelectedKeys');
const $advInfo = document.getElementById('advInfo');
const $advGlobalInfo = document.getElementById('advGlobalInfo');
const $advIdx = document.getElementById('advIdx');
const $advType = document.getElementById('advType');
const $advFlags = document.getElementById('advFlags');
const $advFlagsField = document.getElementById('advFlagsField');
const $advFields = document.getElementById('advFields');
const $advState = document.getElementById('advState');
const $advComboTerm = document.getElementById('advComboTerm');
const $advComboTapHold = document.getElementById('advComboTapHold');
const $advMacroTapHold = document.getElementById('advMacroTapHold');
const $advMtTapMs = document.getElementById('advMtTapMs');
const $advMtTapHold = document.getElementById('advMtTapHold');
const $advTglTapMs = document.getElementById('advTglTapMs');
const $advEndTapHold = document.getElementById('advEndTapHold');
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
const $btnAdvStepsRead = document.getElementById('btnAdvStepsRead');
const $btnAdvStepsSave = document.getElementById('btnAdvStepsSave');
const $btnAdvStepsRecord = document.getElementById('btnAdvStepsRecord');
const $advRecordState = document.getElementById('advRecordState');
const $advDksEditor = document.getElementById('advDksEditor');
const $advDksTop = document.getElementById('advDksTop');
const $advDksBot = document.getElementById('advDksBot');
const $advDksKeyList = document.getElementById('advDksKeyList');
const $advDksRows = document.getElementById('advDksRows');
const $advDksCount = document.getElementById('advDksCount');
const $advDksAddCode = document.getElementById('advDksAddCode');
const $advDksAddBtn = document.getElementById('advDksAddBtn');
const $advDksNote = document.getElementById('advDksNote');

let advBusy = false;
let advInfoCache = null;
let advDefsCache = [];
let advDefsLoading = false;
let advDefsLoaded = false;
let advKeyEls = new Map();
const advWizard = {
  mode: 'idle', /* idle | pick | config | edit */
  ty: 4,
  keys: [],
  idx: null,
};

const ADV_TYPE_HINTS = [
  '同时按下多个物理键触发组合输出',
  '一键输出一组快捷键',
  '把物理键替换成另一个键码',
  '一键播放宏步骤',
  '短按一个键，长按另一个键',
  '点按切换按下/抬起',
  '两个方向键同时按时净化输出',
  '两个键按行程更深者优先',
  '按不同行程触发不同键码',
  '松开时追加一个点按',
  '按不同按压程度绑定多种动作',
];

const ADV_DKS_MAX_KEYS = 8;
const ADV_DKS_STAGE_NAMES = ['按下初段', '按下触底', '抬起初段', '完全释放'];
const advDksState = { rows: [] };
let advDksDrag = null;
let advDksLocked = false;

/* 浏览器 KeyboardEvent.code 到 USB HID usage（Usage Page 0x07）的映射，用于宏录制。 */
const ADV_DOM_CODE_USAGE = {
  KeyA: 0x04, KeyB: 0x05, KeyC: 0x06, KeyD: 0x07, KeyE: 0x08, KeyF: 0x09,
  KeyG: 0x0a, KeyH: 0x0b, KeyI: 0x0c, KeyJ: 0x0d, KeyK: 0x0e, KeyL: 0x0f,
  KeyM: 0x10, KeyN: 0x11, KeyO: 0x12, KeyP: 0x13, KeyQ: 0x14, KeyR: 0x15,
  KeyS: 0x16, KeyT: 0x17, KeyU: 0x18, KeyV: 0x19, KeyW: 0x1a, KeyX: 0x1b,
  KeyY: 0x1c, KeyZ: 0x1d,
  Digit1: 0x1e, Digit2: 0x1f, Digit3: 0x20, Digit4: 0x21, Digit5: 0x22,
  Digit6: 0x23, Digit7: 0x24, Digit8: 0x25, Digit9: 0x26, Digit0: 0x27,
  Enter: 0x28, Escape: 0x29, Backspace: 0x2a, Tab: 0x2b, Space: 0x2c,
  Minus: 0x2d, Equal: 0x2e, BracketLeft: 0x2f, BracketRight: 0x30,
  Backslash: 0x31, Semicolon: 0x33, Quote: 0x34, Backquote: 0x35,
  Comma: 0x36, Period: 0x37, Slash: 0x38, CapsLock: 0x39,
  F1: 0x3a, F2: 0x3b, F3: 0x3c, F4: 0x3d, F5: 0x3e, F6: 0x3f,
  F7: 0x40, F8: 0x41, F9: 0x42, F10: 0x43, F11: 0x44, F12: 0x45,
  PrintScreen: 0x46, ScrollLock: 0x47, Pause: 0x48, Insert: 0x49, Home: 0x4a,
  PageUp: 0x4b, Delete: 0x4c, End: 0x4d, PageDown: 0x4e,
  ArrowRight: 0x4f, ArrowLeft: 0x50, ArrowDown: 0x51, ArrowUp: 0x52,
  NumLock: 0x53, NumpadDivide: 0x54, NumpadMultiply: 0x55, NumpadSubtract: 0x56,
  NumpadAdd: 0x57, NumpadEnter: 0x58,
  Numpad1: 0x59, Numpad2: 0x5a, Numpad3: 0x5b, Numpad4: 0x5c, Numpad5: 0x5d,
  Numpad6: 0x5e, Numpad7: 0x5f, Numpad8: 0x60, Numpad9: 0x61, Numpad0: 0x62,
  NumpadDecimal: 0x63, IntlBackslash: 0x64, ContextMenu: 0x65,
  F13: 0x68, F14: 0x69, F15: 0x6a, F16: 0x6b, F17: 0x6c, F18: 0x6d,
  F19: 0x6e, F20: 0x6f, F21: 0x70, F22: 0x71, F23: 0x72, F24: 0x73,
  ControlLeft: 0xe0, ShiftLeft: 0xe1, AltLeft: 0xe2, MetaLeft: 0xe3,
  ControlRight: 0xe4, ShiftRight: 0xe5, AltRight: 0xe6, MetaRight: 0xe7,
};

let advMacroRecording = false;
let advMacroRecordLast = 0;
const advMacroRecordKeys = new Map();

function advIdxMax() {
  return (advInfoCache && advInfoCache.idxMax) ? advInfoCache.idxMax : ADV_IDX_MAX_DFT;
}

function advMacroStepMax() {
  const max = (advInfoCache && advInfoCache.macroStepMax) ? advInfoCache.macroStepMax : ADV_MACRO_STEP_MAX;
  return Math.max(1, Math.min(255, max));
}

/* 按设备上报的宏步骤上限同步界面输入范围。 */
function advUpdateMacroLimits() {
  const max = advMacroStepMax();
  const nInput = document.getElementById('advMacroN');
  if (nInput) nInput.max = String(max);
  if ($advStepStart) $advStepStart.max = String(max - 1);
  if ($advStepCount) $advStepCount.max = String(max);
}

function advReadTimeMs(id, min, max, label) {
  const el = document.getElementById(id);
  const value = Number(el ? el.value : 0);
  if (!Number.isFinite(value)) throw new Error(tfmt`${label} 必须为数值`);
  if (value === 0) return 0;
  if (!Number.isInteger(value) || value < min || value > max) {
    throw new Error(tfmt`${label} 需为 0（默认）或 ${min}~${max} ms`);
  }
  return value;
}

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
  if (!raw) throw new Error(t('键码不能为空'));
  if (/^s:/i.test(raw)) {
    const v = advHex(raw.slice(2)) & 0xff;
    if (v === 0) throw new Error(tfmt`系统键码无效：${raw}`);
    return KC_BUILDERS.SYS(v);
  }
  if (/^c:/i.test(raw)) {
    const v = advHex(raw.slice(2)) & 0xffff;
    if (v === 0) throw new Error(tfmt`多媒体键码无效：${raw}`);
    return KC_BUILDERS.CSM(v);
  }
  if (/^b:/i.test(raw)) {
    const v = advHex(raw.slice(2)) & 0xff;
    if (v === 0) throw new Error(tfmt`鼠标按键掩码无效：${raw}`);
    return KC_BUILDERS.MS_BTN(v);
  }
  if (/^x:/i.test(raw)) {
    const v = advNumber(raw.slice(2), 5, 10, 5);
    return KC_BUILDERS.MS(v);
  }
  const usage = advHex(raw) & 0xff;
  if (usage === 0) throw new Error(tfmt`键盘键码无效：${raw}`);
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

/* DKS 可视化编辑：每行一个键码，拖动/单击 4 个阶段节点生成事件掩码。 */
function advDksFormatDepth(um) {
  const v = Number(um);
  if (!Number.isFinite(v) || v <= 0) return '--';
  return `${parseFloat((v / 1000).toFixed(2))}mm`;
}

function advDksKeyLabel(code) {
  const v = code >>> 0;
  const ty = (v >>> 1) & 0x1f;
  if (ty === 0) {
    const usage = (v >>> 24) & 0xff;
    if (typeof KC_USAGE_NAMES !== 'undefined' && KC_USAGE_NAMES[usage]) {
      return KC_USAGE_NAMES[usage];
    }
  }
  return advFormatKc(v);
}

/*
 * DKS 单行事件以“图元 token”保存，而不是只靠 8 bit 掩码反推：
 *   hold  = 连续按住区间 start→end（start<end）
 *   tap   = 某阶段单点触发（按下+抬起）
 *   partial = 外部读入的单边位残留
 * 同一行可同时有多个 tap、多个 hold；允许相邻区间共端点（链式 hold），
 * 也允许 hold 终点与 tap 共存。
 *
 * 按固件事件规则合成 8 bit key_event（bit(2a)=阶段a按下，bit(2a+1)=阶段a抬起）：
 *   - 某阶段有按下时，会自动抬起之前按下但未抬起的键码，因此链式 hold
 *     在前一段终点处不再写抬起位（如 hold0-1 + hold1-2 => 0x25，而不是 0x2d）；
 *   - hold 终点与 tap 共存时，该阶段按下+抬起就是点按，保留抬起位（如 0x0d）；
 *   - partial 单边位按原样保留，partial 按下同样会抑制该阶段的 hold 终点抬起位。
 */
function advDksTokensToMask(tokens) {
  let downMask = 0;
  let explicitUpMask = 0;
  let holdEndUpMask = 0;
  let holdStartStages = 0;
  let partialDownStages = 0;
  for (const tok of tokens || []) {
    if (tok.type === 'hold') {
      downMask |= 1 << (2 * tok.start);
      holdStartStages |= 1 << tok.start;
      holdEndUpMask |= 1 << (2 * tok.end + 1);
    } else if (tok.type === 'tap') {
      downMask |= 1 << (2 * tok.stage);
      explicitUpMask |= 1 << (2 * tok.stage + 1);
    } else if (tok.type === 'partial') {
      if (tok.kind === 'up') {
        explicitUpMask |= 1 << (2 * tok.stage + 1);
      } else {
        downMask |= 1 << (2 * tok.stage);
        partialDownStages |= 1 << tok.stage;
      }
    }
  }
  /* 终点处同时有新按下（链式 hold 起点或 partial 按下）时，按下本身已自动抬起旧 hold */
  const suppressStages = holdStartStages | partialDownStages;
  for (let s = 0; s < 4; s++) {
    if ((suppressStages & (1 << s)) !== 0) {
      holdEndUpMask &= ~(1 << (2 * s + 1));
    }
  }
  return (downMask | explicitUpMask | holdEndUpMask) & 0xff;
}

function advDksMaskText(mask) {
  const m = mask & 0xff;
  const bits = m.toString(2).padStart(8, '0');
  return `ev 0x${m.toString(16).toLowerCase().padStart(2, '0')} · 0b${bits.match(/../g).join(' ')}`;
}

/* 从固件 8 bit 掩码恢复可视化 token：按事件规则还原链式 hold、tap 与单边残留。 */
function advDksDecodeTokens(mask) {
  const m = mask & 0xff;
  const tokens = [];
  let open = -1;
  for (let s = 0; s < 4; s++) {
    const down = (m & (1 << (2 * s))) !== 0;
    const up = (m & (1 << (2 * s + 1))) !== 0;
    if (open >= 0) {
      if (down) {
        /* 本阶段有按下：旧 hold 在此自动抬起；若同时有抬起位，本阶段为点按 */
        tokens.push({ type: 'hold', start: open, end: s });
        open = -1;
        if (up) tokens.push({ type: 'tap', stage: s });
        else open = s;
      } else if (up) {
        tokens.push({ type: 'hold', start: open, end: s });
        open = -1;
      }
    } else if (down && up) {
      tokens.push({ type: 'tap', stage: s });
    } else if (down) {
      open = s;
    } else if (up) {
      tokens.push({ type: 'partial', stage: s, kind: 'up' });
    }
  }
  if (open >= 0) {
    tokens.push({ type: 'partial', stage: open, kind: 'down' });
  }
  return tokens;
}

function advDksTokensAtStage(tokens, stage) {
  const taps = [];
  const partial = [];
  const holdStart = [];
  const holdEnd = [];
  const holdCover = [];
  const holdSpan = [];
  for (const tok of tokens || []) {
    if (tok.type === 'tap' && tok.stage === stage) taps.push(tok);
    else if (tok.type === 'partial' && tok.stage === stage) partial.push(tok);
    else if (tok.type === 'hold') {
      if (tok.start === stage) holdStart.push(tok);
      if (tok.end === stage) holdEnd.push(tok);
      if (stage >= tok.start && stage < tok.end) holdCover.push(tok);
      if (stage >= tok.start && stage <= tok.end) holdSpan.push(tok);
    }
  }
  return { taps, partial, holdStart, holdEnd, holdCover, holdSpan };
}

/*
 * 在 token 表上设置/调整连续区间 [lo, hi]（lo<hi）或单点（lo==hi）：
 *  - origin 为被拖动/调整的原 token，会被替换；
 *  - 允许与已有区间仅端点相接（链式区间），例如 hold0-1 + hold1-2；
 *  - 清除新区间内部的旧区间/单点；端点上的单点保留，从而支持 hold 终点 + tap 共存。
 */
function advDksSetHoldTokens(baseTokens, origin, p, q) {
  const lo = Math.min(p, q);
  const hi = Math.max(p, q);
  const out = [];
  for (const tok of baseTokens || []) {
    if (origin && tok === origin) continue;
    if (tok.type === 'hold') {
      if (tok.end <= lo || tok.start >= hi) out.push(tok);
      continue;
    }
    if (tok.type === 'tap') {
      if (tok.stage > lo && tok.stage < hi) continue;
      out.push(tok);
      continue;
    }
    if (tok.type === 'partial') {
      if (tok.stage >= lo && tok.stage <= hi) continue;
      out.push(tok);
    }
  }
  if (lo === hi) {
    if (!out.some(tok => tok.type === 'tap' && tok.stage === lo)) {
      out.push({ type: 'tap', stage: lo });
    }
  } else if (!out.some(tok => tok.type === 'hold' && tok.start === lo && tok.end === hi)) {
    out.push({ type: 'hold', start: lo, end: hi });
  }
  return out;
}

function advDksParseDepths() {
  const topRaw = Number($advDksTop ? $advDksTop.value : NaN);
  const botRaw = Number($advDksBot ? $advDksBot.value : NaN);
  if (!Number.isFinite(topRaw) || !Number.isFinite(botRaw)) {
    throw new Error(t('DKS 深度必须为数值（单位 µm）'));
  }
  const top = Math.round(topRaw);
  const bot = Math.round(botRaw);
  if (top < 100 || top > 3900 || bot < 200 || bot > 4000 || bot < top + 100) {
    throw new Error(t('DKS 深度需满足：顶部 100~3900µm、底部 200~4000µm 且底部 ≥ 顶部 + 100µm'));
  }
  return { top, bot };
}

function advDksUpdateDepthLabels() {
  const top = advDksFormatDepth($advDksTop ? $advDksTop.value : NaN);
  const bot = advDksFormatDepth($advDksBot ? $advDksBot.value : NaN);
  for (const [id, text] of [
    ['advDksDepthTop0', top],
    ['advDksDepthBot0', bot],
    ['advDksDepthBot1', bot],
    ['advDksDepthTop1', top],
  ]) {
    const el = document.getElementById(id);
    if (el) el.textContent = text;
  }
}

function advDksSetNote(text, color = '') {
  if (!$advDksNote) return;
  $advDksNote.textContent = text;
  $advDksNote.style.color = color;
}

function advDksUpdateNote() {
  try {
    advDksParseDepths();
  } catch (error) {
    advDksSetNote(error.message || String(error), '#fc8181');
    return;
  }
  const unbound = advDksState.rows.filter(row => advDksTokensToMask(row.tokens) === 0).length;
  if (unbound > 0) {
    advDksSetNote(tfmt`有 ${unbound} 个键码尚未设置事件阶段：点击 + 添加单点，或拖动生成连续区间。`, '#f6c177');
    return;
  }
  advDksSetNote(t('单击 + 添加单点触发（圆点）；拖动生成连续区间（胶囊），多个区间首尾相接成链时，后一阶段按下会自动抬起前一阶段；末端仍可点 + 加单点；右键清除。'));
}

function advDksApplyLock() {
  if (!$advDksEditor) return;
  const full = advDksState.rows.length >= ADV_DKS_MAX_KEYS;
  for (const el of $advDksEditor.querySelectorAll('button, input')) {
    if (el.id === 'advDksAddBtn' || el === $advDksAddCode) {
      el.disabled = advDksLocked || full;
    } else {
      el.disabled = advDksLocked;
    }
  }
}

function advDksRefreshRow(rowIdx) {
  const row = advDksState.rows[rowIdx];
  const vrow = $advDksRows ? $advDksRows.querySelector(`.dks-vrow[data-row="${rowIdx}"]`) : null;
  if (!row || !vrow) return;
  const card = $advDksKeyList
    ? $advDksKeyList.querySelector(`.dks-key-card[data-row="${rowIdx}"]`) : null;
  const evEl = card ? card.querySelector('.dks-key-ev') : null;
  const mask = advDksTokensToMask(row.tokens);
  if (evEl) {
    evEl.textContent = advDksMaskText(mask);
  }
  const taps = new Set();
  const covered = new Set();
  const partial = new Set();
  for (const tok of row.tokens) {
    if (tok.type === 'tap') {
      taps.add(tok.stage);
    } else if (tok.type === 'hold') {
      /* 连续区间覆盖 [start, end)，结束阶段仍保留独立动作点（可显示 + 或单点圆点） */
      for (let s = tok.start; s < tok.end; s++) covered.add(s);
    } else if (tok.type === 'partial') {
      partial.add(tok.stage);
    }
  }
  for (const pill of vrow.querySelectorAll('.dks-pill')) pill.remove();
  for (const cell of vrow.querySelectorAll('.dks-cell')) {
    const s = Number(cell.dataset.stage);
    cell.classList.remove('tap', 'inside', 'partial');
    if (taps.has(s)) cell.classList.add('tap');
    else if (partial.has(s)) cell.classList.add('partial');
    else if (covered.has(s)) cell.classList.add('inside');
  }
  for (const tok of row.tokens) {
    if (tok.type !== 'hold' || tok.start >= tok.end) continue;
    const pill = document.createElement('span');
    pill.className = 'dks-pill';
    pill.style.left = `calc((${tok.start} + 0.5) * 25% - 10px)`;
    pill.style.width = `calc((${tok.end} - ${tok.start}) * 25%)`;
    vrow.insertBefore(pill, vrow.firstChild);
  }
}

function advDksRender() {
  if (!$advDksKeyList || !$advDksRows) return;
  advDksUpdateDepthLabels();
  $advDksKeyList.textContent = '';
  $advDksRows.textContent = '';
  if ($advDksCount) $advDksCount.textContent = `${advDksState.rows.length}/${ADV_DKS_MAX_KEYS}`;

  if (advDksState.rows.length === 0) {
    const emptyKeys = document.createElement('div');
    emptyKeys.className = 'dks-row-empty';
    emptyKeys.textContent = t('未绑定键码');
    $advDksKeyList.appendChild(emptyKeys);
    const emptyRows = document.createElement('div');
    emptyRows.className = 'dks-row-empty';
    emptyRows.textContent = t('添加键码后点击 + 添加单点，或拖动生成连续区间');
    $advDksRows.appendChild(emptyRows);
  } else {
    advDksState.rows.forEach((row, idx) => {
      const card = document.createElement('div');
      card.className = 'dks-key-card';
      card.dataset.row = String(idx);
      const info = document.createElement('div');
      info.className = 'dks-key-info';
      const main = document.createElement('b');
      main.textContent = advDksKeyLabel(row.code);
      main.title = advFormatKc(row.code);
      const codeEl = document.createElement('small');
      codeEl.className = 'dks-key-code';
      codeEl.textContent = advFormatKc(row.code);
      const evEl = document.createElement('small');
      evEl.className = 'dks-key-ev';
      evEl.textContent = advDksMaskText(advDksTokensToMask(row.tokens));
      info.append(main, codeEl, evEl);
      const del = document.createElement('button');
      del.type = 'button';
      del.className = 'dks-key-del';
      del.textContent = '×';
      del.title = t('移除该键码');
      del.addEventListener('click', () => {
        if (advDksLocked) return;
        advDksState.rows.splice(idx, 1);
        advDksDrag = null;
        advDksRender();
      });
      card.append(info, del);
      $advDksKeyList.appendChild(card);

      const vrow = document.createElement('div');
      vrow.className = 'dks-vrow';
      vrow.dataset.row = String(idx);
      for (let s = 0; s < 4; s++) {
        const cell = document.createElement('button');
        cell.type = 'button';
        cell.className = 'dks-cell';
        cell.dataset.row = String(idx);
        cell.dataset.stage = String(s);
        cell.title = tfmt`阶段${s} ${ADV_DKS_STAGE_NAMES[s]}（bit${2 * s} 按下 / bit${2 * s + 1} 抬起）：单击 + 添加/移除单点，拖动生成或调整连续区间，右键清除`;
        const plus = document.createElement('span');
        plus.className = 'dks-plus';
        plus.textContent = '+';
        const node = document.createElement('span');
        node.className = 'dks-node';
        cell.append(plus, node);
        vrow.appendChild(cell);
      }
      $advDksRows.appendChild(vrow);
      advDksRefreshRow(idx);
    });
  }
  advDksApplyLock();
  advDksUpdateNote();
}

function advDksFindCell(target) {
  if (!target || !target.closest) return null;
  const cell = target.closest('.dks-cell');
  if (!cell || !$advDksEditor || !$advDksEditor.contains(cell)) return null;
  return cell;
}

/* 单击阶段：空白 + 添加单点；已有单点则移除（不影响经过该点的连续区间）。 */
function advDksToggleStage(rowIdx, stage) {
  const row = advDksState.rows[rowIdx];
  if (!row) return false;
  const info = advDksTokensAtStage(row.tokens, stage);
  if (info.taps.length) {
    row.tokens = row.tokens.filter(tok => !(tok.type === 'tap' && tok.stage === stage));
  } else if (info.holdCover.length) {
    /* 连续区间的起点/内部没有 +，不能添加单点 */
    return false;
  } else if (info.partial.length) {
    row.tokens = row.tokens.filter(tok => !(tok.type === 'partial' && tok.stage === stage));
  } else {
    /* 空白 + 或连续区间终点：追加单点，终点可与 hold 共存 */
    row.tokens = [...row.tokens, { type: 'tap', stage }];
  }
  advDksRefreshRow(rowIdx);
  advDksUpdateNote();
  return true;
}

function advDksOnPointerDown(e) {
  const cell = advDksFindCell(e.target);
  if (!cell || advDksLocked || (e.pointerType === 'mouse' && e.button !== 0)) return;
  const rowIdx = Number(cell.dataset.row);
  const stage = Number(cell.dataset.stage);
  const row = advDksState.rows[rowIdx];
  if (!row) return;
  const baseTokens = row.tokens.map(tok => ({ ...tok }));
  const info = advDksTokensAtStage(baseTokens, stage);
  let mode = 'new';
  let origin = null;
  if (info.taps.length) {
    mode = 'tap';
    origin = info.taps[0];
  } else if (info.holdStart.length) {
    mode = 'start';
    origin = info.holdStart[0];
  } else if (info.holdCover.length) {
    mode = 'end';
    origin = info.holdCover[0];
  } else if (info.holdEnd.length) {
    mode = 'end';
    origin = info.holdEnd[0];
  } else if (info.partial.length) {
    mode = 'tap';
    origin = info.partial[0];
  }
  e.preventDefault();
  advDksDrag = {
    row: rowIdx,
    startStage: stage,
    lastStage: stage,
    pointerId: e.pointerId,
    mode,
    origin,
    baseTokens,
    moved: false,
  };
}

function advDksOnPointerMove(e) {
  if (!advDksDrag) return;
  if (advDksDrag.pointerId !== undefined && e.pointerId !== advDksDrag.pointerId) return;
  const el = document.elementFromPoint(e.clientX, e.clientY);
  const cell = advDksFindCell(el);
  if (!cell) return;
  const rowIdx = Number(cell.dataset.row);
  const stage = Number(cell.dataset.stage);
  if (rowIdx !== advDksDrag.row || stage === advDksDrag.lastStage) return;
  const drag = advDksDrag;
  const row = advDksState.rows[rowIdx];
  if (!row) return;
  drag.moved = true;
  drag.lastStage = stage;
  if (drag.mode === 'new' || drag.mode === 'tap') {
    row.tokens = advDksSetHoldTokens(drag.baseTokens, drag.origin, drag.startStage, stage);
  } else if (drag.mode === 'start' && drag.origin) {
    const fixed = drag.origin.end;
    row.tokens = advDksSetHoldTokens(
      drag.baseTokens, drag.origin, Math.min(stage, fixed), Math.max(stage, fixed));
  } else if (drag.mode === 'end' && drag.origin) {
    const fixed = drag.origin.start;
    row.tokens = advDksSetHoldTokens(
      drag.baseTokens, drag.origin, Math.min(fixed, stage), Math.max(fixed, stage));
  }
  advDksRefreshRow(rowIdx);
  advDksUpdateNote();
}

function advDksOnPointerUp(e) {
  if (!advDksDrag) return;
  if (advDksDrag.pointerId !== undefined && e && e.pointerId !== undefined &&
      e.pointerId !== advDksDrag.pointerId) return;
  const drag = advDksDrag;
  advDksDrag = null;
  if (!drag.moved) {
    advDksToggleStage(drag.row, drag.startStage);
  } else {
    advDksUpdateNote();
  }
}

function advDksOnCellClick(e) {
  if (advDksLocked || e.detail !== 0) return;
  const cell = advDksFindCell(e.target);
  if (!cell) return;
  advDksToggleStage(Number(cell.dataset.row), Number(cell.dataset.stage));
}

function advDksOnContextMenu(e) {
  if (advDksLocked) return;
  const cell = advDksFindCell(e.target);
  if (!cell) return;
  const rowIdx = Number(cell.dataset.row);
  const stage = Number(cell.dataset.stage);
  const row = advDksState.rows[rowIdx];
  if (!row) return;
  const info = advDksTokensAtStage(row.tokens, stage);
  let tokens = row.tokens;
  if (info.taps.length) {
    tokens = tokens.filter(tok => !(tok.type === 'tap' && tok.stage === stage));
  } else if (info.partial.length) {
    tokens = tokens.filter(tok => !(tok.type === 'partial' && tok.stage === stage));
  } else if (info.holdSpan.length) {
    const target = info.holdStart[0] || info.holdEnd[0] || info.holdSpan[0];
    tokens = tokens.filter(tok => tok !== target);
  } else {
    return;
  }
  e.preventDefault();
  advDksDrag = null;
  row.tokens = tokens;
  advDksRefreshRow(rowIdx);
  advDksUpdateNote();
}

function advDksAddKey() {
  if (advDksLocked || !$advDksAddCode) return;
  if (advDksState.rows.length >= ADV_DKS_MAX_KEYS) {
    advDksSetNote(tfmt`DKS 最多绑定 ${ADV_DKS_MAX_KEYS} 个键码。`, '#fc8181');
    return;
  }
  const raw = String($advDksAddCode.value || '').trim();
  if (!raw) return;
  try {
    const code = advParseOutput(raw) >>> 0;
    if (advDksState.rows.some(row => (row.code >>> 0) === code)) {
      throw new Error(tfmt`键码 ${advFormatKc(code)} 已存在`);
    }
    advDksState.rows.push({ code, tokens: [] });
    $advDksAddCode.value = '';
    advDksDrag = null;
    advDksRender();
  } catch (error) {
    advDksSetNote(error.message || String(error), '#fc8181');
  }
}

function advDksLoadItem(item) {
  if ($advDksTop) $advDksTop.value = String(item.topDepth || 700);
  if ($advDksBot) $advDksBot.value = String(item.botDepth || 3500);
  const rows = [];
  const codes = item.codes || [];
  const events = item.events || [];
  for (let i = 0; i < codes.length && i < ADV_DKS_MAX_KEYS; i++) {
    if (!codes[i]) continue;
    rows.push({ code: codes[i] >>> 0, tokens: advDksDecodeTokens(events[i] || 0) });
  }
  advDksState.rows = rows;
  advDksDrag = null;
  advDksRender();
}

function advDksDefaultItem() {
  return {
    topDepth: 700,
    botDepth: 3500,
    codes: [advParseOutput('0x04'), advParseOutput('0x07')],
    events: [0x21, 0x30],
  };
}

function advDksSerialize(item) {
  const { top, bot } = advDksParseDepths();
  if (advDksState.rows.length < 1) throw new Error(t('DKS 至少需要 1 个键码'));
  if (advDksState.rows.length > ADV_DKS_MAX_KEYS) {
    throw new Error(tfmt`DKS 最多绑定 ${ADV_DKS_MAX_KEYS} 个键码`);
  }
  item.topDepth = top;
  item.botDepth = bot;
  item.codes = [];
  item.events = [];
  for (const row of advDksState.rows) {
    if (!row.code) throw new Error(t('DKS 存在空键码'));
    const mask = advDksTokensToMask(row.tokens);
    if (mask === 0) {
      throw new Error(tfmt`键码 ${advDksKeyLabel(row.code)} 尚未设置事件阶段`);
    }
    item.codes.push(row.code >>> 0);
    item.events.push(mask);
  }
  if (!item.events.some(ev => ev !== 0)) {
    throw new Error(t('至少需要为 1 个键码配置事件阶段'));
  }
}

function advDksInit() {
  if (!$advDksEditor) return;
  $advDksEditor.addEventListener('pointerdown', advDksOnPointerDown);
  window.addEventListener('pointermove', advDksOnPointerMove);
  window.addEventListener('pointerup', advDksOnPointerUp);
  window.addEventListener('pointercancel', advDksOnPointerUp);
  if ($advDksRows) {
    $advDksRows.addEventListener('click', advDksOnCellClick);
    $advDksRows.addEventListener('contextmenu', advDksOnContextMenu);
  }
  if ($advDksTop) {
    $advDksTop.addEventListener('input', () => {
      advDksUpdateDepthLabels();
      advDksUpdateNote();
    });
  }
  if ($advDksBot) {
    $advDksBot.addEventListener('input', () => {
      advDksUpdateDepthLabels();
      advDksUpdateNote();
    });
  }
  if ($advDksAddBtn) $advDksAddBtn.addEventListener('click', advDksAddKey);
  if ($advDksAddCode) {
    $advDksAddCode.addEventListener('keydown', e => {
      if (e.key === 'Enter') {
        e.preventDefault();
        advDksAddKey();
      }
    });
  }
  advDksLoadItem(advDksDefaultItem());
}

function advParseOutputList(text, min, max) {
  const parts = String(text || '').split(/[\s,;]+/).filter(Boolean);
  if (parts.length < min || parts.length > max) {
    throw new Error(tfmt`需要 ${min}~${max} 个键码，当前 ${parts.length} 个`);
  }
  return parts.map(advParseOutput);
}

function advParseKeyList(text, min, max) {
  const parts = String(text || '').split(/[\s,;]+/).filter(Boolean);
  if (parts.length < min || parts.length > max) {
    throw new Error(tfmt`需要 ${min}~${max} 个物理键索引，当前 ${parts.length} 个`);
  }
  return parts.map(part => {
    const value = Number.parseInt(part, 10);
    if (!Number.isFinite(value) || value < 0 || value > 255) {
      throw new Error(tfmt`物理键索引无效：${part}`);
    }
    return value;
  });
}

function advParseNumList(text, min, max) {
  const parts = String(text || '').split(/[\s,;]+/).filter(Boolean);
  if (parts.length < min || parts.length > max) {
    throw new Error(tfmt`需要 ${min}~${max} 个数值，当前 ${parts.length} 个`);
  }
  return parts.map(part => {
    const value = Number(part);
    if (!Number.isFinite(value) || value < 0) {
      throw new Error(tfmt`数值无效：${part}`);
    }
    return Math.round(value);
  });
}

/* 32 B 上线条目；DKS 为 46 B（2 B idx + 44 B 载荷）。各类型时间字段随定义编码。 */
function advDecodeEntry(ty, buf) {
  const item = {
    ty,
    idx: readLe16(buf, 0),
    flags: ty === 10 ? 0 : buf[2],
  };

  if (ty === 0) {
    const n = Math.min(buf[3], 4);
    const outN = Math.min(buf[8], 4);
    item.keys = [];
    item.out = [];
    for (let i = 0; i < n; i++) item.keys.push(buf[4 + i]);
    item.term = readLe16(buf, 10);
    item.tapHold = readLe16(buf, 12);
    for (let i = 0; i < outN; i++) item.out.push(readLe32(buf, 16 + i * 4));
  } else if (ty === 1) {
    const n = Math.min(buf[3], 4);
    item.keys = [];
    for (let i = 0; i < n; i++) item.keys.push(readLe32(buf, 8 + i * 4));
  } else if (ty === 2) {
    item.target = readLe32(buf, 4);
  } else if (ty === 3) {
    item.n = Math.min(buf[3], advMacroStepMax());
    item.tapHold = readLe16(buf, 4);
  } else if (ty === 4) {
    item.tapMs = readLe16(buf, 4);
    item.tapHold = readLe16(buf, 6);
    item.tap = readLe32(buf, 8);
    item.hold = readLe32(buf, 12);
  } else if (ty === 5) {
    item.tapMs = readLe16(buf, 4);
    item.code = readLe32(buf, 8);
  } else if (ty === 6 || ty === 7) {
    item.code1 = readLe32(buf, 4);
    item.code2 = readLe32(buf, 8);
    item.mode = buf[12];
  } else if (ty === 8) {
    item.depths = [readLe16(buf, 4), readLe16(buf, 6), readLe16(buf, 8)];
    item.codes = [readLe32(buf, 12), readLe32(buf, 16), readLe32(buf, 20)];
  } else if (ty === 9) {
    item.tapHold = readLe16(buf, 4);
    item.code = readLe32(buf, 8);
    item.releaseCode = readLe32(buf, 12);
  } else if (ty === 10) {
    item.topDepth = readLe16(buf, 2);
    item.botDepth = readLe16(buf, 4);
    item.codes = [];
    item.events = [];
    for (let i = 0; i < 8; i++) {
      const code = readLe32(buf, 6 + i * 4) >>> 0;
      const ev = buf[38 + i];
      if (code === 0) continue;
      item.codes.push(code);
      item.events.push(ev);
    }
  }
  return item;
}

function advWireLen(ty) {
  return ty === 10 ? CC.ADV_DKS_DEF_WIRE_LEN : CC.ADV_DEF_WIRE_LEN;
}

function advEncodeEntry(item) {
  const buf = new Uint8Array(advWireLen(item.ty));
  writeLe16(buf, 0, item.idx & 0xffff);
  if (item.ty !== 10) buf[2] = item.flags & 0xff;

  if (item.ty === 0) {
    buf[3] = item.keys.length;
    for (let i = 0; i < item.keys.length; i++) buf[4 + i] = item.keys[i];
    buf[8] = item.out.length;
    writeLe16(buf, 10, item.term & 0xffff);
    writeLe16(buf, 12, item.tapHold & 0xffff);
    for (let i = 0; i < item.out.length; i++) writeLe32(buf, 16 + i * 4, item.out[i]);
  } else if (item.ty === 1) {
    buf[3] = item.keys.length;
    for (let i = 0; i < item.keys.length; i++) writeLe32(buf, 8 + i * 4, item.keys[i]);
  } else if (item.ty === 2) {
    writeLe32(buf, 4, item.target);
  } else if (item.ty === 3) {
    buf[3] = item.n;
    writeLe16(buf, 4, item.tapHold & 0xffff);
  } else if (item.ty === 4) {
    writeLe16(buf, 4, item.tapMs & 0xffff);
    writeLe16(buf, 6, item.tapHold & 0xffff);
    writeLe32(buf, 8, item.tap);
    writeLe32(buf, 12, item.hold);
  } else if (item.ty === 5) {
    writeLe16(buf, 4, item.tapMs & 0xffff);
    writeLe32(buf, 8, item.code);
  } else if (item.ty === 6 || item.ty === 7) {
    writeLe32(buf, 4, item.code1);
    writeLe32(buf, 8, item.code2);
    buf[12] = item.mode & 0xff;
  } else if (item.ty === 8) {
    for (let i = 0; i < 3; i++) writeLe16(buf, 4 + i * 2, item.depths[i]);
    for (let i = 0; i < 3; i++) writeLe32(buf, 12 + i * 4, item.codes[i]);
  } else if (item.ty === 9) {
    writeLe16(buf, 4, item.tapHold & 0xffff);
    writeLe32(buf, 8, item.code);
    writeLe32(buf, 12, item.releaseCode);
  } else if (item.ty === 10) {
    writeLe16(buf, 2, item.topDepth);
    writeLe16(buf, 4, item.botDepth);
    for (let i = 0; i < item.codes.length && i < 8; i++) {
      writeLe32(buf, 6 + i * 4, item.codes[i] >>> 0);
      buf[38 + i] = item.events[i] & 0xff;
    }
  }
  return buf;
}

function advDefSummary(item) {
  switch (item.ty) {
    case 0:
      return `${(item.keys || []).join('+')} → ${(item.out || []).map(advFormatKc).join('+')}` +
        ` · ${item.term || 30}/${item.tapHold || 10}ms`;
    case 1:
      return (item.keys || []).map(advFormatKc).join('+');
    case 2:
      return `→ ${advFormatKc(item.target || 0)}`;
    case 3:
      return tfmt`${item.n || 0} 步 · ${item.tapHold || 10}ms`;
    case 4:
      return `${advFormatKc(item.tap || 0)} / ${advFormatKc(item.hold || 0)}` +
        ` · ${item.tapMs || 200}/${item.tapHold || 10}ms`;
    case 5:
      return `${advFormatKc(item.code || 0)} · ${item.tapMs || 200}ms`;
    case 6:
    case 7:
      return `${advFormatKc(item.code1 || 0)} / ${advFormatKc(item.code2 || 0)} · ${ADV_SOCD_MODE_NAMES[item.mode] || item.mode}`;
    case 8:
      return tfmt`深度 ${(item.depths || []).join('/')} → ${(item.codes || []).map(advFormatKc).join('/')}`;
    case 9:
      return tfmt`${advFormatKc(item.code || 0)} → 松手 ${advFormatKc(item.releaseCode || 0)}` +
        ` · ${item.tapHold || 10}ms`;
    case 10: {
      const binds = (item.codes || []).map((c, i) =>
        `${c ? advFormatKc(c) : '0'}:0x${((item.events || [])[i] || 0).toString(16).padStart(2, '0')}`);
      return tfmt`深度 ${item.topDepth || 0}/${item.botDepth || 0}µm · ${binds.join(' ')}`;
    }
    default:
      return '';
  }
}

function advNeedKeys(ty) {
  if (ty === 0) return { min: 2, max: 4 };
  if (ty === 6 || ty === 7) return { min: 2, max: 2 };
  return { min: 1, max: 1 };
}

function advKeyLabel(ki) {
  if (typeof activeKeyboardLayout !== 'undefined' && activeKeyboardLayout) {
    for (const row of activeKeyboardLayout.rows) {
      for (const [name, index] of row) {
        if (index === ki) return name.replace('\n', ' ');
      }
    }
  }
  return `K${ki}`;
}

function advDecodeMap(code) {
  if (code === undefined) return null;
  const type = (code >>> 1) & 0x1f;
  if (type !== 3) return null;
  const ty = (code >>> 6) & 0x1f;
  const raw = (code >>> 16) & 0xffff;
  const socd = ty === 6 || ty === 7;
  return {
    ty,
    raw,
    slot: socd ? (raw >> 1) : raw,
    side: socd ? (raw & 1) : 0,
  };
}

function advFindDef(ty, slot) {
  return advDefsCache.find(entry => entry.ty === ty && entry.slot === slot) || null;
}

function advComboOwner(ki) {
  return advDefsCache.find(entry => entry.ty === 0 && (entry.keys || []).includes(ki)) || null;
}

function advBoundOnKey(ki) {
  const mapped = advDecodeMap(kcValues.get(kcCacheKey(kcLayerIndex, ki)));
  if (mapped) return mapped;
  const combo = advComboOwner(ki);
  if (combo) return { ty: 0, slot: combo.slot, side: 0, raw: combo.slot };
  return null;
}

function advCollectBound() {
  const items = [];
  const seen = new Set();
  const indices = [...advKeyEls.keys()].sort((a, b) => a - b);
  for (const ki of indices) {
    const bound = advBoundOnKey(ki);
    if (!bound) continue;
    const id = `${bound.ty}:${bound.slot}`;
    if (seen.has(id)) continue;
    seen.add(id);
    const keys = [];
    if (bound.ty === 0) {
      const def = advFindDef(0, bound.slot);
      keys.push(...((def && def.keys) || [ki]));
    } else if (bound.ty === 6 || bound.ty === 7) {
      for (const other of indices) {
        const peer = advDecodeMap(kcValues.get(kcCacheKey(kcLayerIndex, other)));
        if (peer && peer.ty === bound.ty && peer.slot === bound.slot) keys.push(other);
      }
    } else {
      keys.push(ki);
    }
    const def = advFindDef(bound.ty, bound.slot);
    items.push({
      ty: bound.ty,
      slot: bound.slot,
      keys,
      def,
      label: `${ADV_SHORT_NAMES[bound.ty] || 'ADV'} · ${keys.map(advKeyLabel).join('+')}`,
    });
  }
  for (const def of advDefsCache) {
    if (def.ty !== 0) continue;
    const id = `0:${def.slot}`;
    if (seen.has(id)) continue;
    seen.add(id);
    items.push({
      ty: 0,
      slot: def.slot,
      keys: def.keys || [],
      def,
      label: `COMBO · ${(def.keys || []).map(advKeyLabel).join('+')}`,
    });
  }
  return items;
}

function advUpdateSlotLabel() {
  if (!$advSlotLabel) return;
  if (advWizard.mode === 'idle') {
    $advSlotLabel.textContent = t('未选择');
    return;
  }
  const ty = advWizard.ty;
  const keys = advWizard.keys.map(advKeyLabel).join(' + ') || t('未选键');
  $advSlotLabel.textContent = `${advTypeName(ty) || 'ADV'} · ${keys}`;
}

function advRenderTypeList() {
  if (!$advTypeList) return;
  $advTypeList.textContent = '';
  for (const item of ADV_TYPES) {
    const btn = document.createElement('button');
    btn.type = 'button';
    btn.className = `adv-type-btn${advWizard.ty === item.ty && advWizard.mode !== 'idle' ? ' selected' : ''}`;
    btn.innerHTML = `${t(item.name)}<small>${t(ADV_TYPE_HINTS[item.ty] || '')}</small>`;
    btn.addEventListener('click', () => advStartType(item.ty));
    $advTypeList.appendChild(btn);
  }
}

function advRenderLayers() {
  if (!$advLayers) return;
  $advLayers.textContent = '';
  for (let layer = 0; layer < kcLayerCount; layer++) {
    const btn = document.createElement('button');
    btn.type = 'button';
    btn.className = `kc-layer${layer === kcLayerIndex ? ' active' : ''}`;
    btn.textContent = layer === 0 ? t('主层') : `Fn${layer}`;
    btn.addEventListener('click', () => selectLayer(layer));
    $advLayers.appendChild(btn);
  }
}

function renderAdvKeyboard() {
  if (!$advKeyboard) return;
  advKeyEls = buildKeyboard($advKeyboard, advOnKeyClick);
  advSyncKeyboard();
  if (typeof syncKeycapSize === 'function') syncKeycapSize();
}

function advSyncKeyboard() {
  const layer = kcLayerIndex;
  for (const [index, el] of advKeyEls) {
    const code = kcValues.get(kcCacheKey(layer, index));
    const label = el.root.dataset.label;
    const bound = advBoundOnKey(index);
    const picked = advWizard.keys.includes(index);
    el.value.textContent = bound
      ? (ADV_SHORT_NAMES[bound.ty] || 'ADV')
      : (code === undefined ? label : kcDescribe(code));
    el.value.classList.toggle('set', true);
    el.root.classList.toggle('adv-bound', Boolean(bound));
    el.root.classList.toggle('adv-pick', picked);
    el.root.classList.toggle('selected', picked);
    el.root.title = bound
      ? `${label} · ${advTypeName(bound.ty) || 'ADV'}`
      : tfmt`${label} · 索引 ${index}`;
  }
  if ($advSelectedKeys) {
    $advSelectedKeys.textContent = advWizard.keys.length
      ? tfmt`已选：${advWizard.keys.map(advKeyLabel).join(' + ')}`
      : t('尚未选择物理键');
  }
  const comboInput = document.getElementById('advComboKeys');
  if (comboInput && advWizard.ty === 0) comboInput.value = advWizard.keys.join(',');
}

function advRenderList() {
  if (!$advList) return;
  $advList.textContent = '';
  const items = advCollectBound();
  $advListInfo.textContent = tfmt`${items.length} 个`;

  if (items.length === 0) {
    const hint = document.createElement('div');
    hint.className = 'hint';
    if (!device?.opened) hint.textContent = t('连接设备后读取已激活的高级键。');
    else if (advDefsLoading) hint.textContent = t('正在读取...');
    else if (advDefsLoaded) hint.textContent = t('尚未绑定高级键。选择左侧类型后点键盘即可创建。');
    else hint.textContent = t('正在读取...');
    $advList.appendChild(hint);
    return;
  }

  for (const item of items) {
    const row = document.createElement('div');
    row.className = 'adv-item-row';
    const btn = document.createElement('button');
    btn.type = 'button';
    const selected = advWizard.mode === 'edit' && advWizard.ty === item.ty && advWizard.idx === item.slot;
    btn.className = `adv-item${selected ? ' selected' : ''}`;
    btn.textContent = `${item.label}  ${item.def ? advDefSummary(item.def) : ''}`;
    btn.title = tfmt`${advTypeName(item.ty) || 'ADV'} · 点击编辑`;
    btn.addEventListener('click', () => advEditBound(item));
    const del = document.createElement('button');
    del.type = 'button';
    del.className = 'danger adv-item-del';
    del.textContent = '×';
    del.title = t('解除绑定');
    del.addEventListener('click', event => {
      event.stopPropagation();
      advUnbindItem(item);
    });
    row.appendChild(btn);
    row.appendChild(del);
    $advList.appendChild(row);
  }
}

function advSelectSlot(ty, slot) {
  const item = advCollectBound().find(entry => entry.ty === ty && entry.slot === slot);
  if (item) advEditBound(item);
}

function advRenderFields() {
  const idle = advWizard.mode === 'idle';
  const type = advNumber($advType.value, 0, ADV_TYPE_NAMES.length - 1, 0);
  if ($advFlagsField) $advFlagsField.style.display = idle || type === 10 ? 'none' : '';
  if ($advFields) $advFields.style.display = idle ? 'none' : '';
  for (const row of $advFields.querySelectorAll('[data-adv]')) {
    const types = row.dataset.adv.split(',').map(Number);
    row.style.display = !idle && types.includes(type) ? '' : 'none';
  }
}

function advNewDefaults(ty) {
  $advFlags.value = '0';
  $advComboTerm.value = '0';
  $advComboTapHold.value = '0';
  $advMacroTapHold.value = '0';
  $advMtTapMs.value = '0';
  $advMtTapHold.value = '0';
  $advTglTapMs.value = '0';
  $advEndTapHold.value = '0';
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
  advDksLoadItem(advDksDefaultItem());
}

function advApplyDef(item) {
  $advType.value = String(item.ty);
  $advIdx.value = String(item.slot);
  $advFlags.value = String(item.flags || 0);

  if (item.ty === 0) {
    document.getElementById('advComboKeys').value = (item.keys || []).join(',');
    document.getElementById('advComboOut').value = (item.out || []).map(advFormatKc).join(',');
    $advComboTerm.value = String(item.term || 0);
    $advComboTapHold.value = String(item.tapHold || 0);
  } else if (item.ty === 1) {
    document.getElementById('advChord').value = (item.keys || []).map(advFormatKc).join(',');
  } else if (item.ty === 2) {
    document.getElementById('advReplace').value = advFormatKc(item.target || 0);
  } else if (item.ty === 3) {
    document.getElementById('advMacroN').value = String(item.n || 1);
    $advMacroTapHold.value = String(item.tapHold || 0);
    if ($advStepStart) $advStepStart.value = '0';
    if ($advStepCount) $advStepCount.value = String(Math.min(item.n || 1, advMacroStepMax()));
  } else if (item.ty === 4) {
    document.getElementById('advMtTap').value = advFormatKc(item.tap || 0);
    document.getElementById('advMtHold').value = advFormatKc(item.hold || 0);
    $advMtTapMs.value = String(item.tapMs || 0);
    $advMtTapHold.value = String(item.tapHold || 0);
  } else if (item.ty === 5) {
    document.getElementById('advTglCode').value = advFormatKc(item.code || 0);
    $advTglTapMs.value = String(item.tapMs || 0);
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
    $advEndTapHold.value = String(item.tapHold || 0);
  } else if (item.ty === 10) {
    advDksLoadItem(item);
  }
  advRenderFields();
  advUpdateSlotLabel();
  advRenderList();
  advRefreshControls();
}

function advSerializeDef(idx) {
  const ty = advNumber($advType.value, 0, ADV_TYPE_NAMES.length - 1, 0);
  const item = {
    ty,
    idx,
    flags: advNumber($advFlags.value, 0, 255, 0),
  };

  if (ty === 0) {
    const comboKeys = (advWizard.keys.length >= 2)
      ? advWizard.keys.slice()
      : advParseKeyList(document.getElementById('advComboKeys').value, 2, 4);
    item.keys = comboKeys;
    item.out = advParseOutputList(document.getElementById('advComboOut').value, 1, 4);
    if (item.keys.length < 2 || item.keys.length > 4) throw new Error(t('组合键需要选择 2~4 个物理键'));
    if (new Set(item.keys).size !== item.keys.length) throw new Error(t('物理键索引不能重复'));
    item.term = advReadTimeMs('advComboTerm', 5, 200, 'COMBO term_ms');
    item.tapHold = advReadTimeMs('advComboTapHold', 2, 100, 'COMBO tap_hold_ms');
  } else if (ty === 1) {
    item.keys = advParseOutputList(document.getElementById('advChord').value, 1, 4);
  } else if (ty === 2) {
    item.target = advParseOutput(document.getElementById('advReplace').value);
  } else if (ty === 3) {
    item.n = advNumber(document.getElementById('advMacroN').value, 1, advMacroStepMax(), 1);
    item.tapHold = advReadTimeMs('advMacroTapHold', 2, 100, 'MACRO tap_hold_ms');
  } else if (ty === 4) {
    item.tap = advParseOutput(document.getElementById('advMtTap').value);
    item.hold = advParseOutput(document.getElementById('advMtHold').value);
    item.tapMs = advReadTimeMs('advMtTapMs', 10, 1000, 'MT tap_ms');
    item.tapHold = advReadTimeMs('advMtTapHold', 2, 100, 'MT tap_hold_ms');
  } else if (ty === 5) {
    item.code = advParseOutput(document.getElementById('advTglCode').value);
    item.tapMs = advReadTimeMs('advTglTapMs', 10, 1000, 'TGL tap_ms');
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
    item.tapHold = advReadTimeMs('advEndTapHold', 2, 100, 'END tap_hold_ms');
  } else if (ty === 10) {
    advDksSerialize(item);
  }
  return advEncodeEntry(item);
}

async function advReadInfo(force = false) {
  if (advBusy && !force) return;
  const target = findCcTarget();
  if (!target) {
    advSetState(t('没有找到 CC IN/OUT 端点。'), 'err');
    return;
  }
  advBusy = true;
  advRefreshControls();
  advSetState(t('正在读取高级键信息...'));
  try {
    const data = await ccCall(target, client => client.readPayload(
      CC.CMD_ADV, CC.ADV_INFO, CC.ADV_INFO_LEN, { label: t('高级键信息') }
    ));
    const counts = [];
    for (let ty = 0; ty < ADV_TYPES.length; ty++) {
      counts.push(readLe16(data, 12 + ty * 2));
    }
    advInfoCache = {
      version: readLe16(data, 0),
      totalBytes: readLe16(data, 2),
      usedBytes: readLe16(data, 4),
      freeBytes: readLe16(data, 6),
      macroStepMax: readLe16(data, 8),
      idxMax: readLe16(data, 10),
      counts,
    };
    advUpdateMacroLimits();
    if ($advInfo) {
      $advInfo.textContent =
        tfmt`INFO v${advInfoCache.version} · 共享区 ${advInfoCache.usedBytes}/${advInfoCache.totalBytes} B` +
        tfmt` · 空闲 ${advInfoCache.freeBytes} B · 宏每槽 ${advInfoCache.macroStepMax} 步` +
        tfmt` · 下标上限 ${advInfoCache.idxMax}`;
    }
    const parts = [];
    for (let ty = 0; ty < ADV_TYPES.length; ty++) {
      if (counts[ty] > 0) parts.push(`${ADV_SHORT_NAMES[ty]}×${counts[ty]}`);
    }
    if ($advGlobalInfo) {
      $advGlobalInfo.textContent =
        tfmt`已用 ${advInfoCache.usedBytes} / ${advInfoCache.totalBytes} B` +
        (parts.length > 0 ? ` · ${parts.join(' · ')}` : t(' · 暂无定义'));
    }
    advSetState(t('信息已读取。选择类型后在键盘上点选物理键，配置完成即可绑定。'));
  } catch (error) {
    advSetState(tfmt`读取失败：${error.message || error}`, 'err');
  } finally {
    advBusy = false;
    advRefreshControls();
  }
}

async function advLoadDefs() {
  if (advDefsLoading || advBusy) return;
  const target = findCcTarget();
  if (!target) {
    advSetState(t('没有找到 CC IN/OUT 端点。'), 'err');
    return;
  }

  advDefsLoading = true;
  advBusy = true;
  advRefreshControls();
  advSetState(t('正在读取已绑定的高级键...'));
  try {
    const defs = [];
    const keys = [...advKeyEls.keys()].sort((a, b) => a - b);
    await ccCall(target, async client => {
      const seen = new Set();
      for (const ki of keys) {
        const payload = Uint8Array.of(kcLayerIndex & 0xff, ki & 0xff);
        const data = await client.readPayload(
          CC.CMD_ADV, CC.ADV_GET_KEY, CC.ADV_GET_KEY_HDR,
          { payload, label: tfmt`读取键 ${ki} 高级键` }
        );
        const ty = data[0];
        if (ty === CC.ADV_KEY_NONE) continue;
        const idx = readLe16(data, 2);
        const id = `${ty}:${idx}`;
        if (seen.has(id)) continue;
        if (data.length < CC.ADV_GET_KEY_HDR + advWireLen(ty)) {
          throw new Error(tfmt`键 ${ki} 的高级键响应长度异常`);
        }
        seen.add(id);
        const item = advDecodeEntry(ty, data.subarray(CC.ADV_GET_KEY_HDR));
        item.ty = ty;
        item.slot = idx;
        item.label = `${ADV_SHORT_NAMES[ty]}${idx}`;
        defs.push(item);
      }
    });
    defs.sort((a, b) => (a.ty - b.ty) || (a.slot - b.slot));
    advDefsCache = defs;
    advDefsLoaded = true;
    advRenderList();
    advUpdateSlotLabel();
    advSyncKeyboard();
    if (typeof renderPicker === 'function') renderPicker();
    advSetState(tfmt`已读取 ${defs.length} 个高级键定义。`);
  } catch (error) {
    advDefsCache = [];
    advDefsLoaded = false;
    advRenderList();
    advSetState(tfmt`读取高级键列表失败：${error.message || error}`, 'err');
  } finally {
    advDefsLoading = false;
    advBusy = false;
    advRefreshControls();
  }
}

async function advRefreshAll() {
  await advReadInfo();
  if (typeof readKeycodeLayer === 'function') {
    await readKeycodeLayer();
  }
  await advLoadDefs();
  advRenderLayers();
  advRenderTypeList();
  advSyncKeyboard();
  advRenderList();
}

async function advRefreshAfterWrite() {
  advBusy = false;
  await advRefreshAll();
}

function renderAdvPicker(wrap) {
  wrap.textContent = '';
  const hint = document.createElement('span');
  hint.className = 'muted';
  hint.textContent = t('高级键请到“高级键”页选择类型并绑定物理键，完成后立即生效。');
  wrap.appendChild(hint);
}

function advStartType(ty) {
  if (advBusy) return;
  if (advMacroRecording) advMacroRecordStop(t('已切换类型，录制停止'));
  advWizard.mode = 'pick';
  advWizard.ty = ty;
  advWizard.keys = [];
  advWizard.idx = null;
  $advType.value = String(ty);
  $advIdx.value = '0';
  advNewDefaults(ty);
  advRenderFields();
  advRenderTypeList();
  advRenderFields();
  advUpdateSlotLabel();
  if ($advWizardTitle) $advWizardTitle.textContent = advTypeName(ty) || t('配置高级键');
  const need = advNeedKeys(ty);
  if ($advBindHint) {
    $advBindHint.textContent = need.max === 1
      ? t('在键盘上点选一个物理键')
      : tfmt`在键盘上点选 ${need.min}${need.max > need.min ? '~' + need.max : ''} 个物理键`;
  }
  advSetState(tfmt`已选择 ${advTypeName(ty)}，请在键盘上点选物理键。`);
  advSyncKeyboard();
  advRefreshControls();
}

function advCancelWizard() {
  if (advMacroRecording) advMacroRecordStop(t('已取消，录制停止'));
  advWizard.mode = 'idle';
  advWizard.keys = [];
  advWizard.idx = null;
  advRenderFields();
  advUpdateSlotLabel();
  advRenderTypeList();
  advSyncKeyboard();
  if ($advBindHint) $advBindHint.textContent = t('选择类型后，在键盘上点选要绑定的物理键');
  if ($advWizardTitle) $advWizardTitle.textContent = t('配置高级键');
  advSetState(t('已取消。'));
  advRefreshControls();
}

function advFillKeyDefaults() {
  const ty = advWizard.ty;
  const ki = advWizard.keys[0];
  if (ki === undefined) return;
  const code = kcValues.get(kcCacheKey(kcLayerIndex, ki));
  const live = (code !== undefined && advDecodeMap(code) === null) ? code : 0;
  if (ty === 4 && live) {
    document.getElementById('advMtHold').value = advFormatKc(live);
  } else if (ty === 5 && live) {
    document.getElementById('advTglCode').value = advFormatKc(live);
  } else if ((ty === 6 || ty === 7) && advWizard.keys.length === 2) {
    const a = kcValues.get(kcCacheKey(kcLayerIndex, advWizard.keys[0]));
    const b = kcValues.get(kcCacheKey(kcLayerIndex, advWizard.keys[1]));
    if (a !== undefined && advDecodeMap(a) === null) {
      document.getElementById(ty === 6 ? 'advSocdCode1' : 'advRsCode1').value = advFormatKc(a);
    }
    if (b !== undefined && advDecodeMap(b) === null) {
      document.getElementById(ty === 6 ? 'advSocdCode2' : 'advRsCode2').value = advFormatKc(b);
    }
  }
}

function advOnKeyClick(index) {
  if (advBusy) return;
  const bound = advBoundOnKey(index);
  if (advWizard.mode === 'idle') {
    if (bound) {
      const item = advCollectBound().find(entry => entry.ty === bound.ty && entry.slot === bound.slot);
      if (item) advEditBound(item);
      return;
    }
    advSetState(t('请先在左侧选择高级键类型。'), 'warn');
    return;
  }
  if (advWizard.mode === 'edit' && bound &&
      !(bound.ty === advWizard.ty && bound.slot === advWizard.idx)) {
    const item = advCollectBound().find(entry => entry.ty === bound.ty && entry.slot === bound.slot);
    if (item) advEditBound(item);
    return;
  }

  const need = advNeedKeys(advWizard.ty);
  const pos = advWizard.keys.indexOf(index);
  if (pos >= 0) {
    advWizard.keys.splice(pos, 1);
  } else if (advWizard.keys.length < need.max) {
    advWizard.keys.push(index);
  } else if (need.max === 1) {
    advWizard.keys = [index];
  } else {
    advSetState(tfmt`该类型最多选择 ${need.max} 个物理键。`, 'warn');
    return;
  }

  if (advWizard.keys.length >= need.min) {
    advWizard.mode = advWizard.mode === 'edit' ? 'edit' : 'config';
    advFillKeyDefaults();
    if ($advBindHint) $advBindHint.textContent = t('配置参数后点“完成”，高级键会立即绑定到所选物理键');
  } else {
    advWizard.mode = 'pick';
  }
  advUpdateSlotLabel();
  advSyncKeyboard();
  advRefreshControls();
}

async function advEditBound(item) {
  if (advBusy) return;
  if (advMacroRecording) advMacroRecordStop(t('已切换绑定，录制停止'));
  const target = findCcTarget();
  if (!target) {
    advSetState(t('没有找到 CC IN/OUT 端点。'), 'err');
    return;
  }
  const ki = item.keys[0];
  advBusy = true;
  advRefreshControls();
  advSetState(tfmt`正在读取 ${item.label}...`);
  try {
    const payload = Uint8Array.of(kcLayerIndex & 0xff, ki & 0xff);
    const data = await ccCall(target, client => client.readPayload(
      CC.CMD_ADV, CC.ADV_GET_KEY, CC.ADV_GET_KEY_HDR,
      { payload, label: tfmt`读取 ${item.label}` }
    ));
    const ty = data[0];
    if (ty === CC.ADV_KEY_NONE) throw new Error(t('该键当前没有高级键'));
    const idx = readLe16(data, 2);
    const def = advDecodeEntry(ty, data.subarray(CC.ADV_GET_KEY_HDR));
    def.ty = ty;
    def.slot = idx;
    def.idx = idx;
    advWizard.mode = 'edit';
    advWizard.ty = ty;
    advWizard.idx = idx;
    advWizard.keys = item.keys.slice();
    $advIdx.value = String(idx);
    advApplyDef(def);
    if (ty === 3) await advReadSteps();
    advRenderTypeList();
    if ($advWizardTitle) $advWizardTitle.textContent = tfmt`编辑 ${advTypeName(ty)}`;
    if ($advBindHint) $advBindHint.textContent = t('修改后点“完成”保存；点“解除绑定”可恢复默认键码');
    advSetState(tfmt`${item.label} 已载入，可直接修改。`);
  } catch (error) {
    advSetState(tfmt`读取绑定失败：${error.message || error}`, 'err');
  } finally {
    advBusy = false;
    advSyncKeyboard();
    advRefreshControls();
  }
}

async function advWriteMacroSteps(client, slot) {
  const text = String($advSteps.value || '');
  const lines = text.split(/\r?\n/).map(line => line.trim()).filter(Boolean);
  if (lines.length === 0) throw new Error(t('宏至少需要 1 步'));
  const steps = [];
  for (const line of lines) {
    const parts = line.split(/\s+/);
    if (parts.length < 3) throw new Error(tfmt`宏步骤格式错误：${line}`);
    const delay = Number(parts[0]);
    const op = Number(parts[1]);
    const code = advParseOutput(parts[2]);
    steps.push({ delay, op, code });
  }
  const chunk = advStepChunkSize(findCcTarget());
  for (let start = 0; start < steps.length; start += chunk) {
    const slice = steps.slice(start, start + chunk);
    const payload = new Uint8Array(6 + slice.length * 8);
    writeLe16(payload, 0, slot);
    writeLe16(payload, 2, start);
    writeLe16(payload, 4, slice.length);
    slice.forEach((step, i) => {
      const off = 6 + i * 8;
      writeLe32(payload, off, step.code);
      writeLe16(payload, off + 4, step.delay & 0xffff);
      payload[off + 6] = step.op & 0xff;
    });
    await client.statusRequest(CC.CMD_ADV, CC.ADV_STEP_SET, {
      payload,
      label: tfmt`写入宏步骤 ${start}..${start + slice.length - 1}`,
    });
  }
  document.getElementById('advMacroN').value = String(steps.length);
}

async function advSaveDef() {
  const target = findCcTarget();
  if (!target) {
    advSetState(t('没有找到 CC IN/OUT 端点。'), 'err');
    return;
  }
  const ty = advWizard.ty;
  const need = advNeedKeys(ty);
  if (advWizard.keys.length < need.min) {
    advSetState(tfmt`请先选择 ${need.min} 个物理键。`, 'err');
    return;
  }
  const idx = advWizard.idx == null ? 0xffff : advWizard.idx;
  let def;
  try {
    def = advSerializeDef(idx);
    if (ty === 3) {
      const lines = String($advSteps.value || '').split(/\r?\n/).map(line => line.trim()).filter(Boolean);
      if (lines.length === 0) throw new Error(t('宏至少需要 1 步，可先录制或填写步骤'));
      document.getElementById('advMacroN').value = String(lines.length);
      def = advSerializeDef(idx);
    }
  } catch (error) {
    advSetState(error.message || String(error), 'err');
    return;
  }
  const payload = new Uint8Array(CC.ADV_BIND_HDR_LEN + advWireLen(ty));
  payload[0] = kcLayerIndex & 0xff;
  payload[1] = ty;
  payload[2] = advWizard.keys[0] ?? CC.ADV_KEY_NONE;
  payload[3] = (ty === 6 || ty === 7) ? (advWizard.keys[1] ?? CC.ADV_KEY_NONE) : CC.ADV_KEY_NONE;
  payload.set(def, CC.ADV_BIND_HDR_LEN);

  advBusy = true;
  advRefreshControls();
  advSetState(tfmt`正在绑定 ${advTypeName(ty)}...`);
  try {
    const rsp = await ccCall(target, async client => {
      const data = await client.readPayload(CC.CMD_ADV, CC.ADV_BIND, CC.ADV_BIND_RSP_LEN, {
        payload,
        label: tfmt`绑定 ${advTypeName(ty)}`,
      });
      const boundIdx = readLe16(data, 0);
      if (ty === 3) {
        await advWriteMacroSteps(client, boundIdx);
      }
      return data;
    });
    const boundIdx = readLe16(rsp, 0);
    $advIdx.value = String(boundIdx);
    advWizard.idx = boundIdx;
    advWizard.mode = 'edit';
    advSetState(tfmt`${advTypeName(ty)} 已绑定到 ${advWizard.keys.map(advKeyLabel).join(' + ')}。`);
    await advRefreshAfterWrite();
    await advInvalidateKeymap();
    advSetState(tfmt`${advTypeName(ty)} 已绑定到 ${advWizard.keys.map(advKeyLabel).join(' + ')}。`);
  } catch (error) {
    advSetState(tfmt`绑定失败：${error.message || error}`, 'err');
  } finally {
    advBusy = false;
    advRefreshControls();
  }
}

async function advInvalidateKeymap() {
  if (typeof kcValues === 'undefined') return;
  kcValues.clear();
  if (typeof syncKeycaps === 'function') syncKeycaps();
  if (typeof readKeycodeLayer === 'function') {
    await readKeycodeLayer();
  } else if (typeof autoReadKeymap === 'function') {
    autoReadKeymap();
  }
}

async function advUnbindItem(item) {
  if (advBusy) return;
  const target = findCcTarget();
  if (!target) {
    advSetState(t('没有找到 CC IN/OUT 端点。'), 'err');
    return;
  }
  const ki = item.keys[0];
  if (ki === undefined) {
    advSetState(t('找不到要解除的物理键。'), 'err');
    return;
  }
  const payload = Uint8Array.of(kcLayerIndex & 0xff, ki & 0xff);
  advBusy = true;
  advRefreshControls();
  advSetState(tfmt`正在解除 ${item.label}...`);
  try {
    await ccCall(target, client => client.statusRequest(
      CC.CMD_ADV, CC.ADV_UNBIND,
      { payload, label: tfmt`解除 ${item.label}` }
    ));
    advBusy = false;
    advCancelWizard();
    await advRefreshAll();
    await advInvalidateKeymap();
    advSetState(tfmt`已解除 ${item.label}。`);
  } catch (error) {
    advSetState(tfmt`解除失败：${error.message || error}`, 'err');
  } finally {
    advBusy = false;
    advRefreshControls();
  }
}

async function advDeleteDef() {
  const item = advCollectBound().find(entry =>
    entry.ty === advWizard.ty && entry.slot === advWizard.idx);
  if (!item) {
    advSetState(t('请先选择要解除的高级键。'), 'err');
    return;
  }
  await advUnbindItem(item);
}

async function advReset() {
  const target = findCcTarget();
  if (!target) {
    advSetState(t('没有找到 CC IN/OUT 端点。'), 'err');
    return;
  }
  advBusy = true;
  advRefreshControls();
  advSetState(t('正在恢复默认...'));
  try {
    const payload = new Uint8Array(4);
    writeLe32(payload, 0, ADV_RESET_ALL_OPTIONS);
    await ccCall(target, client => client.statusRequest(CC.CMD_SYS, CC.SYS_RESET, {
      payload,
      label: t('恢复全部高级键'),
      timeoutMs: 5000,
    }));
    advSetState(t('已恢复默认值。'));
    await advRefreshAfterWrite();
    $advSteps.value = '';
    $advStepCount.value = '1';
    $advStepInfo.textContent = '--';
    await advInvalidateKeymap();
  } catch (error) {
    advSetState(tfmt`恢复失败：${error.message || error}`, 'err');
  } finally {
    advBusy = false;
    advRefreshControls();
  }
}

async function advResetType() {
  const target = findCcTarget();
  if (!target) {
    advSetState(t('没有找到 CC IN/OUT 端点。'), 'err');
    return;
  }
  const ty = Number($advResetType.value);
  const label = advTypeName(ty) || tfmt`类型 ${ty}`;
  const payload = new Uint8Array(4);
  writeLe32(payload, 0, ADV_RESET_OPTIONS[ty] >>> 0);
  advBusy = true;
  advRefreshControls();
  advSetState(tfmt`正在恢复 ${label}...`);
  try {
    await ccCall(target, client => client.statusRequest(CC.CMD_SYS, CC.SYS_RESET, {
      payload,
      label: tfmt`恢复 ${label} 出厂设置`,
      timeoutMs: 5000,
    }));
    advBusy = false;
    await advRefreshAll();
    await advInvalidateKeymap();
    advSetState(tfmt`已恢复 ${label} 出厂设置，其他类型保留。`);
  } catch (error) {
    advSetState(tfmt`恢复失败：${error.message || error}`, 'err');
  } finally {
    advBusy = false;
    advRefreshControls();
  }
}

/* 统计当前步骤编辑区有效行数。 */
function advMacroStepLines() {
  return String($advSteps.value || '').split(/\r?\n/).map(line => line.trim()).filter(Boolean);
}

/* 追加一条录制步骤；超过步数上限返回 false。 */
function advMacroRecordAppend(delay, op, usage) {
  const max = advMacroStepMax();
  const lines = advMacroStepLines();
  if (lines.length >= max) return false;
  const code = KC_BUILDERS.KBD(usage);
  lines.push(`${delay} ${op} ${advFormatKc(code)}`);
  $advSteps.value = lines.join('\n');
  $advStepStart.value = '0';
  $advStepCount.value = String(lines.length);
  /* 录制时同步宏定义的步骤数，保存定义后即可按完整步数校验和播放。 */
  const nInput = document.getElementById('advMacroN');
  if (nInput && lines.length >= 1) {
    nInput.value = String(Math.min(lines.length, max));
  }
  if ($advStepInfo) $advStepInfo.textContent = tfmt`录制中 · ${lines.length}/${max}`;
  return true;
}

/* 录制按键事件：keydown 记为 DOWN(1)，keyup 记为 UP(2)，delay 为距上一事件的毫秒数。 */
function advMacroRecordOnKey(event) {
  if (!advMacroRecording) return;
  const usage = ADV_DOM_CODE_USAGE[event.code || ''];
  if (!usage) return;
  event.preventDefault();
  event.stopPropagation();
  if (event.stopImmediatePropagation) event.stopImmediatePropagation();
  if (event.repeat) return;

  const op = event.type === 'keydown' ? 1 : 2;
  const max = advMacroStepMax();
  /* keydown 需要为后续 keyup 预留一步，避免最后留下未闭合的 DOWN。 */
  if ((op === 1) && ((advMacroStepLines().length + 2) > max)) {
    advMacroRecordStop(tfmt`剩余步骤不足以记录完整按键，录制停止（上限 ${max} 步）`);
    return;
  }
  const now = performance.now();
  let delay = 0;
  if (advMacroRecordLast !== 0) {
    delay = Math.round(now - advMacroRecordLast);
    if (!Number.isFinite(delay) || delay < 0) delay = 0;
    if (delay > 60000) delay = 60000;
  }
  if (!advMacroRecordAppend(delay, op, usage)) {
    advMacroRecordStop(tfmt`已达到最大步骤数 ${max}，录制停止`);
    return;
  }
  advMacroRecordLast = now;
  if (op === 1) {
    advMacroRecordKeys.set(usage, (advMacroRecordKeys.get(usage) || 0) + 1);
  } else {
    const left = (advMacroRecordKeys.get(usage) || 0) - 1;
    if (left > 0) advMacroRecordKeys.set(usage, left);
    else advMacroRecordKeys.delete(usage);
  }
  if ($advRecordState) {
    $advRecordState.textContent = tfmt`录制中 · ${advMacroStepLines().length}/${max} 步`;
  }
}

function advMacroRecordOnBlur() {
  if (advMacroRecording) advMacroRecordStop(t('窗口失焦，录制停止'));
}

/* 停止录制：补齐仍按住的键为 UP 步骤，避免留下未闭合的 DOWN。 */
function advMacroRecordStop(message) {
  if (!advMacroRecording) return;
  advMacroRecording = false;
  window.removeEventListener('keydown', advMacroRecordOnKey, true);
  window.removeEventListener('keyup', advMacroRecordOnKey, true);
  window.removeEventListener('blur', advMacroRecordOnBlur);
  if (advMacroRecordKeys.size > 0 && $advSteps) {
    const now = performance.now();
    for (const usage of [...advMacroRecordKeys.keys()]) {
      let delay = advMacroRecordLast ? Math.round(now - advMacroRecordLast) : 0;
      if (!Number.isFinite(delay) || delay < 0) delay = 0;
      if (delay > 60000) delay = 60000;
      if (!advMacroRecordAppend(delay, 2, usage)) break;
      advMacroRecordLast = now;
    }
    advMacroRecordKeys.clear();
  }
  if ($btnAdvStepsRecord) $btnAdvStepsRecord.textContent = t('开始录制');
  if ($advRecordState) {
    const count = advMacroStepLines().length;
    $advRecordState.textContent = message || tfmt`已停止 · ${count} 步，可编辑后点“保存步骤”`;
  }
  if ($advStepInfo) $advStepInfo.textContent = tfmt`已录制 ${advMacroStepLines().length} 步`;
  advRefreshControls();
}

/* 开始录制：要求当前类型为 MACRO；清空编辑区并开始监听键盘按下/抬起。 */
function advMacroRecordStart() {
  if (advMacroRecording) return;
  const ty = Number($advType.value);
  if (ty !== 3) {
    advSetState(t('请先选择 MACRO 类型并选中/新建一个宏槽位。'), 'warn');
    return;
  }
  if (!$advSteps) return;
  $advSteps.value = '';
  $advStepStart.value = '0';
  $advStepCount.value = '1';
  $advStepInfo.textContent = tfmt`录制中 · 0/${advMacroStepMax()}`;
  advMacroRecordLast = 0;
  advMacroRecordKeys.clear();
  advMacroRecording = true;
  if (document.activeElement && typeof document.activeElement.blur === 'function') {
    document.activeElement.blur();
  }
  window.addEventListener('keydown', advMacroRecordOnKey, true);
  window.addEventListener('keyup', advMacroRecordOnKey, true);
  window.addEventListener('blur', advMacroRecordOnBlur);
  if ($btnAdvStepsRecord) $btnAdvStepsRecord.textContent = t('停止录制');
  if ($advRecordState) {
    $advRecordState.textContent = t('录制中：直接按键（记录按下/抬起及毫秒间隔），再次点击停止');
  }
  advRefreshControls();
}

function advFormatSteps(data, count) {
  const lines = [];
  for (let i = 0; i < count; i++) {
    const offset = i * 8;
    /* kadv_step_t 布局：code @0（4B）、delay @4（2B）、op @6（1B）、rsv @7。 */
    const code = readLe32(data, offset);
    const delay = readLe16(data, offset + 4);
    const op = data[offset + 6];
    lines.push(`${delay} ${op} ${advFormatKc(code)}`);
  }
  return lines.join('\n');
}

/* 单帧最多能传多少步：请求额外带 6 B 头，响应带 4 B CC 头，取更严格的一侧。 */
function advStepChunkSize(target) {
  const maxData = (target && target.maxDataSize)
    ? target.maxDataSize
    : (CC.MAX_FRAME_SIZE - RG.HEADER_SIZE - CC.HEADER_SIZE);
  return Math.max(1, Math.floor((maxData - 6) / 8));
}

async function advReadSteps() {
  const target = findCcTarget();
  if (!target) {
    advSetState(t('没有找到 CC IN/OUT 端点。'), 'err');
    return;
  }
  if (advMacroRecording) advMacroRecordStop(t('录制已停止'));
  const ty = Number($advType.value);
  if (ty !== 3) {
    advSetState(t('请先选择 MACRO 类型并选中一个宏槽位。'), 'warn');
    return;
  }
  const stepMax = advMacroStepMax();
  const slot = advNumber($advIdx.value, 0, advIdxMax(), 0);
  const start = advNumber($advStepStart.value, 0, stepMax - 1, 0);
  const count = advNumber($advStepCount.value, 1, stepMax, 1);
  if (start + count > stepMax) {
    advSetState(tfmt`步骤范围超出 ${stepMax} 步上限。`, 'err');
    return;
  }
  const chunk = advStepChunkSize(target);

  advBusy = true;
  advRefreshControls();
  advSetState(tfmt`正在读取 MACRO${slot} 步骤 ${start}..${start + count - 1}...`);
  try {
    const data = new Uint8Array(count * 8);
    await ccCall(target, async client => {
      for (let done = 0; done < count; ) {
        const n = Math.min(chunk, count - done);
        const payload = new Uint8Array(6);
        writeLe16(payload, 0, slot);
        writeLe16(payload, 2, start + done);
        writeLe16(payload, 4, n);
        const part = await client.readPayload(
          CC.CMD_ADV, CC.ADV_STEP_GET, n * 8,
          { payload, label: tfmt`读取宏步骤 ${start + done}..${start + done + n - 1}` }
        );
        data.set(part.subarray(0, n * 8), done * 8);
        done += n;
      }
    });
    $advSteps.value = advFormatSteps(data, count);
    $advStepInfo.textContent = `MACRO${slot} · ${start}..${start + count - 1}`;
    advSetState(t('宏步骤已读取。'));
  } catch (error) {
    advSetState(tfmt`读取步骤失败：${error.message || error}`, 'err');
  } finally {
    advBusy = false;
    advRefreshControls();
  }
}

async function advSaveSteps() {
  const target = findCcTarget();
  if (!target) {
    advSetState(t('没有找到 CC IN/OUT 端点。'), 'err');
    return;
  }
  if (advMacroRecording) advMacroRecordStop(t('录制已停止'));
  const ty = Number($advType.value);
  if (ty !== 3) {
    advSetState(t('请先选择 MACRO 类型并选中一个宏槽位。'), 'warn');
    return;
  }
  const stepMax = advMacroStepMax();
  const slot = advNumber($advIdx.value, 0, advIdxMax(), 0);
  const start = advNumber($advStepStart.value, 0, stepMax - 1, 0);
  const lines = $advSteps.value.split(/\r?\n/).map(line => line.trim()).filter(Boolean);
  if (lines.length === 0 || start + lines.length > stepMax) {
    advSetState(tfmt`步骤数必须为 1~${stepMax} 行，且不能超过 ${stepMax} 步上限。`, 'err');
    return;
  }
  const steps = [];
  try {
    lines.forEach((line, index) => {
      const parts = line.split(/\s+/);
      if (parts.length !== 3) throw new Error(tfmt`第 ${index + 1} 行格式应为：delay op code`);
      const delay = Number(parts[0]);
      const op = Number(parts[1]);
      if (!Number.isFinite(delay) || delay < 0 || delay > 60000) {
        throw new Error(tfmt`第 ${index + 1} 行 delay 无效`);
      }
      if (!Number.isFinite(op) || op < 0 || op > 2) {
        throw new Error(tfmt`第 ${index + 1} 行 op 必须是 0/1/2`);
      }
      steps.push({ delay, op, code: advParseOutput(parts[2]) });
    });
  } catch (error) {
    advSetState(error.message || String(error), 'err');
    return;
  }
  const chunk = advStepChunkSize(target);

  advBusy = true;
  advRefreshControls();
  advSetState(tfmt`正在保存 MACRO${slot} 步骤并提交...`);
  $advStepCount.value = String(steps.length);
  try {
    await ccCall(target, async client => {
      for (let done = 0; done < steps.length; ) {
        const n = Math.min(chunk, steps.length - done);
        const payload = new Uint8Array(6 + n * 8);
        writeLe16(payload, 0, slot);
        writeLe16(payload, 2, start + done);
        writeLe16(payload, 4, n);
        for (let i = 0; i < n; i++) {
          const step = steps[done + i];
          const offset = 6 + i * 8;
          /* 与固件 kadv_step_t 布局一致：code @0、delay @4、op @6、rsv @7。 */
          writeLe32(payload, offset, step.code);
          writeLe16(payload, offset + 4, step.delay);
          payload[offset + 6] = step.op;
        }
        await client.statusRequest(CC.CMD_ADV, CC.ADV_STEP_SET, {
          payload,
          label: tfmt`保存宏步骤 ${start + done}..${start + done + n - 1}`,
        });
        done += n;
      }
    });
    advSetState(t('宏步骤已保存。'));
    await advRefreshAfterWrite();
  } catch (error) {
    advSetState(tfmt`保存步骤失败：${error.message || error}`, 'err');
  } finally {
    advBusy = false;
    advRefreshControls();
  }
}

function advRefreshControls() {
  const busy = advBusy || isFirmwareActive() || kcBusy || sysBusy || ccQueryPromise !== null;
  const ready = Boolean(device?.opened) && links.length > 0 && findCcTarget() !== null;
  const need = advNeedKeys(advWizard.ty);
  const canSave = ready && !busy && advWizard.keys.length >= need.min &&
    (advWizard.mode === 'config' || advWizard.mode === 'edit');

  if (advMacroRecording && !ready) {
    advMacroRecordStop(t('设备已断开，录制停止'));
  }
  if (!ready) {
    advInfoCache = null;
    if ($advInfo) $advInfo.textContent = t('高级键信息未读取');
    if ($advGlobalInfo) $advGlobalInfo.textContent = '--';
    if (advDefsCache.length > 0) {
      advDefsCache = [];
      advDefsLoaded = false;
      advRenderList();
      advUpdateSlotLabel();
      if (typeof renderPicker === 'function') renderPicker();
    }
  }

  for (const button of [
    $btnAdvDelete, $btnAdvInfo, $btnAdvSave, $btnAdvCancel, $btnAdvReset,
    $btnAdvResetType, $btnAdvStepsRead, $btnAdvStepsSave,
  ]) {
    if (button) button.disabled = busy || !ready;
  }
  for (const input of [
    $advIdx, $advType, $advFlags, $advComboTerm, $advComboTapHold,
    $advMacroTapHold, $advMtTapMs, $advMtTapHold, $advTglTapMs, $advEndTapHold,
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
    document.getElementById('advDksTop'), document.getElementById('advDksBot'),
  ]) {
    if (input) input.disabled = busy || !ready;
  }
  advDksLocked = busy || !ready;
  advDksApplyLock();
  if ($btnAdvSave) $btnAdvSave.disabled = !canSave;
  if ($btnAdvCancel) $btnAdvCancel.disabled = busy || advWizard.mode === 'idle';
  if ($btnAdvDelete) {
    $btnAdvDelete.disabled = busy || !ready || advWizard.mode !== 'edit';
  }
  if ($btnAdvStepsRecord) {
    $btnAdvStepsRecord.disabled = busy || !ready || (advWizard.ty !== 3);
    $btnAdvStepsRecord.textContent = advMacroRecording ? t('停止录制') : t('开始录制');
  }
}

function advInit() {
  advDksInit();
  advUpdateMacroLimits();
  advRenderFields();
  advRenderTypeList();
  advRenderLayers();
  renderAdvKeyboard();
  advRenderList();
  advRefreshControls();
  advSetState(t('连接设备后选择类型，点选物理键并完成绑定。'));
}

if ($advType) {
  $advType.addEventListener('change', () => {
    if (advMacroRecording) advMacroRecordStop(t('已切换类型，录制停止'));
    advRenderFields();
    advUpdateSlotLabel();
    advRenderList();
    advRefreshControls();
  });
}
if ($btnAdvDelete) $btnAdvDelete.addEventListener('click', () => advDeleteDef());
if ($btnAdvInfo) $btnAdvInfo.addEventListener('click', () => advRefreshAll());
if ($btnAdvSave) $btnAdvSave.addEventListener('click', () => advSaveDef());
if ($btnAdvCancel) $btnAdvCancel.addEventListener('click', () => advCancelWizard());
if ($btnAdvReset) $btnAdvReset.addEventListener('click', () => advReset());
if ($btnAdvResetType) $btnAdvResetType.addEventListener('click', () => advResetType());
if ($btnAdvStepsRead) $btnAdvStepsRead.addEventListener('click', () => advReadSteps());
if ($btnAdvStepsSave) $btnAdvStepsSave.addEventListener('click', () => advSaveSteps());
if ($btnAdvStepsRecord) {
  $btnAdvStepsRecord.addEventListener('click', () => {
    if (advMacroRecording) advMacroRecordStop();
    else advMacroRecordStart();
  });
}

advInit();
