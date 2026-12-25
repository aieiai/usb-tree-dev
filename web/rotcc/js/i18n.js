'use strict';

/*
 * 多语言运行时。
 * 新增语言：
 * 1. 在 I18N_LOCALES 增加 { id, name, htmlLang }
 * 2. 复制 js/i18n/en.js 为 js/i18n/<id>.js 并翻译
 * 3. 在 index.html 里、本文件之后加载该语言包
 * 未翻译的条目会回退到英文，再回退到中文源文案。
 */

const I18N_STORE_KEY = `${String(APP_NAME).toLowerCase()}-lang`;
const I18N_DEFAULT = 'en';
const I18N_SOURCE = 'zh';

const I18N_LOCALES = [
  { id: 'en', name: 'English', htmlLang: 'en' },
  { id: 'zh', name: '中文', htmlLang: 'zh-CN' },
];

const I18N_TABLES = Object.create(null);
const I18N_NAME_TABLES = Object.create(null);

function registerLocaleTables(id, table, nameTable) {
  I18N_TABLES[id] = table || Object.create(null);
  I18N_NAME_TABLES[id] = nameTable || Object.create(null);
}

function localeMeta(id) {
  return I18N_LOCALES.find(item => item.id === id) || I18N_LOCALES[0];
}

function isKnownLocale(id) {
  return I18N_LOCALES.some(item => item.id === id);
}

let currentLang = I18N_DEFAULT;

function readStoredLang() {
  try {
    const stored = localStorage.getItem(I18N_STORE_KEY);
    if (isKnownLocale(stored)) return stored;
  } catch (error) {
    /* ignore private-mode storage errors */
  }
  return I18N_DEFAULT;
}

function lookupText(source, nameMode) {
  if (currentLang === I18N_SOURCE) return source;
  const tables = nameMode
    ? [I18N_NAME_TABLES[currentLang], I18N_TABLES[currentLang],
       I18N_NAME_TABLES[I18N_DEFAULT], I18N_TABLES[I18N_DEFAULT]]
    : [I18N_TABLES[currentLang], I18N_TABLES[I18N_DEFAULT]];
  for (const table of tables) {
    if (table && table[source]) return table[source];
  }
  return source;
}

function applyVars(text, vars) {
  const merged = Object.assign({ name: typeof APP_NAME === 'string' ? APP_NAME : '' }, vars || {});
  let out = text;
  for (const [key, value] of Object.entries(merged)) {
    out = out.split(`{${key}}`).join(String(value));
  }
  return out;
}

function t(text, vars) {
  if (text == null) return '';
  return applyVars(lookupText(String(text), false), vars);
}

function tfmt(strings, ...values) {
  const key = strings.reduce(
    (acc, part, index) => acc + part + (index < values.length ? `{${index}}` : ''),
    ''
  );
  const vars = {};
  values.forEach((value, index) => {
    vars[index] = value;
  });
  return t(key, vars);
}

function tn(name) {
  if (name == null) return '';
  return applyVars(lookupText(String(name), true));
}

function applyBrand() {
  const name = typeof APP_NAME === 'string' ? APP_NAME : '';
  for (const el of document.querySelectorAll('[data-brand]')) {
    el.textContent = name;
  }
}

function fillLangSelect() {
  const select = document.getElementById('selLang');
  if (!select) return;
  const previous = select.value;
  select.textContent = '';
  for (const locale of I18N_LOCALES) {
    const option = document.createElement('option');
    option.value = locale.id;
    option.textContent = locale.name;
    select.appendChild(option);
  }
  select.value = isKnownLocale(previous) ? previous : currentLang;
}

function applyDomI18n(root = document) {
  document.documentElement.lang = localeMeta(currentLang).htmlLang;
  document.title = t('{name} 键盘配置');
  applyBrand();

  for (const el of root.querySelectorAll('[data-i18n]')) {
    el.textContent = t(el.getAttribute('data-i18n'));
  }
  for (const el of root.querySelectorAll('[data-i18n-html]')) {
    el.innerHTML = t(el.getAttribute('data-i18n-html'));
  }
  for (const el of root.querySelectorAll('[data-i18n-title]')) {
    el.title = t(el.getAttribute('data-i18n-title'));
  }
  for (const el of root.querySelectorAll('[data-i18n-placeholder]')) {
    el.placeholder = t(el.getAttribute('data-i18n-placeholder'));
  }
  for (const el of root.querySelectorAll('[data-i18n-aria]')) {
    el.setAttribute('aria-label', t(el.getAttribute('data-i18n-aria')));
  }
  fillLangSelect();
}

function refreshLocalizedUi() {
  applyDomI18n();
  if (typeof renderPicker === 'function') renderPicker();
  if (typeof renderQuickSelect === 'function') renderQuickSelect();
  if (typeof renderLayers === 'function') renderLayers();
  if (typeof renderParamTabs === 'function') {
    renderParamTabs();
    if (typeof renderParamForm === 'function') {
      renderParamForm(null);
    }
  }
  if (typeof renderAxisTabs === 'function') renderAxisTabs();
  if (typeof renderAxisOptions === 'function') renderAxisOptions();
  if (typeof syncParamSelection === 'function') syncParamSelection();
  if (typeof syncAxisSelection === 'function') syncAxisSelection();
  if (typeof syncKeycaps === 'function') syncKeycaps();
  if (typeof renderInterfaces === 'function') renderInterfaces();
  if (typeof updateCcPacketInfo === 'function') updateCcPacketInfo();
  if (typeof advRenderTypeList === 'function') advRenderTypeList();
  if (typeof advRenderLayers === 'function') advRenderLayers();
  if (typeof advRenderList === 'function') advRenderList();
  if (typeof advUpdateSlotLabel === 'function') advUpdateSlotLabel();
  if (typeof advDksRender === 'function') advDksRender();
  if (typeof updateSensorState === 'function') updateSensorState();
  if (typeof sensorUpdateChartTitle === 'function') sensorUpdateChartTitle();
  if (typeof sensorUpdateRecordState === 'function') sensorUpdateRecordState();
  if (typeof sensorUpdateControls === 'function') sensorUpdateControls();
  if (typeof refreshControls === 'function') refreshControls();
  if (typeof refreshConnectionStatus === 'function') refreshConnectionStatus();
}

function setLang(lang) {
  currentLang = isKnownLocale(lang) ? lang : I18N_DEFAULT;
  try {
    localStorage.setItem(I18N_STORE_KEY, currentLang);
  } catch (error) {
    /* ignore */
  }
  refreshLocalizedUi();
}

function bindLangSwitchers() {
  const select = document.getElementById('selLang');
  if (!select) return;
  fillLangSelect();
  select.addEventListener('change', () => setLang(select.value));
}

currentLang = readStoredLang();
