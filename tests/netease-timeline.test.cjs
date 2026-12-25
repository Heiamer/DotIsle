// Read-only page fixtures exercise the exact JS scripts embedded by Cpp/island-core/src/netease_cdp.cpp.
const fs = require('node:fs');
const vm = require('node:vm');
const assert = require('node:assert/strict');
const test = require('node:test');
const path = require('node:path');

const cdpSource = fs.readFileSync(
  path.join(__dirname, '../Cpp/island-core/src/netease_cdp.cpp'),
  'utf8',
);

function extractRawJsLiteral(symbolName) {
  const re = new RegExp(
    `constexpr\\s+char\\s+${symbolName}\\[\\]\\s*=\\s*R"JS\\(([\\s\\S]*?)\\)JS";`,
  );
  const match = cdpSource.match(re);
  assert.ok(match, `failed to extract ${symbolName} from Cpp/island-core/src/netease_cdp.cpp`);
  return match[1];
}

const timelineSource = extractRawJsLiteral('kTimelineJs');
const controlSource = extractRawJsLiteral('kControlJsPrefix');
const seekSource = extractRawJsLiteral('kSeekJsPrefix');

function timelineFixture(change = () => {}) {
  const playing = {
    resourceType: 'track',
    resourceTrackId: 71,
    playingState: 2,
    playId: '71_live',
    curPlaying: {
      track: {
        id: 71,
        name: '雾中的灯',
        duration: 180000,
        artists: [{ name: '测试歌手' }],
        album: { name: '海岸', picUrl: 'https://example.invalid/cover.jpg' },
      },
    },
  };
  const f = {
    playing,
    percent: '25%',
    href: 'orpheus://orpheus/pub/app.html',
    sliders: 1,
    missingRoot: false,
    modernRoot: false,
  };
  change(f);
  let writes = 0;
  function readonly(value) {
    if (!value || typeof value !== 'object') return value;
    for (const k of Object.keys(value)) value[k] = readonly(value[k]);
    return new Proxy(Object.freeze(value), {
      set() {
        writes++;
        throw Error('write attempted');
      },
      deleteProperty() {
        writes++;
        throw Error('delete attempted');
      },
    });
  }
  const state = readonly({ playing });
  const store = {
    getState: () => state,
    dispatch: () => {
      throw Error('dispatch attempted');
    },
    subscribe: () => {
      throw Error('listener attempted');
    },
  };
  const fiber = { memoizedProps: { value: { store } } };
  fiber.sibling = fiber;
  const element = f.modernRoot
    ? { '__reactContainer$dotisle': { current: fiber } }
    : { _reactRootContainer: { _internalRoot: { current: fiber } } };
  const context = {
    location: { href: f.href },
    document: {
      getElementById: (id) => {
        assert.equal(id, 'root');
        return f.missingRoot ? null : element;
      },
      querySelectorAll: (selector) => {
        assert.equal(selector, '[aria-label="播放进度调节"]');
        return Array.from({ length: f.sliders }, () => ({
          style: {
            getPropertyValue: (key) => {
              assert.equal(key, '--track-precent');
              return f.percent;
            },
          },
        }));
      },
    },
  };
  return {
    run: () => vm.runInNewContext(timelineSource, context, { timeout: 500 }),
    writes: () => writes,
  };
}

test('reads metadata, progress and active state without writes or listeners', () => {
  for (const modernRoot of [false, true]) {
    const f = timelineFixture((cfg) => {
      cfg.modernRoot = modernRoot;
    });
    const result = f.run();
    assert.equal(result.songId, '71');
    assert.equal(result.position, 45);
    assert.equal(result.duration, 180);
    assert.equal(result.hasTimeline, true);
    assert.equal(result.title, '雾中的灯');
    assert.equal(result.artist, '测试歌手');
    assert.equal(result.album, '海岸');
    assert.equal(result.playing, true);
    assert.equal(result.controlReady, true);
    assert.equal(f.writes(), 0);
  }
});

test('paused state does not become playing', () => {
  assert.equal(timelineFixture((f) => { f.playing.playingState = 1; }).run().playing, false);
});

test('rejects a changing identity before returning progress', () => {
  assert.throws(
    () => timelineFixture((f) => { f.playing.curPlaying.track.id = 72; }).run(),
    /metadata_mismatch/,
  );
});

test('rejects wrong page and missing root', () => {
  assert.throws(
    () => timelineFixture((f) => { f.href = 'https://example.invalid/'; }).run(),
    /page_mismatch/,
  );
  assert.throws(
    () => timelineFixture((f) => { f.missingRoot = true; }).run(),
    /root_unavailable/,
  );
});

test('marks hasTimeline false for ambiguous sliders or invalid progress', () => {
  for (const count of [0, 2]) {
    const r = timelineFixture((f) => { f.sliders = count; }).run();
    assert.equal(r.hasTimeline, false);
    assert.equal(r.position, 0);
    assert.equal(r.duration, 0);
  }
  for (const percent of ['NaN%', '101%', '-1%', '0.5', '']) {
    const r = timelineFixture((f) => { f.percent = percent; }).run();
    assert.equal(r.hasTimeline, false);
    assert.equal(r.position, 0);
    assert.equal(r.duration, 0);
  }
});

test('rejects unsupported playback states, loading and video', () => {
  for (const state of [0, 3, null]) {
    assert.throws(
      () => timelineFixture((f) => { f.playing.playingState = state; }).run(),
      /playback_state_unavailable/,
    );
  }
  for (const key of ['isLoadingFirst', 'isPlayingVideo']) {
    assert.throws(
      () => timelineFixture((f) => { f.playing[key] = true; }).run(),
      /track_unavailable/,
    );
  }
});

test('reads a restored paused song without advertising seek readiness', () => {
  const f = timelineFixture((cfg) => {
    cfg.playing.playingState = 1;
    cfg.playing.playId = '';
    cfg.playing.restoreResource = { id: '71', trackId: '71', pause: true, current: 45 };
  });
  const r = f.run();
  assert.equal(r.hasTimeline, true);
  assert.equal(r.position, 45);
  assert.equal(r.playing, false);
  assert.equal(r.controlReady, false);
  assert.equal(f.writes(), 0);
});

test('live control requires a playback instance', () => {
  assert.equal(timelineFixture().run().controlReady, true);
  assert.equal(timelineFixture((f) => { f.playing.playId = ''; }).run().controlReady, false);
});

test('kControlJsPrefix dispatches matching aria-label button and enforces page guard', () => {
  let clicked = null;
  const ctx = {
    location: { href: 'orpheus://orpheus/pub/app.html' },
    document: {
      querySelector: (selector) => {
        if (selector === '[aria-label="下一首"]') {
          return { click: () => { clicked = selector; } };
        }
        return null;
      },
    },
  };
  const fn = vm.runInNewContext(controlSource, ctx, { timeout: 500 });
  assert.deepEqual({ ...fn('next') }, { dispatched: true });
  assert.equal(clicked, '[aria-label="下一首"]');
  assert.deepEqual({ ...fn('previous') }, { dispatched: false });

  const badFn = vm.runInNewContext(
    controlSource,
    { location: { href: 'https://example.invalid/' }, document: { querySelector: () => null } },
    { timeout: 500 },
  );
  assert.throws(() => badFn('play'), /player_page_mismatch/);
});

test('kSeekJsPrefix enforces readiness, track guard, and no forbidden side effects', () => {
  for (const forbidden of ['webpackJsonp', 'activeWindow', 'showWindow', 'bringWindowToTop', 'setTimeout']) {
    assert.equal(seekSource.includes(forbidden), false, `seek script must not reference ${forbidden}`);
  }
  const calls = [];
  const playing = {
    resourceTrackId: '71',
    playId: '71_live',
    resourceType: 'track',
    isLoadingFirst: false,
    isPlayingVideo: false,
    restoreResource: null,
  };
  const store = {
    getState: () => ({ playing }),
    dispatch: (action) => calls.push(action),
  };
  const fiber = { memoizedProps: { value: { store } } };
  const ctx = {
    location: { href: 'orpheus://orpheus/pub/app.html' },
    document: {
      getElementById: () => ({ _reactRootContainer: { _internalRoot: { current: fiber } } }),
    },
  };
  const fn = vm.runInNewContext(seekSource, ctx, { timeout: 500 });
  assert.deepEqual({ ...fn('71', 30, false) }, { dispatched: false, trackId: '71', playId: '71_live' });
  assert.equal(calls.length, 0);
  assert.deepEqual({ ...fn('71', 30, true) }, { dispatched: true, trackId: '71', playId: '71_live' });
  assert.deepEqual(
    JSON.parse(JSON.stringify(calls)),
    [{ type: 'playing/setPlayingPosition', payload: { duration: 30 } }],
  );
  assert.throws(() => fn('99', 30, true), /track_changed/);
});
