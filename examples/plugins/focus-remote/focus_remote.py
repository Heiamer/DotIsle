"""Keep the interactive example card synchronized with its DotIsle timer."""

import argparse
import json
import os
import sys
import tempfile
import time
from pathlib import Path
from urllib.error import HTTPError
from urllib.parse import urlsplit
from urllib.request import HTTPRedirectHandler, ProxyHandler, Request, build_opener


class NoRedirect(HTTPRedirectHandler):
    def redirect_request(self, req, fp, code, msg, headers, newurl):
        return None


def call(data, path):
    endpoint = json.loads((data / "api-endpoint.json").read_text(encoding="utf-8"))
    url = urlsplit(endpoint["baseUrl"])
    if (
        endpoint["apiVersion"] != 1
        or url.scheme != "http"
        or url.hostname != "127.0.0.1"
        or not url.port
        or url.username
        or url.password
        or url.path
        or url.query
        or url.fragment
    ):
        raise ValueError("需要有效的点屿 v1 本机发现文件")
    request = Request(endpoint["baseUrl"] + "/api/v1/" + path, headers={"Authorization": "Bearer " + endpoint["token"]})
    with build_opener(ProxyHandler({}), NoRedirect()).open(request, timeout=18) as response:
        return json.load(response)


def write_state(timer=None, *, connected=True):
    view = {
        "clock": "--:--",
        "progress": 0,
        "canStart": connected,
        "canToggle": False,
        "status": "等待点击开始" if connected else "同步已离线",
    }
    if timer is not None:
        finished, running = timer["finished"], timer["running"]
        view.update(
            clock=timer["clock"],
            progress=timer["progress"],
            canStart=finished,
            canToggle=not finished,
            toggleArgs={"id": timer["id"], "action": "toggle"},
            status="已结束" if finished else "计时中" if running else "已暂停",
        )
    folder = Path(__file__).resolve().parent
    with tempfile.NamedTemporaryFile(
        mode="w", encoding="utf-8", dir=folder, prefix=".state-", suffix=".tmp", delete=False
    ) as stream:
        temporary = Path(stream.name)
        try:
            json.dump({"timer": view}, stream, ensure_ascii=False)
            stream.close()
            os.replace(temporary, folder / "state.json")
        finally:
            stream.close()
            temporary.unlink(missing_ok=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--data", type=Path, required=True, help="点屿正在使用的数据目录")
    parser.add_argument("--once", action="store_true", help="同步一次并退出，供测试用")
    args = parser.parse_args()
    try:
        if call(args.data, "capabilities").get("pluginCards", {}).get("buttons") is not True:
            raise ValueError("当前点屿版本缺少卡片按钮支持")
        while True:
            try:
                timers = call(args.data, "state")["timers"]
                owned = [item for item in timers if item["name"] == "插件示例计时"]
                timer = owned[-1] if owned else None
                write_state(timer)
            except HTTPError as error:
                if error.code != 429 or args.once:
                    raise
            if args.once:
                return 0
            time.sleep(0.8)
    except KeyboardInterrupt:
        return 0
    except (OSError, ValueError, KeyError) as error:
        print(f"同步已停止：{error}", file=sys.stderr)
        return 1
    finally:
        if not args.once:
            write_state(connected=False)


if __name__ == "__main__":
    sys.exit(main())
