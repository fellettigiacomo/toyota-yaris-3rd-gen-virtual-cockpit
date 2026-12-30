// Goes through the whole guided procedure on the maintenance page the way a
// phone does, against page_server.cpp, and keeps a picture of every step. Needs
// Node and Playwright:
//   node page_test.js <path to page_server> [folder for the pictures]
//   node page_test.js <path to page_server> <folder> short    where near and far look alike
const { chromium, devices } = require('playwright');
const { spawn } = require('child_process');
const fs = require('fs');

const [, , server, out = 'page_shots', variant] = process.argv;
const SHORT = variant === 'short'; // walks away less far: enough to unlock, not to lock
const PORT = 8000 + process.pid % 1000;
const URL_ = `http://localhost:${PORT}`;
const SPEED = 6;
fs.mkdirSync(out, { recursive: true });

let failures = 0;
const check = (ok, what) => { console.log((ok ? 'ok      ' : 'FAILED  ') + what); if (!ok) failures++; };
const wait = (ms) => new Promise((r) => setTimeout(r, ms));
const world = (what, m = 0) => fetch(`${URL_}/world?do=${what}&m=${m}`, { method: 'POST' });

(async () => {
  const car = spawn(server, [PORT, SPEED], { stdio: 'inherit' });
  const over = new Promise((r) => car.on('exit', r));
  await wait(800);
  const browser = await chromium.launch();
  const ctx = await browser.newContext({ ...devices['iPhone 13'], deviceScaleFactor: 2, acceptDownloads: true });
  const page = await ctx.newPage();
  page.on('pageerror', (e) => { console.log('page error: ' + e.message); failures++; });
  page.on('dialog', (d) => d.accept());
  const shot = (name) => page.locator('#keyCard').screenshot({ path: `${out}/${name}.png` });
  const text = (sel) => page.locator(sel).innerText();
  const until = async (what, f, seconds = 25) => {
    for (const end = Date.now() + seconds * 1000; Date.now() < end; await wait(100)) {
      if (await f().catch(() => false)) return check(true, what);
    }
    await page.screenshot({ path: `${out}/failed.png`, fullPage: true });
    check(false, what);
    throw new Error('stuck at: ' + what);
  };
  const says = (sel, re) => async () => re.test(await text(sel));

  try {
    await page.goto(URL_);
    await until('the card is there, nothing set up', says('#keyCard', /Not set up/));
    check(await page.locator('#kStart').isEnabled(), 'the set-up can be started');
    check(!(await page.locator('#kAuto').isVisible()), 'no switches before a key is paired');
    await shot('0_home');

    // Bluetooth has failed twice, before anything was switched on.
    await world('cut');
    await until('two faults: the way back is on the page', () => page.locator('#kEnable').isVisible());
    check(!(await page.locator('#kStart').isEnabled()), 'and the set-up waits for it');
    await shot('0_cut');
    await page.click('#kEnable');
    await until('it can be started again', async () => await page.locator('#kStart').isEnabled() && !(await page.locator('#kCut').isVisible()));

    await page.click('#kStart');
    await until('it says that the cockpit restarts', says('#kStartMsg', /restarting/));
    await until('the set-up comes back by itself', says('#kHead', /Set-up/));
    check(!(await page.locator('#profList').isVisible()), 'only the key is on the page');
    check(await page.locator('#s2').evaluate((e) => e.classList.contains('locked')), 'step 2 waits for step 1');
    check(await page.locator('#s4').evaluate((e) => e.classList.contains('locked')), 'step 4 waits');
    await shot('1_pair');

    // The key's minute is over by now, at the speed this world runs.
    await wait(5000);
    await page.click('#kPair');
    await until('a key not reset is not paired, and the page says why', says('#kPairMsg', /reset once/), 30);
    check(await page.locator('#kPair').isVisible(), 'in the step that is open');
    await shot('1_pair_refused');
    await world('reset');
    await page.click('#kPair');
    await until('paired', says('#s1', /Version 1\\.0\\.0 · battery 80% · self-test passed|Version 1\.0\.0 · battery 80% · self-test passed/));
    await shot('1_paired');
    await page.locator('#s1 button:has-text("Next step")').click();

    await until('connected', says('#kLink', /Key connected/));
    const record = async (id, doing, stopAfter) => {
      await doing();
      await wait(500);
      const b = page.locator(`#p_${id} .body > button`);
      await until(`${id}: its turn, without a tap`, () => b.isVisible());
      await until(`${id}: can start`, () => b.isEnabled());
      await b.click();
      await until(`${id}: measuring`, says(`#p_${id}`, /Measuring/));
      if (stopAfter) {
        await stopAfter(b);
        await until(`${id}: can stop`, () => b.isEnabled());
        await b.click();
      }
      await until(`${id}: measured`, says(`#p_${id} .top`, /usually/), 25);
    };
    await shot('2_range');
    await record('around', () => world('around'), async (b) => {
      check(!(await b.isEnabled()), 'not to be stopped too early');
      await wait(1500);
      await shot('2_measuring');
      await page.reload(); // the phone let go of the page: the measuring goes on
      await until('still measuring after a reload', says('#p_around', /Measuring/));
      await wait(2500);
    });
    await record('seat', () => world('seat'));
    await record('glovebox', () => world('glovebox'));
    if (SHORT) await world('cover'); // under the shopping it sounds as if it were far away
    await record('boot', () => world('boot'));
    await record('away', async () => { await world('pocket'); await world('around'); await wait(500); }, async () => {
      await world('walk', SHORT ? 17 : 25);
      await wait(3800);
      await world('walk', 1.5);
      await wait(SHORT ? 2600 : 3300);
    });
    // The hotspot falls asleep: an old picture must not look alive.
    await ctx.setOffline(true);
    await until('no answer: the page says so', () => page.locator('#kStale').isVisible());
    await page.locator('#keyCard').scrollIntoViewIfNeeded();
    await page.screenshot({ path: `${out}/2_no_answer.png` });
    check(await page.locator('#kSetup').evaluate((e) => e.inert), 'and nothing can be tapped');
    await ctx.setOffline(false);
    await until('and it goes on by itself', async () => !(await page.locator('#kStale').isVisible()));
    await until('the verdict', says('#kVerdict', SHORT ? /Enough to unlock, not to lock/ : /The margin is enough/));
    if (!SHORT) {
      await until('but the boot was never seen open', says('#kVerdict', /has not yet reported its boot open/));
      await until('the car is asleep: its turn', says('#kVerdict', /Now open the boot/));
      await shot('2_no_boot');
      await world('lid');
      await wait(300);
      await world('close');
      await until('now it was', says('#kVerdict', /The margin is enough\. At/));
    }
    await shot('2_verdict');
    await page.locator('#s2 button:has-text("Next step")').click();

    await world('seat');
    const door = async (id, done) => {
      await until(id + ' can be tapped', () => page.locator('#' + id).isEnabled());
      await page.click('#' + id);
      await until(id + ' did it', says('#kDoorMsg', done), 15);
    };
    check(await page.locator('#s4').evaluate((e) => e.classList.contains('locked')), 'still no automatic');
    await world('deaf');
    await door('kLock', /Not done: the locks did not move/);
    await shot('3_not_done');
    await world('heal');
    await door('kLock', /reports that it is locked/);
    await door('kUnlock', /reports that it is unlocked/);
    if (SHORT) {
      await page.locator('#s3 button:has-text("Next step")').click();
      const may = (a) => page.locator(`#kSwitches .sw[data-action=${a}]`).isEnabled();
      await until('unlocking can be switched on', () => may('unlock'));
      check(!(await may('lock')), 'locking cannot');
      check(/too much alike/.test(await text('#kSwitches')), 'and the page says why');
      await page.click('#kSwitches .sw[data-action=unlock]');
      await until('only unlocking: it does not lock by itself', says('#kTry', /does NOT lock by itself/));
      check(!/The car locks/.test(await text('#kTry')), 'and nothing promises it');
      await shot('4_unlock_only');
      await page.click('#exitBtn');
      await until('nor afterwards', says('main', /Closed[\s\S]*does NOT lock by itself/));
      await page.screenshot({ path: `${out}/6_closed.png`, fullPage: true });
      check(await over === 0, 'and no rule was broken on the way');
      return;
    }
    await until('going on without the handle is not the obvious thing', async () =>
      /without automatic locking/.test(await text('#s3 .body > button:last-child')));
    await door('kLock', /reports that it is locked/);
    await until('the handle is asked for', () => page.locator('#kInside').isVisible());
    await world('button'); // the wrong thing, and then the door
    await until('unlocked by the button inside: that does not count', () => page.locator('#kMissed').isVisible());
    check(!/Done/.test(await text('#kDoorMsg')), 'and it is not said to be locked any more');
    await shot('3_missed');
    await world('open');
    await until('a door is open', says('#kCar', /a door is open/));
    await page.click('#kLock');
    await until('locking is refused, and nothing says that it was done', says('#kDoorMsg', /A door is open/));
    await world('close');
    await until('closed again', says('#kCar', /doors closed/));
    await until('and the reason is gone with it', async () => !/A door is open/.test(await text('#kDoorMsg')));
    check(!/✓/.test(await text('#kT3')), 'the handle is still to be tried');
    await door('kLock', /reports that it is locked/);
    await until('the handle is asked for again', () => page.locator('#kInside').isVisible());
    await shot('3_handle');
    await world('handle');
    await until('opened from the inside', says('#kT3', /✓/));
    await world('close');
    await shot('3_done');
    await page.locator('#s3 button:has-text("Next step")').click();

    const unlock = page.locator('#kSwitches .sw[data-action=unlock]'), lock = page.locator('#kSwitches .sw[data-action=lock]');
    await until('both switches can be turned', async () => await unlock.isEnabled() && await lock.isEnabled());
    check(await unlock.getAttribute('aria-checked') === 'false' && await lock.getAttribute('aria-checked') === 'false', 'both off until then');
    await shot('4_off');
    await unlock.click();
    await lock.click();
    await until('both on', async () => await unlock.getAttribute('aria-checked') === 'true' && await lock.getAttribute('aria-checked') === 'true');
    await until('what to do next', says('#kTry', /The car locks[\s\S]*unlocks when you are next to it/));
    await shot('4_on');

    await page.locator('#kMore summary').click();
    await until('the settings are there', () => page.locator('#set_far').isVisible());
    const far = Number(await page.locator('#set_far').inputValue());
    const set = async (key, value, answer) => {
      await page.locator('#set_' + key).fill(String(value));
      await page.locator('#set_' + key).press('Enter');
      await until(`${key} = ${value}: ${answer}`, says('#kSetMsg', answer));
    };
    await set('far', -40, /not allowed/);
    await set('far', far - 1, /saved/);
    await set('parkHours', 72, /saved/);
    await set('pollMs', 'x', /not a number/);
    await shot('5_settings');

    const [download] = await Promise.all([page.waitForEvent('download'), page.click('#kDiag')]);
    await download.saveAs(`${out}/diagnostics.txt`);
    const d = fs.readFileSync(`${out}/diagnostics.txt`, 'utf8');
    check(/verdict: complete 1/.test(d) && /parkHours=72/.test(d) && /end\s*$/.test(d), 'the diagnostics are whole');
    check(/address \.\.:02:01/.test(d) && !/([0-9a-f]{2}:){3}/i.test(d), 'with no whole address');
    check(!/[0-9a-f]{16}/i.test(d), 'and nothing like a secret');

    const refused = await fetch(`${URL_}/api/key/door`, { method: 'POST', body: new URLSearchParams({ action: 'unlock' }) });
    check(refused.status === 403, 'a request from another page is refused');

    await page.click('#exitBtn');
    await until('closed', says('main', /Closed[\s\S]*The car locks[\s\S]*unlocks when you are next to it/));
    await page.screenshot({ path: `${out}/6_closed.png`, fullPage: true });
    check(await over === 0, 'and no rule was broken on the way');
  } catch (e) {
    console.log(e.message);
    failures++;
  } finally {
    await browser.close();
    car.kill();
    console.log(failures ? failures + ' FAILED' : 'all as expected');
    process.exit(failures ? 1 : 0);
  }
})();
