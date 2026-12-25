import assert from 'node:assert/strict';
import fs from 'node:fs';
import vm from 'node:vm';

const cdpPath = new URL('../Cpp/island-core/src/netease_cdp.cpp', import.meta.url);
const cdpSource = fs.readFileSync(cdpPath, 'utf8');

function extractRawJsLiteral(symbolName) {
  const re = new RegExp(
    `constexpr\\s+char\\s+${symbolName}\\[\\]\\s*=\\s*R"JS\\(([\\s\\S]*?)\\)JS";`,
  );
  const match = cdpSource.match(re);
  assert.ok(match, `failed to extract ${symbolName} from Cpp/island-core/src/netease_cdp.cpp`);
  return match[1];
}

const scripts = { seek: extractRawJsLiteral('kSeekJsPrefix') };

function run(kind, p, args, { modern = false, missing = false } = {}) {
  const calls = [];
  const store = {
    getState() {
      return { playing: p };
    },
    dispatch(v) {
      calls.push(v);
    },
  };
  const fiber = { child: { memoizedProps: { value: { store } } } };
  const element = modern
    ? { '__reactContainer$test': { current: fiber } }
    : { _reactRootContainer: { _internalRoot: { current: fiber } } };
  const ctx = {
    location: { href: 'orpheus://orpheus/pub/app.html' },
    document: { getElementById: () => (missing ? null : element) },
  };
  const fn = vm.runInNewContext(scripts[kind], ctx, { timeout: 300 });
  let result;
  let error;
  try {
    result = fn(...args);
  } catch (e) {
    error = e.message;
  }
  return { result, error, calls };
}

const p = {
  resourceTrackId: '123',
  playId: '123_a',
  resourceType: 'track',
  resourceDuration: 240,
  playingState: 2,
  isLoadingFirst: false,
  restoreResource: null,
  isPlayingVideo: false,
};

const checks = [];
for (const modern of [false, true]) {
  for (const seconds of [0, 12.75, 239.9]) {
    const r = run('seek', p, ['123', seconds, true], { modern });
    assert.equal(r.error, undefined);
    assert.equal(r.calls.length, 1);
    assert.equal(r.calls[0].payload.duration, seconds);
  }
}
checks.push('legacy and modern React roots; zero/fractional/end seek');

assert.equal(run('seek', p, ['123', 0, false]).calls.length, 0);
checks.push('readiness probe never writes playback');

for (const [key, value] of [
  ['isLoadingFirst', true],
  ['restoreResource', {}],
  ['isPlayingVideo', true],
  ['playId', ''],
  ['resourceType', 'video'],
]) {
  const r = run('seek', { ...p, [key]: value }, ['123', 20, true]);
  assert.equal(r.error, 'player_not_ready');
  assert.equal(r.calls.length, 0);
}
checks.push('refuses loading, restore, video, missing instance and non-track resource');

{
  const r = run('seek', p, ['999', 20, true]);
  assert.equal(r.error, 'track_changed');
  assert.equal(r.calls.length, 0);
}
checks.push('mismatched track id cancels without dispatch');

assert.equal(run('seek', p, ['123', 20, true], { missing: true }).error, 'player_store_unavailable');
checks.push('missing root fails without writes');

for (const forbidden of ['webpackJsonp', 'activeWindow', 'showWindow', 'bringWindowToTop', 'setTimeout']) {
  assert.ok(!scripts.seek.includes(forbidden));
}
checks.push('compatibility script never activates a window or starts asynchronous work');

console.log(JSON.stringify({ success: true, checks }, null, 2));
