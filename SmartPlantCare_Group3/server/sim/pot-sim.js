#!/usr/bin/env node
// fake pot for testing the server without hardware (same MQTT msgs + watering rules)
//   node sim/pot-sim.js                       live: one wake every 20 s (real time)
//   node sim/pot-sim.js --backfill 48         first publish 48 h of history (15-min wakes), then live
//   node sim/pot-sim.js --backfill 24 --exit  history only, then quit
//   options: --broker mqtt://127.0.0.1:1883  --plant pot01  --every 20 (seconds between live wakes)
//            --user U --pass P (cloud server; or MQTT_USER / MQTT_PASS)
//            --seed 7  --reservoir 1500 (mL)  --no-ina  --no-dht  --bme (BME280 instead of DHT11)  --bh (BH1750 fitted)
const mqtt = require('mqtt');

const argv = process.argv.slice(2);
const opt = (name, def) => { const i = argv.indexOf('--' + name); return i >= 0 ? (argv[i + 1] && !argv[i + 1].startsWith('--') ? argv[i + 1] : true) : def; };
const BROKER = opt('broker', 'mqtt://127.0.0.1:1883');
const PLANT = opt('plant', 'pot01');
const BACKFILL_H = Number(opt('backfill', 0));
const EVERY_S = Number(opt('every', 20));
const EXIT = opt('exit', false) === true;
const HAS = { ina: !opt('no-ina', false), dht: !opt('no-dht', false) && !opt('bme', false), bme: !!opt('bme', false), bh: !!opt('bh', false) };

// seeded random
let seed = Number(opt('seed', 7));
const rand = () => ((seed = (seed * 1664525 + 1013904223) % 4294967296) / 4294967296);
const noise = (a) => (rand() - 0.5) * 2 * a;

const cfg = { moist_low: 35, moist_target: 55, confirm_reads: 3, raw_dry: 3000, raw_wet: 1200, pulse_ms: 2000,
  max_pulses: 4, soak_ms: 60000, pump_ml_s: 20, daily_cap_ml: 400, lockout_s: 1800, sleep_min: 15 };

const world = {
  moist: 48,
  reservoirMl: Number(opt('reservoir', 1500)),
  battV: 3.95,
  potMl: 1200,
};
function dayFrac(t) { const d = new Date(t * 1000); const h = (d.getUTCHours() + 19) % 24 + d.getUTCMinutes() / 60; return h; } // Toronto (EST)
function sun(t) { const h = dayFrac(t); return h > 7 && h < 17 ? Math.sin(Math.PI * (h - 7) / 10) : 0; }
function airT(t) { return 20 + 3 * Math.sin(Math.PI * (dayFrac(t) - 9) / 12) + noise(0.2); }
function airRh(t) { return 45 - 8 * Math.sin(Math.PI * (dayFrac(t) - 9) / 12) + noise(1); }
function lux(t) { return Math.max(0, 9000 * sun(t) * (0.6 + 0.4 * rand()) + 40 + noise(10)); }
function dry(t, dtS) {
  const rate = 0.35 + 2.2 * sun(t);                       // % per hour
  world.moist = Math.max(3, world.moist - rate * dtS / 3600);
}
function wet(ml) { world.moist = Math.min(85, world.moist + ml * 0.09); }   // ~11 mL per %
function battery(t, dtS, awakeMs, pumpMs) {
  // guessed currents. sleep ~15 mA (devkit regulator, USB chip, LED + boost loss)
  const chargeMa = 700 * sun(t) * (0.15 + 0.85 * rand());
  const sleepMa = 15, awakeMa = 110, pumpMa = 350;
  const netMah = (chargeMa - sleepMa) * dtS / 3600 - awakeMa * awakeMs / 3.6e6 - pumpMa * pumpMs / 3.6e6;
  world.battV = Math.min(4.18, Math.max(3.0, world.battV + netMah / 2600 * 1.2));
}
const rawFromPct = (p) => Math.round(cfg.raw_dry - p / 100 * (cfg.raw_dry - cfg.raw_wet) + noise(8));

// like the RTC vars
const st = { cycle: 0, boot: 1, dryStreak: 0, lockoutLeftS: 0, waterToday: 0, yday: -1, lastWaterTs: 0,
  faultNoRise: false, prevAwakeMs: 0, prevMaAvg: null, prevMah: null, prevLightMs: 0 };

function wake(t) {
  st.cycle++;
  const alerts = [];
  const yday = Math.floor((t - 5 * 3600) / 86400);
  if (st.yday !== yday) { if (st.yday !== -1) st.waterToday = 0; st.yday = yday; }
  st.lockoutLeftS = Math.max(0, st.lockoutLeftS - cfg.sleep_min * 60);

  let awakeMs = 1800, pumpMs = 0, lightMs = 0, watered = 0;
  const battV = world.battV + noise(0.01);
  const reservoirOk = world.reservoirMl > 150;
  let moist = world.moist + noise(0.6);
  const tel = { ts: t, cycle: st.cycle, boot: st.boot };

  if (battV < 3.20) { st.prevAwakeMs = 250; return null; }               // critical, no wifi
  const low = battV < 3.40;
  if (low) alerts.push('low_battery');
  if (!reservoirOk) alerts.push('reservoir_empty');

  if (!low) {
    if (moist < cfg.moist_low) st.dryStreak++; else st.dryStreak = 0;
    if (st.dryStreak >= cfg.confirm_reads && !st.faultNoRise && st.lockoutLeftS === 0) {
      if (!reservoirOk) { /* alert already added */ }
      else if (st.waterToday >= cfg.daily_cap_ml) alerts.push('daily_cap_reached');
      else {
        const perPulse = cfg.pump_ml_s * cfg.pulse_ms / 1000;
        const start = moist; let pulses = 0;
        while (pulses < cfg.max_pulses) {
          if (st.waterToday + perPulse > cfg.daily_cap_ml) { alerts.push('daily_cap_reached'); break; }
          if (world.reservoirMl <= 150) { alerts.push('reservoir_empty'); break; }
          const ml = Math.min(perPulse, world.reservoirMl);
          world.reservoirMl -= ml; wet(ml);
          pulses++; st.waterToday += perPulse; watered += perPulse;
          pumpMs += cfg.pulse_ms; lightMs += cfg.soak_ms;
          moist = world.moist + noise(0.6);
          if (moist >= cfg.moist_target) break;
        }
        if (pulses) { st.lastWaterTs = t; st.lockoutLeftS = cfg.lockout_s; }
        if (pulses === cfg.max_pulses && moist - start < 3) { st.faultNoRise = true; alerts.push('no_rise'); }
      }
    }
  }
  awakeMs += pumpMs + lightMs;

  if (HAS.ina) { tel.batt_v = +battV.toFixed(3); tel.batt_ma = +(110 - 450 * sun(t) * (0.15 + 0.85 * rand()) + noise(5)).toFixed(1); }
  else tel.batt_v = +battV.toFixed(2);
  tel.moist_raw = rawFromPct(moist);
  tel.moist_pct = +Math.max(0, Math.min(100, moist)).toFixed(1);
  tel.dry_streak = st.dryStreak;
  if (HAS.bme) { tel.air_t = +airT(t).toFixed(2); tel.air_rh = +airRh(t).toFixed(1); tel.air_hpa = +(1013 + noise(2)).toFixed(1); }
  else if (HAS.dht) { tel.air_t = +airT(t).toFixed(1); tel.air_rh = Math.round(airRh(t)); }   // DHT11 resolution
  if (HAS.bh) tel.lux = +lux(t).toFixed(0);
  tel.reservoir_ok = reservoirOk;
  tel.watered_ml = watered;
  tel.pump_ms = pumpMs;
  tel.light_on = false;
  if (st.prevAwakeMs) tel.prev_awake_ms = st.prevAwakeMs;
  if (st.prevLightMs) tel.prev_light_sleep_ms = st.prevLightMs;
  if (HAS.ina && st.prevMaAvg !== null) { tel.prev_awake_ma_avg = st.prevMaAvg; tel.prev_awake_ma_max = st.prevMaMax; tel.prev_awake_mah = st.prevMah; }

  // power numbers go out next wake like the firmware
  const measMs = awakeMs - lightMs;
  st.prevAwakeMs = awakeMs; st.prevLightMs = lightMs;
  st.prevMaAvg = +((110 * (measMs - pumpMs) + 460 * pumpMs) / measMs + noise(3)).toFixed(1);
  st.prevMaMax = pumpMs ? 470 : 240;
  st.prevMah = +((110 * (measMs - pumpMs) + 460 * pumpMs) / 3.6e6).toFixed(3);
  battery(t, cfg.sleep_min * 60, awakeMs, pumpMs);

  const state = { water_ml_today: st.waterToday, lux_kh_today: 0, last_water_ts: st.lastWaterTs,
    fault_no_rise: st.faultNoRise, lockout_s_left: st.lockoutLeftS, pumps_inhibited: false,
    batt_src: HAS.ina ? 'ina219' : 'divider', has_bme280: HAS.bme, has_dht: HAS.dht, has_bh1750: HAS.bh, has_ina219: HAS.ina, fw: '0.4.5-sim', buffer_on: false };
  return { tel, state, alerts, watered };
}

const base = 'plants/' + PLANT + '/';
// self signed cert, not checked (same as firmware)
const client = mqtt.connect(BROKER, { clientId: 'pot-sim-' + PLANT + '-' + process.pid, clean: true,
  username: opt('user', process.env.MQTT_USER), password: opt('pass', process.env.MQTT_PASS), rejectUnauthorized: false });
const pub = (topic, obj, retain = false) => new Promise((res) => client.publish(base + topic,
  typeof obj === 'string' ? obj : JSON.stringify(obj), { qos: 1, retain }, res));

client.on('message', (topic, buf) => {
  if (!buf.length) return;
  let msg; try { msg = JSON.parse(buf.toString()); } catch (e) { return; }
  if (topic.endsWith('/config')) {
    const before = JSON.stringify(cfg);
    for (const k of Object.keys(cfg)) if (typeof msg[k] === 'number') cfg[k] = msg[k];
    if (JSON.stringify(cfg) !== before) console.log('[sim] config applied:', JSON.stringify(msg));
  } else if (topic.endsWith('/cmd')) {
    if (msg.clear_fault) { st.faultNoRise = false; console.log('[sim] no_rise fault cleared'); }
    client.publish(base + 'cmd', '', { qos: 1, retain: true });
  }
});

async function runWake(t, quiet) {
  const r = wake(t);
  if (!r) { if (!quiet) console.log('[sim] critical battery: no publish'); return; }
  await pub('telemetry', r.tel);
  await pub('state', r.state, true);
  for (const a of r.alerts) await pub('alert', { kind: a, ts: t });
  if (!quiet || r.watered || r.alerts.length)
    console.log(`[sim] ${new Date(t * 1000).toISOString()} moist ${r.tel.moist_pct}% batt ${r.tel.batt_v} V` +
      (r.watered ? ` WATERED ${r.watered} mL` : '') + (r.alerts.length ? ' alerts: ' + r.alerts.join(',') : ''));
}

client.on('connect', async () => {
  console.log('[sim] connected to', BROKER, 'as', PLANT);
  client.subscribe([base + 'config', base + 'cmd'], { qos: 1 });
  await new Promise((r) => setTimeout(r, 300));               // wait for retained config
  const now = Math.floor(Date.now() / 1000);
  if (BACKFILL_H > 0) {
    const n = Math.floor(BACKFILL_H * 3600 / (cfg.sleep_min * 60));
    let t = now - n * cfg.sleep_min * 60;
    console.log(`[sim] backfilling ${BACKFILL_H} h = ${n} wakes`);
    for (let i = 0; i < n; i++, t += cfg.sleep_min * 60) {
      const prev = world.moist;
      dry(t, cfg.sleep_min * 60);
      if (i === Math.floor(n * 0.7)) world.reservoirMl = Math.min(world.reservoirMl, 100);  // run dry...
      if (i === Math.floor(n * 0.8)) world.reservoirMl = 1500;                             // ...then refill
      await runWake(t, true);
      if (i % 20 === 0) await new Promise((r) => setTimeout(r, 20));
      void prev;
    }
    console.log('[sim] backfill done');
  }
  if (EXIT) { setTimeout(() => client.end(false, () => process.exit(0)), 500); return; }
  let t = now;
  const tick = async () => { t += cfg.sleep_min * 60; dry(t, cfg.sleep_min * 60); await runWake(Math.floor(Date.now() / 1000)); };
  await tick();
  setInterval(tick, EVERY_S * 1000);
});
client.on('error', (e) => { console.error('[sim] MQTT error:', e.message); });
