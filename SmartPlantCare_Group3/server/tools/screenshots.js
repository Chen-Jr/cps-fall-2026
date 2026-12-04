// screenshots of all dashboard pages (desktop + phone): node tools/screenshots.js <outdir>
const { chromium, devices } = require('playwright');
// laptop by default. cloud:
//   PC_URL=https://<ip>:1880 PC_MQTT=mqtts://<ip>:8883 PC_USER=.. PC_PASS=.. MQTT_USER=.. MQTT_PASS=..
const URL_BASE = process.env.PC_URL || 'http://127.0.0.1:1880';
const MQTT_URL = process.env.PC_MQTT || 'mqtt://127.0.0.1:1883';
const MQTT_OPTS = { username: process.env.MQTT_USER, password: process.env.MQTT_PASS, rejectUnauthorized: false };
const HTTP_CREDS = process.env.PC_USER ? { username: process.env.PC_USER, password: process.env.PC_PASS } : undefined;

const out = process.argv[2] || 'screenshots';
(async () => {
  const browser = await chromium.launch();
  const errors = [];
  for (const [label, ctxOpts] of [['desktop', { viewport: { width: 1360, height: 900 }, deviceScaleFactor: 2 }],
                                  ['phone', { ...devices['iPhone 13'] }]]) {
    const ctx = await browser.newContext({ ...ctxOpts, httpCredentials: HTTP_CREDS, ignoreHTTPSErrors: true });
    const page = await ctx.newPage();
    page.on('console', (m) => { if (m.type() === 'error') errors.push(label + ': ' + m.text()); });
    page.on('pageerror', (e) => errors.push(label + ' pageerror: ' + e.message));
    const pages = label === 'phone' ? ['live'] : ['live', 'trends', 'events', 'settings'];
    for (const p of pages) {
      await page.goto(URL_BASE + '/dashboard/' + p, { waitUntil: 'networkidle' });
      await page.waitForTimeout(3500);
      await page.screenshot({ path: `${out}/${label}-${p}.png`, fullPage: true });
      console.log('saved', `${out}/${label}-${p}.png`);
    }
    await ctx.close();
  }
  await browser.close();
  console.log(errors.length ? 'console errors:\n' + errors.join('\n') : 'no console errors');
})();
