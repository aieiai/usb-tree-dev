'use strict';

applyDomI18n();
bindLangSwitchers();
renderLayers();
clearKeyboards();
renderQuickSelect();
renderPicker();
renderParamTabs();
renderParamForm(null);
renderAxisTabs();
ccSetNotificationHandler(handleCcNotification);
if (globalThis.ResizeObserver) {
  const keyboardObserver = new ResizeObserver(syncKeycapSize);
  for (const keyboard of [$keyboard, $paramKeyboard, $axisKeyboard, $calibKeyboard, $gamepadKeyboard, $advKeyboard]) {
    if (keyboard) keyboardObserver.observe(keyboard.closest('.keyboard-card'));
  }
  new ResizeObserver(syncBoardSize).observe($pickerGroups);
}

const navButtons = [...document.querySelectorAll('.nav-btn')];
let currentView = 'remap';

/* 进入页面时自动读取该页的设置，不再依赖“读取”按钮。 */
function autoReadView(name) {
  if (!device?.opened || links.length === 0 || sysBusy || kcBusy || isFirmwareActive()) {
    return;
  }
  if (name === 'remap') {
    autoReadKeymap();
  } else if (name === 'gamepad') {
    refreshGamepadSettings();
  } else if (name === 'system') {
    refreshSystemSettings();
  } else if (name === 'calib') {
    refreshCalibSettings();
  } else if (name === 'axis') {
    scheduleAxisTypeRead();
  } else if (name === 'adv') {
    advRefreshAll();
  }
}

function selectView(name) {
  const changed = currentView !== name;
  currentView = name;

  for (const btn of navButtons) {
    btn.classList.toggle('active', btn.dataset.view === name);
  }
  for (const view of ['remap', 'param', 'axis', 'calib', 'upgrade', 'gamepad', 'adv', 'system', 'debug']) {
    document.getElementById(`view-${view}`)
      .classList.toggle('active', view === name);
  }
  /* 日志在隐藏状态下无法滚动，切到调试页时补到底。 */
  if (name === 'debug') {
    scrollLogToBottom();
    requestAnimationFrame(scrollLogToBottom);
    setTimeout(scrollLogToBottom, 50);
    setTimeout(scrollLogToBottom, 200);
  }
  /* 校准页隐藏时画布尺寸为 0，显示后补画一次 sensor 曲线。 */
  if (name === 'calib') {
    requestAnimationFrame(() => {
      sensorUpdateChartTitle();
      drawSensorChart();
    });
  }
  if (changed) autoReadView(name);
  requestAnimationFrame(syncKeycapSize);
}
for (const btn of navButtons) {
  btn.addEventListener('click', () => selectView(btn.dataset.view));
}

$firmwareFile.addEventListener('change', () => {
  resetFirmwareDuration();
  const file = $firmwareFile.files[0];
  if (!file) {
    setFirmwareState(t('请选择升级文件。'));
    updateFirmwareProgress(0, 0);
    refreshFirmwareControls();
    return;
  }
  updateFirmwareProgress(0, file.size);
  setFirmwareState(t('已选择 {name}，等待开始升级。', { name: file.name }));
  refreshFirmwareControls();
});
$btnFirmwareStart.addEventListener('click', startFirmwareUpgrade);
$btnFirmwareCancel.addEventListener('click', cancelFirmwareUpgrade);
$btnCcQuery.addEventListener('click', () => {
  queryCcDeviceInfo().catch(() => {});
});
$btnHandshake.addEventListener('click', () => {
  setSysState(t('正在握手...'));
  queryHandshake().catch(() => {});
});
$btnKeyCount.addEventListener('click', () => {
  queryKeyCount().catch(() => {});
});
$btnSysReboot.addEventListener('click', rebootDevice);
$chkPopup.addEventListener('change', writePopupState);
$chkGpEnable.addEventListener('change', () => {
  refreshControls();
  writeGpMode();
});
$selGpMode.addEventListener('change', onGpTypeChange);
$btnSysReset.addEventListener('click', () => {
  let options = 0;
  if ($chkResetKc.checked) options |= SYS_RESET_KC;
  if ($chkResetRgb.checked) options |= SYS_RESET_RGB;
  const advResetBits = [
    [$chkResetAdvCombo, SYS_RESET_ADV_COMBO],
    [$chkResetAdvShortcut, SYS_RESET_ADV_SHORTCUT],
    [$chkResetAdvReplace, SYS_RESET_ADV_REPLACE],
    [$chkResetAdvMacro, SYS_RESET_ADV_MACRO],
    [$chkResetAdv, SYS_RESET_ADV_MT],
    [$chkResetAdvTgl, SYS_RESET_ADV_TGL],
    [$chkResetAdvSocd, SYS_RESET_ADV_SOCD],
    [$chkResetAdvRs, SYS_RESET_ADV_RS],
    [$chkResetAdvMpt, SYS_RESET_ADV_MPT],
    [$chkResetAdvEnd, SYS_RESET_ADV_END],
    [$chkResetAdvDks, SYS_RESET_ADV_DKS],
  ];
  for (const [chk, bit] of advResetBits) {
    if (chk.checked) options |= bit;
  }
  if (options === 0) {
    setSysState(t('请至少选择一个模块。'), 'warn');
    return;
  }
  resetDevice(options, t('恢复所选模块'));
});
$btnSysResetAll.addEventListener('click', () => {
  resetDevice(SYS_RESET_ALL, t('恢复出厂'));
});
$btnCalibStart.addEventListener('click', () => {
  writeCalibStatus(CC.CALIB_STA_START).catch(() => {});
});
$btnCalibFinish.addEventListener('click', () => {
  writeCalibStatus(CC.CALIB_STA_DONE).catch(() => {});
});
$btnCalibStop.addEventListener('click', () => {
  writeCalibStatus(CC.CALIB_STA_STOP).catch(() => {});
});
$chkAutoCalib.addEventListener('change', writeAutoCalib);
$chkSensorRpt.addEventListener('change', writeSensorReport);
$numSensorFreq.addEventListener('change', writeSensorFreq);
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
$btnParamSelectAll.addEventListener('click', selectAllParamKeys);
$btnParamClear.addEventListener('click', clearParamSelection);
$btnAxisSelectAll.addEventListener('click', selectAllAxisKeys);
$btnAxisClear.addEventListener('click', clearAxisSelection);
$axisValue.addEventListener('change', () => {
  writeAxisToSelection();
});
btnConnect.addEventListener('click', connect);
btnDisconnect.addEventListener('click', disconnect);
const btnConnectWelcome = document.getElementById('btnConnectWelcome');
if (btnConnectWelcome) {
  btnConnectWelcome.addEventListener('click', connect);
}
const btnWelcomeSettings = document.getElementById('btnWelcomeSettings');
if (btnWelcomeSettings) {
  btnWelcomeSettings.addEventListener('click', () => {
    document.body.classList.add('host-settings');
    selectView('system');
  });
}
document.getElementById('btnClear').addEventListener('click', () => {
  $log.textContent = '';
  rxBytes = 0;
  txBytes = 0;
  $traffic.textContent = 'RX 0 B · TX 0 B';
});
$chkLf.addEventListener('change', () => {
  for (const link of links) {
    for (const ep of link.alt.endpoints) {
      if (ep.direction !== 'out') continue;
      const input = link.ui.get(endpointKey(ep))?.input;
      if (input) input.placeholder = $inputMode.value === 'hex'
        ? t('例如：01 02 0a ff')
        : t('输入文本，按回车或点击发送');
    }
  }
});
$inputMode.addEventListener('change', () => {
  for (const link of links) {
    for (const ep of link.alt.endpoints) {
      if (ep.direction !== 'out') continue;
      const input = link.ui.get(endpointKey(ep))?.input;
      if (input) input.placeholder = $inputMode.value === 'hex'
        ? t('例如：01 02 0a ff')
        : t('输入文本，按回车或点击发送');
    }
  }
});
$chkAll.addEventListener('change', async () => {
  if (!$chkAll.checked || !device || !device.opened) return;
  for (const link of links) {
    if (!link.claimed) await claimLink(link);
  }
  refreshControls();
});

navigator.usb?.addEventListener('disconnect', event => {
  if (device && event.device === device) {
    appendLine(t('[设备已拔出]'), 'err');
    disconnect();
  }
});
