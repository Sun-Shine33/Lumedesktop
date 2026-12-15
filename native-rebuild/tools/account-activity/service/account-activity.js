'use strict';

const { createHmac, randomBytes } = require('node:crypto');
const { constants, promises: fs } = require('node:fs');
const path = require('node:path');

const MINUTES_15 = 15 * 60_000;
const HOURS_24 = 24 * 60 * 60_000;
const MAX_ACCOUNTS = 50_000;
const SNAPSHOT_INTERVAL_MS = 30_000;
const AGGREGATE_NAME = 'activity-v1.json';
const STATE_NAME = 'activity-private-v1.json';

async function readState(filePath, maxAccounts, now) {
  // Read at most the maximum encoded size. Do not follow a symlink or trust
  // private state from a file that was exposed to other users.
  const limit = maxAccounts * 55 + 1024;
  let file;
  try {
    file = await fs.open(filePath, constants.O_RDONLY | (constants.O_NOFOLLOW || 0) | (constants.O_NONBLOCK || 0));
    const stat = await file.stat();
    if (!stat.isFile() || stat.size > limit || (process.platform !== 'win32' && (stat.mode & 0o077))) {
      throw new Error('Invalid activity state file');
    }
    const buffer = Buffer.alloc(stat.size + 1);
    let offset = 0;
    while (offset < buffer.length) {
      const { bytesRead } = await file.read(buffer, offset, buffer.length - offset, offset);
      if (!bytesRead) break;
      offset += bytesRead;
    }
    if (offset !== stat.size) throw new Error('Activity state changed while opening');
    const value = JSON.parse(buffer.toString('utf8', 0, offset));
    if (value?.schemaVersion !== 1 || typeof value.pepper !== 'string' ||
        !/^[a-f0-9]{64}$/.test(value.pepper) || !Array.isArray(value.entries) ||
        value.entries.length > maxAccounts) throw new Error('Invalid activity state');
    const accounts = new Map();
    for (const pair of value.entries) {
      if (!Array.isArray(pair) || pair.length !== 2 || typeof pair[0] !== 'string' ||
          !/^[a-f0-9]{32}$/.test(pair[0]) || !Number.isSafeInteger(pair[1]) || pair[1] > now) {
        throw new Error('Invalid activity entry');
      }
      if (pair[1] > now - HOURS_24) accounts.set(pair[0], pair[1]);
    }
    return { pepper: Buffer.from(value.pepper, 'hex'), accounts };
  } finally {
    if (file) await file.close();
  }
}

async function replacePrivate(filePath, object) {
  const temporary = `${filePath}.tmp`;
  try {
    await fs.writeFile(temporary, `${JSON.stringify(object)}\n`, { mode: 0o600, flag: 'wx' });
    await fs.rename(temporary, filePath);
  } finally {
    await fs.unlink(temporary).catch(() => {});
  }
}

function createAccountActivity({ directory, now = Date.now, intervalMs = SNAPSHOT_INTERVAL_MS,
  maxAccounts = MAX_ACCOUNTS, onProblem = () => {} } = {}) {
  if (typeof directory !== 'string' || !path.isAbsolute(directory) ||
      typeof now !== 'function' || !Number.isSafeInteger(intervalMs) || intervalMs < 0 ||
      !Number.isSafeInteger(maxAccounts) || maxAccounts < 1 || maxAccounts > MAX_ACCOUNTS) {
    throw new TypeError('Invalid account activity configuration');
  }
  const aggregatePath = path.join(directory, AGGREGATE_NAME);
  const statePath = path.join(directory, STATE_NAME);
  let recordingSince, lastClock, pepper, accounts, timer, writing;
  let closed = false;
  let problem = false;
  const warn = () => {
    if (problem) return;
    problem = true;
    try { onProblem(); } catch {}
  };
  function timestamp() {
    const value = now();
    if (!Number.isSafeInteger(value) || value <= 0 || value > 8_640_000_000_000_000) {
      throw new Error('Invalid account activity clock');
    }
    if (value < lastClock) {
      // A backward clock step makes prior wall-time samples ambiguous.
      accounts.clear();
      pepper.fill(0);
      pepper = randomBytes(32);
      recordingSince = value;
    }
    lastClock = value;
    return value;
  }
  function observe(subject) {
    // Synchronous work on the request path is one small HMAC and Map write.
    if (closed || !accounts || typeof subject !== 'string' || !subject || subject.length > 512) return;
    try {
      const value = timestamp();
      const hash = createHmac('sha256', pepper).update(subject, 'utf8').digest('hex').slice(0, 32);
      if (accounts.size >= maxAccounts && !accounts.has(hash)) {
        // Under load a dropped sample must prevent a misleading full count.
        // Periodic pruning frees expired accounts without scanning per request.
        recordingSince = value;
        return;
      }
      accounts.set(hash, value);
    } catch { warn(); }
  }
  async function publish() {
    const value = timestamp();
    let count15 = 0;
    for (const [hash, seen] of accounts) {
      if (seen <= value - HOURS_24) accounts.delete(hash);
      else if (seen > value - MINUTES_15) count15++;
    }
    const summary = {
      schemaVersion: 1,
      sampledAt: new Date(value).toISOString(),
      recordingSince: new Date(recordingSince).toISOString(),
      windows: {
        minutes15: { count: count15, complete: value - recordingSince >= MINUTES_15 },
        hours24: { count: accounts.size, complete: value - recordingSince >= HOURS_24 },
      },
    };
    const state = { schemaVersion: 1, pepper: pepper.toString('hex'), entries: [...accounts] };
    await replacePrivate(statePath, state);
    await replacePrivate(aggregatePath, summary);
    problem = false;
  }
  function flush() {
    if (!accounts) return Promise.resolve(false);
    if (!writing) {
      writing = publish().then(() => true, () => { warn(); return false; })
        .finally(() => { writing = undefined; });
    }
    return writing;
  }
  const ready = (async () => {
    try {
      const start = now();
      if (!Number.isSafeInteger(start) || start <= 0 || start > 8_640_000_000_000_000) {
        throw new Error('Invalid account activity clock');
      }
      let restored;
      try { restored = await readState(statePath, maxAccounts, start); }
      catch (error) { if (error?.code !== 'ENOENT') warn(); }
      // The account service is a single writer. Remove a leftover temporary
      // file before resuming instead of accumulating private copies on crashes.
      for (const filePath of [statePath, aggregatePath]) {
        await fs.unlink(`${filePath}.tmp`).catch(error => { if (error?.code !== 'ENOENT') warn(); });
      }
      if (closed) return false;
      lastClock = recordingSince = now();
      accounts = restored?.accounts || new Map();
      pepper = restored?.pepper || randomBytes(32);
      // Restored samples reduce undercounting, but a process downtime could
      // miss events. Only a full window after startup is marked complete.
      if (intervalMs) {
        timer = setInterval(() => { void flush(); }, intervalMs);
        timer.unref();
      }
      return await flush();
    } catch { warn(); return false; }
  })();
  async function close() {
    if (closed) return;
    closed = true;
    clearInterval(timer);
    await ready;
    if (writing) await writing;
    if (accounts) await flush();
    pepper?.fill(0);
    accounts?.clear();
  }
  return Object.freeze({ observe, ready, flush, close });
}

module.exports = { createAccountActivity, AGGREGATE_NAME, STATE_NAME };
