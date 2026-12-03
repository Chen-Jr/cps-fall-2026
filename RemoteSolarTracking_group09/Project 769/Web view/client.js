// =============================================================================
// Project 769 — PC-Side Web View Application (D:\Program\GA program\Project 769\Web view)
// Connects over LAN/Wi-Fi to Raspberry Pi WebRTC (/api/offer), WebSocket (/ws),
// and REST APIs (/api/status, /api/control, /api/capture, /api/logs/*),
// and saves CSV/JSON/PNG files locally on the PC (both browser download and
// directly into `D:\Program\GA program\Project 769\Web view\saved_data\`).
// =============================================================================

// --- DOM Elements: Top Bar ---
const piHostInput = document.getElementById('piHostInput');
const startBtn = document.getElementById('startBtn');
const autoFindPiBtn = document.getElementById('autoFindPiBtn');
const restartBleBtn = document.getElementById('restartBleBtn');
const rtcConnBadge = document.getElementById('rtcConnBadge');
const bleBadge = document.getElementById('bleBadge');
const demoStatusBadge = document.getElementById('demoStatusBadge');

const demoToggleBtn = document.getElementById('demoToggleBtn');
const maintParkBtn = document.getElementById('maintParkBtn');
const yawModeToggleBtn = document.getElementById('yawModeToggleBtn');
const panDirToggleBtn = document.getElementById('panDirToggleBtn');
const runHomingBtn = document.getElementById('runHomingBtn');
const trackerModeSelect = document.getElementById('trackerModeSelect');
const stepHoldToggleBtn = document.getElementById('stepHoldToggleBtn');

const rtcDatetimeInput = document.getElementById('rtcDatetimeInput');
const setCustomRtcBtn = document.getElementById('setCustomRtcBtn');
const syncNowRtcBtn = document.getElementById('syncNowRtcBtn');
const rtcStatusMsg = document.getElementById('rtcStatusMsg');

const manualPanInput = document.getElementById('manualPanInput');
const manualTiltInput = document.getElementById('manualTiltInput');
const sendManualAnglesBtn = document.getElementById('sendManualAnglesBtn');

const calImuBtn = document.getElementById('calImuBtn');
const recoverI2cBtn = document.getElementById('recoverI2cBtn');
const thermalToggleBtn = document.getElementById('thermalToggleBtn');

// --- DOM Elements: Left Side (Camera & Phase 11) ---
const video = document.getElementById('video');
const videoFallbackCanvas = document.getElementById('videoFallbackCanvas');
const camLiveDot = document.getElementById('camLiveDot');
const hudCamInfo = document.getElementById('hudCamInfo');
const hudTrackerPose = document.getElementById('hudTrackerPose');
const captureBtn = document.getElementById('captureBtn');
const snapshotVideoBtn = document.getElementById('snapshotVideoBtn');
const resetCamBtn = document.getElementById('resetCamBtn');
const restartCamBtn = document.getElementById('restartCamBtn');

const camFocusMode = document.getElementById('camFocusMode');
const camLensSlider = document.getElementById('camLensSlider');
const camZoomSlider = document.getElementById('camZoomSlider');
const lblZoomVal = document.getElementById('lblZoomVal');
const camRotSelect = document.getElementById('camRotSelect');
const demoPathCanvas = document.getElementById('demoPathCanvas');
const servoBoxTitle = document.getElementById('servoBoxTitle');
const servoPage1Btn = document.getElementById('servoPage1Btn');
const servoPage2Btn = document.getElementById('servoPage2Btn');
const servoPage1 = document.getElementById('servoPage1');
const servoPage2 = document.getElementById('servoPage2');
const servoLivePose = document.getElementById('servoLivePose');
const servoLiveSun = document.getElementById('servoLiveSun');

// --- DOM Elements: Right Side (Telemetry & Charts) ---
const switchMcuBtn = document.getElementById('switchMcuBtn');
const timeScaleCycleBtn = document.getElementById('timeScaleCycleBtn');
const metricGroupSelect = document.getElementById('metricGroupSelect');
const chartTypeSwitchGroup = document.getElementById('chartTypeSwitchGroup');
const focusMetricSelect = document.getElementById('focusMetricSelect');
const histBinsSelect = document.getElementById('histBinsSelect');
const windowSizeSelect = document.getElementById('windowSizeSelect');
const telemetryChartCanvas = document.getElementById('telemetryChartCanvas');

// --- DOM Elements: Bottom Bar (Logs & File Save) ---
const logsEl = document.getElementById('logs');
const logStreamToggle = document.getElementById('logStreamToggle');
const logAutoscrollToggle = document.getElementById('logAutoscrollToggle');
const clearLogBtn = document.getElementById('clearLogBtn');

const recStateBadge = document.getElementById('recStateBadge');
const pcRowCountEl = document.getElementById('pcRowCount');
const pcSpecCountEl = document.getElementById('pcSpecCount');
const toggleRecBtn = document.getElementById('toggleRecBtn');
const savePcCsvBtn = document.getElementById('savePcCsvBtn');
const savePcSpecCsvBtn = document.getElementById('savePcSpecCsvBtn');
const savePcJsonBtn = document.getElementById('savePcJsonBtn');
const saveChartPngBtn = document.getElementById('saveChartPngBtn');
const clearBufferBtn = document.getElementById('clearBufferBtn');
const autoDiskSaveToggle = document.getElementById('autoDiskSaveToggle');
const dlPiTelemBtn = document.getElementById('dlPiTelemBtn');
const dlPiSpecBtn = document.getElementById('dlPiSpecBtn');

// --- Runtime State ---
let pc = null;
let ws = null;
let controlChannel = null;
let pcLocalServerAvailable = false;

let isRecording = true;
let pcRecordedTelemetry = [];
let pcRecordedSpectrum = [];
let latestTelemetry = null;
let latestSpectrum = null;

let stepHoldEnabled = true;
let thermalDerateEnabled = true;
let maintParkLatched = false;
let demoActive = false;
let demoToggleHoldUntil = 0;
let lastSelectedMode = 'HYBRID';
let realBleConnected = false;
let mcuBusyUntil = 0;
let yaw180Mode = false;
let panInverted = false;
let camHflip = false;
let camVflip = false;

// Chart State
let activeChartType = 'bar';          // 'timeseries' | 'histogram' | 'bar' | 'boxplot'
let activeMetricGroup = 'power_mw';   // same-unit group key in GROUP_METRICS
let activeFocusMetric = 'panel_mw';
let activeServoPage = 1;
let lastAutoDemoObserved = false;

const TIME_SCALES = [
    { key: '1h',  ms: 1 * 3600 * 1000,  buckets: 12, bucketLbl: '5m',  offsets: ['-1h', '-45m', '-30m', '-15m', 'Now'] },
    { key: '3h',  ms: 3 * 3600 * 1000,  buckets: 12, bucketLbl: '15m', offsets: ['-3h', '-2h15m', '-1h30m', '-45m', 'Now'] },
    { key: '6h',  ms: 6 * 3600 * 1000,  buckets: 6,  bucketLbl: '1h',  offsets: ['-6h', '-4.5h', '-3h', '-1.5h', 'Now'] },
    { key: '12h', ms: 12 * 3600 * 1000, buckets: 12, bucketLbl: '1h',  offsets: ['-12h', '-9h', '-6h', '-3h', 'Now'] },
    { key: '1d',  ms: 24 * 3600 * 1000, buckets: 24, bucketLbl: '1h',  offsets: ['-24h', '-18h', '-12h', '-6h', 'Now'] }
];
let activeTimeScaleIdx = 0;

// Local Demo Simulator State
let simTimer = null;
let simTick = 0;

const AS7343_COLORS = {
    F1_405nm: '#7c3aed', F1_415nm: '#7c3aed',
    F2_425nm: '#4f46e5', F2_445nm: '#4f46e5',
    FZ_450nm: '#2563eb',
    F3_475nm: '#0284c7', F3_480nm: '#0284c7',
    F4_515nm: '#059669',
    F5_550nm: '#65a30d',
    FY_555nm: '#16a34a',
    FXL_600nm: '#d97706',
    F6_640nm: '#ea580c',
    F7_690nm: '#dc2626',
    F8_745nm: '#991b1b',
    NIR_855nm: '#7f1d1d',
    CLEAR_A: '#0284c7', VIS: '#374151',
    CLEAR_B: '#0369a1', FD: '#4b5563'
};

const SPECTRUM_METRICS = [
    'F1_405nm', 'F2_425nm', 'F3_475nm', 'F4_515nm',
    'F5_550nm', 'F6_640nm', 'F7_690nm', 'F8_745nm',
    'FZ_450nm', 'FY_555nm', 'FXL_600nm', 'NIR_855nm',
    'CLEAR_A', 'CLEAR_B'
];
const SPECTRUM_SET = new Set(SPECTRUM_METRICS);

// Metric Metadata Definitions (Units, Colors, Expected Range for Normalized Plots)
const METRIC_META = {
    panel_mw:          { label: 'Solar Power',   unit: 'mW',  color: '#10b981', min: 0,   max: 3500 },
    panel_v:           { label: 'Solar Voltage', unit: 'V',   color: '#0284c7', min: 0,   max: 6.5  },
    panel_ma:          { label: 'Solar Current', unit: 'mA',  color: '#d97706', min: 0,   max: 650  },
    battery_v:         { label: '18650 Battery', unit: 'V',   color: '#7c3aed', min: 3.0, max: 4.25 },
    pan_deg:           { label: 'Servo Pan',     unit: '°',   color: '#2563eb', min: 0,   max: 180  },
    tilt_deg:          { label: 'Servo Tilt',    unit: '°',   color: '#059669', min: 0,   max: 180  },
    sun_azimuth_deg:   { label: 'Sun Azimuth',   unit: '°',   color: '#d97706', min: 0,   max: 360  },
    sun_elevation_deg: { label: 'Sun Elevation', unit: '°',   color: '#ca8a04', min: -10, max: 90   },
    imu_pitch_deg:     { label: 'IMU Pitch',     unit: '°',   color: '#0891b2', min: -10, max: 180  },
    imu_roll_deg:      { label: 'IMU Roll',      unit: '°',   color: '#db2777', min: -45, max: 45   },
    panel_temp_c:      { label: 'Panel Temp',    unit: '°C',  color: '#dc2626', min: 10,  max: 65   },
    ambient_lux:       { label: 'Ambient Lux',   unit: 'lx',  color: '#d97706', min: 0,   max: 2500 },
    ml_sun_pct:        { label: 'ML Sun',        unit: '%',   color: '#059669', min: 0,   max: 100  },
    ml_overcast_pct:   { label: 'ML Overcast',   unit: '%',   color: '#2563eb', min: 0,   max: 100  },
    ml_nolight_pct:    { label: 'ML No Light',   unit: '%',   color: '#6b7280', min: 0,   max: 100  },
    ml_indoor_pct:     { label: 'ML Indoor',     unit: '%',   color: '#9333ea', min: 0,   max: 100  },
    ml_artif_pct:      { label: 'ML Artificial', unit: '%',   color: '#d97706', min: 0,   max: 100  },
    F1_405nm:          { label: 'F1 405nm',  short: 'F1',    sub: '405nm', unit: 'cts', color: '#7c3aed', min: 0, max: 65535 },
    F2_425nm:          { label: 'F2 425nm',  short: 'F2',    sub: '425nm', unit: 'cts', color: '#4f46e5', min: 0, max: 65535 },
    F3_475nm:          { label: 'F3 475nm',  short: 'F3',    sub: '475nm', unit: 'cts', color: '#0284c7', min: 0, max: 65535 },
    F4_515nm:          { label: 'F4 515nm',  short: 'F4',    sub: '515nm', unit: 'cts', color: '#059669', min: 0, max: 65535 },
    F5_550nm:          { label: 'F5 550nm',  short: 'F5',    sub: '550nm', unit: 'cts', color: '#65a30d', min: 0, max: 65535 },
    F6_640nm:          { label: 'F6 640nm',  short: 'F6',    sub: '640nm', unit: 'cts', color: '#ea580c', min: 0, max: 65535 },
    F7_690nm:          { label: 'F7 690nm',  short: 'F7',    sub: '690nm', unit: 'cts', color: '#dc2626', min: 0, max: 65535 },
    F8_745nm:          { label: 'F8 745nm',  short: 'F8',    sub: '745nm', unit: 'cts', color: '#991b1b', min: 0, max: 65535 },
    FZ_450nm:          { label: 'FZ 450nm',  short: 'FZ',    sub: '450nm', unit: 'cts', color: '#2563eb', min: 0, max: 65535 },
    FY_555nm:          { label: 'FY 555nm',  short: 'FY',    sub: '555nm', unit: 'cts', color: '#16a34a', min: 0, max: 65535 },
    FXL_600nm:         { label: 'FXL 600nm', short: 'FXL',   sub: '600nm', unit: 'cts', color: '#d97706', min: 0, max: 65535 },
    NIR_855nm:         { label: 'NIR 855nm', short: 'NIR',   sub: '855nm', unit: 'cts', color: '#7f1d1d', min: 0, max: 65535 },
    CLEAR_A:           { label: 'CLEAR A',   short: 'CLEAR', sub: 'A',     unit: 'cts', color: '#0284c7', min: 0, max: 65535 },
    CLEAR_B:           { label: 'CLEAR B',   short: 'CLEAR', sub: 'B',     unit: 'cts', color: '#0369a1', min: 0, max: 65535 }
};

const GROUP_METRICS = {
    power_mw:   ['panel_mw'],
    voltage_v:  ['panel_v', 'battery_v'],
    current_ma: ['panel_ma'],
    angles_deg: ['pan_deg', 'tilt_deg', 'sun_azimuth_deg', 'sun_elevation_deg'],
    imu_deg:    ['imu_pitch_deg', 'imu_roll_deg'],
    temp_c:     ['panel_temp_c'],
    light_lux:  ['ambient_lux'],
    ml_pct:     ['ml_sun_pct', 'ml_overcast_pct', 'ml_nolight_pct', 'ml_indoor_pct', 'ml_artif_pct'],
    spectrum:   SPECTRUM_METRICS
};

const GROUP_TITLES = {
    power_mw:   'Solar Power',
    voltage_v:  'Voltage',
    current_ma: 'Solar Current',
    angles_deg: 'Tracker Angles',
    imu_deg:    'IMU Attitude',
    temp_c:     'Temperature',
    light_lux:  'Ambient Light',
    ml_pct:     'ML Classes',
    spectrum:   'AS7343 Spectrum'
};

let spectrumPeakHold = {};

// =============================================================================
// 1. PI HOST URL RESOLVER & INITIALIZATION
// =============================================================================
function getPiHost() {
    let raw = (piHostInput.value || '').trim();
    if (!raw) {
        raw = (location.host && location.port === '8080') ? location.host : 'raspberrypi.local:8080';
    }
    raw = raw.replace(/^https?:\/\//, '').replace(/^wss?:\/\//, '').replace(/\/+$/, '');
    localStorage.setItem('p769_pi_host', raw);
    return raw;
}

function getPiHttpBase() {
    return `http://${getPiHost()}`;
}

function getPiWsUrl() {
    return `ws://${getPiHost()}/ws`;
}

// Restore saved Pi Host from localStorage
const savedHost = localStorage.getItem('p769_pi_host');
if (savedHost) {
    piHostInput.value = savedHost;
} else if (location.host && location.port === '8080') {
    piHostInput.value = location.host;
}

function log(msg, level = 'info') {
    const ts = new Date().toISOString().split('T')[1].slice(0, 8);
    const cls = level === 'cmd' ? 'log-cmd' : level === 'warn' ? 'log-warn' : level === 'err' ? 'log-err' : level === 'ok' ? 'log-ok' : '';
    const line = document.createElement('div');
    line.className = `log-line ${cls}`;
    line.innerHTML = `<span class="log-ts">[${ts}]</span> ${msg}`;
    logsEl.appendChild(line);

    while (logsEl.childNodes.length > 250) {
        logsEl.removeChild(logsEl.firstChild);
    }
    if (logAutoscrollToggle.checked) {
        logsEl.scrollTop = logsEl.scrollHeight;
    }
}

function populateCurrentLocalDatetime() {
    const now = new Date();
    const pad = (n) => String(n).padStart(2, '0');
    const localIso = `${now.getFullYear()}-${pad(now.getMonth() + 1)}-${pad(now.getDate())}T${pad(now.getHours())}:${pad(now.getMinutes())}:${pad(now.getSeconds())}`;
    rtcDatetimeInput.value = localIso;
    return localIso;
}
populateCurrentLocalDatetime();

clearLogBtn.addEventListener('click', () => { logsEl.innerHTML = ''; });

// Probe local PC Python Server (`/pc/ping`) so we know if direct disk saving into `Web view\saved_data\` is active
fetch('/pc/ping')
    .then(r => r.json())
    .then(info => {
        if (info && info.status === 'ok') {
            pcLocalServerAvailable = true;
            log(`PC Local Storage Server active → auto-saving files to: ${info.save_dir}`, 'ok');
        }
    })
    .catch(() => {
        log('Running in standalone browser mode. Start `pc_server.py` (or `start_webview.bat`) to enable direct disk write into `Web view\\saved_data\\`.', 'info');
    });

// =============================================================================
// 2. UNIFIED COMMAND DISPATCHER (WebRTC DataChannel -> WebSocket -> Pi HTTP REST)
// =============================================================================
async function sendControlCommand(payloadObj) {
    const jsonStr = JSON.stringify(payloadObj);
    if (controlChannel && controlChannel.readyState === 'open') {
        controlChannel.send(jsonStr);
        log(`WebRTC DC → ${jsonStr}`, 'cmd');
        return;
    }
    if (ws && ws.readyState === WebSocket.OPEN) {
        ws.send(jsonStr);
        log(`WebSocket → ${jsonStr}`, 'cmd');
        return;
    }
    try {
        const res = await fetch(`${getPiHttpBase()}/api/control`, {
            method: 'POST',
            headers: { 'Content-Type': 'application/json' },
            body: jsonStr
        });
        const ans = await res.json();
        log(`Pi HTTP (${getPiHost()}) → ${JSON.stringify(ans)}`, 'cmd');
        handleIncomingPayload(ans);
    } catch (e) {
        log(`Offline/Sim Command Preview (${getPiHost()} unreachable): ${jsonStr}`, 'warn');
    }
}

// =============================================================================
// 3. TOP BAR CONTROLS (Connection, Auto-Search, Phase 11, Mode, RTC, Servos)
// =============================================================================
async function probeEndpoint(hostPort, timeoutMs = 1200) {
    const ctrl = new AbortController();
    const timer = setTimeout(() => ctrl.abort(), timeoutMs);
    try {
        const res = await fetch(`http://${hostPort}/api/status`, { signal: ctrl.signal });
        clearTimeout(timer);
        if (res.ok) {
            const st = await res.json();
            if (st && st.type === 'status') {
                return st;
            }
        }
    } catch (_) {
        clearTimeout(timer);
    }
    return null;
}

async function connectOrAutoSearchPi(forceScan = false) {
    const primaryHost = getPiHost();
    if (!forceScan) {
        log(`Trying configured address ${primaryHost}...`, 'info');
        const st = await probeEndpoint(primaryHost, 1500);
        if (st) {
            log(`Connected to ${primaryHost}`, 'ok');
            handleIncomingPayload(st);
            startWebSocket();
            startWebRTC();
            return;
        }
        log(`Default address ${primaryHost} unavailable — searching open PC / LAN endpoints...`, 'warn');
    } else {
        log('Auto-searching open PC localhost & LAN endpoints for Project 769 gateway...', 'info');
    }

    const candidates = [];
    const addCandidate = (hp) => {
        if (hp && !candidates.includes(hp)) candidates.push(hp);
    };

    if (location.hostname) {
        [8080, 8769, 8090, 5050].forEach(p => addCandidate(`${location.hostname}:${p}`));
    }
    ['127.0.0.1', 'localhost', 'raspberrypi.local', 'picamera.local', 'solartracker.local'].forEach(h => {
        [8080, 8769, 8090, 5050].forEach(p => addCandidate(`${h}:${p}`));
    });

    for (const candidate of candidates) {
        const st = await probeEndpoint(candidate, 950);
        if (st) {
            piHostInput.value = candidate;
            localStorage.setItem('p769_pi_host', candidate);
            log(`Found active gateway at ${candidate}! Connecting WebRTC + WebSocket...`, 'ok');
            handleIncomingPayload(st);
            startWebSocket();
            startWebRTC();
            return;
        }
    }

    log('No active gateway responded on candidate addresses. Attempting WebRTC/WS on current input or use "🧪 Live Demo Sim".', 'warn');
    startWebSocket();
    startWebRTC();
}

startBtn.addEventListener('click', () => {
    connectOrAutoSearchPi(false);
});

autoFindPiBtn.addEventListener('click', () => {
    connectOrAutoSearchPi(true);
});

restartBleBtn.addEventListener('click', () => {
    sendControlCommand({ cmd: 'restart_ble' });
});

function setServoBoxPage(pageNum) {
    activeServoPage = (pageNum === 2) ? 2 : 1;
    if (servoPage1 && servoPage2) {
        servoPage1.style.display = (activeServoPage === 1) ? 'flex' : 'none';
        servoPage2.style.display = (activeServoPage === 2) ? 'flex' : 'none';
    }
    if (servoPage1Btn && servoPage2Btn) {
        servoPage1Btn.classList.toggle('active', activeServoPage === 1);
        servoPage2Btn.classList.toggle('active', activeServoPage === 2);
    }
    if (servoBoxTitle) {
        servoBoxTitle.innerText = (activeServoPage === 2)
            ? '🧭 Fixed-Path & 3-Singularity Trajectory'
            : '🎯 Servo Control';
    }
}

if (servoPage1Btn) servoPage1Btn.addEventListener('click', () => setServoBoxPage(1));
if (servoPage2Btn) servoPage2Btn.addEventListener('click', () => setServoBoxPage(2));

function updateDemoButtonUI(isActive) {
    demoActive = Boolean(isActive);
    if (demoToggleBtn) {
        demoToggleBtn.innerText = demoActive ? '■ Stop Demo' : '▶ Start Demo';
        demoToggleBtn.className = demoActive ? 'danger sm' : 'warning sm';
    }
}

demoToggleBtn.addEventListener('click', () => {
    const nextDemo = !demoActive;
    demoToggleHoldUntil = Date.now() + 1200;
    updateDemoButtonUI(nextDemo);
    setServoBoxPage(nextDemo ? 2 : 1);
    sendControlCommand({ cmd: 'toggle_demo_mode', enable: nextDemo });
    if (simTimer && latestTelemetry) {
        latestTelemetry.mode_id = nextDemo ? 8 : 3;
        latestTelemetry.mode_name = nextDemo ? 'DEMO' : 'HYBRID';
    }
});

function updateMaintParkButtonUI(isParked) {
    maintParkLatched = isParked;
    if (isParked) {
        maintParkBtn.innerText = '▶ Resume (Parked)';
        maintParkBtn.className = 'success sm';
    } else {
        maintParkBtn.innerText = '🛠 Park';
        maintParkBtn.className = 'danger sm';
    }
}

maintParkBtn.addEventListener('click', () => {
    if (!maintParkLatched) {
        const ok = confirm(
            'Enter Maintenance Park mode?\n\n' +
            'The solar panel will move to safe stow and STAY PARKED (tracking & sleep paused) until you click "Resume".'
        );
        if (!ok) return;
        updateMaintParkButtonUI(true);
        trackerModeSelect.value = 'PARKED_NIGHT';
        lastSelectedMode = 'PARKED_NIGHT';
        log('Maintenance Park CONFIRMED -> holding panel parked until user resumes.', 'warn');
        sendControlCommand({ cmd: 'set_tracker_mode', mode: 'PARKED_NIGHT' });
    } else {
        const ok = confirm('Exit Maintenance Park and resume autonomous solar tracking?');
        if (!ok) return;
        updateMaintParkButtonUI(false);
        trackerModeSelect.value = 'HYBRID';
        lastSelectedMode = 'HYBRID';
        log('Maintenance Park released -> resuming autonomous tracking (HYBRID).', 'ok');
        sendControlCommand({ cmd: 'set_tracker_mode', mode: 'HYBRID' });
    }
});

function updateYawModeUI(is180) {
    yaw180Mode = Boolean(is180);
    yawModeToggleBtn.innerText = yaw180Mode ? '🔄 Yaw 1:1' : '🔄 Yaw 1:2';
    yawModeToggleBtn.className = yaw180Mode ? 'purple sm' : 'secondary sm';

    const wp0 = document.getElementById('wp0');
    const wp2 = document.getElementById('wp2');
    const wp3 = document.getElementById('wp3');
    const wp4 = document.getElementById('wp4');
    if (yaw180Mode) {
        if (wp0) wp0.innerHTML = '<b>WP1 Morning East:</b> Az=100°, El=30° → Direct Branch 0 (S1=10°, S2=30°) → Sleep 15s';
        if (wp2) wp2.innerHTML = '<b>WP3 Singularity #1 (Over-the-Top Flip):</b> Az=10°, El=65° → Flips to Branch 1 (Yaw=190°/S1=100°, Tilt=115°) → Sleep 15s';
        if (wp3) wp3.innerHTML = '<b>WP4 Afternoon West:</b> Az=260°, El=25° → Unflips to Branch 0 (S1=170°, S2=25°) → Sleep 15s';
        if (wp4) wp4.innerHTML = '<b>WP5 Singularity #2 (Long-Way Night Reset):</b> Az=90° East, El=0° → Unwinds 260°→180°→90° (S1 170°→0°, S2=0°) → Sleep 60s';
    } else {
        if (wp0) wp0.innerHTML = '<b>WP1 Morning East:</b> Az=100°, El=30° → Direct Branch 0 (S1=50°, S2=30°) → Sleep 15s';
        if (wp2) wp2.innerHTML = '<b>WP3 Singularity #1 (Dual-Branch Flip):</b> Az=10°, El=65° → Flips to Branch 1 (Yaw=190°/S1=95°, Tilt=115°) → Sleep 15s';
        if (wp3) wp3.innerHTML = '<b>WP4 Afternoon West:</b> Az=260°, El=25° → Unflips to Branch 0 (S1=130°, S2=25°) → Sleep 15s';
        if (wp4) wp4.innerHTML = '<b>WP5 Singularity #2 (Long-Way Night Reset):</b> Az=90° East, El=0° → Unwinds 260°→180°→90° (S1 130°→45°, S2=0°) → Sleep 60s';
    }
}

function updatePanDirUI(isInv) {
    panInverted = Boolean(isInv);
    if (panDirToggleBtn) {
        panDirToggleBtn.innerText = panInverted ? '⇄ Pan Inverted' : '⇄ Pan Normal';
        panDirToggleBtn.className = panInverted ? 'warning sm' : 'secondary sm';
    }
}

yawModeToggleBtn.addEventListener('click', () => {
    const target180 = !yaw180Mode;
    const msg = target180
        ? 'Switch to 180° Yaw Mode (1:1 Direct Drive)?\n\n• Pan 0°=East(90°), 90°=South(180°), 180°=West(270°)\n• Northern sky (270°..90°) is automatically covered via Over-the-Top Tilt Flip (Branch B).'
        : 'Switch back to 360° Yaw Mode (1:2 Gearbox)?\n\n• Pan 0°=North(0°), 90°=South(180°), 180°=North(360°).';
    if (!confirm(msg)) return;
    updateYawModeUI(target180);
    drawDemoTrajectoryCanvas(latestTelemetry, -1);
    sendControlCommand({ cmd: 'set_yaw_180_mode', enable: target180 });

    if (!simTimer) {
        setTimeout(() => {
            if (!latestTelemetry) return;
            if (latestTelemetry.is_yaw_180_mode === undefined) {
                log('⚠ Pi gateway is running older Python code (missing is_yaw_180_mode) — copy updated Pi camera/solar_tracker/*.py to the Pi & restart main.py, or type "yaw 180" in Arduino Serial!', 'err');
            } else if (Boolean(latestTelemetry.is_yaw_180_mode) !== target180) {
                log('⚠ Nano 33 BLE did not confirm Yaw mode switch — re-upload updated SolarTracker firmware & check BLE connection.', 'warn');
            }
        }, 1600);
    }
});

if (panDirToggleBtn) {
    panDirToggleBtn.addEventListener('click', () => {
        const targetInv = !panInverted;
        const msg = targetInv
            ? 'Invert Pan Servo Direction (CCW ↔ CW)?\n\nUse this when a 1:1 direct-mounted servo rotates East←South←West instead of East→South→West (smooth transition, zero jump).'
            : 'Restore Normal Pan Servo Direction?';
        if (!confirm(msg)) return;
        updatePanDirUI(targetInv);
        sendControlCommand({ cmd: 'set_pan_inverted', invert: targetInv });
    });
}

runHomingBtn.addEventListener('click', () => {
    log('Triggering Phase 9b Step 5 Safe 2.5° Tilt Gear Probe & Compass Homing...', 'warn');
    triggerMcuBusy(6000);
    sendControlCommand({ cmd: 'run_homing' });
});

trackerModeSelect.addEventListener('change', () => {
    const mode = trackerModeSelect.value;
    if (mode === 'PARKED_NIGHT') {
        const ok = confirm(
            'Enter Maintenance Park mode?\n\n' +
            'The solar panel will move to safe stow and STAY PARKED until you exit Park mode.'
        );
        if (!ok) {
            trackerModeSelect.value = lastSelectedMode;
            return;
        }
        updateMaintParkButtonUI(true);
    } else {
        updateMaintParkButtonUI(false);
    }
    lastSelectedMode = mode;
    sendControlCommand({ cmd: 'set_tracker_mode', mode });
});

stepHoldToggleBtn.addEventListener('click', () => {
    stepHoldEnabled = !stepHoldEnabled;
    stepHoldToggleBtn.innerText = `Hold ${stepHoldEnabled ? 'ON' : 'OFF'}`;
    sendControlCommand({ cmd: 'toggle_step_hold', enable: stepHoldEnabled });
});

function updateMcuStatusUI() {
    if (!rtcStatusMsg) return;
    if (!realBleConnected && !simTimer) {
        rtcStatusMsg.innerText = 'MCU Offline';
        rtcStatusMsg.style.color = '#991b1b';
    } else if (Date.now() < mcuBusyUntil) {
        rtcStatusMsg.innerText = 'MCU Busy';
        rtcStatusMsg.style.color = '#92400e';
    } else {
        rtcStatusMsg.innerText = 'MCU Ready';
        rtcStatusMsg.style.color = '#065f46';
    }
}

function triggerMcuBusy(durationMs = 1400) {
    if (!realBleConnected && !simTimer) {
        updateMcuStatusUI();
        return;
    }
    mcuBusyUntil = Date.now() + durationMs;
    updateMcuStatusUI();
    setTimeout(updateMcuStatusUI, durationMs + 50);
}

function updateCamLiveDot() {
    if (!camLiveDot) return;
    const isLive = Boolean((pc && pc.connectionState === 'connected') || simTimer);
    camLiveDot.className = `live-dot ${isLive ? 'online' : 'offline'}`;
    camLiveDot.title = isLive ? 'Camera Stream Online' : 'Camera Stream Offline';
}

setCustomRtcBtn.addEventListener('click', () => {
    const val = rtcDatetimeInput.value;
    if (!val) {
        alert('Please enter a valid date and time.');
        return;
    }
    triggerMcuBusy(1500);
    sendControlCommand({ cmd: 'set_rtc_datetime', datetime: val });
});

syncNowRtcBtn.addEventListener('click', () => {
    const nowIso = populateCurrentLocalDatetime();
    triggerMcuBusy(1500);
    sendControlCommand({ cmd: 'set_rtc_datetime', datetime: nowIso });
});

sendManualAnglesBtn.addEventListener('click', () => {
    const pan = parseFloat(manualPanInput.value) || 90;
    const tilt = parseFloat(manualTiltInput.value) || 45;
    triggerMcuBusy(1800);
    sendControlCommand({ cmd: 'set_manual_angles', pan, tilt });
});

calImuBtn.addEventListener('click', () => { triggerMcuBusy(1200); sendControlCommand({ cmd: 'calibrate_imu' }); });
recoverI2cBtn.addEventListener('click', () => { triggerMcuBusy(1200); sendControlCommand({ cmd: 'recover_i2c' }); });
thermalToggleBtn.addEventListener('click', () => {
    thermalDerateEnabled = !thermalDerateEnabled;
    thermalToggleBtn.innerText = `Thermal Derate ${thermalDerateEnabled ? 'ON' : 'OFF'}`;
    triggerMcuBusy(900);
    sendControlCommand({ cmd: 'toggle_thermal', enable: thermalDerateEnabled });
});

// =============================================================================
// 4. LEFT PANE: CAMERA CONTROLS & PHASE 11 2D TRAJECTORY VISUALIZER
// =============================================================================
captureBtn.addEventListener('click', () => {
    if (controlChannel && controlChannel.readyState === 'open') {
        log('Requesting 4K JPEG still capture via WebRTC DataChannel...', 'cmd');
        controlChannel.send(JSON.stringify({ cmd: 'capture', resolution: '4k' }));
    } else {
        window.open(`${getPiHttpBase()}/api/capture?resolution=4k`, '_blank');
    }
});

snapshotVideoBtn.addEventListener('click', () => {
    const snapCanvas = document.createElement('canvas');
    snapCanvas.width = 1280;
    snapCanvas.height = 720;
    const ctx = snapCanvas.getContext('2d');
    if (video.srcObject) {
        ctx.drawImage(video, 0, 0, snapCanvas.width, snapCanvas.height);
    } else {
        ctx.drawImage(videoFallbackCanvas, 0, 0, snapCanvas.width, snapCanvas.height);
    }
    const dataUrl = snapCanvas.toDataURL('image/png');
    const fn = `camera_frame_${new Date().toISOString().replace(/[:.]/g, '-')}.png`;
    saveDataUrlToPc(dataUrl, fn);
});

resetCamBtn.addEventListener('click', () => {
    camZoomSlider.value = '1.0';
    lblZoomVal.innerText = '1.0x';
    camFocusMode.value = 'auto';
    camLensSlider.value = '1.0';
    camRotSelect.value = '0';
    camHflip = false;
    camVflip = false;
    video.style.filter = 'none';
    sendControlCommand({ cmd: 'reset_controls' });
});
restartCamBtn.addEventListener('click', () => sendControlCommand({ cmd: 'restart_camera' }));

camFocusMode.addEventListener('change', () => {
    const isManual = camFocusMode.value === 'manual';
    const pos = parseFloat(camLensSlider.value);
    if (isManual) {
        sendControlCommand({ cmd: 'set_focus', mode: 'manual', lens_position: pos });
    } else {
        sendControlCommand({ cmd: 'set_focus', mode: 'auto', lens_position: null });
        sendControlCommand({ cmd: 'trigger_af' });
    }
});

camLensSlider.addEventListener('input', () => {
    if (camFocusMode.value !== 'manual') {
        camFocusMode.value = 'manual';
    }
    const pos = parseFloat(camLensSlider.value);
    sendControlCommand({ cmd: 'set_focus', mode: 'manual', lens_position: pos });
});

camZoomSlider.addEventListener('input', () => {
    const z = parseFloat(camZoomSlider.value);
    lblZoomVal.innerText = `${z.toFixed(1)}x`;
    sendControlCommand({ cmd: 'set_zoom', factor: z });
});

camRotSelect.addEventListener('change', () => {
    const val = camRotSelect.value;
    if (val === 'hflip') {
        camHflip = !camHflip;
        sendControlCommand({ cmd: 'set_rotation', angle: 0, hflip: camHflip, vflip: camVflip });
    } else if (val === 'vflip') {
        camVflip = !camVflip;
        sendControlCommand({ cmd: 'set_rotation', angle: 0, hflip: camHflip, vflip: camVflip });
    } else {
        camHflip = false;
        camVflip = false;
        const angle = parseInt(val, 10) || 0;
        sendControlCommand({ cmd: 'set_rotation', angle, hflip: false, vflip: false });
    }
});

// Phase 11 2D Sky Dome & Singularity Avoidance Visualizer
const DEMO_WAYPOINTS = [
    { name: 'WP1 East',      az: 100, el: 30, pan: 50,  pan180: 10,  tilt: 30,  color: '#38bdf8' },
    { name: 'WP2 Keyhole#3', az: 180, el: 85, pan: 90,  pan180: 90,  tilt: 85,  color: '#f59e0b' },
    { name: 'WP3 Flip#1',    az: 10,  el: 65, pan: 95,  pan180: 100, tilt: 115, color: '#a855f7' },
    { name: 'WP4 West',      az: 260, el: 25, pan: 130, pan180: 170, tilt: 25,  color: '#10b981' },
    { name: 'WP5 Unwind#2',  az: 90,  el: 0,  pan: 45,  pan180: 0,   tilt: 0,   color: '#ef4444' }
];

function drawDemoTrajectoryCanvas(t, activeWpIndex) {
    const ctx = demoPathCanvas.getContext('2d');
    const w = demoPathCanvas.width;
    const h = demoPathCanvas.height;
    ctx.clearRect(0, 0, w, h);

    const cx = w / 2;
    const cy = h / 2 + 2;
    const maxR = Math.min(cx, cy) - 24;

    // Sky dome concentric elevation circles (0°, 30°, 60°, 85° keyhole)
    ctx.strokeStyle = 'rgba(110, 102, 75, 0.35)';
    ctx.lineWidth = 1.2;
    [0, 30, 60].forEach(el => {
        const r = maxR * (1 - el / 90);
        ctx.beginPath();
        ctx.arc(cx, cy, r, 0, Math.PI * 2);
        ctx.stroke();
    });

    // Singularity #3 Zenith Keyhole warning circle (El > 85°)
    const keyholeR = maxR * (1 - 85 / 90);
    ctx.fillStyle = 'rgba(245, 158, 11, 0.22)';
    ctx.strokeStyle = '#d97706';
    ctx.lineWidth = 1.5;
    ctx.beginPath();
    ctx.arc(cx, cy, keyholeR + 4, 0, Math.PI * 2);
    ctx.fill();
    ctx.stroke();

    // Seam indicator: North (0°) in 360° mode vs East-West (90°/270°) in 180° mode
    ctx.strokeStyle = 'rgba(220, 38, 38, 0.65)';
    ctx.lineWidth = 1.4;
    ctx.setLineDash([4, 4]);
    ctx.beginPath();
    if (yaw180Mode) {
        ctx.moveTo(cx - maxR, cy);
        ctx.lineTo(cx + maxR, cy);
    } else {
        ctx.moveTo(cx, cy);
        ctx.lineTo(cx, cy - maxR);
    }
    ctx.stroke();
    ctx.setLineDash([]);

    // Cardinal labels
    ctx.fillStyle = '#4a4438';
    ctx.font = 'bold 11.5px monospace';
    ctx.textAlign = 'center';
    ctx.fillText(yaw180Mode ? 'N (Flip B)' : 'N (0° Stop)', cx, 15);
    ctx.fillText('S (180°)', cx, h - 6);
    ctx.fillText('E', w - 11, cy + 4);
    ctx.fillText('W', 11, cy + 4);

    const azElToXY = (azDeg, elDeg) => {
        const clampedEl = Math.max(0, Math.min(90, elDeg));
        const r = maxR * (1 - clampedEl / 90);
        const rad = (azDeg - 90) * Math.PI / 180;
        return { x: cx + r * Math.cos(rad), y: cy + r * Math.sin(rad) };
    };

    // Draw fixed-path trajectory lines connecting WP1 -> WP2 -> WP3 -> WP4 -> WP5
    ctx.strokeStyle = 'rgba(37, 99, 235, 0.55)';
    ctx.lineWidth = 2;
    ctx.beginPath();
    DEMO_WAYPOINTS.forEach((wp, idx) => {
        const pt = azElToXY(wp.az, wp.el);
        if (idx === 0) ctx.moveTo(pt.x, pt.y);
        else ctx.lineTo(pt.x, pt.y);
    });
    ctx.closePath();
    ctx.stroke();

    // Draw each waypoint node
    DEMO_WAYPOINTS.forEach((wp, idx) => {
        const pt = azElToXY(wp.az, wp.el);
        const isAct = idx === activeWpIndex;
        ctx.fillStyle = wp.color;
        ctx.beginPath();
        ctx.arc(pt.x, pt.y, isAct ? 7.5 : 5.2, 0, Math.PI * 2);
        ctx.fill();
        if (isAct) {
            ctx.strokeStyle = '#92400e';
            ctx.lineWidth = 2.4;
            ctx.stroke();
        }
        ctx.fillStyle = isAct ? '#78350f' : '#242019';
        ctx.font = isAct ? 'bold 11px monospace' : 'bold 10.5px monospace';
        ctx.fillText(`W${idx + 1}`, pt.x + (pt.x >= cx ? 13 : -13), pt.y - 6);
    });

    // Draw live tracker panel normal pointer
    if (t) {
        const rawPanelYaw = yaw180Mode ? (t.pan_deg + 90.0) : (t.pan_deg * 2.0);
        const panelYaw = (t.tilt_deg > 90)
            ? ((rawPanelYaw + 180.0) % 360.0)
            : (rawPanelYaw % 360.0);
        const panelEl = (t.tilt_deg > 90) ? (180.0 - t.tilt_deg) : t.tilt_deg;
        const curPt = azElToXY(panelYaw, panelEl);

        ctx.strokeStyle = '#059669';
        ctx.lineWidth = 2.6;
        ctx.beginPath();
        ctx.arc(curPt.x, curPt.y, 7, 0, Math.PI * 2);
        ctx.stroke();
    }
}
drawDemoTrajectoryCanvas(null, -1);

// =============================================================================
// 5. RIGHT PANE: MULTI-MODE STATISTICAL TELEMETRY CHARTS WITH SWITCH BUTTONS
// =============================================================================

chartTypeSwitchGroup.querySelectorAll('.switch-btn').forEach(btn => {
    btn.addEventListener('click', () => {
        chartTypeSwitchGroup.querySelectorAll('.switch-btn').forEach(b => b.classList.remove('active'));
        btn.classList.add('active');
        activeChartType = btn.dataset.chart;
        histBinsSelect.style.display = (activeChartType === 'histogram') ? '' : 'none';
        renderActiveChart();
    });
});

function setMetricGroup(groupName) {
    activeMetricGroup = groupName;
    if (metricGroupSelect && metricGroupSelect.value !== groupName) {
        metricGroupSelect.value = groupName;
    }

    const groupList = GROUP_METRICS[groupName];
    if (groupList && !groupList.includes(activeFocusMetric)) {
        activeFocusMetric = groupList[0];
        focusMetricSelect.value = activeFocusMetric;
    }
    renderActiveChart();
}

metricGroupSelect.addEventListener('change', () => {
    setMetricGroup(metricGroupSelect.value);
});

focusMetricSelect.addEventListener('change', () => {
    activeFocusMetric = focusMetricSelect.value;
    for (const [gKey, mList] of Object.entries(GROUP_METRICS)) {
        if (mList.includes(activeFocusMetric)) {
            activeMetricGroup = gKey;
            if (metricGroupSelect) metricGroupSelect.value = gKey;
            break;
        }
    }
    renderActiveChart();
});
histBinsSelect.addEventListener('change', renderActiveChart);
windowSizeSelect.addEventListener('change', renderActiveChart);

function updateTimeScaleUI() {
    const sc = TIME_SCALES[activeTimeScaleIdx];
    if (timeScaleCycleBtn) {
        timeScaleCycleBtn.innerText = `🕒 Scale: ${sc.key}`;
    }
}

if (timeScaleCycleBtn) {
    timeScaleCycleBtn.addEventListener('click', () => {
        activeTimeScaleIdx = (activeTimeScaleIdx + 1) % TIME_SCALES.length;
        updateTimeScaleUI();
        renderActiveChart();
    });
    timeScaleCycleBtn.addEventListener('contextmenu', (e) => {
        e.preventDefault();
        activeTimeScaleIdx = (activeTimeScaleIdx - 1 + TIME_SCALES.length) % TIME_SCALES.length;
        updateTimeScaleUI();
        renderActiveChart();
    });
}

function getSpectrumKeys() {
    if (latestSpectrum && latestSpectrum.channels) {
        const liveKeys = Object.keys(latestSpectrum.channels);
        if (liveKeys.length > 0) return liveKeys;
    }
    return SPECTRUM_METRICS;
}

function extractMetricValue(row, metricKey) {
    let v = row[metricKey];
    if (v === undefined) {
        if (metricKey === 'ml_sun_pct') v = (row.ml_sun ?? 0) * 100;
        else if (metricKey === 'ml_overcast_pct') v = (row.ml_overcast ?? 0) * 100;
        else if (metricKey === 'ml_nolight_pct') v = (row.ml_no_light ?? 0) * 100;
        else if (metricKey === 'ml_indoor_pct') v = (row.ml_indoor ?? 0) * 100;
        else if (metricKey === 'ml_artif_pct') v = (row.ml_artificial_light ?? 0) * 100;
    }
    return v;
}

function getTimedSeries(metricKey) {
    const winSize = parseInt(windowSizeSelect.value, 10) || 0;
    const nowMs = Date.now();
    const cutoffMs = nowMs - TIME_SCALES[activeTimeScaleIdx].ms;

    if (SPECTRUM_SET.has(metricKey) || (latestSpectrum?.channels && metricKey in latestSpectrum.channels)) {
        const timeFiltered = pcRecordedSpectrum.filter(r => !r._rx_ms || r._rx_ms >= cutoffMs);
        const specSlice = (winSize > 0 && timeFiltered.length > winSize)
            ? timeFiltered.slice(-winSize)
            : timeFiltered;
        const pts = [];
        for (let i = 0; i < specSlice.length; i++) {
            const v = specSlice[i][metricKey];
            if (typeof v === 'number' && !isNaN(v)) {
                pts.push({ t: specSlice[i]._rx_ms || nowMs, v });
            }
        }
        if (pts.length === 0 && latestSpectrum?.channels && typeof latestSpectrum.channels[metricKey] === 'number') {
            pts.push({ t: nowMs, v: latestSpectrum.channels[metricKey] });
        }
        return pts;
    }

    const timeFiltered = pcRecordedTelemetry.filter(r => !r._rx_ms || r._rx_ms >= cutoffMs);
    const slice = (winSize > 0 && timeFiltered.length > winSize)
        ? timeFiltered.slice(-winSize)
        : timeFiltered;

    const pts = [];
    for (let i = 0; i < slice.length; i++) {
        const v = extractMetricValue(slice[i], metricKey);
        if (typeof v === 'number' && !isNaN(v)) {
            pts.push({ t: slice[i]._rx_ms || nowMs, v });
        }
    }
    if (pts.length === 0 && latestTelemetry) {
        const v = extractMetricValue(latestTelemetry, metricKey);
        if (typeof v === 'number' && !isNaN(v)) {
            pts.push({ t: nowMs, v });
        }
    }
    return pts;
}

function getMetricSeries(metricKey) {
    return getTimedSeries(metricKey).map(p => p.v);
}

function computeStats(values) {
    const n = values.length;
    if (n === 0) {
        return { n: 0, mean: 0, std: 0, min: 0, q1: 0, median: 0, q3: 0, max: 0, iqr: 0, whiskerLow: 0, whiskerHigh: 0, outliers: [], latest: 0 };
    }
    const latest = values[n - 1];
    const sorted = [...values].sort((a, b) => a - b);
    const min = sorted[0];
    const max = sorted[n - 1];

    const quantile = (p) => {
        const pos = (n - 1) * p;
        const base = Math.floor(pos);
        const rest = pos - base;
        if (sorted[base + 1] !== undefined) {
            return sorted[base] + rest * (sorted[base + 1] - sorted[base]);
        }
        return sorted[base];
    };

    const q1 = quantile(0.25);
    const median = quantile(0.50);
    const q3 = quantile(0.75);
    const iqr = q3 - q1;

    let sum = 0;
    for (let i = 0; i < n; i++) sum += values[i];
    const mean = sum / n;

    let sqDiff = 0;
    for (let i = 0; i < n; i++) sqDiff += (values[i] - mean) ** 2;
    const std = n > 1 ? Math.sqrt(sqDiff / (n - 1)) : 0;

    const lowFence = q1 - 1.5 * iqr;
    const highFence = q3 + 1.5 * iqr;
    let whiskerLow = min;
    let whiskerHigh = max;
    const outliers = [];

    for (let i = 0; i < n; i++) {
        const v = sorted[i];
        if (v < lowFence || v > highFence) {
            outliers.push(v);
        }
    }
    for (let i = 0; i < n; i++) {
        if (sorted[i] >= lowFence) { whiskerLow = sorted[i]; break; }
    }
    for (let i = n - 1; i >= 0; i--) {
        if (sorted[i] <= highFence) { whiskerHigh = sorted[i]; break; }
    }

    return { n, mean, std, min, q1, median, q3, max, iqr, whiskerLow, whiskerHigh, outliers, latest };
}

function updateStatsStrip(metricKey, st) {
    const meta = METRIC_META[metricKey] || { label: metricKey, unit: '' };
    document.getElementById('stMetric').innerText = `${meta.label} (${meta.unit})`;
    document.getElementById('stCount').innerText = st.n;
    if (st.n === 0) {
        ['stMean', 'stStd', 'stMin', 'stQ1', 'stMedian', 'stQ3', 'stMax'].forEach(id => {
            document.getElementById(id).innerText = '--';
        });
        return;
    }
    const fmt = (v) => Math.abs(v) >= 100 ? v.toFixed(1) : v.toFixed(2);
    document.getElementById('stMean').innerText = fmt(st.mean);
    document.getElementById('stStd').innerText = fmt(st.std);
    document.getElementById('stMin').innerText = fmt(st.min);
    document.getElementById('stQ1').innerText = fmt(st.q1);
    document.getElementById('stMedian').innerText = fmt(st.median);
    document.getElementById('stQ3').innerText = fmt(st.q3);
    document.getElementById('stMax').innerText = fmt(st.max);
}

function formatAxisVal(v, unit = '') {
    const abs = Math.abs(v);
    if (unit === 'cts') return String(Math.round(v));
    if (abs >= 100) return `${v.toFixed(0)}${unit}`;
    if (abs >= 10) return `${v.toFixed(1)}${unit}`;
    return `${v.toFixed(2)}${unit}`;
}

function computeNiceRange(values, unit = '') {
    const nonNegativeUnits = new Set(['mW', 'V', 'mA', 'lx', '%', 'cts']);
    if (!values || values.length === 0) return { lo: 0, hi: 10 };
    let lo = Infinity, hi = -Infinity;
    for (let i = 0; i < values.length; i++) {
        if (values[i] < lo) lo = values[i];
        if (values[i] > hi) hi = values[i];
    }
    if (!isFinite(lo) || !isFinite(hi)) return { lo: 0, hi: 10 };
    if (Math.abs(hi - lo) < 1e-3) {
        const pad = Math.max(1.0, Math.abs(hi) * 0.08);
        lo -= pad;
        hi += pad;
    } else {
        const span = hi - lo;
        lo -= span * 0.10;
        hi += span * 0.12;
    }
    if (nonNegativeUnits.has(unit) && Math.min(...values) >= 0) {
        lo = Math.max(0, lo);
    }
    if (unit === '%') hi = Math.min(100, Math.max(hi, 1));
    return { lo, hi };
}

function drawTopHeaderAndLiveLegend(ctx, w, padL, padR, titleText, metrics) {
    ctx.font = 'bold 11.5px monospace';
    ctx.textAlign = 'left';
    ctx.fillStyle = '#242019';
    ctx.fillText(titleText, padL, 17);

    let lx = w - padR;
    ctx.font = 'bold 10.5px monospace';
    ctx.textAlign = 'right';
    const shown = metrics.length > 5 ? [activeFocusMetric, ...metrics.filter(m => m !== activeFocusMetric).slice(0, 3)] : metrics;
    [...shown].reverse().forEach(mKey => {
        const meta = METRIC_META[mKey] || { label: mKey, short: mKey.split('_')[0], unit: '', color: AS7343_COLORS[mKey] || '#0284c7' };
        const pts = getTimedSeries(mKey);
        const cur = pts.length > 0 ? pts[pts.length - 1].v : null;
        const valStr = cur !== null ? formatAxisVal(cur, meta.unit) : `--${meta.unit}`;
        const nameStr = meta.short || meta.label;
        const fullTxt = `● ${nameStr}:${valStr}`;
        ctx.fillStyle = meta.color;
        ctx.fillText(fullTxt, lx, 17);
        lx -= ctx.measureText(fullTxt).width + 10;
    });
}

// Draws bottom time-axis marks ONLY for Time Series & Box Plot
function drawBottomTimeAxis(ctx, padL, plotW, axisY, sc) {
    ctx.strokeStyle = 'rgba(82, 75, 62, 0.55)';
    ctx.lineWidth = 1.2;
    ctx.beginPath();
    ctx.moveTo(padL, axisY);
    ctx.lineTo(padL + plotW, axisY);
    ctx.stroke();

    ctx.font = 'bold 10px monospace';
    for (let i = 0; i <= 4; i++) {
        const x = padL + (plotW * i) / 4;
        ctx.strokeStyle = 'rgba(82, 75, 62, 0.7)';
        ctx.beginPath();
        ctx.moveTo(x, axisY);
        ctx.lineTo(x, axisY + 5);
        ctx.stroke();

        ctx.fillStyle = (i === 4) ? '#0f4c81' : '#524b3e';
        ctx.textAlign = (i === 0) ? 'left' : (i === 4 ? 'right' : 'center');
        ctx.fillText(sc.offsets[i], x, axisY + 17);
    }
}

function renderActiveChart() {
    const canvas = telemetryChartCanvas;
    const ctx = canvas.getContext('2d');
    const w = canvas.width;
    const h = canvas.height;
    ctx.clearRect(0, 0, w, h);

    const focusVals = getMetricSeries(activeFocusMetric);
    const focusStats = computeStats(focusVals);
    updateStatsStrip(activeFocusMetric, focusStats);

    const needsSpectrum = (activeMetricGroup === 'spectrum');
    if (needsSpectrum) {
        if (!latestSpectrum && pcRecordedSpectrum.length === 0) {
            ctx.fillStyle = '#524b3e';
            ctx.font = '13px monospace';
            ctx.textAlign = 'center';
            ctx.fillText('Waiting for AS7343 14-channel spectral packet...', w / 2, h / 2);
            return;
        }
    } else if (pcRecordedTelemetry.length === 0 && !latestTelemetry) {
        ctx.fillStyle = '#524b3e';
        ctx.font = '13px monospace';
        ctx.textAlign = 'center';
        ctx.fillText('Waiting for Pi BLE telemetry stream...', w / 2, h / 2);
        return;
    }

    if (activeChartType === 'bar') {
        if (activeMetricGroup === 'spectrum') {
            drawSpectrumChart(ctx, w, h);
        } else {
            drawBarChart(ctx, w, h);
        }
    } else if (activeChartType === 'boxplot') {
        drawBoxPlotChart(ctx, w, h);
    } else if (activeChartType === 'histogram') {
        drawHistogramChart(ctx, w, h);
    } else if (activeChartType === 'timeseries') {
        drawTimeSeriesChart(ctx, w, h);
    }
}

// --- CHART 1: Exact-Unit Bar Chart (Bottom X-Axis = Reading Benchmarks or Same-Unit Metrics) ---
function drawBarChart(ctx, w, h) {
    const metrics = GROUP_METRICS[activeMetricGroup] || GROUP_METRICS.power_mw;
    const groupTitle = GROUP_TITLES[activeMetricGroup] || activeMetricGroup;
    const firstMeta = METRIC_META[metrics[0]] || { unit: '', color: '#0284c7', label: metrics[0] };
    const unit = firstMeta.unit;
    const padL = 54, padR = 20, padT = 30, padB = 40;
    const plotW = w - padL - padR;
    const plotH = h - padT - padB;
    const axisY = padT + plotH;

    drawTopHeaderAndLiveLegend(ctx, w, padL, padR, `${groupTitle} (${unit}) — Bar Summary`, metrics);

    if (metrics.length === 1) {
        const st = computeStats(getMetricSeries(metrics[0]));
        const bars = [
            { lbl: 'Live',     val: st.latest, color: firstMeta.color },
            { lbl: 'Mean (μ)', val: st.mean,   color: '#4F7CAC' },
            { lbl: 'Min',      val: st.min,    color: '#6b7280' },
            { lbl: 'Q1 (25%)', val: st.q1,     color: '#0891b2' },
            { lbl: 'Median',   val: st.median, color: '#b45309' },
            { lbl: 'Q3 (75%)', val: st.q3,     color: '#0891b2' },
            { lbl: 'Max',      val: st.max,    color: '#059669' }
        ];
        const { lo, hi } = computeNiceRange([0, ...bars.map(b => b.val)], unit);

        ctx.strokeStyle = 'rgba(110, 102, 75, 0.26)';
        ctx.lineWidth = 1;
        for (let i = 0; i <= 3; i++) {
            const y = padT + (plotH * i) / 3;
            const v = hi - ((hi - lo) * i) / 3;
            ctx.beginPath();
            ctx.moveTo(padL, y);
            ctx.lineTo(w - padR, y);
            ctx.stroke();

            ctx.fillStyle = '#524b3e';
            ctx.font = '10px monospace';
            ctx.textAlign = 'right';
            ctx.fillText(formatAxisVal(v, ''), padL - 6, y + 3);
        }

        ctx.strokeStyle = 'rgba(82, 75, 62, 0.6)';
        ctx.beginPath();
        ctx.moveTo(padL, axisY);
        ctx.lineTo(w - padR, axisY);
        ctx.stroke();

        const colW = plotW / bars.length;
        bars.forEach((b, idx) => {
            const xc = padL + idx * colW + colW / 2;
            const bw = Math.min(44, colW * 0.56);
            const norm = Math.max(0, Math.min(1, (b.val - lo) / Math.max(1e-6, hi - lo)));
            const bh = norm * plotH;
            const y = axisY - bh;

            ctx.fillStyle = b.color;
            ctx.fillRect(xc - bw / 2, y, bw, bh);

            ctx.fillStyle = '#242019';
            ctx.font = 'bold 10px monospace';
            ctx.textAlign = 'center';
            ctx.fillText(formatAxisVal(b.val, unit), xc, Math.max(padT + 10, y - 5));

            ctx.strokeStyle = 'rgba(82, 75, 62, 0.7)';
            ctx.beginPath();
            ctx.moveTo(xc, axisY);
            ctx.lineTo(xc, axisY + 4);
            ctx.stroke();

            ctx.fillStyle = '#242019';
            ctx.font = 'bold 10px monospace';
            ctx.fillText(b.lbl, xc, axisY + 17);
        });
        return;
    }

    const statsList = metrics.map(m => computeStats(getMetricSeries(m)));
    const allVals = [0];
    statsList.forEach(st => { allVals.push(st.min, st.latest, st.mean, st.max); });
    const { lo, hi } = computeNiceRange(allVals, unit);

    ctx.strokeStyle = 'rgba(110, 102, 75, 0.26)';
    ctx.lineWidth = 1;
    for (let i = 0; i <= 3; i++) {
        const y = padT + (plotH * i) / 3;
        const v = hi - ((hi - lo) * i) / 3;
        ctx.beginPath();
        ctx.moveTo(padL, y);
        ctx.lineTo(w - padR, y);
        ctx.stroke();

        ctx.fillStyle = '#524b3e';
        ctx.font = '10px monospace';
        ctx.textAlign = 'right';
        ctx.fillText(formatAxisVal(v, ''), padL - 6, y + 3);
    }

    ctx.strokeStyle = 'rgba(82, 75, 62, 0.6)';
    ctx.beginPath();
    ctx.moveTo(padL, axisY);
    ctx.lineTo(w - padR, axisY);
    ctx.stroke();

    const valToY = (v) => axisY - Math.max(0, Math.min(1, (v - lo) / Math.max(1e-6, hi - lo))) * plotH;
    const zeroY = valToY(Math.max(lo, Math.min(hi, 0)));
    const colW = plotW / metrics.length;

    metrics.forEach((mKey, idx) => {
        const meta = METRIC_META[mKey];
        const st = statsList[idx];
        const xc = padL + idx * colW + colW / 2;
        const barW = Math.min(30, colW * 0.26);

        const yCur = valToY(st.latest);
        const yMean = valToY(st.mean);
        const yMax = valToY(st.max);

        ctx.fillStyle = meta.color;
        ctx.fillRect(xc - barW * 1.15, Math.min(yCur, zeroY), barW, Math.max(2, Math.abs(zeroY - yCur)));

        ctx.fillStyle = 'rgba(82, 75, 62, 0.45)';
        ctx.fillRect(xc + barW * 0.05, Math.min(yMean, zeroY), barW * 0.9, Math.max(2, Math.abs(zeroY - yMean)));

        ctx.strokeStyle = '#b45309';
        ctx.lineWidth = 2;
        ctx.beginPath();
        ctx.moveTo(xc - barW * 1.15, yMax);
        ctx.lineTo(xc + barW * 0.95, yMax);
        ctx.stroke();

        ctx.fillStyle = '#242019';
        ctx.font = 'bold 10px monospace';
        ctx.textAlign = 'center';
        ctx.fillText(formatAxisVal(st.latest, unit), xc - barW * 0.1, Math.max(padT + 10, Math.min(yCur, yMax) - 5));

        ctx.strokeStyle = 'rgba(82, 75, 62, 0.7)';
        ctx.beginPath();
        ctx.moveTo(xc, axisY);
        ctx.lineTo(xc, axisY + 4);
        ctx.stroke();

        ctx.fillStyle = '#242019';
        ctx.font = 'bold 10px monospace';
        ctx.fillText(meta.label, xc, axisY + 15);
        ctx.fillStyle = '#524b3e';
        ctx.font = '9px monospace';
        ctx.fillText(`μ:${formatAxisVal(st.mean, unit)}`, xc, axisY + 27);
    });
}

// --- CHART 2: Time-Bucketed / Hourly Box Plot (Bottom X-Axis = Time Marks matching Scale) ---
function drawBoxPlotChart(ctx, w, h) {
    const sc = TIME_SCALES[activeTimeScaleIdx];
    const isSpecGroup = (activeMetricGroup === 'spectrum');
    const plotMetrics = isSpecGroup
        ? [SPECTRUM_SET.has(activeFocusMetric) ? activeFocusMetric : SPECTRUM_METRICS[0]]
        : (GROUP_METRICS[activeMetricGroup] || GROUP_METRICS.power_mw);
    const firstMeta = METRIC_META[plotMetrics[0]] || { label: plotMetrics[0], unit: '', color: '#0284c7' };
    const unit = firstMeta.unit;
    const titlePrefix = isSpecGroup ? `${firstMeta.label} (${unit})` : `${GROUP_TITLES[activeMetricGroup]} (${unit})`;

    const padL = 54, padR = 20, padT = 30, padB = 30;
    const plotW = w - padL - padR;
    const plotH = h - padT - padB;
    const axisY = padT + plotH;

    drawTopHeaderAndLiveLegend(ctx, w, padL, padR, `${titlePrefix} — ${sc.bucketLbl} Box Plot (${sc.key})`, plotMetrics);

    const nowMs = Date.now();
    const startMs = nowMs - sc.ms;
    const numBuckets = sc.buckets;
    const bucketMs = sc.ms / numBuckets;

    const seriesByMetric = {};
    const allVals = [];
    plotMetrics.forEach(mKey => {
        const pts = getTimedSeries(mKey);
        seriesByMetric[mKey] = pts;
        for (let i = 0; i < pts.length; i++) allVals.push(pts[i].v);
    });

    const { lo, hi } = computeNiceRange(allVals, unit);
    const valToY = (v) => axisY - Math.max(0, Math.min(1, (v - lo) / Math.max(1e-6, hi - lo))) * plotH;

    ctx.strokeStyle = 'rgba(110, 102, 75, 0.26)';
    ctx.lineWidth = 1;
    for (let i = 0; i <= 2; i++) {
        const y = padT + (plotH * i) / 2;
        const v = hi - ((hi - lo) * i) / 2;
        ctx.beginPath();
        ctx.moveTo(padL, y);
        ctx.lineTo(w - padR, y);
        ctx.stroke();

        ctx.fillStyle = '#524b3e';
        ctx.font = '10px monospace';
        ctx.textAlign = 'right';
        ctx.fillText(formatAxisVal(v, ''), padL - 6, y + 3);
    }

    const slotW = plotW / numBuckets;
    const mCount = plotMetrics.length;
    const subW = Math.min(16, (slotW * 0.78) / mCount);

    for (let b = 0; b < numBuckets; b++) {
        const bStart = startMs + b * bucketMs;
        const bEnd = bStart + bucketMs;
        const slotCenter = padL + (b + 0.5) * slotW;

        plotMetrics.forEach((mKey, mIdx) => {
            const meta = METRIC_META[mKey] || { color: AS7343_COLORS[mKey] || '#0284c7' };
            const pts = seriesByMetric[mKey];
            const bVals = [];
            for (let i = 0; i < pts.length; i++) {
                const t = pts[i].t;
                const inBucket = (b === numBuckets - 1) ? (t >= bStart && t <= bEnd + 2000) : (t >= bStart && t < bEnd);
                if (inBucket) bVals.push(pts[i].v);
            }
            if (bVals.length === 0) return;

            const st = computeStats(bVals);
            const xc = slotCenter + (mIdx - (mCount - 1) / 2) * (subW + 1.5);
            const bw = Math.max(4, subW);

            const yWL = valToY(st.whiskerLow);
            const yQ1 = valToY(st.q1);
            const yMed = valToY(st.median);
            const yQ3 = valToY(st.q3);
            const yWH = valToY(st.whiskerHigh);

            ctx.strokeStyle = meta.color;
            ctx.lineWidth = 1.3;
            ctx.beginPath();
            ctx.moveTo(xc, yWH);
            ctx.lineTo(xc, yQ3);
            ctx.moveTo(xc, yQ1);
            ctx.lineTo(xc, yWL);
            ctx.stroke();

            const boxTop = Math.min(yQ1, yQ3);
            const boxH = Math.max(4, Math.abs(yQ1 - yQ3));
            ctx.fillStyle = meta.color;
            ctx.fillRect(xc - bw / 2, boxTop, bw, boxH);

            ctx.strokeStyle = '#fffef8';
            ctx.lineWidth = 1.6;
            ctx.beginPath();
            ctx.moveTo(xc - bw / 2 + 0.5, yMed);
            ctx.lineTo(xc + bw / 2 - 0.5, yMed);
            ctx.stroke();

            if (st.outliers.length > 0) {
                const outV = st.outliers[st.outliers.length - 1];
                ctx.fillStyle = meta.color;
                ctx.beginPath();
                ctx.arc(xc, valToY(outV), 2.5, 0, Math.PI * 2);
                ctx.fill();
            }
        });
    }

    drawBottomTimeAxis(ctx, padL, plotW, axisY, sc);
}

// --- CHART 3: Percentage Frequency Histogram (Y = 0–50–100%, Bottom X = Reading Value Marks) ---
function drawHistogramChart(ctx, w, h) {
    const isSpecGroup = (activeMetricGroup === 'spectrum');
    const plotMetrics = isSpecGroup
        ? [SPECTRUM_SET.has(activeFocusMetric) ? activeFocusMetric : SPECTRUM_METRICS[0]]
        : (GROUP_METRICS[activeMetricGroup] || GROUP_METRICS.power_mw);
    const firstMeta = METRIC_META[plotMetrics[0]] || { label: plotMetrics[0], unit: '', color: '#0284c7' };
    const unit = firstMeta.unit;
    const titlePrefix = isSpecGroup ? `${firstMeta.label} (${unit})` : `${GROUP_TITLES[activeMetricGroup]} (${unit})`;

    const numBins = parseInt(histBinsSelect.value, 10) || 12;
    const padL = 54, padR = 20, padT = 30, padB = 30;
    const plotW = w - padL - padR;
    const plotH = h - padT - padB;
    const axisY = padT + plotH;

    drawTopHeaderAndLiveLegend(ctx, w, padL, padR, `${titlePrefix} — Distribution (%)`, plotMetrics);

    const seriesMap = {};
    const allVals = [];
    plotMetrics.forEach(mKey => {
        const vals = getMetricSeries(mKey);
        seriesMap[mKey] = vals;
        for (let i = 0; i < vals.length; i++) allVals.push(vals[i]);
    });

    let { lo: minV, hi: maxV } = computeNiceRange(allVals, unit);
    if (Math.abs(maxV - minV) < 1e-5) { minV -= 1; maxV += 1; }
    const binWidth = (maxV - minV) / numBins;

    ctx.fillStyle = '#524b3e';
    ctx.font = 'bold 10px monospace';
    ctx.textAlign = 'right';
    ctx.fillText('%', padL - 6, padT - 7);

    ctx.strokeStyle = 'rgba(110, 102, 75, 0.26)';
    ctx.lineWidth = 1;
    [0, 0.5, 1].forEach(frac => {
        const y = padT + plotH * (1 - frac);
        ctx.beginPath();
        ctx.moveTo(padL, y);
        ctx.lineTo(w - padR, y);
        ctx.stroke();

        ctx.fillStyle = '#524b3e';
        ctx.font = '10px monospace';
        ctx.textAlign = 'right';
        ctx.fillText(`${Math.round(frac * 100)}%`, padL - 6, y + 3);
    });

    const binPxW = plotW / numBins;
    const mCount = plotMetrics.length;
    const barW = Math.max(2, (binPxW - 4) / mCount);

    plotMetrics.forEach((mKey, mIdx) => {
        const meta = METRIC_META[mKey] || { color: AS7343_COLORS[mKey] || '#0284c7' };
        const vals = seriesMap[mKey];
        if (vals.length === 0) return;

        const bins = new Array(numBins).fill(0);
        for (let i = 0; i < vals.length; i++) {
            let b = Math.floor((vals[i] - minV) / binWidth);
            if (b >= numBins) b = numBins - 1;
            if (b < 0) b = 0;
            bins[b]++;
        }

        for (let b = 0; b < numBins; b++) {
            if (bins[b] === 0) continue;
            const pct = bins[b] / vals.length;
            const bh = Math.max(2, pct * plotH);
            const x = padL + b * binPxW + 2 + mIdx * barW;
            const y = axisY - bh;

            ctx.fillStyle = meta.color;
            ctx.fillRect(x, y, Math.max(1.5, barW - 1), bh);
        }
    });

    // Bottom X-Axis with Reading Value Marks (NO time marks)
    ctx.strokeStyle = 'rgba(82, 75, 62, 0.6)';
    ctx.lineWidth = 1.2;
    ctx.beginPath();
    ctx.moveTo(padL, axisY);
    ctx.lineTo(padL + plotW, axisY);
    ctx.stroke();

    ctx.font = 'bold 10px monospace';
    ctx.fillStyle = '#524b3e';
    for (let i = 0; i <= 4; i++) {
        const x = padL + (plotW * i) / 4;
        const v = minV + ((maxV - minV) * i) / 4;
        ctx.beginPath();
        ctx.moveTo(x, axisY);
        ctx.lineTo(x, axisY + 5);
        ctx.stroke();

        ctx.textAlign = (i === 0) ? 'left' : (i === 4 ? 'right' : 'center');
        ctx.fillText(formatAxisVal(v, unit), x, axisY + 17);
    }
}

// --- CHART 4: Exact-Unit Time Series + Trendline (Bottom X-Axis = Time Marks matching Scale) ---
function drawTimeSeriesChart(ctx, w, h) {
    const sc = TIME_SCALES[activeTimeScaleIdx];
    const isSpecGroup = (activeMetricGroup === 'spectrum');
    const metrics = isSpecGroup ? getSpectrumKeys() : (GROUP_METRICS[activeMetricGroup] || GROUP_METRICS.power_mw);
    const groupTitle = GROUP_TITLES[activeMetricGroup] || activeMetricGroup;
    const firstMeta = METRIC_META[metrics[0]] || { unit: 'cts', color: '#0284c7' };
    const unit = firstMeta.unit;

    const padL = 54, padR = 20, padT = 30, padB = 30;
    const plotW = w - padL - padR;
    const plotH = h - padT - padB;
    const axisY = padT + plotH;

    drawTopHeaderAndLiveLegend(ctx, w, padL, padR, `${groupTitle} (${unit}) — Time Series (${sc.key})`, metrics);

    const nowMs = Date.now();
    const startMs = nowMs - sc.ms;
    const numSlots = 24;
    const slotMs = sc.ms / numSlots;

    const timedMap = {};
    const allVals = [];
    metrics.forEach(mKey => {
        const pts = getTimedSeries(mKey);
        timedMap[mKey] = pts;
        for (let i = 0; i < pts.length; i++) allVals.push(pts[i].v);
    });

    const { lo, hi } = computeNiceRange(allVals, unit);
    const valToY = (v) => axisY - Math.max(0, Math.min(1, (v - lo) / Math.max(1e-6, hi - lo))) * plotH;

    ctx.strokeStyle = 'rgba(110, 102, 75, 0.26)';
    ctx.lineWidth = 1;
    for (let i = 0; i <= 2; i++) {
        const y = padT + (plotH * i) / 2;
        const v = hi - ((hi - lo) * i) / 2;
        ctx.beginPath();
        ctx.moveTo(padL, y);
        ctx.lineTo(w - padR, y);
        ctx.stroke();

        ctx.fillStyle = '#524b3e';
        ctx.font = '10px monospace';
        ctx.textAlign = 'right';
        ctx.fillText(formatAxisVal(v, ''), padL - 6, y + 3);
    }

    metrics.forEach((mKey, mIdx) => {
        const meta = METRIC_META[mKey] || { color: AS7343_COLORS[mKey] || '#0284c7' };
        const pts = timedMap[mKey];
        if (!pts || pts.length === 0) return;

        // Bucket into 24 time slots along [startMs, nowMs] for smooth trend curve
        const slotPts = [];
        for (let s = 0; s < numSlots; s++) {
            const s0 = startMs + s * slotMs;
            const s1 = s0 + slotMs;
            let sum = 0, cnt = 0;
            for (let i = 0; i < pts.length; i++) {
                const t = pts[i].t;
                const ok = (s === numSlots - 1) ? (t >= s0 && t <= s1 + 2000) : (t >= s0 && t < s1);
                if (ok) { sum += pts[i].v; cnt++; }
            }
            if (cnt > 0) {
                const x = padL + ((s + 0.5) / numSlots) * plotW;
                slotPts.push({ x, y: valToY(sum / cnt) });
            }
        }

        // If session just started (<2 slots occupied), plot exact timestamps near Now
        const drawPts = slotPts.length >= 2
            ? slotPts
            : pts.slice(-80).map(p => ({
                x: padL + Math.max(0, Math.min(1, (p.t - startMs) / sc.ms)) * plotW,
                y: valToY(p.v)
            }));

        if (drawPts.length >= 2 && !isSpecGroup) {
            // Subtle area fill under first trace
            if (mIdx === 0) {
                ctx.fillStyle = `${meta.color}1e`;
                ctx.beginPath();
                ctx.moveTo(drawPts[0].x, axisY);
                drawPts.forEach(p => ctx.lineTo(p.x, p.y));
                ctx.lineTo(drawPts[drawPts.length - 1].x, axisY);
                ctx.closePath();
                ctx.fill();
            }

            // Subtle dashed linear trendline
            let sx = 0, sy = 0, sxy = 0, sxx = 0;
            const n = drawPts.length;
            for (let i = 0; i < n; i++) {
                sx += drawPts[i].x; sy += drawPts[i].y;
                sxy += drawPts[i].x * drawPts[i].y;
                sxx += drawPts[i].x * drawPts[i].x;
            }
            const denom = n * sxx - sx * sx;
            if (Math.abs(denom) > 1e-3) {
                const slope = (n * sxy - sx * sy) / denom;
                const inter = (sy - slope * sx) / n;
                const xA = drawPts[0].x, xB = drawPts[n - 1].x;
                ctx.strokeStyle = `${meta.color}77`;
                ctx.lineWidth = 1.2;
                ctx.setLineDash([5, 5]);
                ctx.beginPath();
                ctx.moveTo(xA, slope * xA + inter);
                ctx.lineTo(xB, slope * xB + inter);
                ctx.stroke();
                ctx.setLineDash([]);
            }
        }

        if (drawPts.length >= 2) {
            ctx.strokeStyle = meta.color;
            ctx.lineWidth = isSpecGroup ? 1.8 : 2.4;
            ctx.beginPath();
            drawPts.forEach((p, idx) => {
                if (idx === 0) ctx.moveTo(p.x, p.y);
                else ctx.lineTo(p.x, p.y);
            });
            ctx.stroke();
        }

        if (!isSpecGroup || drawPts.length < 2) {
            ctx.fillStyle = meta.color;
            drawPts.forEach(p => {
                ctx.beginPath();
                ctx.arc(p.x, p.y, 2.8, 0, Math.PI * 2);
                ctx.fill();
            });
        }
    });

    drawBottomTimeAxis(ctx, padL, plotW, axisY, sc);
}

// --- CHART 5: 14-Channel AS7343 Spectral Bar Chart (Bottom X-Axis = Wavelength Channels) ---
function drawSpectrumChart(ctx, w, h) {
    const padL = 54, padR = 18, padT = 30, padB = 40;
    const plotW = w - padL - padR;
    const plotH = h - padT - padB;
    const axisY = padT + plotH;

    const keys = getSpectrumKeys();
    drawTopHeaderAndLiveLegend(ctx, w, padL, padR, 'AS7343 Spectrum (cts) — 14-Ch Bar Chart', keys);

    const entries = keys.map(ch => {
        const series = getMetricSeries(ch);
        const st = computeStats(series);
        const cur = (latestSpectrum?.channels && typeof latestSpectrum.channels[ch] === 'number')
            ? latestSpectrum.channels[ch]
            : st.latest;
        return { ch, val: cur, mean: st.mean, max: st.max };
    });

    let maxVal = 100;
    entries.forEach(({ ch, val, max }) => {
        spectrumPeakHold[ch] = Math.max(spectrumPeakHold[ch] || 0, val, max);
        if (spectrumPeakHold[ch] > maxVal) maxVal = spectrumPeakHold[ch];
    });

    ctx.strokeStyle = 'rgba(110, 102, 75, 0.26)';
    ctx.lineWidth = 1;
    for (let i = 0; i <= 3; i++) {
        const y = padT + (plotH * i) / 3;
        ctx.beginPath();
        ctx.moveTo(padL, y);
        ctx.lineTo(w - padR, y);
        ctx.stroke();

        ctx.fillStyle = '#524b3e';
        ctx.font = '10px monospace';
        ctx.textAlign = 'right';
        ctx.fillText(String(Math.round(maxVal * (1 - i / 3))), padL - 6, y + 3);
    }

    ctx.strokeStyle = 'rgba(82, 75, 62, 0.6)';
    ctx.beginPath();
    ctx.moveTo(padL, axisY);
    ctx.lineTo(w - padR, axisY);
    ctx.stroke();

    const colW = plotW / entries.length;
    entries.forEach(({ ch, val, mean }, idx) => {
        const x = padL + idx * colW;
        const xc = x + colW / 2;
        const bh = (val / maxVal) * plotH;
        const y = axisY - bh;
        const color = AS7343_COLORS[ch] || '#0284c7';

        ctx.fillStyle = color;
        ctx.fillRect(x + 4, y, Math.max(4, colW - 8), bh);

        const meanY = axisY - (mean / maxVal) * plotH;
        ctx.strokeStyle = 'rgba(36, 32, 25, 0.55)';
        ctx.lineWidth = 1.5;
        ctx.beginPath();
        ctx.moveTo(x + 5, meanY);
        ctx.lineTo(x + colW - 5, meanY);
        ctx.stroke();

        const peakY = axisY - ((spectrumPeakHold[ch] || val) / maxVal) * plotH;
        ctx.strokeStyle = '#b45309';
        ctx.lineWidth = 2;
        ctx.beginPath();
        ctx.moveTo(x + 4, peakY);
        ctx.lineTo(x + colW - 4, peakY);
        ctx.stroke();

        ctx.fillStyle = '#242019';
        ctx.font = 'bold 9.5px monospace';
        ctx.textAlign = 'center';
        ctx.fillText(String(Math.round(val)), xc, Math.max(padT + 10, y - 4));

        ctx.strokeStyle = 'rgba(82, 75, 62, 0.65)';
        ctx.lineWidth = 1;
        ctx.beginPath();
        ctx.moveTo(xc, axisY);
        ctx.lineTo(xc, axisY + 4);
        ctx.stroke();

        const shortLbl = ch.replace('_', '\n').split('\n')[0];
        const nmLbl = ch.includes('_') ? ch.split('_')[1] : '';
        ctx.fillStyle = '#242019';
        ctx.font = 'bold 9.5px monospace';
        ctx.fillText(shortLbl, xc, axisY + 15);
        ctx.fillStyle = '#524b3e';
        ctx.font = '8.5px monospace';
        ctx.fillText(nmLbl, xc, axisY + 26);
    });
}

// =============================================================================
// 6. TELEMETRY & SPECTRUM PACKET HANDLERS
// =============================================================================
const FRIENDLY_MODE_BY_ID = {
    0: 'Init (IN)',
    1: 'Standby (SB)',
    2: 'Astro (AT)',
    3: 'Track (T)',
    4: 'Thermal (TD)',
    5: 'Parked (PK)',
    6: 'Manual (M)',
    7: 'Low Power (LP)',
    8: 'Demo (DM)'
};
const FRIENDLY_MODE_BY_NAME = {
    INIT: 'Init (IN)',
    STANDBY: 'Standby (SB)',
    ASTRONOMICAL: 'Astro (AT)',
    HYBRID: 'Track (T)',
    THERMAL_DERATE: 'Thermal (TD)',
    PARKED_NIGHT: 'Parked (PK)',
    MANUAL: 'Manual (M)',
    STEP_HOLD: 'Low Power (LP)',
    DEMO: 'Demo (DM)'
};

function formatFriendlyMode(t) {
    if (!t) return '--';
    return FRIENDLY_MODE_BY_NAME[t.mode_name] || FRIENDLY_MODE_BY_ID[t.mode_id] || String(t.mode_name || '--');
}

if (switchMcuBtn) {
    switchMcuBtn.addEventListener('click', () => {
        log('Mesh MCU Switcher: Active node is MCU #1 (SolarTracker-MCU). Multi-MCU mesh switching ready for future nodes.', 'cmd');
    });
}

function updateDemoWaypointHighlight(t) {
    if (t.is_yaw_180_mode !== undefined && Boolean(t.is_yaw_180_mode) !== yaw180Mode) {
        updateYawModeUI(Boolean(t.is_yaw_180_mode));
    }
    if (t.is_pan_inverted !== undefined && Boolean(t.is_pan_inverted) !== panInverted) {
        updatePanDirUI(Boolean(t.is_pan_inverted));
    }
    const isDemo = (t.mode_id === 8 || t.mode_name === 'DEMO');
    const isParked = (t.mode_id === 5 || t.mode_name === 'PARKED_NIGHT');
    if (Date.now() > demoToggleHoldUntil || isDemo === demoActive) {
        updateDemoButtonUI(isDemo);
    }
    if (isDemo && !lastAutoDemoObserved && !simTimer) {
        setServoBoxPage(2);
    }
    lastAutoDemoObserved = isDemo;
    updateMaintParkButtonUI(isParked);
    if (['HYBRID', 'ASTRONOMICAL', 'MANUAL', 'PARKED_NIGHT'].includes(t.mode_name)) {
        trackerModeSelect.value = t.mode_name;
        lastSelectedMode = t.mode_name;
    }
    const friendlyMode = formatFriendlyMode(t);
    demoStatusBadge.innerText = `Mode: ${friendlyMode}`;
    demoStatusBadge.className = `badge ${isDemo ? 'warn' : (isParked ? 'err' : 'ok')}`;

    let activeWp = -1;
    if (isDemo) {
        const az = t.sun_azimuth_deg;
        const el = t.sun_elevation_deg;
        if (Math.abs(az - 100) < 3) activeWp = 0;
        else if (Math.abs(az - 180) < 3 && el > 80) activeWp = 1;
        else if (Math.abs(az - 10) < 3) activeWp = 2;
        else if (Math.abs(az - 260) < 3) activeWp = 3;
        else if (Math.abs(az - 90) < 3 && el < 5) activeWp = 4;
    }

    for (let i = 0; i < 5; i++) {
        const el = document.getElementById(`wp${i}`);
        if (el) el.classList.toggle('active', i === activeWp);
    }

    drawDemoTrajectoryCanvas(t, activeWp);
}

function renderTelemetry(t) {
    t._rx_ms = Date.now();
    t.ml_sun_pct = (t.ml_sun ?? 0) * 100;
    t.ml_overcast_pct = (t.ml_overcast ?? 0) * 100;
    t.ml_nolight_pct = (t.ml_no_light ?? 0) * 100;
    t.ml_indoor_pct = (t.ml_indoor ?? 0) * 100;
    t.ml_artif_pct = (t.ml_artificial_light ?? 0) * 100;

    latestTelemetry = t;

    if (isRecording) {
        pcRecordedTelemetry.push(t);
        pcRowCountEl.innerText = pcRecordedTelemetry.length;
    }

    if (logStreamToggle.checked) {
        log(`Telem: Mode=${t.mode_name} Pan=${t.pan_deg.toFixed(1)}° Tilt=${t.tilt_deg.toFixed(1)}° P=${t.panel_mw.toFixed(1)}mW ML=${t.ml_class_name}`);
    }

    updateDemoWaypointHighlight(t);

    hudTrackerPose.innerText = `Pan: ${t.pan_deg.toFixed(1)}° | Tilt: ${t.tilt_deg.toFixed(1)}° | Sun: ${t.sun_azimuth_deg.toFixed(0)}°/${t.sun_elevation_deg.toFixed(0)}°`;
    if (servoLivePose) servoLivePose.innerText = `${t.pan_deg.toFixed(1)}° / ${t.tilt_deg.toFixed(1)}°`;
    if (servoLiveSun) servoLiveSun.innerText = `${t.sun_azimuth_deg.toFixed(1)}° / ${t.sun_elevation_deg.toFixed(1)}°`;

    document.getElementById('valMode').innerText = formatFriendlyMode(t);
    document.getElementById('valTime').innerText = `${(t.timestamp_ms / 1000).toFixed(1)} s`;
    document.getElementById('valServo').innerText = `${t.pan_deg.toFixed(1)}° / ${t.tilt_deg.toFixed(1)}°`;
    document.getElementById('valSun').innerText = `${t.sun_azimuth_deg.toFixed(1)}° / ${t.sun_elevation_deg.toFixed(1)}°`;
    document.getElementById('valImu').innerText = `${t.imu_pitch_deg.toFixed(1)}° / ${t.imu_roll_deg.toFixed(1)}°`;
    document.getElementById('valTemp').innerText = `${t.panel_temp_c.toFixed(2)} °C`;
    document.getElementById('valLux').innerText = `${t.ambient_lux.toFixed(1)} lx`;
    document.getElementById('valBatt').innerText = `${t.battery_v.toFixed(2)} V (${t.is_charging ? 'CHG' : 'IDLE'})`;
    document.getElementById('valPv').innerText = `${t.panel_v.toFixed(2)} V`;
    document.getElementById('valPi').innerText = `${t.panel_ma.toFixed(1)} mA`;
    document.getElementById('valPw').innerText = `${t.panel_mw.toFixed(1)} mW`;

    const alertsEl = document.getElementById('valAlerts');
    if (t.error_messages && t.error_messages.length > 0) {
        alertsEl.innerText = `⚠ ${t.error_messages.join(', ')}`;
        alertsEl.className = 'badge err';
    } else {
        alertsEl.innerText = 'Alerts: OK';
        alertsEl.className = 'badge ok';
    }

    if (t.ml_class_name !== undefined) {
        document.getElementById('valMlClass').innerText = t.ml_class_name;
        document.getElementById('valMlConf').innerText = `Conf: ${((t.ml_confidence ?? 0) * 100).toFixed(1)}%`;

        const setMlBar = (barId, valId, pct) => {
            document.getElementById(barId).style.width = `${Math.max(0, Math.min(100, pct)).toFixed(1)}%`;
            document.getElementById(valId).innerText = `${pct.toFixed(1)}%`;
        };
        setMlBar('barMlSun', 'valMlSun', t.ml_sun_pct);
        setMlBar('barMlOvercast', 'valMlOvercast', t.ml_overcast_pct);
        setMlBar('barMlNoLight', 'valMlNoLight', t.ml_nolight_pct);
        setMlBar('barMlIndoor', 'valMlIndoor', t.ml_indoor_pct);
        setMlBar('barMlArtif', 'valMlArtif', t.ml_artif_pct);
    }

    renderActiveChart();
}

function renderSpectrum(s) {
    latestSpectrum = s;
    if (isRecording) {
        pcRecordedSpectrum.push({
            _rx_ms: Date.now(),
            timestamp: new Date().toISOString(),
            gain_index: s.gain_index,
            is_saturated: s.is_saturated,
            flicker_hz: s.flicker_hz ?? 0,
            ...(s.channels || {})
        });
        pcSpecCountEl.innerText = pcRecordedSpectrum.length;
    }

    const metaEl = document.getElementById('specMeta');
    const gridEl = document.getElementById('specGrid');
    metaEl.innerText = `Gain: ${s.gain_index} | Sat: ${s.is_saturated ? 'YES' : 'NO'} | Flicker: ${s.flicker_hz ?? 0} Hz`;

    if (s.channels) {
        gridEl.innerHTML = Object.entries(s.channels)
            .map(([ch, val]) => {
                const col = AS7343_COLORS[ch] || '#065f46';
                return `<div class="spec-cell"><div style="color:#4a4438;font-weight:600;font-size:10px;">${ch}</div><div style="color:${col};font-weight:700">${val}</div></div>`;
            })
            .join('');
    }

    if (activeMetricGroup === 'spectrum' || SPECTRUM_SET.has(activeFocusMetric)) {
        renderActiveChart();
    }
}

function handleIncomingPayload(msg) {
    if (!msg || typeof msg !== 'object') return;

    if (msg.status === 'error') {
        log(`⚠ Gateway Rejected (${msg.cmd || 'cmd'}): ${msg.msg || JSON.stringify(msg)} — update & restart Pi camera/solar_tracker/*.py on the Pi!`, 'err');
        return;
    }

    if (msg.cmd in { 'set_rtc_datetime': 1, 'set_rtc': 1 } && msg.status === 'ok') {
        mcuBusyUntil = Date.now() + 450;
        updateMcuStatusUI();
        setTimeout(updateMcuStatusUI, 500);
        log(`RTC Updated on Nano 33 BLE: ${msg.rtc_datetime}`, 'ok');
    }

    if (msg.type === 'status') {
        if (msg.camera) {
            const bCode = msg.camera.board?.board_code || 'Pi';
            const cName = msg.camera.friendly_name || 'Camera';
            hudCamInfo.innerText = `${bCode} • ${cName}`;
        }
        if (msg.ble) {
            realBleConnected = Boolean(msg.ble.connected);
            bleBadge.innerText = realBleConnected ? 'BLE: Online' : 'BLE: Offline';
            bleBadge.className = `badge ${realBleConnected ? 'ok' : 'err'}`;
            updateMcuStatusUI();
            if (msg.ble.telemetry) renderTelemetry(msg.ble.telemetry);
            if (msg.ble.spectrum) renderSpectrum(msg.ble.spectrum);
        }
    } else if (msg.type === 'ble_connection') {
        realBleConnected = Boolean(msg.connected);
        bleBadge.innerText = realBleConnected ? 'BLE: Online' : 'BLE: Offline';
        bleBadge.className = `badge ${realBleConnected ? 'ok' : 'err'}`;
        updateMcuStatusUI();
    } else if (msg.type === 'telemetry' && msg.data) {
        renderTelemetry(msg.data);
    } else if (msg.type === 'spectrum' && msg.data) {
        renderSpectrum(msg.data);
    }
}

// =============================================================================
// 7. BOTTOM BAR: LOCAL PC FILE SAVE (`Web view\saved_data\`) & PI LOG DOWNLOAD
// =============================================================================
toggleRecBtn.addEventListener('click', () => {
    isRecording = !isRecording;
    recStateBadge.innerText = isRecording ? '● REC ACTIVE' : '⏸ REC PAUSED';
    recStateBadge.className = `badge ${isRecording ? 'ok' : 'warn'}`;
    toggleRecBtn.innerText = isRecording ? '⏸ Pause Rec' : '▶ Resume Rec';
    log(`Local PC telemetry buffer recording ${isRecording ? 'RESUMED' : 'PAUSED'}.`, 'warn');
});

async function saveTextToPc(content, filename, mimeType) {
    // 1. If local PC Python Server (`pc_server.py`) is running and checkbox is checked, write directly to `Web view\saved_data\`
    if (pcLocalServerAvailable && autoDiskSaveToggle.checked) {
        try {
            const res = await fetch('/pc/save_file', {
                method: 'POST',
                headers: { 'Content-Type': 'application/json' },
                body: JSON.stringify({ filename, content, encoding: 'utf-8' })
            });
            const ans = await res.json();
            if (ans.status === 'ok') {
                log(`Saved directly to PC disk: ${ans.saved_path}`, 'ok');
            }
        } catch (_) {}
    }

    // 2. Also trigger standard browser file download
    const blob = new Blob([content], { type: mimeType });
    const url = URL.createObjectURL(blob);
    const a = document.createElement('a');
    a.href = url;
    a.download = filename;
    a.click();
    URL.revokeObjectURL(url);
}

async function saveDataUrlToPc(dataUrl, filename) {
    if (pcLocalServerAvailable && autoDiskSaveToggle.checked) {
        try {
            const b64 = dataUrl.split(',')[1];
            const res = await fetch('/pc/save_file', {
                method: 'POST',
                headers: { 'Content-Type': 'application/json' },
                body: JSON.stringify({ filename, content: b64, encoding: 'base64' })
            });
            const ans = await res.json();
            if (ans.status === 'ok') {
                log(`Saved image directly to PC disk: ${ans.saved_path}`, 'ok');
            }
        } catch (_) {}
    }
    const a = document.createElement('a');
    a.href = dataUrl;
    a.download = filename;
    a.click();
}

savePcCsvBtn.addEventListener('click', () => {
    if (pcRecordedTelemetry.length === 0) {
        alert('No telemetry rows buffered on PC yet.');
        return;
    }
    const headers = Object.keys(pcRecordedTelemetry[0]);
    const csvLines = [
        headers.join(','),
        ...pcRecordedTelemetry.map(row => headers.map(k => JSON.stringify(row[k] ?? '')).join(','))
    ];
    const fn = `pc_telemetry_${new Date().toISOString().replace(/[:.]/g, '-')}.csv`;
    saveTextToPc(csvLines.join('\n'), fn, 'text/csv;charset=utf-8;');
    log(`Exported ${pcRecordedTelemetry.length} telemetry rows → ${fn}`, 'ok');
});

savePcSpecCsvBtn.addEventListener('click', () => {
    if (pcRecordedSpectrum.length === 0) {
        alert('No spectral rows buffered on PC yet.');
        return;
    }
    const headers = Object.keys(pcRecordedSpectrum[0]);
    const csvLines = [
        headers.join(','),
        ...pcRecordedSpectrum.map(row => headers.map(k => JSON.stringify(row[k] ?? '')).join(','))
    ];
    const fn = `pc_spectrum_${new Date().toISOString().replace(/[:.]/g, '-')}.csv`;
    saveTextToPc(csvLines.join('\n'), fn, 'text/csv;charset=utf-8;');
    log(`Exported ${pcRecordedSpectrum.length} AS7343 spectral rows → ${fn}`, 'ok');
});

savePcJsonBtn.addEventListener('click', () => {
    const summaryStats = {};
    Object.keys(METRIC_META).forEach(k => {
        summaryStats[k] = computeStats(getMetricSeries(k));
    });
    const payload = {
        exported_at: new Date().toISOString(),
        pi_host: getPiHost(),
        telemetry_count: pcRecordedTelemetry.length,
        spectrum_count: pcRecordedSpectrum.length,
        statistics_summary: summaryStats,
        telemetry: pcRecordedTelemetry,
        spectrum: pcRecordedSpectrum
    };
    const fn = `project769_session_${new Date().toISOString().replace(/[:.]/g, '-')}.json`;
    saveTextToPc(JSON.stringify(payload, null, 2), fn, 'application/json');
    log(`Exported full session JSON + box-plot/histogram statistics → ${fn}`, 'ok');
});

saveChartPngBtn.addEventListener('click', () => {
    const dataUrl = telemetryChartCanvas.toDataURL('image/png');
    const fn = `telemetry_${activeChartType}_${activeMetricGroup}_${new Date().toISOString().replace(/[:.]/g, '-')}.png`;
    saveDataUrlToPc(dataUrl, fn);
    log(`Saved active ${activeChartType.toUpperCase()} chart → ${fn}`, 'ok');
});

clearBufferBtn.addEventListener('click', () => {
    pcRecordedTelemetry = [];
    pcRecordedSpectrum = [];
    spectrumPeakHold = {};
    pcRowCountEl.innerText = '0';
    pcSpecCountEl.innerText = '0';
    renderActiveChart();
    log('Cleared local PC telemetry and spectral buffers.', 'warn');
});

dlPiTelemBtn.addEventListener('click', () => {
    window.open(`${getPiHttpBase()}/api/logs/telemetry`, '_blank');
});

dlPiSpecBtn.addEventListener('click', () => {
    window.open(`${getPiHttpBase()}/api/logs/spectrum`, '_blank');
});

// =============================================================================
// 8. WEBSOCKET & WEBRTC CONNECTION PIPELINE TO RASPBERRY PI
// =============================================================================
function startWebSocket() {
    if (ws && ws.readyState === WebSocket.OPEN) {
        ws.close();
    }
    const wsUrl = getPiWsUrl();
    log(`Opening WebSocket to ${wsUrl}...`);
    ws = new WebSocket(wsUrl);
    ws.onopen = () => log(`WebSocket connected to ${wsUrl}`, 'ok');
    ws.onmessage = (e) => {
        if (typeof e.data === 'string') {
            try { handleIncomingPayload(JSON.parse(e.data)); } catch (_) {}
        }
    };
    ws.onerror = () => log(`WebSocket error on ${wsUrl}`, 'err');
    ws.onclose = () => log('WebSocket closed.', 'warn');
}

async function startWebRTC() {
    if (pc) {
        try { pc.close(); } catch (_) {}
    }
    rtcConnBadge.innerText = 'WebRTC: Offline';
    rtcConnBadge.className = 'badge err';
    const offerUrl = `${getPiHttpBase()}/api/offer`;
    log(`Starting WebRTC negotiation with ${offerUrl}...`);

    pc = new RTCPeerConnection({ iceServers: [] });

    pc.onconnectionstatechange = () => {
        if (!pc) return;
        log(`WebRTC state: ${pc.connectionState}`);
        const isOnline = (pc.connectionState === 'connected');
        rtcConnBadge.innerText = isOnline ? 'WebRTC: Online' : 'WebRTC: Offline';
        rtcConnBadge.className = `badge ${isOnline ? 'ok' : 'err'}`;
        updateCamLiveDot();
    };

    controlChannel = pc.createDataChannel('control');
    controlChannel.onopen = () => {
        log("WebRTC 'control' DataChannel opened.", 'ok');
        setInterval(() => {
            if (controlChannel && controlChannel.readyState === 'open') {
                controlChannel.send(JSON.stringify({ cmd: 'ping' }));
            }
        }, 15000);
    };
    controlChannel.onmessage = (e) => {
        if (typeof e.data === 'string') {
            try {
                const parsed = JSON.parse(e.data);
                if (parsed.status === 'pong') return;
                handleIncomingPayload(parsed);
            } catch (_) {}
        } else {
            log(`Received binary 4K JPEG still (${e.data.byteLength} bytes)`, 'ok');
            const blob = new Blob([e.data], { type: 'image/jpeg' });
            const url = URL.createObjectURL(blob);
            window.open(url, '_blank');
        }
    };

    const telemetryChannel = pc.createDataChannel('telemetry');
    telemetryChannel.onmessage = (e) => {
        try { handleIncomingPayload(JSON.parse(e.data)); } catch (_) {}
    };

    const spectrumChannel = pc.createDataChannel('spectrum');
    spectrumChannel.onmessage = (e) => {
        try { handleIncomingPayload(JSON.parse(e.data)); } catch (_) {}
    };

    pc.ontrack = (evt) => {
        if (evt.track.kind === 'video') {
            log('WebRTC Video track received from Pi Camera.', 'ok');
            videoFallbackCanvas.style.display = 'none';
            video.srcObject = evt.streams[0];
        }
    };

    try {
        const offer = await pc.createOffer({ offerToReceiveVideo: true });
        await pc.setLocalDescription(offer);

        const res = await fetch(offerUrl, {
            method: 'POST',
            headers: { 'Content-Type': 'application/json' },
            body: JSON.stringify({
                sdp: pc.localDescription.sdp,
                type: pc.localDescription.type
            })
        });

        const answer = await res.json();
        await pc.setRemoteDescription(answer);
        log('WebRTC Remote SDP description applied.', 'ok');
    } catch (err) {
        rtcConnBadge.innerText = 'WebRTC: Offline';
        rtcConnBadge.className = 'badge err';
        updateCamLiveDot();
        log(`WebRTC signaling failed (${offerUrl}): ${err.message}`, 'err');
    }
}

// =============================================================================
// 9. INITIAL CHART & TIME-SCALE RENDER
// =============================================================================
updateTimeScaleUI();
renderActiveChart();

