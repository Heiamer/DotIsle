"""Capture and measure the released native music island in an isolated job."""

import argparse
import math
import sys
import tempfile
import time
import wave
from array import array
from pathlib import Path

from PIL import Image

sys.path.insert(0, str(Path(__file__).resolve().parent))
from rig import ROOT, Rig, check_png, require, write

SHORT = '星光'
TRANSLATION = 'Stars light the road into the morning'
LONG = '沿着海风经过沉睡的码头，越过渐亮的地平线直到世界醒来' * 4
LONG_TRANSLATION = ('We follow the sea wind across the waking horizon. ' * 5).strip()
SOLO = '晨风穿过安静的小巷'
FIXTURES = [(SHORT, TRANSLATION), (LONG, LONG_TRANSLATION), (SOLO, ''), (LONG, '')]
LRC = (
    f'[00:00.50]<00:00.50>星<00:04.00>光\n[00:00.50]{TRANSLATION}\n'
    f'[00:07.00]{LONG}\n[00:07.00]{LONG_TRANSLATION}\n[00:13.00]{SOLO}\n'
)


def capture(rig, name):
    path = rig.evidence / f'{name}.png'
    frame = rig.ok('debugSnapshot', str(path))
    image = check_png(path)
    visual = frame['visualPx']
    require(frame['inputPx'] == visual, f'{name}: render and input HWND differ')
    require(image.size == (visual[2] - visual[0], visual[3] - visual[1]), f'{name}: PNG and HWND differ')
    frame['png'] = path.name
    return frame


def settled(rig, name, expanded, line, translation):
    # The previous width is still a valid spring target until the new line
    # clears the compact stability window. Let that target be published first.
    time.sleep(0.23)
    for _ in range(18):
        frame = capture(rig, name)
        key = 'card' if expanded else 'capsule'
        target = frame['cardTarget' if expanded else 'compactTarget']
        expected = 1.0 if translation else 0.0
        shape = frame['shape']
        scale = frame['dpi'] / 96
        region = frame['inputRegionPx']
        if (
            frame['expanded'] == expanded
            and frame['line'] == line
            and frame['translation'] == translation
            and abs(frame[key]['w'] - target) < 0.001
            and abs(frame['shape']['w'] - target) < 0.001
            and abs(shape['h'] - frame[key]['h']) < 0.01
            and abs(frame['translationPresence'] - expected) < 0.001
            and region
            and abs(region[0] - shape['x'] * scale) <= 1
            and abs(region[2] - (shape['x'] + shape['w']) * scale) <= 1
            and frame['visualPx'][2] - frame['visualPx'][0] >= frame['card']['w'] * scale
        ):
            return frame
        time.sleep(0.06)
    raise AssertionError(f'{name}: frame did not settle: {frame}')


def demo_matrix(rig):
    rig.seed(
        Animation=True,
        AutoCompactWidth=True,
        HideWhenPaused=False,
        ClassicCapsuleMaterial='Acrylic',
        IslandMaterial='Acrylic',
        MusicExpandedLayout='Console',
        CompactWidth=260,
    )
    rig.launch('--demo')
    rig.drawn()
    rows = {}

    def inject(line, translation, index):
        rig.ok('testCompactFrame', {'line': line, 'translation': translation, 'index': index})

    def setting(key, value):
        rig.ok('update', {'key': key, 'value': value})
        require(rig.state()['settings'][key] == value, f'{key} did not apply to the isolated demo')

    def variant(prefix, expanded):
        labels = ('short-bilingual', 'long-bilingual', 'short-single', 'long-single')
        for index, ((line, translation), label) in enumerate(zip(FIXTURES, labels), 1):
            inject(line, translation, index)
            if index == 2 and prefix == 'adaptive-capsule':
                time.sleep(0.055)
                samples = [capture(rig, f'{prefix}-swap-{i}') for i in range(9)]
                minimum = rows[prefix + '-short-bilingual']['shape']['w']
                widths = [frame['shape']['w'] for frame in samples]
                require(
                    any(minimum + 2 < width < widths[-1] - 2 for width in widths),
                    f'{prefix}: no intermediate growth frame {widths}',
                )
                rows[prefix + '-transition'] = samples
            name = f'{prefix}-{label}'
            rows[name] = settled(rig, name, expanded, line, translation)

    variant('adaptive-capsule', False)
    inject(SHORT, '', 1)
    rows['same-original-single'] = settled(rig, 'same-original-single', False, SHORT, '')
    inject(SHORT, TRANSLATION, 1)
    time.sleep(0.045)
    rows['translation-arrives'] = [capture(rig, f'translation-arrives-{index}') for index in range(6)]
    rows['same-original-bilingual'] = settled(rig, 'same-original-bilingual', False, SHORT, TRANSLATION)
    require(
        rows['same-original-bilingual']['capsule']['w'] > rows['same-original-single']['capsule']['w'] + 10,
        'The unchanged original did not resize for a wider translation',
    )
    inject(SHORT, '', 1)
    time.sleep(0.045)
    rows['translation-leaves'] = [capture(rig, f'translation-leaves-{index}') for index in range(6)]
    setting('IslandSizeMode', 'Mini')
    inject(SHORT, TRANSLATION, 1)
    rows['mini-with-translation'] = settled(rig, 'mini-with-translation', False, SHORT, '')
    inject(SHORT, '', 1)
    rows['mini-single'] = settled(rig, 'mini-single', False, SHORT, '')
    mini_scale = rows['mini-single']['dpi'] / 96.0
    mini_height = math.ceil(14.0 * mini_scale) / mini_scale
    require(
        rows['mini-with-translation']['capsule'] == rows['mini-single']['capsule']
        and rows['mini-single']['capsule']['h'] == mini_height,
        'Mini capsule geometry depended on a translation',
    )
    setting('IslandSizeMode', 'Classic')
    setting('AutoCompactWidth', False)
    variant('fixed-capsule', False)
    rig.ok('expand')
    variant('fixed-card', True)
    setting('AutoCompactWidth', True)
    variant('adaptive-card', True)
    rig.ok('testPointerClick', {'x': (442.0 - 42.0) / 442.0, 'y': 25.0 / 213.0})
    inject(SHORT, TRANSLATION, 1)
    rows['console-lyrics-tab'] = settled(rig, 'console-lyrics-tab', True, SHORT, TRANSLATION)
    for layout in ('SideBySide', 'Separated', 'LyricFocus'):
        setting('MusicExpandedLayout', layout)
        for line, translation, label in [(LONG, LONG_TRANSLATION, 'bilingual'), (SOLO, '', 'single')]:
            inject(line, translation, 5)
            name = f'{layout}-{label}'
            rows[name] = settled(rig, name, True, line, translation)
    short = rows['adaptive-capsule-short-bilingual']
    long = rows['adaptive-capsule-long-bilingual']
    require(long['capsule']['w'] > short['capsule']['w'] + 24.0, 'Capsule has no adaptive range')
    require(
        rows['adaptive-capsule-long-single']['capsule']['w']
        > rows['adaptive-capsule-short-single']['capsule']['w'] + 24.0,
        'A long original without translation did not resize the capsule',
    )
    require(long['visualPx'] == short['visualPx'], 'The backing window moved or resized with the lyric')
    long_region = long['inputRegionPx']
    short_region = short['inputRegionPx']
    require(
        long_region[2] - long_region[0] > short_region[2] - short_region[0],
        'The capsule input region did not grow with the drawn lyric',
    )
    require(
        {frame['capsule']['w'] for name, frame in rows.items() if name.startswith('fixed-capsule-')} == {260.0},
        'Fixed capsule did not keep the configured width',
    )
    heights = {
        frame['capsule']['h']
        for name, frame in rows.items()
        if isinstance(frame, dict) and name.startswith(('adaptive-capsule-', 'fixed-capsule-'))
    }
    require(heights == {40.0}, f'Classic capsule height differs by lyric content: {heights}')
    cards = {
        (frame['card']['w'], frame['card']['h'])
        for frame in rows.values()
        if isinstance(frame, dict) and frame['expanded']
    }
    require(cards == {(442.0, 213.0)}, f'Expanded cards did not retain the common size: {cards}')
    write(rig.evidence / 'matrix.json', rows)


def centered_notification(rig):
    rig.seed(Animation=True, AutoCompactWidth=True)
    rig.launch('--demo')
    rig.drawn()
    rig.ok('testCompactFrame', {'line': SHORT, 'translation': '', 'index': 1})
    before = settled(rig, 'capsule-before-notice', False, SHORT, '')
    rig.ok('notificationPreview')
    rig.ok('testCompactFrame', {'line': LONG, 'translation': LONG_TRANSLATION, 'index': 2})
    time.sleep(0.60)
    notice = rig.state()['notificationGeometry']
    during = capture(rig, 'centered-notification')
    scale = during['dpi'] / 96.0
    original_center = (before['visualPx'][0] + before['visualPx'][2]) / 2.0
    notice_center = during['visualPx'][0] + (notice['x'] + notice['w'] / 2.0) * scale
    require(
        notice['open'] and abs(notice_center - original_center) <= 1.0,
        f'Notification shifted horizontally by {notice_center - original_center:.2f}px',
    )
    require(
        abs(during['inputRegionPx'][0] - notice['x'] * scale) <= 1.0,
        'Notification input region is offset from the paint',
    )
    write(
        rig.evidence / 'notification-center.json',
        {
            'musicCenterPx': original_center,
            'noticeCenterPx': notice_center,
            'notice': notice,
            'before': before,
            'during': during,
        },
    )


def lrc_playback(rig, publisher):
    lyrics = rig.scratch / 'lyrics'
    lyrics.mkdir()
    (lyrics / 'First track.lrc').write_text(LRC, encoding='utf-8')
    (rig.evidence / 'First track.lrc').write_text(LRC, encoding='utf-8')
    for name, color in [('a', 'firebrick'), ('b', 'royalblue')]:
        Image.new('RGB', (96, 96), color).save(rig.scratch / f'{name}.png')
    rig.seed(Animation=True, AutoCompactWidth=True, AllowedSources=['verify_smtc'], LocalFolders=[str(lyrics)])
    rig.launch()
    rig.setting('AutoCompactWidth', False)
    rig.setting('AutoCompactWidth', True)
    rig.spawn_command(
        publisher, [rig.scratch, rig.scratch / 'a.png', rig.scratch / 'b.png', '40'], 'smtc.log', rig.scratch
    )
    rows = []
    for index, (line, translation) in enumerate(FIXTURES[:3]):
        state = rig.until(
            lambda s: s['isPlaying'] and s['title'] == 'First track' and s['musicPreview']['lyric'] == line,
            f'SMTC LRC line {index + 1}',
            16,
        )
        require(state['musicPreview']['secondary'] == translation, 'Released pipeline lost the LRC translation')
        if index > 0 and not state['expanded']:
            rig.ok('expand')
        frame = settled(rig, f'lrc-{index + 1}', index != 0, line, translation)
        rows.append({'position': state['position'], 'source': state['lyricSource'], 'frame': frame})
        if index == 0:
            rig.ok('expand')
    require(rows[0]['position'] < rows[1]['position'] < rows[2]['position'], 'Playback clock did not advance')
    write(rig.evidence / 'lrc-playback.json', rows)


def netease_spot_check(rig):
    rig.seed(Animation=True, AutoCompactWidth=True, AllowedSources=['Netease'], OnlineSongInfo=False)
    rig.launch()
    samples = []
    for _ in range(12):
        state = rig.state()
        player = state['player']
        if player and 'netease' in player.casefold():
            samples.append(
                {
                    'player': player,
                    'playing': state['isPlaying'],
                    'position': state['position'],
                    'source': state['lyricSource'],
                    'line': state['musicPreview']['lyric'],
                }
            )
            if len(samples) >= 2 and samples[-1]['position'] > samples[0]['position'] and state['isPlaying']:
                capture(rig, 'netease-capsule')
                rig.ok('expand')
                time.sleep(0.65)
                capture(rig, 'netease-card')
                break
        time.sleep(0.30)
    playing = (rig.evidence / 'netease-card.png').is_file()
    write(rig.evidence / 'netease.json', {'playingVerified': playing, 'samples': samples})
    return playing


def browser_audio(rig, chrome):
    title = 'DotIsle local audio fixture'
    rate = 12000
    tones = (196.0, 246.94, 293.66, 392.0)
    samples = array(
        'h',
        (
            int(
                500
                * math.sin(2 * math.pi * tones[(i // rate) % len(tones)] * i / rate)
                * math.sin(math.pi * (i % rate) / rate)
            )
            for i in range(24 * rate)
        ),
    )
    with wave.open(str(rig.scratch / 'track.wav'), 'wb') as audio:
        audio.setparams((1, 2, rate, 0, 'NONE', ''))
        audio.writeframes(samples.tobytes())
    (rig.scratch / f'{title}.lrc').write_text(LRC, encoding='utf-8')
    page = rig.scratch / 'player.html'
    page.write_text(
        f'''<!doctype html><meta charset="utf-8"><title>{title}</title>
<audio id="player" src="track.wav" autoplay controls></audio>
<script>
navigator.mediaSession.metadata = new MediaMetadata({{title: '{title}', artist: 'DotIsle QA'}});
navigator.mediaSession.setActionHandler('seekto', event => player.currentTime = event.seekTime);
function position() {{
  if (Number.isFinite(player.duration)) navigator.mediaSession.setPositionState({{
    duration: player.duration, position: Math.min(player.currentTime, player.duration), playbackRate: player.playbackRate
  }});
}}
player.addEventListener('seeked', position);
player.addEventListener('timeupdate', position);
</script>''',
        encoding='utf-8',
    )
    rig.seed(
        Animation=True,
        AutoCompactWidth=True,
        AllowedSources=['Chrome', 'Browser'],
        IgnoredSources=[],
        BrowserMediaEnabled=True,
        LocalFolders=[str(rig.scratch)],
    )
    rig.launch()
    rig.spawn_command(
        chrome,
        [
            f'--user-data-dir={rig.scratch / "chrome"}',
            '--no-first-run',
            '--start-minimized',
            '--disable-extensions',
            '--disable-background-networking',
            '--autoplay-policy=no-user-gesture-required',
            f'--app={page.as_uri()}',
        ],
        'chrome.log',
        rig.scratch,
    )
    samples = []
    for index, (line, translation) in enumerate(FIXTURES[:3]):
        state = rig.until(
            lambda s: s['isPlaying'] and s['title'] == title and s['musicPreview']['lyric'] == line,
            f'Chrome audio LRC line {index + 1}',
            16,
        )
        if index > 0 and not state['expanded']:
            rig.ok('expand')
        frame = settled(rig, f'chrome-audio-{index + 1}', index > 0, line, translation)
        samples.append(
            {'player': state['player'], 'position': state['position'], 'source': state['lyricSource'], 'frame': frame}
        )
        if index == 0:
            rig.ok('expand')
    require(
        samples[0]['position'] < samples[1]['position'] < samples[2]['position'],
        'Chrome playback clock did not advance',
    )
    write(rig.evidence / 'chrome-audio.json', samples)
    seeks = []
    for target, line in [(1.0, SHORT), (13.1, SOLO)]:
        result = rig.ok('media', {'action': 'seek', 'seconds': target})
        state = rig.until(
            lambda s: (
                s['mediaCommand']['id'] == result['commandId'] and s['mediaCommand']['state'] in ('confirmed', 'failed')
            ),
            f'Chrome seek to {target}',
            6,
        )
        require(state['mediaCommand']['state'] == 'confirmed', f'Chrome rejected seek to {target}')
        state = rig.until(lambda s: s['musicPreview']['lyric'] == line, f'LRC after seek to {target}', 3)
        require(
            target - 0.25 <= state['position'] <= target + 1.2,
            f'Unexpected position after seek to {target}: {state["position"]}',
        )
        seeks.append({'target': target, 'position': state['position'], 'line': line})
        capture(rig, f'chrome-seek-{len(seeks)}')
    write(rig.evidence / 'chrome-seek.json', seeks)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--runtime', type=Path, required=True)
    parser.add_argument('--evidence', type=Path, required=True)
    parser.add_argument('--publisher', type=Path, default=ROOT / 'target/release/examples/verify_smtc.exe')
    parser.add_argument('--sample-netease', action='store_true')
    parser.add_argument('--chrome', type=Path, help='Also play local audio through an isolated Chrome instance')
    args = parser.parse_args()
    checks = [
        ('matrix', demo_matrix),
        ('notification', centered_notification),
        ('playback', lambda rig: lrc_playback(rig, args.publisher.resolve())),
    ]
    if args.sample_netease:
        checks.append(('netease', netease_spot_check))
    if args.chrome:
        checks.append(('chrome-audio', lambda rig: browser_audio(rig, args.chrome.resolve())))
    for label, verify in checks:
        evidence = args.evidence.resolve() / label
        evidence.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(prefix='dotisle-varwidth-') as scratch:
            rig = Rig(args.runtime.resolve(), Path(scratch), evidence)
            try:
                result = verify(rig)
            finally:
                rig.cleanup()
        print(f'{label}: {"recorded without active playback" if result is False else "PASS"} {evidence}', flush=True)


if __name__ == '__main__':
    main()
