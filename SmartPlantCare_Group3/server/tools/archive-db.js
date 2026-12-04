// backs up plantcare.db to archive/ then clears one pot's telemetry + events. stop Node-RED first!
//   npm run fresh-start [-- --plant pot01]    (pot01 is the default)
//   npm run fresh-start -- --all              (empty database)
const fs = require('fs');
const path = require('path');
const root = path.join(__dirname, '..');
const db = path.join(root, 'plantcare.db');
const args = process.argv.slice(2);
const all = args.includes('--all');
const pi = args.indexOf('--plant');
const plant = pi >= 0 ? args[pi + 1] : (process.env.PLANT_ID || 'pot01');
if (!fs.existsSync(db)) { console.log('No plantcare.db yet: nothing to archive. Start Node-RED and it creates a new one.'); process.exit(0); }
if (!all && !/^[A-Za-z0-9_-]+$/.test(plant || '')) { console.error('Give a pot ID, e.g. --plant pot01'); process.exit(1); }
const dir = path.join(root, 'archive');
fs.mkdirSync(dir, { recursive: true });
const stamp = new Date().toISOString().slice(0, 16).replace(/[-:T]/g, '');
const dest = path.join(dir, `plantcare-${stamp}.db`);
if (all) {
  try { fs.renameSync(db, dest); } catch (e) {
    console.error('Could not move plantcare.db. Is Node-RED still running? Stop it (Ctrl+C) and try again.\n' + e.message);
    process.exit(1);
  }
  console.log(`Archived to ${path.relative(root, dest)}. Start Node-RED (npm start) for a clean database.`);
  console.log('Your saved settings were in that file too: open the Settings page and press "Send to pot" once for each pot.');
  process.exit(0);
}
fs.copyFileSync(db, dest);
for (const ext of ['-wal', '-shm']) if (fs.existsSync(db + ext)) fs.copyFileSync(db + ext, dest + ext);
const sqlite3 = require('sqlite3');
const con = new sqlite3.Database(db);
con.serialize(() => {
  let n = { telemetry: 0, events: 0 };
  con.run('DELETE FROM telemetry WHERE plant = ?', [plant], function (e) { if (e) { console.error(e.message); process.exit(1); } n.telemetry = this.changes; });
  con.run('DELETE FROM events WHERE plant = ?', [plant], function (e) { if (e) { console.error(e.message); process.exit(1); } n.events = this.changes; });
  con.run('VACUUM', () => {
    con.close();
    console.log(`Full copy archived to ${path.relative(root, dest)}.`);
    console.log(`Removed ${n.telemetry} readings and ${n.events} events of ${plant}; other pots and all saved settings are kept.`);
    console.log('Start Node-RED again (npm start).');
  });
});
