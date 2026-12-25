'use strict';

function refreshControls() {
  const active = isFirmwareActive() || kcBusy || sysBusy || ccQueryPromise !== null;
  const welcomeBtn = document.getElementById('btnConnectWelcome');
  if (welcomeBtn) welcomeBtn.disabled = btnConnect.disabled;

  for (const link of links) {
    if (link.claimButton) {
      link.claimButton.textContent = link.claimed ? t('释放接口') : t('占用接口');
      link.claimButton.disabled = !device || !device.opened || isFirmwareActive();
      link.claimState.textContent = link.claimed ? t('已占用') : t('未占用');
      link.claimState.className = `claim ${link.claimed ? 'ok' : ''}`;
    }
    for (const ep of link.alt.endpoints) {
      const ui = link.ui.get(endpointKey(ep));
      if (!ui) continue;
      if (ep.direction === 'in') {
        ui.start.disabled = !link.claimed || link.reads.has(endpointKey(ep));
        ui.start.textContent = link.reads.has(endpointKey(ep)) ? t('监听中') : t('开始监听');
        ui.state.textContent = link.reads.has(endpointKey(ep)) ? t('监听中') : t('未监听');
      } else if (ui.send) {
        ui.send.disabled = !link.claimed || isFirmwareActive();
        ui.input.disabled = isFirmwareActive();
      }
    }
  }
  refreshFirmwareControls();
  refreshDebugControls();
  refreshSystemControls();
  refreshGamepadControls();
  refreshCalibControls();
  refreshParamControls();
  if (typeof refreshAdvControls === 'function') {
    refreshAdvControls();
  }
}

function refreshFirmwareControls() {
  const active = isFirmwareActive();
  $firmwareFile.disabled = active;
  $chkAll.disabled = active;
  $btnFirmwareStart.disabled =
    active || kcBusy || sysBusy || ccQueryPromise !== null ||
    !device || !device.opened || !$firmwareFile.files[0];
  $btnFirmwareCancel.disabled = !firmwareSession;
}

function refreshDebugControls() {
  const busy = isFirmwareActive() || kcBusy || sysBusy || ccQueryPromise !== null;
  const ready = Boolean(device?.opened) && links.length > 0;
  $btnCcQuery.disabled = busy || !ready;
  for (const btn of $kcLayers.children) btn.disabled = busy;
}

function refreshSystemControls() {
  const busy = isFirmwareActive() || kcBusy || sysBusy || ccQueryPromise !== null;
  const ready = Boolean(device?.opened) && links.length > 0;
  const popupSupported = ccPopupSupported === true;
  for (const btn of [$btnHandshake, $btnKeyCount, $btnSysReboot,
                     $btnSysReset, $btnSysResetAll]) {
    btn.disabled = busy || !ready;
  }
  for (const chk of [$chkResetKc, $chkResetRgb, ...sysResetAdvChecks]) {
    chk.disabled = busy || !ready;
  }
  $chkPopup.disabled = busy || !ready || !popupSupported;
}

function refreshGamepadControls() {
  const busy = isFirmwareActive() || kcBusy || sysBusy || ccQueryPromise !== null;
  const ready = Boolean(device?.opened) && links.length > 0;

  $chkGpEnable.disabled = busy || !ready;
  /* 手柄类型随时可选；未启用手柄模式时只作为预设，不下发 */
  $selGpMode.disabled = busy || !ready;
}

function refreshCalibControls() {
  const busy = isFirmwareActive() || kcBusy || sysBusy || ccQueryPromise !== null;
  const ready = Boolean(device?.opened) && links.length > 0;
  const known = ccCalibSta !== null;
  const calibrating = ccCalibSta === CC.CALIB_STA_START;

  $btnCalibStart.disabled = busy || !ready || (known && calibrating);
  $btnCalibFinish.disabled = busy || !ready || (known && !calibrating);
  $btnCalibStop.disabled = busy || !ready || (known && !calibrating);
  /* 设置项修改后立即下发，未连接时不可改。 */
  $chkAutoCalib.disabled = busy || !ready;
  $chkSensorRpt.disabled = busy || !ready;
  $numSensorFreq.disabled = busy || !ready;
}

function refreshParamControls() {
  const busy = isFirmwareActive() || kcBusy || sysBusy || ccQueryPromise !== null;
  const ready = Boolean(device?.opened) && links.length > 0;
  const hasParamSelection = paramSelected.size > 0;
  const hasAxisSelection = axisSelected.size > 0;

  $btnParamSelectAll.disabled =
    busy || paramSelected.size >= paramKeyEls.size;
  $btnParamClear.disabled = busy || !hasParamSelection;
  $btnAxisSelectAll.disabled =
    busy || axisSelected.size >= axisKeyEls.size;
  $btnAxisClear.disabled = busy || !hasAxisSelection;
  $axisValue.disabled =
    busy || !ready || (axisSupport.length === 0) || !hasAxisSelection;

  for (const btn of $paramTabs.children) {
    btn.disabled = busy;
  }
  for (const btn of $axisTabs.children) {
    btn.disabled = busy;
  }
}

