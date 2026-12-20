"""Compare production idle CPU/memory without polling the process under test."""

import argparse
import ctypes as c
import json
import statistics
import time
import uuid
from ctypes import wintypes as w
from pathlib import Path

from _harness import poll_until
from verify_pomodoro import Runtime


class Memory(c.Structure):
    _fields_ = [('cb', w.DWORD), ('faults', w.DWORD)] + [
        (key, c.c_size_t)
        for key in (
            'peakWorkingSet',
            'workingSet',
            'quotaPeakPaged',
            'quotaPaged',
            'quotaPeakNonPaged',
            'quotaNonPaged',
            'pagefile',
            'peakPagefile',
            'private',
        )
    ]


def sample(process):
    handle = w.HANDLE(int(process._handle))
    times = (c.c_uint64 * 4)()
    if not c.windll.kernel32.GetProcessTimes(handle, *(c.byref(times, i * 8) for i in range(4))):
        raise c.WinError()
    memory = Memory()
    memory.cb = c.sizeof(memory)
    if not c.windll.psapi.GetProcessMemoryInfo(handle, c.byref(memory), memory.cb):
        raise c.WinError()
    return (times[2] + times[3]) / 10_000, memory.private, memory.workingSet


def bench(runtime, scratch, seconds, *, warmup_seconds=7, post_wait_seconds=24):
    app = Runtime(runtime, scratch / uuid.uuid4().hex)
    try:
        app.data.mkdir(parents=True)
        app.write_settings()
        path = app.data / 'settings.json'
        settings = json.loads(path.read_text(encoding='utf-8'))
        settings.update(
            NotificationsEnabled=True,
            PauseNotifications=False,
            StartupSignatureEnabled=False,
            StartupGreetingEnabled=False,
            WeatherAlertsEnabled=False,
            Animation=False,
            AllowedSources=['LyricIsland.Verify13'],
        )
        path.write_text(json.dumps(settings), encoding='utf-8')
        app.start(preserve_settings=True)
        time.sleep(warmup_seconds)
        first = app.request('state')
        assert not first['islandVisible'] and not first['isPlaying'] and not first['timers'], first
        start = time.monotonic()
        cpu, _, _ = sample(app.process)
        time.sleep(seconds)
        end_cpu, private, working_set = sample(app.process)
        elapsed = time.monotonic() - start
        last = app.request('state')
        cold = dict(
            cpuMsPerSecond=(end_cpu - cpu) / elapsed,
            privateBytes=private,
            workingSetBytes=working_set,
            renderedFrames=last['renderFrames'] - first['renderFrames'],
        )

        def wait_state(predicate, label):
            latest = None

            def check():
                nonlocal latest
                latest = app.request('state')
                return latest if predicate(latest) else None

            return poll_until(
                check,
                timeout=5.0,
                interval=0.05,
                on_timeout=lambda _: AssertionError(f'{label}: {latest}'),
            )

        preview_reply = app.request('notificationPreview')
        assert preview_reply.get('success'), (
            f'notificationPreview failed: {json.dumps(preview_reply, ensure_ascii=False)}'
        )
        active = wait_state(lambda s: s.get('notificationVisible'), 'notificationPreview did not become visible')
        deadline = time.monotonic() + 20
        while time.monotonic() < deadline:
            if not app.request('state')['islandVisible']:
                break
            time.sleep(0.15)
        else:
            raise AssertionError('notification did not retire')
        time.sleep(post_wait_seconds)
        _, private, working_set = sample(app.process)
        idle = app.request('state')
        warmed = dict(
            privateBytes=private,
            workingSetBytes=working_set,
            rendererLoaded=idle.get('rendererLoaded', idle['rendererGeneration'] == active['rendererGeneration']),
        )
        assert not idle['islandVisible'], idle
        resume_reply = app.request('notificationPreview')
        assert resume_reply.get('success'), (
            f'notificationPreview (resume) failed: {json.dumps(resume_reply, ensure_ascii=False)}'
        )
        wait_state(
            lambda s: s.get('notificationVisible') and s['renderFrames'] > idle['renderFrames'],
            'notificationPreview (resume) did not become visible or present a new frame',
        )
        return dict(cold=cold, after24SecondsHidden=warmed)
    finally:
        app.stop()


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('--runtime', type=Path, default=None, help='single-runtime steady-state mode')
    parser.add_argument('--baseline', type=Path, default=None)
    parser.add_argument('--candidate', type=Path, default=None)
    parser.add_argument('--report', type=Path, required=True)
    parser.add_argument('--seconds', type=int, default=16)
    parser.add_argument('--runs', type=int, default=2)
    parser.add_argument('--warmup-seconds', type=float, default=7.0)
    parser.add_argument('--post-wait-seconds', type=float, default=24.0)
    args = parser.parse_args()
    if args.runtime is not None:
        order = [('candidate', args.runtime)]
    elif args.baseline is not None and args.candidate is not None:
        order = [('baseline', args.baseline), ('candidate', args.candidate)]
    else:
        parser.error('Provide either --runtime or both --baseline and --candidate')
    args.report.parent.mkdir(parents=True, exist_ok=True)
    results = {}
    for trial in range(args.runs):
        for variant, runtime in order if trial % 2 == 0 else reversed(order):
            result = bench(
                runtime.resolve(),
                args.report.resolve().parent / 'perf-data',
                args.seconds,
                warmup_seconds=args.warmup_seconds,
                post_wait_seconds=args.post_wait_seconds,
            )
            print(variant, result, flush=True)
            results.setdefault(variant, []).append(result)
    median = {
        variant: {
            phase: {
                key: statistics.median(r[phase][key] for r in rows) for key in rows[0][phase] if key != 'rendererLoaded'
            }
            for phase in rows[0]
        }
        for variant, rows in results.items()
    }
    args.report.write_text(
        json.dumps(dict(success=True, seconds=args.seconds, runs=args.runs, samples=results, median=median), indent=2),
        encoding='utf-8',
    )
