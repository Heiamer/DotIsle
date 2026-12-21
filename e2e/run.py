"""[Category C · 本地手动专项脚本] Run DotIsle's Windows release acceptance cases in separate scratch directories.

本套件依赖解锁交互式 Windows 桌面、Pillow `ImageGrab`、物理键鼠输入（Ctrl+K/拖拽）、
多屏环境以及本地发布包目录，属于本地手工验收专项套件；每 PR headless CI 门禁由
`tests/qa_full_e2e_gate.py` 与 `tests/qa_legacy_e2e_runner.py` 覆盖。
"""

import argparse
import sys
import tempfile
import time
import traceback
from collections import Counter
from datetime import datetime
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))  # python -I removes the script directory
import desktop_cases
import service_cases
import source_cases
from rig import ROOT, Rig, read_runtime_version, write
from scenarios import CASES, Release


def run_case(case, release, output):
    evidence = output / case.name
    evidence.mkdir()
    started = time.monotonic()
    result = {
        'name': case.name,
        'modules': case.modules,
        'features': case.features,
        'method': case.method,
        'result': 'pass',
    }
    try:
        with tempfile.TemporaryDirectory(prefix='dotisle-e2e-') as directory:
            scratch = Path(directory).resolve()
            rig = Rig(release.runtime if case.runtime else None, scratch, evidence)
            try:
                result['observations'] = case.run(release, rig)
            except BaseException as error:
                try:
                    rig.cleanup()
                except Exception as cleanup_error:
                    error.add_note(f'Cleanup failed: {cleanup_error!r}')
                raise
            else:
                rig.cleanup()
    except Exception as error:
        result.update(result='fail', error=str(error).strip() or type(error).__name__)
        (evidence / 'failure.log').write_text(traceback.format_exc(), encoding='utf-8')
    result['seconds'] = round(time.monotonic() - started, 3)
    result['evidence'] = sorted(p.relative_to(output).as_posix() for p in evidence.rglob('*') if p.is_file())
    return result


def report(output, release, results, elapsed):
    counts = dict(Counter(row['result'] for row in results))
    write(
        output / 'results.json',
        {
            'release': str(release.directory),
            'version': release.version,
            'seconds': round(elapsed, 3),
            'counts': counts,
            'cases': results,
        },
    )
    lines = [
        '# DotIsle E2E',
        '',
        f'{len(results)} cases · {counts.get("pass", 0)} passed · {counts.get("fail", 0)} failed · {elapsed:.1f} s',
        '',
        '| Case | Module | Feature | Method | Result | Seconds | Evidence |',
        '| --- | --- | --- | --- | --- | ---: | --- |',
    ]
    for row in results:
        lines.append(
            f'| {row["name"]} | {", ".join(row["modules"])} | {row["features"]} | '
            f'{row["method"]} | {row["result"]} | {row["seconds"]:.1f} | '
            f'[{row["name"]}]({row["name"]}/) |'
        )
    for row in results:
        if row['result'] == 'fail':
            lines.extend(['', f'## {row["name"]}', '', row['error'], '', f'[Traceback]({row["name"]}/failure.log)'])
    (output / 'summary.md').write_text('\n'.join(lines) + '\n', encoding='utf-8')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--release', type=Path, default=ROOT / 'publish/local-20261206')
    parser.add_argument('--version', default=read_runtime_version())
    parser.add_argument('--filter', action='append', default=[], help='Case or module substring, repeatable')
    parser.add_argument('--list', action='store_true')
    args = parser.parse_args()
    selected = [
        case
        for case in CASES
        if not args.filter
        or any(query.casefold() in ' '.join((case.name, *case.modules)).casefold() for query in args.filter)
    ]
    if not selected:
        parser.error('No case matched --filter')
    if args.list:
        for case in selected:
            print(f'{case.name:30} {", ".join(case.modules)}  [{case.method}]')
        return 0
    if sys.flags.optimize:
        parser.error('Run without -O so the reused acceptance assertions remain enabled')
    if not args.release.is_dir():
        parser.error(f'Missing release directory: {args.release}')
    release = Release(args.release.resolve(), args.version)
    output = ROOT / 'outputs/e2e' / datetime.now().strftime('%Y%m%d-%H%M%S-%f')
    output.mkdir(parents=True)
    print(f'Evidence: {output}', flush=True)
    started = time.monotonic()
    results = []
    try:
        for case in selected:  # serial: native windows and display gestures share the active desktop
            result = run_case(case, release, output)
            results.append(result)
            print(f'{result["result"].upper():4} {case.name} ({result["seconds"]:.1f}s)', flush=True)
    finally:
        report(output, release, results, time.monotonic() - started)
    return int(any(result['result'] != 'pass' for result in results))


if __name__ == '__main__':
    raise SystemExit(main())
