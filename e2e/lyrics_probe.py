"""Standalone probe of the shipped lyrics DLL's bounded JSON service ABI."""

import ctypes as c
import json
import sys
import time
from pathlib import Path


class Buffer(c.Structure):
    _fields_ = [('pointer', c.c_void_p), ('length', c.c_size_t)]


class Service:
    def __init__(self, path):
        dll = c.CDLL(str(path), winmode=0x1100)
        call = dll.dotisle_service_call
        call.argtypes = [c.c_char_p, c.c_size_t]
        call.restype = Buffer
        free = dll.dotisle_service_free
        free.argtypes = [Buffer]
        free.restype = None
        self.call, self.free = call, free

    def __call__(self, method, **args):
        packet = json.dumps({'method': method, 'args': args}, ensure_ascii=False).encode('utf-8')
        result = self.call(packet, len(packet))
        try:
            assert result.pointer and 0 < result.length <= 4 * 1024 * 1024
            response = json.loads(c.string_at(result.pointer, result.length))
        finally:
            self.free(result)
        assert response['ok'], response
        return response['value']


def lookup(service, scratch, track):
    identifier = service(
        'search.start',
        track=track,
        data=str(scratch / 'data'),
        logs=str(scratch / 'logs'),
        settings={'LocalLyricsOnly': True, 'OnlineSongInfo': False, 'LocalFolders': [str(scratch / 'lyrics')]},
    )
    deadline = time.monotonic() + 10
    try:
        while time.monotonic() < deadline:
            result = service('search.poll', id=identifier)
            if result['ready']:
                return result
            time.sleep(0.05)
    except BaseException:
        service('search.cancel', id=identifier)
        raise
    service('search.cancel', id=identifier)
    raise TimeoutError('Local lyrics lookup timed out')


def read_frames(service, track, selection):
    handle = service('timeline.new')['handle']
    try:
        service('timeline.begin', handle=handle, track=track)
        service('timeline.complete', handle=handle, track=track, selection=selection)
        return [
            service('timeline.frame', handle=handle, track=track, positionMs=position)
            for position in (2000, 12000, 2000)
        ]
    finally:
        service('timeline.drop', handle=handle)


def main(runtime, scratch, output):
    service = Service(runtime / 'dotisle_lyrics.dll')
    plan = {
        'First track': ('Morning light', 'Across the sea'),
        'Embedded song': ('Embedded first', 'Embedded second'),
        'Translated song': ('第一行', '第二行'),
    }
    evidence = {}
    for title, expected in plan.items():
        track = {
            'id': title,
            'title': title,
            'artist': 'Fixture singer',
            'album': '',
            'source_app': 'E2E fixture',
            'duration': {'secs': 30, 'nanos': 0},
            'song_id': None,
        }
        result = lookup(service, scratch, track)
        assert result['status'] == 'found' and result['lyrics']['provider_id'] == 'Local', result
        frames = read_frames(service, track, result['lyrics'])
        assert [row['frame']['current_line'] for row in frames] == [*expected, expected[0]], frames
        assert [row['frame']['current_line_index'] for row in frames] == [0, 1, 0], frames
        if title == 'Translated song':
            assert [row['frame']['current_translation'] for row in frames] == [
                'First line',
                'Second line',
                'First line',
            ], frames
        evidence[title] = frames
    output.write_text(json.dumps(evidence, ensure_ascii=False, indent=2), encoding='utf-8')


if __name__ == '__main__':
    main(*map(Path, sys.argv[1:]))
