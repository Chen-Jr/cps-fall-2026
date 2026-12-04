// no plantcare-secrets.json = laptop mode (no logins, plain http/mqtt).
// with it: logins, and https if certs/server.crt + .key are there. build:cloud puts mqtt on 8883
const fs = require('fs');
const path = require('path');
const crypto = require('crypto');

process.env.PLANT_ID = process.env.PLANT_ID || 'pot01';      // default pot
process.env.OFFLINE_MIN = process.env.OFFLINE_MIN || '45';   // minutes

const here = __dirname;
const secretsFile = path.join(here, 'plantcare-secrets.json');
const certFile = path.join(here, 'certs', 'server.crt');
const keyFile = path.join(here, 'certs', 'server.key');

let secrets = null;
if (fs.existsSync(secretsFile)) {
  secrets = JSON.parse(fs.readFileSync(secretsFile, 'utf8'));
  for (const k of ['dashboard_user', 'dashboard_password', 'mqtt_user', 'mqtt_password']) {
    if (!secrets[k] || String(secrets[k]).length < (k.endsWith('password') ? 10 : 3)) {
      throw new Error(`plantcare-secrets.json: "${k}" is missing or too short (passwords need 10+ characters)`);
    }
  }
  // flows_cred.json gets rewritten every start
  const id = (name) => crypto.createHash('sha1').update(name).digest('hex').slice(0, 16);   // same ids as build-flows.js
  const creds = {
    [id('broker')]: { username: secrets.mqtt_user, password: secrets.mqtt_password },
    [id('mqttcfg')]: { user: secrets.mqtt_user, password: secrets.mqtt_password },
  };
  fs.writeFileSync(path.join(here, 'flows_cred.json'), JSON.stringify(creds, null, 2), { mode: 0o600 });
}

let bcrypt = null;
if (secrets) bcrypt = require('bcryptjs');
const hash = (pw) => bcrypt.hashSync(pw, 8);
const useHttps = !!secrets && fs.existsSync(certFile) && fs.existsSync(keyFile);

module.exports = {
  uiPort: process.env.PORT || 1880,
  flowFile: 'flows.json',
  flowFilePretty: true,
  credentialSecret: false,
  fileWorkingDirectory: here,
  adminAuth: secrets ? { type: 'credentials', users: [{ username: secrets.dashboard_user, password: hash(secrets.dashboard_password), permissions: '*' }] } : undefined,
  httpNodeAuth: secrets ? { user: secrets.dashboard_user, pass: hash(secrets.dashboard_password) } : undefined,
  https: useHttps ? { key: fs.readFileSync(keyFile), cert: fs.readFileSync(certFile) } : undefined,
  requireHttps: useHttps,
  diagnostics: { enabled: false, ui: false },
  runtimeState: { enabled: false, ui: false },
  logging: { console: { level: 'info', metrics: false, audit: false } },
  editorTheme: { projects: { enabled: false }, tours: false },
  functionGlobalContext: {},
  exportGlobalContextKeys: false,
};
