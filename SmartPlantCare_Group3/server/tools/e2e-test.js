// end to end test (Node-RED and pot-sim need to be running already).
// settings form, retained config, clear fault, telemetry in sqlite, CSV export
const { chromium } = require('playwright');
const mqtt = require('mqtt');
const sqlite3 = require('sqlite3');
// laptop by default. cloud:
//   PC_URL=https://<ip>:1880 PC_MQTT=mqtts://<ip>:8883 PC_USER=.. PC_PASS=.. MQTT_USER=.. MQTT_PASS=..
const URL_BASE = process.env.PC_URL || 'http://127.0.0.1:1880';
const MQTT_URL = process.env.PC_MQTT || 'mqtt://127.0.0.1:1883';
const MQTT_OPTS = { username: process.env.MQTT_USER, password: process.env.MQTT_PASS, rejectUnauthorized: false };
const HTTP_CREDS = process.env.PC_USER ? { username: process.env.PC_USER, password: process.env.PC_PASS } : undefined;

const PLANT = process.env.PLANT_ID || 'pot01';
let fails = 0;
const check = (ok, msg) => { console.log((ok ? '  PASS ' : '  FAIL ') + msg); if (!ok) fails++; };
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const q = (sql, p = []) => new Promise((res, rej) => new sqlite3.Database('plantcare.db').all(sql, p, (e, r) => (e ? rej(e) : res(r))));

(async () => {
  const seen = { config: [], cmd: [] };
  const c = mqtt.connect(MQTT_URL, { ...MQTT_OPTS, clientId: 'e2e-' + process.pid });
  await new Promise((r) => c.on('connect', r));
  c.subscribe([`plants/${PLANT}/config`, `plants/${PLANT}/cmd`]);
  c.on('message', (t, b) => { if (b.length) seen[t.endsWith('/config') ? 'config' : 'cmd'].push(b.toString()); });

  const browser = await chromium.launch();
  const page = await browser.newPage({ viewport: { width: 1280, height: 900 }, httpCredentials: HTTP_CREDS, ignoreHTTPSErrors: true });

  console.log('Settings form');
  await page.goto(URL_BASE + '/dashboard/settings', { waitUntil: 'networkidle' });
  await sleep(2500);
  const field = page.getByLabel('Dry threshold (%) - water below this');
  const before = await field.inputValue();
  check(before !== '', `form prefilled (dry threshold shows "${before}")`);
  // target below threshold should be refused
  const target = page.getByLabel('Target moisture (%) - stop at this');
  const oldTarget = await target.inputValue();
  await target.fill('30');
  await page.getByRole('button', { name: 'Send to pot' }).click();
  await sleep(1500);
  check(await page.getByText('Not sent:').count() > 0, 'target below threshold is refused with a message');
  await target.fill(oldTarget || '55');
  const newVal = String(Number(before || 35) === 38 ? 36 : 38);
  await field.fill(newVal);
  const nConfig = seen.config.length;
  await page.getByRole('button', { name: 'Send to pot' }).click();
  await sleep(2000);
  const last = seen.config.length > nConfig ? JSON.parse(seen.config[seen.config.length - 1]) : {};
  check(last.moist_low === Number(newVal), `config published on plants/${PLANT}/config with moist_low ${last.moist_low}`);
  const saved = await q('SELECT json FROM config WHERE plant = ?', [PLANT]);
  check(saved.length && JSON.parse(saved[0].json).moist_low === Number(newVal), 'config saved in SQLite');
  const ev = await q("SELECT detail FROM events WHERE plant = ? AND kind = 'config_sent' ORDER BY id DESC LIMIT 1", [PLANT]);
  check(ev.length && ev[0].detail.includes('moist_low'), `config_sent event logged ("${ev.length ? ev[0].detail : ''}")`);
  await page.screenshot({ path: process.argv[2] ? process.argv[2] + '/e2e-settings-sent.png' : 'e2e-settings-sent.png', fullPage: true });

  // check it's retained
  const c2 = mqtt.connect(MQTT_URL, { ...MQTT_OPTS, clientId: 'e2e2-' + process.pid });
  const retained = await new Promise((res) => {
    c2.on('connect', () => c2.subscribe(`plants/${PLANT}/config`));
    c2.on('message', (t, b, p) => res(p.retain ? JSON.parse(b.toString()) : null));
    setTimeout(() => res(null), 2000);
  });
  c2.end();
  check(retained && retained.moist_low === Number(newVal), 'config is retained (a pot waking later still gets it)');

  console.log('Offline-buffer checkbox and bench battery override');
  const box = page.getByLabel(/Keep readings on the pot/);
  await box.check();
  const nC2 = seen.config.length;
  await page.getByRole('button', { name: 'Send to pot' }).click();
  await sleep(1500);
  const lastC = seen.config.length > nC2 ? JSON.parse(seen.config[seen.config.length - 1]) : {};
  check(lastC.buffer === true, `ticking the box sends "buffer": true (got ${JSON.stringify(lastC.buffer)})`);
  await box.uncheck();
  await page.getByRole('button', { name: 'Send to pot' }).click();
  await sleep(1000);
  const benchMsgs = [];
  const c3 = mqtt.connect(MQTT_URL, { ...MQTT_OPTS, clientId: 'e2e3-' + process.pid });
  await new Promise((r) => c3.on('connect', r));
  c3.subscribe('plants/pot01/cmd');
  c3.on('message', (t, b) => { if (b.length) benchMsgs.push(b.toString()); });
  await page.getByLabel('Pretend battery voltage (V), 0 = off').fill('3.3');
  await page.getByRole('button', { name: 'Send override' }).click();
  await sleep(1500);
  check(benchMsgs.some((m) => JSON.parse(m).sim_batt_v === 3.3), 'bench override publishes {"sim_batt_v": 3.3} to plants/pot01/cmd');
  await page.getByLabel('Pretend battery voltage (V), 0 = off').fill('0');
  await page.getByRole('button', { name: 'Send override' }).click();
  await sleep(1000);
  c3.publish('plants/pot01/cmd', '', { retain: true }); c3.end();

  console.log('Clear fault button');
  await page.goto(URL_BASE + '/dashboard/live', { waitUntil: 'networkidle' });
  await sleep(1500);
  const nCmd = seen.cmd.length;
  await page.getByRole('button', { name: /Clear no-rise fault/ }).click();
  await sleep(1500);
  check(seen.cmd.slice(nCmd).some((m) => JSON.parse(m).clear_fault === true), 'clear_fault published on the cmd topic');

  console.log('Telemetry storage and CSV');
  const n = await q('SELECT COUNT(*) n, MAX(recv_ts) last FROM telemetry WHERE plant = ?', [PLANT]);
  check(n[0].n > 100 && Date.now() / 1000 - n[0].last < 120, `${n[0].n} telemetry rows, newest received ${Math.round(Date.now() / 1000 - n[0].last)} s ago`);
  const csv = await (await fetch(URL_BASE + '/plantcare/export.csv?days=3', HTTP_CREDS ? { headers: { Authorization: 'Basic ' + Buffer.from(HTTP_CREDS.username + ':' + HTTP_CREDS.password).toString('base64') } } : {})).text();
  const lines = csv.trim().split('\n');
  check(lines[0].startsWith('time_iso,ts,batt_v') && lines.length > 100, `CSV export: ${lines.length - 1} rows`);

  // put it back
  await page.goto(URL_BASE + '/dashboard/settings', { waitUntil: 'networkidle' });
  await sleep(2000);
  await page.getByLabel('Dry threshold (%) - water below this').fill(before || '35');
  await page.getByRole('button', { name: 'Send to pot' }).click();
  await sleep(1000);

  await browser.close();
  c.end();
  console.log(fails ? `\nRESULT: ${fails} check(s) FAILED` : '\nRESULT: all checks passed');
  process.exit(fails ? 1 : 0);
})().catch((e) => { console.error(e); process.exit(2); });
