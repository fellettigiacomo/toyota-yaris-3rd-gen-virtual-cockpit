// Renders web/index.html as an iPhone shows it, the cockpit's API mocked with
// made-up answers, into web/screenshots/. Needs Node and Playwright:
//   npm install playwright && npx playwright install chromium
//   node web/render_screenshots.js           (from firmware/)
const { chromium, devices } = require('playwright');
const fs = require('fs');
const path = require('path');
const page_html = fs.readFileSync(path.join(__dirname, 'index.html'), 'utf8');
const out = path.join(__dirname, 'screenshots');

const base = {
  phase: 'online', note: 'up_to_date', progress: 0, build: '#57 a1b2c3d', sha: 'a1b2c3d', run: 57, ci: true,
  newBuild: '', address: '172.20.10.3', saved: 'iPhone di Giacomo',
  hotspot: { ssid: 'YARIS-COCKPIT', password: 'K7MQ2XPR' },
  repo: 'fellettigiacomo/toyota-yaris-3rd-gen-virtual-cockpit', rssi: -52, own: false,
  leds: { state: 'synced', error: '', ssid: 'YARIS', password: 'wled1234', channel: 6, files: 'ab923a23',
    wled: { state: 'current', error: '', installed: '16.1.0', wanted: '16.1.0' } },
};
// The scene table as the firmware has it (lib/ambient/ambient_scenes.h).
const scenes = [
  { id: 'riviera', name: 'RIVIERA', colors: ['#7BFBEC', '#0081BE'] },
  { id: 'velvet', name: 'VELVET DRIVE', colors: ['#5600FF', '#FF0000'] },
  { id: 'northern', name: 'NORTHERN DRIVE', colors: ['#00C817', '#01052D'] },
  { id: 'redline', name: 'REDLINE', colors: ['#F20C08', '#1A0000'] },
  { id: 'spectrum', name: 'SPECTRUM', colors: ['#FF0040', '#4000FF'] },
  { id: 'white', name: 'WHITE', colors: ['#FFFFFF', '#6B6B6B'] },
  { id: 'off', name: 'OFF', colors: ['#1A1A1A', '#000000'] },
];
const screens = ['Cockpit', 'Energy flow', 'Efficiency', 'G-meter'];
const profiles = {
  max: 3, active: 0, screens, scenes,
  profiles: [
    { name: 'Giacomo', screen: 0, scene: 'riviera' },
    { name: 'Niccolò', screen: 1, scene: 'velvet' },
  ],
};
const noProfiles = { ...profiles, active: -1, profiles: [] };
const nets = [
  { ssid: 'iPhone di Giacomo', rssi: -41, secure: true },
  { ssid: 'YARIS', rssi: -48, secure: true },
  { ssid: 'FASTWEB-7C2A11', rssi: -71, secure: true },
  { ssid: 'Vodafone-Guest', rssi: -83, secure: false },
];

async function shot(browser, name, status, extra, profs = profiles) {
  const ctx = await browser.newContext({ ...devices['iPhone 13'], deviceScaleFactor: 2 });
  const page = await ctx.newPage();
  await page.route('**/*', async (route) => {
    const url = new URL(route.request().url());
    if (url.pathname === '/') return route.fulfill({ contentType: 'text/html', body: page_html });
    if (url.pathname === '/api/status') return route.fulfill({ contentType: 'application/json', body: JSON.stringify(status) });
    if (url.pathname === '/api/scan') return route.fulfill({ contentType: 'application/json', body: JSON.stringify(nets) });
    if (url.pathname === '/api/profiles') return route.fulfill({ contentType: 'application/json', body: JSON.stringify(profs) });
    return route.fulfill({ status: 404, body: '' });
  });
  await page.goto('http://192.168.4.1/');
  await page.waitForTimeout(700);
  if (extra) await extra(page);
  await page.screenshot({ path: `${out}/${name}.png`, fullPage: true });
  await ctx.close();
}

(async () => {
  const browser = await chromium.launch();
  await shot(browser, 'online', base);
  await shot(browser, 'profile_edit', base, async (p) => {
    await p.click('#profList li:nth-child(2)');
    await p.waitForTimeout(200);
  });
  await shot(browser, 'hotspot', {
    ...base, phase: 'hotspot', own: true, note: 'network_not_found', address: '192.168.4.1', rssi: 0,
    leds: { ...base.leds, wled: { ...base.leds.wled, state: 'due', installed: '16.0.1' } },
  }, async (p) => { await p.click('#scanBtn'); await p.waitForTimeout(400); }, noProfiles);
  await shot(browser, 'downloading', { ...base, phase: 'downloading', note: '', progress: 48, newBuild: '#58 e4f5a6b' });
  await browser.close();
})();
