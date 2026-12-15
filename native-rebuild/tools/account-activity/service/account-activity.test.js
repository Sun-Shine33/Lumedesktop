'use strict';

const assert = require('node:assert/strict');
const { promises: fs } = require('node:fs');
const http = require('node:http');
const os = require('node:os');
const path = require('node:path');
const { test } = require('node:test');
const { createAccountActivity, AGGREGATE_NAME, STATE_NAME } = require('./account-activity');

const MINUTE = 60_000;
const DAY = 24 * 60 * MINUTE;
const START = Date.UTC(2026, 11, 12, 0, 0, 0);

async function fixture(t, configuration = {}) {
  const directory = await fs.mkdtemp(path.join(os.tmpdir(), 'lume-activity-test-'));
  let current = START;
  const instances = [];
  t.after(async () => {
    for (const item of instances) await item.close();
    await fs.rm(directory, { recursive: true, force: true });
  });
  const start = async () => {
    const instance = createAccountActivity({ directory, intervalMs: 0, now: () => current, ...configuration });
    instances.push(instance);
    assert.equal(await instance.ready, true);
    return instance;
  };
  return {
    directory, start, step: increment => { current += increment; },
    read: async (name = AGGREGATE_NAME) => JSON.parse(await fs.readFile(path.join(directory, name), 'utf8')),
  };
}

test('deduplicates accounts, retains only 24 hours, and never exports identifiers', async t => {
  const f = await fixture(t);
  const activity = await f.start();
  for (let i = 0; i < 5; i++) activity.observe('original-account-A');
  activity.observe('original-account-B');
  activity.observe('');
  f.step(16 * MINUTE);
  activity.observe('original-account-A');
  assert.equal(await activity.flush(), true);
  let summary = await f.read();
  assert.equal(summary.schemaVersion, 1);
  assert.equal(summary.sampledAt, new Date(START + 16 * MINUTE).toISOString());
  assert.deepEqual(summary.windows, { minutes15: { count: 1, complete: true }, hours24: { count: 2, complete: false } });
  const exported = JSON.stringify(summary);
  assert.doesNotMatch(exported, /original-account|(?:pepper|entries)/);
  const stored = await f.read(STATE_NAME);
  assert.equal(stored.entries.length, 2);
  for (const [key] of stored.entries) assert.match(key, /^[a-f0-9]{32}$/);
  assert.doesNotMatch(JSON.stringify(stored), /original-account/);
  if (process.platform !== 'win32') {
    for (const name of [STATE_NAME, AGGREGATE_NAME]) {
      assert.equal((await fs.stat(path.join(f.directory, name))).mode & 0o777, 0o600);
    }
  }
  f.step(DAY);
  await activity.flush();
  summary = await f.read();
  assert.deepEqual(summary.windows, { minutes15: { count: 0, complete: true }, hours24: { count: 0, complete: true } });
  assert.deepEqual((await f.read(STATE_NAME)).entries, []);
});

test('retains valid last-seen values across restart, but resets per-window coverage', async t => {
  const f = await fixture(t);
  const first = await f.start();
  first.observe('same-account');
  await first.close();
  f.step(MINUTE);
  await fs.writeFile(path.join(f.directory, `${STATE_NAME}.tmp`), 'interrupted');
  const second = await f.start();
  second.observe('same-account');
  await second.flush();
  const summary = await f.read();
  assert.equal(summary.recordingSince, new Date(START + MINUTE).toISOString());
  assert.deepEqual(summary.windows, { minutes15: { count: 1, complete: false }, hours24: { count: 1, complete: false } });
  await assert.rejects(fs.stat(path.join(f.directory, `${STATE_NAME}.tmp`)), { code: 'ENOENT' });
});

test('marks overflow incomplete and does not leak path or subject on I/O errors', async t => {
  let problems = 0;
  const f = await fixture(t, { maxAccounts: 1, onProblem: (...args) => { assert.deepEqual(args, []); problems++; } });
  const activity = await f.start();
  activity.observe('account-A');
  f.step(16 * MINUTE);
  activity.observe('account-B');
  await activity.flush();
  const summary = await f.read();
  assert.equal(summary.recordingSince, summary.sampledAt);
  assert.deepEqual(summary.windows, { minutes15: { count: 0, complete: false }, hours24: { count: 1, complete: false } });
  await fs.unlink(path.join(f.directory, AGGREGATE_NAME));
  await fs.mkdir(path.join(f.directory, AGGREGATE_NAME));
  activity.observe('account-C');
  assert.equal(await activity.flush(), false);
  assert.equal(await activity.flush(), false);
  assert.equal(problems, 1);
  await fs.rmdir(path.join(f.directory, AGGREGATE_NAME));
  assert.equal(await activity.flush(), true);
  assert.equal((await f.read()).windows.hours24.count, 1);
});

test('a backwards clock or corrupt persisted data resets coverage without breaking snapshots', async t => {
  const f = await fixture(t);
  const first = await f.start();
  first.observe('account-A');
  f.step(16 * MINUTE);
  await first.flush();
  f.step(-MINUTE);
  await first.flush();
  assert.deepEqual((await f.read()).windows, { minutes15: { count: 0, complete: false }, hours24: { count: 0, complete: false } });
  await first.close();
  await fs.writeFile(path.join(f.directory, STATE_NAME), '{not valid JSON');
  await f.start();
  assert.equal((await f.read()).windows.hours24.complete, false);
});

// Opt-in integration: point at the prepared exact service source. All requests
// target this test's loopback listener and the authenticator/store are injected.
test('the real instrumented route counts only authenticated current device responses',
  { skip: !process.env.LUME_ACTIVITY_STAGED_API }, async t => {
    const { createDeviceSessionApi } = require(path.resolve(process.env.LUME_ACTIVITY_STAGED_API));
    const f = await fixture(t);
    const activity = await f.start();
    const deviceId = '11111111-aaaa-aaaa-aaaa-aaaaaaaaaaaa';
    const staleId = '22222222-bbbb-bbbb-bbbb-bbbbbbbbbbbb';
    const lastDeviceFor = new Map();
    const authenticate = async token => {
      if (token === 'fixture-denied') return undefined;
      if (token === 'fixture-A' || token === 'fixture-B') return { subject: `${token}-canonical-id` };
      throw new Error('Fixture issuer unavailable');
    };
    const api = createDeviceSessionApi({ activity, authenticate, store: {
      register(subject, device) { lastDeviceFor.set(subject, device); return { active: true }; },
      isActive(subject, device) { return lastDeviceFor.get(subject) === device; },
    } });
    const server = http.createServer(async (request, response) => {
      try {
        if (!await api.handle(request, response, new URL(request.url, 'http://127.0.0.1'))) {
          response.writeHead(404).end();
        }
      } catch { response.writeHead(503).end(); }
    });
    await new Promise(resolve => server.listen(0, '127.0.0.1', resolve));
    t.after(() => new Promise(resolve => server.close(resolve)));
    const request = async (method, token, device, route = '/api/devices/session') => {
      const headers = device ? { 'x-lume-device-id': device } : {};
      if (token) headers.authorization = `Bearer ${token}`;
      return fetch(`http://127.0.0.1:${server.address().port}${route}`, { method, headers });
    };
    assert.equal((await request('GET', 'fixture-A', deviceId)).status, 200);
    assert.equal((await request('GET', 'fixture-A', undefined)).status, 400);
    assert.equal((await request('POST', 'fixture-denied', deviceId)).status, 401);
    assert.equal((await request('GET', 'fixture-issuer-down', deviceId)).status, 503);
    assert.equal((await request('GET', 'fixture-A', deviceId, '/api/active-accounts')).status, 404);
    await activity.flush();
    assert.equal((await f.read()).windows.minutes15.count, 0);
    assert.deepEqual(await (await request('POST', 'fixture-A', deviceId)).json(), { ok: true, active: true });
    assert.deepEqual(await (await request('GET', 'fixture-A', staleId)).json(), { ok: true, active: false });
    assert.deepEqual(await (await request('GET', 'fixture-A', deviceId)).json(), { ok: true, active: true });
    assert.deepEqual(await (await request('POST', 'fixture-B', deviceId)).json(), { ok: true, active: true });
    f.step(16 * MINUTE);
    assert.deepEqual(await (await request('GET', 'fixture-A', deviceId)).json(), { ok: true, active: true });
    assert.deepEqual(await (await request('GET', 'fixture-B', staleId)).json(), { ok: true, active: false });
    await activity.flush();
    assert.deepEqual((await f.read()).windows,
      { minutes15: { count: 1, complete: true }, hours24: { count: 2, complete: false } });
  });
