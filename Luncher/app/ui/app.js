'use strict';

// 调试辅助：?noanim 时禁用 CSS 动画（仅用于自动化截图验证，正常启动器不受影响）
if (location.search.indexOf('noanim') >= 0) {
  const style = document.createElement('style');
  style.textContent = '*,*::before,*::after{animation:none!important;transition:none!important}';
  document.head.appendChild(style);
}

/* ---------- 与 C++ 宿主的桥接 ---------- */

const bridge = (window.chrome && window.chrome.webview) ? window.chrome.webview : null;
const DEMO = !bridge;

function post(cmd, payload) {
  if (!bridge) return;
  try {
    const msg = Object.assign({ type: cmd }, payload || {});
    bridge.postMessage(msg);
  } catch (err) { /* 忽略桥接异常 */ }
}

const $ = (id) => document.getElementById(id);

/* ---------- 全局 UI 状态 ---------- */

const ui = {
  status: '就绪',
  localVersion: '未知',
  gamePath: '—',
  launcherVersion: 'v0.0.005',
  busy: false,
  paused: false,
  progressShow: false,
  progress: 0,
  progressTotal: 0,
  progressFile: '',
  downloading: false,
  remaining: 0,
  pending: [],
  pendingText: '',
  checked: false,
  gameInstalled: false,
  gameRunning: false,
  opMode: 0,
  frames: [],
  fps: 12,
  settings: {
    gamePath: '',
    serverUrl: '',
    speed: 0,
    frameDir: 'Background',
    fps: 12,
    autoCheck: true,
    autoRepair: false,
  },
};

/* ---------- 背景序列帧（Canvas 播放：帧未就绪保持上一帧，绝不黑屏） ---------- */

let backgroundPlaying = false;
let bgRaf = 0;
let frameResize = null;

function setupFrames(urls, fps) {
  const canvas = $('bgSeq');
  const ctx = canvas.getContext('2d');
  const frames = Array.isArray(urls) ? urls : [];
  if (bgRaf) { cancelAnimationFrame(bgRaf); bgRaf = 0; }
  if (frameResize) window.removeEventListener('resize', frameResize);
  ui.frames = frames;
  ui.fps = Math.max(1, Number(fps) || 24);
  backgroundPlaying = backgroundPlaying && frames.length > 0;
  const toggle = $('btnBackground');
  const backgroundLabel = backgroundPlaying ? '切换到封面背景' : '播放动态背景';
  toggle.disabled = frames.length === 0;
  toggle.title = backgroundLabel;
  toggle.classList.toggle('playing', backgroundPlaying);
  toggle.setAttribute('aria-label', backgroundLabel);

  // 仅在选择动态背景后载入序列帧，封面图由 CSS 提供。
  const images = backgroundPlaying ? frames.map((src) => {
    const image = new Image();
    image.src = src;
    return image;
  }) : [];
  let current = -1;
  let next = 0;
  let lastSwitch = 0;

  const draw = (i) => {
    const image = images[i];
    if (!image || !image.complete || !image.naturalWidth || !image.naturalHeight) return false;
    const cw = canvas.width;
    const ch = canvas.height;
    const scale = Math.max(cw / image.naturalWidth, ch / image.naturalHeight);
    const dw = image.naturalWidth * scale;
    const dh = image.naturalHeight * scale;
    ctx.clearRect(0, 0, cw, ch);
    ctx.imageSmoothingEnabled = true;
    ctx.imageSmoothingQuality = 'high';
    ctx.drawImage(image, (cw - dw) / 2, (ch - dh) / 2, dw, dh);
    return true;
  };

  const resize = () => {
    const dpr = Math.min(window.devicePixelRatio || 1, 2);
    canvas.width = images.length ? Math.floor(innerWidth * dpr) : 0;
    canvas.height = images.length ? Math.floor(innerHeight * dpr) : 0;
    if (current >= 0) draw(current);
  };
  resize();
  window.addEventListener('resize', resize);
  frameResize = resize;

  const frameMs = 1000 / ui.fps;
  const tick = (now) => {
    if (document.hidden) {
      lastSwitch = now;
    } else if (current < 0) {
      current = images.findIndex((_, index) => draw(index));
      if (current >= 0) next = (current + 1) % images.length;
      lastSwitch = now;
    } else if (images.length > 1 && now - lastSwitch >= frameMs) {
      lastSwitch = now;
      if (draw(next)) current = next;
      if (images[next].complete) next = (next + 1) % images.length;
    }
    bgRaf = requestAnimationFrame(tick);
  };
  if (images.length) bgRaf = requestAnimationFrame(tick);
}

$('btnBackground').addEventListener('click', () => {
  if (!ui.frames.length) return;
  backgroundPlaying = !backgroundPlaying;
  setupFrames(ui.frames, ui.fps);
});

/* ---------- 渲染 ---------- */

function renderStatus(text) {
  ui.status = text || '就绪';
  $('operationStatus').textContent = ui.status;
  $('operationStatus').classList.remove('error');
}

function canPauseCurrentOp() {
  return ui.busy && (ui.opMode === 2 || ui.opMode === 3);
}

function syncPauseButton() {
  const btnPause = $('btnPause');
  if (!btnPause) return;
  const canPause = canPauseCurrentOp();
  btnPause.classList.toggle('hidden', !canPause);
  btnPause.classList.toggle('resuming', ui.paused);
  btnPause.disabled = !canPause;
  btnPause.textContent = ui.paused ? '继续' : '暂停';
}

function renderPaused(paused) {
  ui.paused = !!paused && ui.busy;
  if (ui.paused) {
    dlSpeed = 0; dlLastBytes = 0; dlLastTime = 0; lastDlRender = 0;
  }
  syncPauseButton();
  updateLaunchButton();
}

function renderBusy(busy, mode) {
  ui.busy = !!busy;
  ui.opMode = Number(mode) || 0;
  if (!ui.busy) ui.paused = false;
  $('btnLaunch').disabled = ui.busy && !canPauseCurrentOp();
  document.querySelectorAll('.menuItem, #btnRepairMenu, #btnRefresh, #btnGameFolder, #btnQuickRepair, #btnBrowse, #btnSettingsSave').forEach((b) => {
    b.disabled = ui.busy;
  });
  if (ui.busy) setRepairMenu(false);
  const btnCancel = $('btnCancel');
  if (btnCancel) {
    btnCancel.disabled = false;
    btnCancel.textContent = '取消';
    btnCancel.classList.toggle('hidden', !ui.busy);
  }
  renderPaused(ui.paused);
}

let dlSpeed = 0, dlLastBytes = 0, dlLastTime = 0, lastDlRender = 0;

function trackDownloadSpeed(doneBytes) {
  const now = performance.now();
  if (doneBytes <= 0 || doneBytes < dlLastBytes) {
    dlSpeed = 0; dlLastBytes = 0; dlLastTime = 0;
    lastDlRender = 0;
    return;
  }
  if (dlLastTime) {
    const dt = (now - dlLastTime) / 1000;
    const db = doneBytes - dlLastBytes;
    if (dt > 0 && db >= 0) {
      const inst = db / dt;
      dlSpeed = dlSpeed ? dlSpeed * 0.7 + inst * 0.3 : inst;
    }
  }
  dlLastBytes = doneBytes;
  dlLastTime = now;
}

function fmtSpeed(bps) {
  if (!bps || bps <= 0) return '';
  if (bps >= 1024 * 1024 * 1024) return (bps / 1024 / 1024 / 1024).toFixed(2) + ' GB/s';
  if (bps >= 1024 * 1024) return (bps / 1024 / 1024).toFixed(1) + ' MB/s';
  if (bps >= 1024) return (bps / 1024).toFixed(1) + ' KB/s';
  return bps.toFixed(0) + ' B/s';
}

function renderProgress(show, p, file, total, download, mode) {
  ui.progressShow = !!show;
  ui.progress = Math.max(0, Math.min(1, Number(p) || 0));
  ui.progressFile = file || '';
  ui.progressTotal = Number(total) || 0;
  ui.downloading = !!download && ui.progressShow;
  ui.opMode = Number(mode) || ui.opMode;
  syncPauseButton();
  $('currentFile').textContent = ui.progressShow ? ui.progressFile : '';
  $('currentFile').title = ui.progressShow ? ui.progressFile : '';
  ui.remaining = 0;

  if (ui.downloading) {
    trackDownloadSpeed(ui.progress * ui.progressTotal);
    ui.remaining = dlSpeed > 0 ? Math.ceil(ui.progressTotal * (1 - ui.progress) / dlSpeed) : 0;
    $('transferInfo').textContent = ui.progressTotal > 0
      ? (fmtSize(ui.progress * ui.progressTotal) || '0 B') + ' / ' + fmtSize(ui.progressTotal) + (ui.remaining > 0 ? ' · 预计剩余 ' + fmtClock(ui.remaining) : '') : '正在获取下载大小…';
    const now = performance.now();
    if (lastDlRender && now - lastDlRender < 100) return;  // 节流，避免高频刷新
    lastDlRender = now;
  } else $('transferInfo').textContent = '';
  updateLaunchButton();
}

function fmtClock(seconds) {
  const hours = Math.floor(seconds / 3600);
  const minutes = Math.floor(seconds % 3600 / 60);
  return [hours, minutes, seconds % 60].map(value => String(value).padStart(2, '0')).join(':');
}

function fmtSize(bytes) {
  const n = Number(bytes) || 0;
  if (n <= 0) return '';
  if (n >= 1024 * 1024 * 1024) return (n / 1024 / 1024 / 1024).toFixed(2) + ' GB';
  if (n >= 1024 * 1024) return (n / 1024 / 1024).toFixed(1) + ' MB';
  if (n >= 1024) return (n / 1024).toFixed(1) + ' KB';
  return n + ' B';
}

function renderPending(items, text) {
  ui.pending = Array.isArray(items) ? items : [];
  ui.pendingText = text || '';
  $('pendingStatus').textContent = ui.pendingText || (ui.pending.length ? '发现待更新包' : '暂无待更新包');
  $('updateDetails').classList.toggle('hidden', !ui.pending.length);
  if (!ui.pending.length) $('updateDetails').open = false;
  const total = ui.pending.reduce((sum, item) => sum + Math.max(0, Number(item.totalSize) || 0), 0);
  $('updateSummary').textContent = ui.pending.length + ' 个待更新包' + (total ? ' · ' + fmtSize(total) : '') + ' · 查看明细';
  $('updateList').replaceChildren();
  ui.pending.forEach(item => {
    const row = document.createElement('li');
    row.textContent = ({full:'程序包', resource:'资源基础包', patch:'资源补丁'}[item.type] || '更新包') + ' ' + item.versionId + ' · ' + (fmtSize(item.totalSize) || '大小待确认');
    $('updateList').appendChild(row);
  });
  updateLaunchButton();
}

function renderResult(ok, message) {
  $('operationStatus').textContent = message || (ok ? '操作完成' : '操作失败，请重试');
  $('operationStatus').classList.toggle('error', !ok);
}

function toast(message, kind) {
  const box = $('toasts');
  const t = document.createElement('div');
  t.className = 'toast ' + (kind || 'info');
  const icon = document.createElement('span');
  icon.className = 'toastIcon';
  icon.textContent = kind === 'ok' ? '✓' : kind === 'err' ? '!' : 'i';
  const text = document.createElement('span');
  text.textContent = message || '';
  t.append(icon, text);
  box.appendChild(t);
  setTimeout(() => {
    t.classList.add('out');
    setTimeout(() => t.remove(), 320);
  }, 4600);
}

/* ---------- 初始化 ---------- */

function fillSettingsForm() {
  const s = ui.settings;
  $('setGamePath').value = s.gamePath || '';
  $('setServerUrl').value = s.serverUrl || '';
  $('setSpeed').value = s.speed || 0;
  $('setFrameDir').value = s.frameDir || 'Background';
  $('setFps').value = s.fps || 12;
  $('setAutoCheck').checked = !!s.autoCheck;
  $('setAutoRepair').checked = !!s.autoRepair;
}

const defaultGameTitle = $('gameTitle').textContent;

function renderGameTitle(value) {
  const text = typeof value === 'string' ? value.trim() : '';
  const title = $('gameTitle');
  title.textContent = text || defaultGameTitle;
  title.style.setProperty('--title-length', Math.max(4, [...title.textContent].length));
}

function renderAnnouncement(value) {
  const announcement = $('announcement');
  const title = typeof value?.title === 'string' ? value.title : '';
  const body = typeof value?.body === 'string' ? value.body : '';
  announcement.hidden = !title || !body;
  if (announcement.hidden) announcement.open = false;
  $('announcementTitle').textContent = title;
  $('announcementBody').textContent = body;
}

function applyInit(d) {
  renderGameTitle(d.gameTitle);
  renderAnnouncement(d.announcement);
  const rawLauncherVersion = d.launcherVersion || '0.0.005';
  ui.launcherVersion = 'v' + rawLauncherVersion;
  ui.localVersion = d.localVersion || '未知';
  ui.gamePath = d.gamePath || '—';
  ui.checked = !!d.checked;
  ui.gameInstalled = !!d.installed;
  ui.gameRunning = !!d.gameRunning;
  $('localVersion').textContent = ui.localVersion;
  $('launcherVersion').textContent = '启动器 ' + ui.launcherVersion;
  const settingsLauncherVersion = $('settingsLauncherVersion');
  if (settingsLauncherVersion) settingsLauncherVersion.textContent = rawLauncherVersion;
  $('installStatus').textContent = ui.gameInstalled ? '游戏已安装' : '游戏尚未安装';
  $('gameDirectory').textContent = ui.gamePath;
  $('gameDirectory').title = ui.gamePath;

  setupFrames(d.frames, d.frameFps);
  renderStatus(d.status || '就绪');
  renderBusy(d.busy, d.mode);
  renderPaused(d.paused);
  renderProgress(d.showProgress, d.progress, d.currentFile, d.total, d.download, d.mode);
  renderPending(d.pending, d.pendingText);
  if (d.lastResult && !d.busy) renderResult(d.lastResultOk !== false, d.lastResult);
  updateLaunchButton();

  ui.settings = {
    gamePath: d.gamePath || '',
    serverUrl: d.serverUrl || '',
    speed: d.speedLimitKBps || 0,
    frameDir: d.frameDir || 'Background',
    fps: d.frameFps || 12,
    autoCheck: !!d.autoCheckOnStart,
    autoRepair: !!d.autoRepairOnStart,
  };
  if (!$('settingsPanel').open) fillSettingsForm();
}

function handleHost(d) {
  if (!d || typeof d.type !== 'string') return;
  switch (d.type) {
    case 'init':
      applyInit(d);
      break;
    case 'game_title':
      renderGameTitle(d.gameTitle);
      break;
    case 'announcement':
      renderAnnouncement(d.announcement);
      break;
    case 'status':
      renderStatus(d.text);
      break;
    case 'busy':
      renderBusy(d.busy, d.mode);
      break;
    case 'paused':
      renderPaused(d.paused);
      break;
    case 'progress':
      renderProgress(d.show, d.progress, d.file, d.total, d.download, d.mode);
      break;
    case 'pending':
      renderPending(d.items, d.text);
      break;
    case 'game_state':
      ui.gameRunning = !!d.running;
      updateLaunchButton();
      break;
    case 'result':
      ui.checked = true;
      ui.downloading = false;
      renderResult(d.ok, d.message);
      updateLaunchButton();
      toast(d.message, d.ok ? 'ok' : 'err');
      break;
    case 'folder_selected':
      if (d.path) {
        $('setGamePath').value = d.path;
        if (!$('settingsPanel').open) post('set_game_path', { path: d.path });
      }
      break;
    case 'settings_saved':
      if (d.ok === false) {
        if ($('settingsPanel').open) $('settingsMessage').textContent = d.message || '保存设置失败';
        else toast(d.message || '保存设置失败', 'err');
        break;
      }
      toast('设置已保存', 'ok');
      closeSettings();
      break;
    default:
      break;
  }
}

if (bridge) {
  bridge.addEventListener('message', (e) => {
    let d = e.data;
    if (typeof d === 'string') {
      try { d = JSON.parse(d); } catch (err) { return; }
    }
    handleHost(d);
  });
}

/* ---------- 设置弹窗 ---------- */

function openSettings() {
  const panel = $('settingsPanel');
  if (panel.open) return;
  fillSettingsForm();
  $('settingsMessage').textContent = '';
  panel.showModal();
  selectSettingsSection('settingsGeneral', true);
}

function closeSettings() {
  const panel = $('settingsPanel');
  if (!panel.open) return;
  panel.close();
  $('btnSettings').focus();
}

$('btnSettings').addEventListener('click', openSettings);
$('btnSettingsClose').addEventListener('click', closeSettings);
$('btnSettingsCancel').addEventListener('click', closeSettings);
$('settingsPanel').addEventListener('cancel', (e) => {
  e.preventDefault();
  closeSettings();
});

$('settingsForm').addEventListener('invalid', (e) => {
  const section = e.target.closest('[data-settings-section]');
  if (section) selectSettingsSection(section.dataset.settingsSection);
}, true);

$('settingsForm').addEventListener('submit', (e) => {
  e.preventDefault();
  const message = $('settingsMessage');
  if (ui.busy) { message.textContent = '请等待当前操作完成后保存设置'; return; }
  message.textContent = '';
  try {
    const url = new URL($('setServerUrl').value.trim());
    if (!['http:', 'https:'].includes(url.protocol) || !url.hostname) throw new Error();
  } catch (_) {
    message.textContent = '请输入有效的 HTTP 或 HTTPS 服务器地址';
    selectSettingsSection('settingsGeneral');
    $('setServerUrl').focus();
    return;
  }
  post('settings_save', {
    gamePath: $('setGamePath').value.trim(),
    serverUrl: $('setServerUrl').value.trim(),
    speedLimitKBps: Math.max(0, Number($('setSpeed').value) || 0),
    frameDir: $('setFrameDir').value.trim() || 'Background',
    frameFps: Math.max(1, Number($('setFps').value) || 12),
    autoCheckOnStart: $('setAutoCheck').checked,
    autoRepairOnStart: $('setAutoRepair').checked,
  });
});

$('btnBrowse').addEventListener('click', () => post('browse'));

/* ---------- 窗口控制 ---------- */

$('btnWinMin').addEventListener('click', () => post('window_minimize'));
$('btnWinMax').addEventListener('click', () => post('window_maximize'));
$('btnWinClose').addEventListener('click', () => post('window_close'));

const titlebar = $('titlebar');
titlebar.addEventListener('mousedown', (e) => {
  if (e.button !== 0) return;
  if (e.target.closest('button')) return;
  e.preventDefault();
  post('window_drag');
});
titlebar.addEventListener('dblclick', (e) => {
  if (e.target.closest('button')) return;
  post('window_maximize');
});

/* ---------- 主操作 ---------- */

function updateLaunchButton() {
  const btn = $('btnLaunch');
  const label = $('launchLabel');
  const meta = $('launchMeta');
  const badge = $('launchBadge');
  const opLabels = { 1: '检查中', 2: '下载中', 3: '修复中', 4: '自检中', 5: '背景更新中', 6: '资源更新中', 7: '卸载中' };
  const canPause = canPauseCurrentOp();
  btn.classList.remove('updateMode', 'downloadMode', 'runningMode', 'progressMode', 'pausedMode');
  btn.style.removeProperty('--dl-pct');
  btn.disabled = ui.busy && !canPause;
  btn.title = '';
  meta.textContent = '';
  badge.classList.add('hidden');

  if (ui.busy) {
    const action = ui.paused ? '已暂停' : (opLabels[ui.opMode] || '处理中');
    label.textContent = action + (ui.progressShow || ui.paused ? '' : '…');
    if (ui.paused) btn.classList.add('pausedMode');
    if (canPause) btn.title = ui.paused ? '点击继续恢复下载' : '点击暂停下载';
    if (ui.progressShow) {
      btn.classList.add('progressMode');
      const percent = Math.round(ui.progress * 100);
      const speed = (!ui.paused && ui.downloading) ? fmtSpeed(dlSpeed) : '';
      const eta = (!ui.paused && ui.remaining > 0) ? fmtClock(ui.remaining) : '';
      $('launchPercentValue').textContent = String(percent);
      btn.style.setProperty('--dl-pct', percent + '%');
      meta.textContent = ui.paused ? '点击继续恢复下载' : ([eta, speed].filter(Boolean).join(' · ') || (canPause ? '点击暂停' : ''));
      btn.setAttribute('aria-label', [action + ' ' + percent + '%', eta && '预计剩余 ' + eta, speed].filter(Boolean).join('，'));
    } else {
      if (canPause) meta.textContent = ui.paused ? '点击继续恢复下载' : '点击暂停';
      btn.setAttribute('aria-label', label.textContent);
    }
    return;
  }

  dlSpeed = 0; dlLastBytes = 0; dlLastTime = 0; lastDlRender = 0;
  if (ui.gameRunning) {
    btn.classList.add('runningMode');
    label.textContent = '关闭游戏';
  } else if (!ui.gameInstalled) {
    btn.classList.add('downloadMode');
    label.textContent = '下载游戏';
  } else if (ui.pending.length > 0) {
    btn.classList.add('updateMode');
    label.textContent = '开始更新';
    badge.textContent = ui.pending.length;
    badge.classList.remove('hidden');
  } else {
    label.textContent = '启动游戏';
  }
  btn.setAttribute('aria-label', label.textContent);
}

$('btnLaunch').addEventListener('click', () => {
  if (ui.busy) {
    if (canPauseCurrentOp()) post(ui.paused ? 'resume' : 'pause');
    return;
  }
  if (ui.gameRunning) post('close_game');
  else if (!ui.gameInstalled) post('download_game');
  else if (ui.pending.length > 0) post('apply');
  else post('launch');
});
if ($('btnPause')) {
  $('btnPause').addEventListener('click', () => {
    if (!canPauseCurrentOp()) return;
    post(ui.paused ? 'resume' : 'pause');
  });
}
if ($('btnCancel')) {
  $('btnCancel').addEventListener('click', () => {
    if (!ui.busy) return;
    $('btnCancel').disabled = true;
    $('btnCancel').textContent = '正在取消…';
    post('cancel');
  });
}
$('btnRefresh').addEventListener('click', () => post('refresh'));

function bindTabs(names, vertical = false) {
  const previousKey = vertical ? 'ArrowUp' : 'ArrowLeft';
  const nextKey = vertical ? 'ArrowDown' : 'ArrowRight';
  function select(name, focusTab = false) {
    names.forEach((item) => {
      const active = item === name;
      const tab = $(item + 'Tab');
      const panel = $(item + 'Panel');
      if (!tab || !panel) return;
      tab.tabIndex = active ? 0 : -1;
      tab.setAttribute('aria-selected', String(active));
      panel.hidden = !active;
      if (active && focusTab) tab.focus();
    });
  }

  names.forEach((name, index) => {
    const tab = $(name + 'Tab');
    if (!tab) return;
    tab.addEventListener('click', () => select(name));
    tab.addEventListener('keydown', (e) => {
      const destinations = {
        [previousKey]: (index + names.length - 1) % names.length,
        [nextKey]: (index + 1) % names.length,
        Home: 0,
        End: names.length - 1,
      };
      if (!Object.hasOwn(destinations, e.key)) return;
      e.preventDefault();
      select(names[destinations[e.key]], true);
    });
  });
  return select;
}

const showSection = bindTabs(['activity', 'updates', 'install']);
const selectSettingsSection = bindTabs(['settingsGeneral', 'settingsDownload', 'settingsBackground', 'settingsAbout'], true);
$('btnHome').addEventListener('click', () => showSection('activity', true));
$('btnVersion').addEventListener('click', () => showSection('updates', true));
$('btnUpdates').addEventListener('click', () => {
  showSection('updates', true);
  $('updateDetails').open = ui.pending.length > 0;
});
$('btnGameFolder').addEventListener('click', () => { if (!ui.busy) post('browse'); });
$('btnQuickRepair').addEventListener('click', () => { if (!ui.busy) post('repair'); });

function setRepairMenu(open) {
  $('repairMenu').classList.toggle('open', open);
  $('btnRepairMenu').setAttribute('aria-expanded', String(open));
}

const repairMenu = $('repairMenu');
$('btnRepairMenu').addEventListener('click', (e) => {
  e.stopPropagation();
  if (!ui.busy) setRepairMenu(!repairMenu.classList.contains('open'));
});
repairMenu.querySelectorAll('.menuItem').forEach((item) => {
  item.addEventListener('click', (e) => {
    e.stopPropagation();
    if (ui.busy) return;
    setRepairMenu(false);
    $('btnRepairMenu').focus();
    post(item.dataset.action);
  });
});
document.addEventListener('click', () => setRepairMenu(false));

document.addEventListener('contextmenu', (e) => e.preventDefault());
document.addEventListener('keydown', (e) => {
  if (e.key !== 'Escape') return;
  if (repairMenu.classList.contains('open')) {
    setRepairMenu(false);
    $('btnRepairMenu').focus();
  }
});

/* ---------- 启动 ---------- */

if (bridge) post('init');

if (DEMO) {
  // 浏览器预览模式：模拟宿主数据，便于纯前端调试
  applyInit({
    launcherVersion: '1.0.0',
    localVersion: '1.2.3',
    gamePath: 'D:\\Games\\CodeBuild',
    installed: false,
    status: '已是最新版本',
    busy: false,
  paused: false,
    showProgress: true,
    progress: 0.42,
    currentFile: 'CodeBuild\\Content\\Paks\\demo.pak',
    pending: [
      { versionId: '1.3.0', type: 'patch', totalSize: 345678901, date: '2026-08-06' },
      { versionId: '1.4.0', type: 'full', totalSize: 1200000000, date: '2026-08-06' },
    ],
    pendingText: '发现 2 个更新版本',
    frameFps: 12,
    serverUrl: 'https://serversetting.susudesu.top/BNS',
    frameDir: 'Background',
    speedLimitKBps: 0,
    autoCheckOnStart: true,
    autoRepairOnStart: false,
  });

  // 演示下载进度与速度（仅浏览器预览）
  const demoTotal = 612993710;
  let demoDone = 0;
  const demoStart = performance.now();
  const demoInt = setInterval(() => {
    demoDone += 6 * 1024 * 1024;  // 模拟约 6MB/300ms
    if (demoDone >= demoTotal) {
      clearInterval(demoInt);
      handleHost({ type: 'busy', busy: false });
      handleHost({ type: 'progress', show: false, progress: 1, file: '', total: demoTotal, download: true });
      handleHost({ type: 'result', ok: true, message: '下载完成' });
      // 演示游戏运行状态：按钮变为“关闭游戏”，2 秒后自动退出
      handleHost({ type: 'game_state', running: true });
      setTimeout(() => {
        handleHost({ type: 'game_state', running: false });
        // 演示修复进度显示在主按钮上（无全屏弹窗）
        handleHost({ type: 'busy', busy: true, mode: 3 });
        let rep = 0;
        const repInt = setInterval(() => {
          rep += 0.08;
          if (rep >= 1) {
            clearInterval(repInt);
            handleHost({ type: 'busy', busy: false, mode: 0 });
            handleHost({ type: 'progress', show: false, progress: 1, file: '', total: 0, download: false, mode: 0 });
            handleHost({ type: 'result', ok: true, message: '修复完成' });
            return;
          }
          handleHost({
            type: 'progress',
            show: true,
            progress: rep,
            file: 'Engine\\Binaries\\x.pak',
            total: 0,
            download: false,
            mode: 3,
          });
        }, 400);
      }, 2000);
      return;
    }
    handleHost({ type: 'busy', busy: true, mode: 2 });
    handleHost({
      type: 'progress',
      show: true,
      progress: demoDone / demoTotal,
      file: 'CodeBuild-Win64-Shipping.exe',
      total: demoTotal,
      download: true,
      mode: 2,
    });
  }, 300);
}
