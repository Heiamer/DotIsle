"""Publish a built release to the Gitee and GitCode mirror repositories.

The GitHub side of the release is handled by the workflow with `gh`. This
script takes care of the two mirrors: it makes sure the version tag exists,
creates or updates the release entry, uploads the portable archive and its
SHA256 checksum, and finally verifies that both attachments are in place.

Token values are read from GITEE_TOKEN / GITCODE_TOKEN. Missing tokens in a
real publish run are a hard error before any network call is made.
"""

import argparse
import base64
import contextlib
import hashlib
import io
import json
import os
import re
import selectors
import signal
import subprocess
import sys
import tempfile
import threading
import time
import urllib.error
import urllib.parse
import urllib.request
import uuid
from pathlib import Path

CHANNELS = ("gitee", "gitcode")
TOKEN_ENVIRON = {"gitee": "GITEE_TOKEN", "gitcode": "GITCODE_TOKEN"}
RELEASE_NAME = "点屿 DotIsle {version}"
DEFAULT_TIMEOUT_SECONDS = 600
PIPE_CLEANUP_TIMEOUT_SECONDS = 0.5
UPLOAD_ATTEMPTS = 3
UPLOAD_BACKOFF_SECONDS = (5, 20, 60)
GITCODE_403_BACKOFF_SECONDS = (5, 15, 45)
TAG_SYNC_TIMEOUT_SECONDS = 20 * 60
TAG_SYNC_POLL_SECONDS = 30
MAX_REDIRECTS = 5

_GITCODE_403_MIRROR_READONLY_MARKERS = (
    "mirror repository",
    "is a mirror",
    "read-only mirror",
    "readonly mirror",
    "mirror is read-only",
    "read-only",
    "readonly",
    "read only",
    "syncing",
    "synchronizing",
    "mirroring",
    "push is disabled",
    "cannot push",
    "repository is locked",
    "只读",
    "镜像同步",
    "同步中",
    "同步未完成",
)
_GITCODE_403_AUTH_FAILURE_MARKERS = (
    "unauthorized",
    "invalid token",
    "token expired",
    "bad credentials",
    "authentication",
    "access denied",
    "insufficient scope",
    "鉴权",
    "令牌",
    "未授权",
    "无权限",
)


class GitCodeMirrorDegradedError(ValueError):
    """GitCode 镜像仓库处于只读同步等待或标签同步超时（可降级告警，不阻断主发布）。"""


def classify_gitcode_http_403(body):
    """区分 GitCode 403 响应为「mirror_readonly（镜像只读同步等待）」或「auth_failed（真正鉴权失败）」。"""
    text = (body or "").lower()
    if any(marker in text for marker in _GITCODE_403_MIRROR_READONLY_MARKERS):
        return "mirror_readonly"
    if any(marker in text for marker in _GITCODE_403_AUTH_FAILURE_MARKERS):
        return "auth_failed"
    return "auth_failed"


def _is_gitcode_source(source):
    return "gitcode" in str((source or {}).get("host", "")).lower()


def _gitcode_http_with_403_backoff(
    stage_name, request_fn, *, secrets=(), backoff_seconds=GITCODE_403_BACKOFF_SECONDS
):
    """对 GitCode 403 响应执行分类：镜像只读同步走指数退避，真正鉴权失败立即报错。"""
    max_attempts = len(backoff_seconds) + 1
    start_t = time.monotonic()
    last_body = ""
    for attempt in range(1, max_attempts + 1):
        status, body = request_fn()
        if status != 403:
            return status, body
        safe_body = sanitize_text(body, secrets)[:500]
        last_body = safe_body
        kind = classify_gitcode_http_403(safe_body)
        elapsed = max(0.0, time.monotonic() - start_t)
        if kind == "auth_failed":
            raise ValueError(
                f"GitCode 鉴权失败（{stage_name}，HTTP 403，耗时 {elapsed:.2f}s）: {safe_body}"
            )
        if attempt < max_attempts:
            delay = backoff_seconds[attempt - 1]
            print(
                f"  [gitcode][{stage_name}] 检测到镜像只读同步 403（第 {attempt}/{max_attempts} 次，"
                f"已耗时 {elapsed:.2f}s），{delay}s 后指数退避重试"
            )
            time.sleep(delay)
    total_elapsed = max(0.0, time.monotonic() - start_t)
    raise GitCodeMirrorDegradedError(
        f"GitCode 镜像只读同步等待超时（{stage_name}，重试 {max_attempts} 次，耗时 {total_elapsed:.2f}s，"
        f"HTTP 403）: {last_body}"
    )
REDIRECT_STATUSES = frozenset({301, 302, 303, 307, 308})
SENSITIVE_AUTH_HEADERS = frozenset(
    {"authorization", "private-token", "proxy-authorization", "cookie"}
)

_URL_USERINFO_RE = re.compile(r"//[^/@\s]+@")
_AUTH_HEADER_RE = re.compile(
    r'(?i)(Authorization\s*:\s*(?:Basic|Bearer)\s+)[^\s\'",;)}\]]+'
)
_PRIVATE_TOKEN_HEADER_RE = re.compile(r'(?i)(PRIVATE-TOKEN\s*:\s*)[^\s\'",;)}\]]+')
_ACCESS_TOKEN_QUERY_RE = re.compile(r'(?i)(access_token=)[^&\s\'",;)}\]]+')
_ORIGINAL_SUBPROCESS_RUN = subprocess.run

_WIN32_CREATE_SUSPENDED = 0x00000004
_WIN32_KERNEL32 = None

if os.name == "nt":
    import ctypes
    from ctypes import wintypes

    _JOB_OBJECT_EXTENDED_LIMIT_INFORMATION_CLASS = 9
    _JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE = 0x00002000
    _TH32CS_SNAPTHREAD = 0x00000004
    _THREAD_SUSPEND_RESUME = 0x0002
    _DUPLICATE_SAME_ACCESS = 0x00000002
    _INVALID_HANDLE_VALUE = ctypes.c_void_p(-1).value

    class _JOBOBJECT_BASIC_LIMIT_INFORMATION(ctypes.Structure):
        _fields_ = [
            ("PerProcessUserTimeLimit", ctypes.c_int64),
            ("PerJobUserTimeLimit", ctypes.c_int64),
            ("LimitFlags", wintypes.DWORD),
            ("MinimumWorkingSetSize", ctypes.c_size_t),
            ("MaximumWorkingSetSize", ctypes.c_size_t),
            ("ActiveProcessLimit", wintypes.DWORD),
            ("Affinity", ctypes.c_size_t),
            ("PriorityClass", wintypes.DWORD),
            ("SchedulingClass", wintypes.DWORD),
        ]

    class _IO_COUNTERS(ctypes.Structure):
        _fields_ = [
            ("ReadOperationCount", ctypes.c_uint64),
            ("WriteOperationCount", ctypes.c_uint64),
            ("OtherOperationCount", ctypes.c_uint64),
            ("ReadTransferCount", ctypes.c_uint64),
            ("WriteTransferCount", ctypes.c_uint64),
            ("OtherTransferCount", ctypes.c_uint64),
        ]

    class _JOBOBJECT_EXTENDED_LIMIT_INFORMATION(ctypes.Structure):
        _fields_ = [
            ("BasicLimitInformation", _JOBOBJECT_BASIC_LIMIT_INFORMATION),
            ("IoInfo", _IO_COUNTERS),
            ("ProcessMemoryLimit", ctypes.c_size_t),
            ("JobMemoryLimit", ctypes.c_size_t),
            ("PeakProcessMemoryUsed", ctypes.c_size_t),
            ("PeakJobMemoryUsed", ctypes.c_size_t),
        ]

    class _THREADENTRY32(ctypes.Structure):
        _fields_ = [
            ("dwSize", wintypes.DWORD),
            ("cntUsage", wintypes.DWORD),
            ("th32ThreadID", wintypes.DWORD),
            ("th32OwnerProcessID", wintypes.DWORD),
            ("tpBasePri", wintypes.LONG),
            ("tpDeltaPri", wintypes.LONG),
            ("dwFlags", wintypes.DWORD),
        ]

    def _win32_kernel32():
        global _WIN32_KERNEL32
        if _WIN32_KERNEL32 is not None:
            return _WIN32_KERNEL32
        kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
        kernel32.CreateJobObjectW.argtypes = [wintypes.LPVOID, wintypes.LPCWSTR]
        kernel32.CreateJobObjectW.restype = wintypes.HANDLE
        kernel32.SetInformationJobObject.argtypes = [
            wintypes.HANDLE,
            ctypes.c_int,
            wintypes.LPVOID,
            wintypes.DWORD,
        ]
        kernel32.SetInformationJobObject.restype = wintypes.BOOL
        kernel32.AssignProcessToJobObject.argtypes = [wintypes.HANDLE, wintypes.HANDLE]
        kernel32.AssignProcessToJobObject.restype = wintypes.BOOL
        kernel32.TerminateJobObject.argtypes = [wintypes.HANDLE, wintypes.UINT]
        kernel32.TerminateJobObject.restype = wintypes.BOOL
        kernel32.CreateToolhelp32Snapshot.argtypes = [wintypes.DWORD, wintypes.DWORD]
        kernel32.CreateToolhelp32Snapshot.restype = wintypes.HANDLE
        kernel32.Thread32First.argtypes = [
            wintypes.HANDLE,
            ctypes.POINTER(_THREADENTRY32),
        ]
        kernel32.Thread32First.restype = wintypes.BOOL
        kernel32.Thread32Next.argtypes = [
            wintypes.HANDLE,
            ctypes.POINTER(_THREADENTRY32),
        ]
        kernel32.Thread32Next.restype = wintypes.BOOL
        kernel32.OpenThread.argtypes = [wintypes.DWORD, wintypes.BOOL, wintypes.DWORD]
        kernel32.OpenThread.restype = wintypes.HANDLE
        kernel32.ResumeThread.argtypes = [wintypes.HANDLE]
        kernel32.ResumeThread.restype = wintypes.DWORD
        kernel32.GetCurrentProcess.argtypes = []
        kernel32.GetCurrentProcess.restype = wintypes.HANDLE
        kernel32.GetCurrentThread.argtypes = []
        kernel32.GetCurrentThread.restype = wintypes.HANDLE
        kernel32.DuplicateHandle.argtypes = [
            wintypes.HANDLE,
            wintypes.HANDLE,
            wintypes.HANDLE,
            ctypes.POINTER(wintypes.HANDLE),
            wintypes.DWORD,
            wintypes.BOOL,
            wintypes.DWORD,
        ]
        kernel32.DuplicateHandle.restype = wintypes.BOOL
        kernel32.CancelSynchronousIo.argtypes = [wintypes.HANDLE]
        kernel32.CancelSynchronousIo.restype = wintypes.BOOL
        kernel32.CloseHandle.argtypes = [wintypes.HANDLE]
        kernel32.CloseHandle.restype = wintypes.BOOL
        _WIN32_KERNEL32 = kernel32
        return kernel32

    def _win32_create_kill_on_close_job():
        kernel32 = _win32_kernel32()
        job = kernel32.CreateJobObjectW(None, None)
        if not job:
            return None
        info = _JOBOBJECT_EXTENDED_LIMIT_INFORMATION()
        info.BasicLimitInformation.LimitFlags = _JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE
        ok = kernel32.SetInformationJobObject(
            job,
            _JOB_OBJECT_EXTENDED_LIMIT_INFORMATION_CLASS,
            ctypes.byref(info),
            ctypes.sizeof(info),
        )
        if not ok:
            kernel32.CloseHandle(job)
            return None
        return job

    def _win32_assign_process_to_job(job, proc):
        if not job:
            return False
        kernel32 = _win32_kernel32()
        return bool(kernel32.AssignProcessToJobObject(job, int(proc._handle)))

    def _win32_resume_process(proc):
        kernel32 = _win32_kernel32()
        resumed = False
        snapshot = kernel32.CreateToolhelp32Snapshot(_TH32CS_SNAPTHREAD, 0)
        if snapshot and snapshot != _INVALID_HANDLE_VALUE:
            try:
                entry = _THREADENTRY32()
                entry.dwSize = ctypes.sizeof(_THREADENTRY32)
                has_entry = bool(kernel32.Thread32First(snapshot, ctypes.byref(entry)))
                while has_entry:
                    if entry.th32OwnerProcessID == proc.pid:
                        thread_handle = kernel32.OpenThread(
                            _THREAD_SUSPEND_RESUME, False, entry.th32ThreadID
                        )
                        if thread_handle:
                            try:
                                if kernel32.ResumeThread(thread_handle) != 0xFFFFFFFF:
                                    resumed = True
                            finally:
                                kernel32.CloseHandle(thread_handle)
                    entry.dwSize = ctypes.sizeof(_THREADENTRY32)
                    has_entry = bool(
                        kernel32.Thread32Next(snapshot, ctypes.byref(entry))
                    )
            finally:
                kernel32.CloseHandle(snapshot)
        if resumed:
            return True
        with contextlib.suppress(OSError, AttributeError):
            ntdll = ctypes.WinDLL("ntdll")
            ntdll.NtResumeProcess.argtypes = [wintypes.HANDLE]
            ntdll.NtResumeProcess.restype = ctypes.c_long
            return ntdll.NtResumeProcess(int(proc._handle)) == 0
        return False

    def _win32_duplicate_current_thread_handle():
        kernel32 = _win32_kernel32()
        current_proc = kernel32.GetCurrentProcess()
        current_thread = kernel32.GetCurrentThread()
        duplicated = wintypes.HANDLE()
        ok = kernel32.DuplicateHandle(
            current_proc,
            current_thread,
            current_proc,
            ctypes.byref(duplicated),
            0,
            False,
            _DUPLICATE_SAME_ACCESS,
        )
        return duplicated.value if ok and duplicated.value else None

    def _win32_cancel_synchronous_io(thread_handle):
        if not thread_handle:
            return False
        with contextlib.suppress(OSError):
            return bool(_win32_kernel32().CancelSynchronousIo(int(thread_handle)))
        return False

    def _win32_terminate_job(job):
        if not job:
            return False
        kernel32 = _win32_kernel32()
        return bool(kernel32.TerminateJobObject(job, 1))

    def _win32_close_handle(handle):
        if handle:
            with contextlib.suppress(OSError):
                _win32_kernel32().CloseHandle(handle)

else:

    def _win32_create_kill_on_close_job():
        return None

    def _win32_assign_process_to_job(job, proc):
        _ = (job, proc)
        return False

    def _win32_resume_process(proc):
        _ = proc
        return True

    def _win32_duplicate_current_thread_handle():
        return None

    def _win32_cancel_synchronous_io(thread_handle):
        _ = thread_handle
        return False

    def _win32_terminate_job(job):
        _ = job
        return False

    def _win32_close_handle(handle):
        _ = handle


def configure_utf8_io():
    """Ensure Windows non-UTF-8 terminals (e.g. cp1252) do not fail on UTF-8 output."""
    for stream_name in ("stdout", "stderr"):
        stream = getattr(sys, stream_name, None)
        if stream is not None and hasattr(stream, "reconfigure"):
            try:
                stream.reconfigure(encoding="utf-8", errors="replace")
            except (OSError, ValueError):
                pass


def active_secrets(extra=()):
    """Collect active token values from environment variables plus explicit extras."""
    collected = []
    seen = set()
    candidates = [os.environ.get(env_name, "") for env_name in TOKEN_ENVIRON.values()]
    if isinstance(extra, str):
        candidates.append(extra)
    elif extra:
        candidates.extend(extra)
    for item in candidates:
        if item and item not in seen:
            seen.add(item)
            collected.append(item)
    return tuple(collected)


def sanitize_text(text, secrets=()):
    """Scrub raw tokens, URL-encoded tokens, auth headers, and access_token queries."""
    result = "" if text is None else str(text)
    if not result:
        return result

    secret_list = [secrets] if isinstance(secrets, str) else list(secrets or ())
    encoded_variants = set()
    raw_variants = set()
    for secret in secret_list:
        if not secret:
            continue
        raw_variants.add(secret)
        encoded_variants.add(urllib.parse.quote(secret, safe=""))
        encoded_variants.add(urllib.parse.quote_plus(secret))
        encoded_variants.add(urllib.parse.quote(secret, safe="/"))

    for variant in sorted(encoded_variants, key=len, reverse=True):
        if variant:
            result = re.sub(re.escape(variant), "***", result, flags=re.IGNORECASE)
    for variant in sorted(raw_variants, key=len, reverse=True):
        if variant:
            result = result.replace(variant, "***")

    result = _URL_USERINFO_RE.sub("//***@", result)
    result = _AUTH_HEADER_RE.sub(r"\1***", result)
    result = _PRIVATE_TOKEN_HEADER_RE.sub(r"\1***", result)
    result = _ACCESS_TOKEN_QUERY_RE.sub(r"\1***", result)
    return result


def parse_repo_url(url):
    parts = urllib.parse.urlparse(url)
    if parts.scheme not in ("http", "https") or not parts.netloc:
        raise ValueError(f"Invalid repository URL: {url}")
    path = parts.path.strip("/").removesuffix(".git")
    segments = [segment for segment in path.split("/") if segment]
    if len(segments) != 2:
        raise ValueError(f"Invalid repository URL: {url}")
    return {"host": parts.netloc, "owner": segments[0], "repo": segments[1], "url": url}


def load_sources(sources_path):
    data = json.loads(sources_path.read_text(encoding="utf-8"))
    sources = {}
    for channel in CHANNELS:
        key = f"{channel}Repository"
        if key not in data:
            raise ValueError(f"Missing {key} in {sources_path}")
        sources[channel] = parse_repo_url(data[key])
    return sources


def api_base_url(source):
    return f"https://{source['host']}/api/v5/repos/{source['owner']}/{source['repo']}"


def release_lookup_url(source, version):
    return f"{api_base_url(source)}/releases/tags/{urllib.parse.quote(f'v{version}', safe='')}"


def git_push_url(source, token=None):
    """Return a clean HTTPS remote URL without embedded credentials."""
    _ = token
    return f"https://{source['host']}/{source['owner']}/{source['repo']}.git"


def git_basic_auth_value(source, token):
    credentials = f"{source['owner']}:{token}".encode()
    return base64.b64encode(credentials).decode("ascii")


@contextlib.contextmanager
def git_auth_config(source, token):
    """Create a 0600 temporary git config file scoped to the target host."""
    if not token:
        yield []
        return
    encoded = git_basic_auth_value(source, token)
    fd, raw_path = tempfile.mkstemp(prefix="dotisle-git-auth-", suffix=".gitconfig")
    path = Path(raw_path)
    try:
        with os.fdopen(fd, "w", encoding="utf-8", newline="\n") as handle:
            if os.name != "nt":
                os.chmod(path, 0o600)
            handle.write(
                f'[http "https://{source["host"]}/"]\n'
                f"\textraHeader = Authorization: Basic {encoded}\n"
            )
        yield ["-c", f"include.path={path.as_posix()}"]
    finally:
        with contextlib.suppress(OSError):
            path.unlink()


def api_auth_headers(source, token):
    if not token:
        return {}
    headers = {"Authorization": f"Bearer {token}"}
    if "gitcode" in source.get("host", "").lower():
        headers["PRIVATE-TOKEN"] = token
    return headers


def mask_url(url, secrets=()):
    return sanitize_text(url, secrets=secrets)


def verify_version(version):
    if not re.fullmatch(r"\d+\.\d+\.\d+(?:-rc[1-9]\d*)?", version):
        raise ValueError(f"Invalid version: {version}")


def collect_assets(assets_dir, version):
    if not assets_dir.is_dir():
        raise ValueError(f"Assets directory does not exist: {assets_dir}")
    archives = [
        p
        for p in sorted(assets_dir.iterdir())
        if p.is_file() and version in p.name and p.name.endswith((".zip", ".7z"))
    ]
    checksums = [
        p
        for p in sorted(assets_dir.iterdir())
        if p.is_file()
        and version in p.name
        and p.name.endswith(".txt")
        and "SHA256" in p.name
    ]
    if len(archives) != 1:
        raise ValueError(
            f"Expected exactly one archive for {version} in {assets_dir}, found: {[p.name for p in archives]}"
        )
    if len(checksums) != 1:
        raise ValueError(
            f"Expected exactly one SHA256 checksum for {version} in {assets_dir}, found: {[p.name for p in checksums]}"
        )
    return archives[0], checksums[0]


def verify_checksum(assets_dir, version):
    archive, checksum = collect_assets(assets_dir, version)
    match = re.search(
        r"^([0-9a-f]{64})\s+(\S+)", checksum.read_text(encoding="utf-8"), re.MULTILINE
    )
    if not match:
        raise ValueError(f"Invalid checksum file: {checksum}")
    digest = hashlib.sha256(archive.read_bytes()).hexdigest()
    if digest != match.group(1):
        raise ValueError(
            f"Checksum mismatch: {checksum.name} declares {match.group(1)} but {archive.name} is {digest}"
        )
    if match.group(2) != archive.name:
        raise ValueError(
            f"Checksum file {checksum.name} names {match.group(2)} but archive is {archive.name}"
        )
    return archive, checksum, digest


def build_release_payload(version, notes_text):
    tag = f"v{version}"
    return {
        "tag_name": tag,
        "name": RELEASE_NAME.format(version=version),
        "body": notes_text,
        "target_commitish": tag,
        "prerelease": "false",
    }


def _positive_int_env(name, default):
    raw = os.environ.get(name, "").strip()
    if not raw:
        return default
    try:
        value = int(raw)
    except ValueError:
        raise ValueError(f"Invalid {name}: {raw}") from None
    if value <= 0:
        raise ValueError(f"{name} must be positive: {raw}")
    return value


def request_timeout():
    return _positive_int_env("DOTISLE_PUBLISH_TIMEOUT", DEFAULT_TIMEOUT_SECONDS)


def tag_sync_timeout():
    return _positive_int_env("DOTISLE_TAG_SYNC_TIMEOUT", TAG_SYNC_TIMEOUT_SECONDS)


def _header_secrets(headers):
    extracted = []
    for key, value in (headers or {}).items():
        lower_key = key.lower()
        if lower_key == "authorization" and isinstance(value, str):
            parts = value.strip().split(None, 1)
            extracted.append(parts[1] if len(parts) == 2 else value.strip())
        elif lower_key == "private-token" and isinstance(value, str):
            extracted.append(value.strip())
    return extracted


class _NoRedirectHandler(urllib.request.HTTPRedirectHandler):
    def redirect_request(self, req, fp, code, msg, headers, newurl):
        return None


def _url_origin(url):
    parts = urllib.parse.urlsplit(url)
    scheme = parts.scheme.lower()
    hostname = (parts.hostname or "").lower()
    port = parts.port
    if port is None:
        port = 443 if scheme == "https" else 80 if scheme == "http" else None
    return scheme, hostname, port


def _open_no_redirect(request, timeout):
    opener = urllib.request.build_opener(_NoRedirectHandler())
    return opener.open(request, timeout=timeout)


def http_request(url, method="GET", data=None, headers=None, secrets=()):
    all_secrets = active_secrets((*tuple(secrets or ()), *_header_secrets(headers)))
    current_url = url
    current_method = method.upper()
    current_data = data
    current_headers = dict(headers or {})
    timeout = request_timeout()

    for redirect_count in range(MAX_REDIRECTS + 1):
        # 大于 64 KB 的字节载荷改用 io.BytesIO + Content-Length 流式分块发送，
        # 让 http.client 按 8 KB 分块调用 sendall，避免跨境慢链路整包写入触发写超时。
        payload = current_data
        req_headers = dict(current_headers)
        if isinstance(current_data, (bytes, bytearray)) and len(current_data) > 64 * 1024:
            payload = io.BytesIO(current_data)
            if not any(k.lower() == "content-length" for k in req_headers):
                req_headers["Content-Length"] = str(len(current_data))
        request = urllib.request.Request(
            current_url, data=payload, method=current_method
        )
        for key, value in req_headers.items():
            request.add_header(key, value)
        try:
            with _open_no_redirect(request, timeout=timeout) as response:
                return response.status, response.read().decode("utf-8", "replace")
        except urllib.error.HTTPError as error:
            location = (
                error.headers.get("Location", "").strip() if error.headers else ""
            )
            if error.code in REDIRECT_STATUSES and location:
                with contextlib.suppress(Exception):
                    error.close()
                if redirect_count >= MAX_REDIRECTS:
                    raise urllib.error.URLError(
                        f"Too many redirects (exceeded {MAX_REDIRECTS})"
                    ) from None
                next_url = urllib.parse.urljoin(current_url, location)
                cur_origin = _url_origin(current_url)
                next_origin = _url_origin(next_url)
                if next_origin[0] not in ("http", "https") or not next_origin[1]:
                    raise urllib.error.URLError(
                        sanitize_text(
                            f"Blocked redirect to unsupported URL: {next_url}",
                            all_secrets,
                        )
                    ) from None
                if cur_origin[0] == "https" and next_origin[0] == "http":
                    raise urllib.error.URLError(
                        sanitize_text(
                            f"Blocked insecure HTTPS-to-HTTP redirect: {next_url}",
                            all_secrets,
                        )
                    ) from None
                current_headers = {
                    k: v for k, v in current_headers.items() if k.lower() != "host"
                }
                if next_origin != cur_origin:
                    current_headers = {
                        k: v
                        for k, v in current_headers.items()
                        if k.lower() not in SENSITIVE_AUTH_HEADERS
                    }
                if (error.code == 303 and current_method not in ("GET", "HEAD")) or (
                    error.code in (301, 302) and current_method == "POST"
                ):
                    current_method = "GET"
                    current_data = None
                    current_headers = {
                        k: v
                        for k, v in current_headers.items()
                        if k.lower() not in ("content-length", "content-type")
                    }
                current_url = next_url
                continue
            body = error.read().decode("utf-8", "replace")
            with contextlib.suppress(Exception):
                error.close()
            return error.code, sanitize_text(body, all_secrets)
        except urllib.error.URLError as error:
            raise urllib.error.URLError(
                sanitize_text(error.reason, all_secrets)
            ) from None

    raise urllib.error.URLError(f"Too many redirects (exceeded {MAX_REDIRECTS})")


def encode_multipart(fields, files):
    boundary = "----dotisle-" + uuid.uuid4().hex
    body = b""
    for key, value in fields.items():
        body += (
            f'--{boundary}\r\nContent-Disposition: form-data; name="{key}"\r\n\r\n{value}\r\n'
        ).encode()
    for field, filename, content in files:
        body += (
            f'--{boundary}\r\nContent-Disposition: form-data; name="{field}"; filename="{filename}"\r\n'
            "Content-Type: application/octet-stream\r\n\r\n"
        ).encode()
        body += content + b"\r\n"
    body += f"--{boundary}--\r\n".encode()
    return body, f"multipart/form-data; boundary={boundary}"


def parse_remote_tag_output(output, tag):
    """Return the commit SHA of `tag` from `git ls-remote --tags` output.

    An annotated tag is listed twice: the tag object under refs/tags/<tag>
    and its peeled commit under refs/tags/<tag>^{}. Prefer the peeled commit
    so comparisons use commits even when one side is a lightweight tag.
    """
    plain = ""
    peeled = ""
    plain_ref = f"refs/tags/{tag}"
    peeled_ref = plain_ref + "^{}"
    for line in output.splitlines():
        fields = line.split()
        if len(fields) < 2:
            continue
        sha, ref = fields[0], fields[1]
        if ref == peeled_ref:
            peeled = sha
        elif ref == plain_ref:
            plain = sha
    return peeled or plain


def _timeout_detail(error, secrets):
    raw_stderr = getattr(error, "stderr", None)
    if isinstance(raw_stderr, bytes):
        raw_stderr = raw_stderr.decode("utf-8", "replace")
    detail = f"timed out after {error.timeout}s"
    if raw_stderr and str(raw_stderr).strip():
        detail = f"{detail}: {str(raw_stderr).strip()}"
    return sanitize_text(detail, secrets)[:500]


def _remaining_budget(deadline):
    return max(0.0, deadline - time.monotonic())


def _decode_pipe_chunks(chunks):
    if not chunks:
        return ""
    return (
        b"".join(chunks)
        .decode("utf-8", errors="replace")
        .replace("\r\n", "\n")
        .replace("\r", "\n")
    )


class _PipeReader:
    """Drain an unbuffered subprocess pipe on a daemon thread without io locks."""

    def __init__(self, stream):
        self._stream = stream
        self._chunks = []
        self._lock = threading.Lock()
        self._thread_handle = None
        self._cancelled = False
        self._thread = threading.Thread(target=self._run, daemon=True)

    def start(self):
        self._thread.start()

    def join(self, timeout=None):
        self._thread.join(timeout=timeout)

    def is_alive(self):
        return self._thread.is_alive()

    def snapshot(self):
        return _decode_pipe_chunks(list(self._chunks))

    def cancel(self):
        with self._lock:
            self._cancelled = True
            handle = self._thread_handle
            if handle:
                _win32_cancel_synchronous_io(handle)

    def _run(self):
        handle = _win32_duplicate_current_thread_handle()
        with self._lock:
            if self._cancelled:
                should_stop = True
            else:
                self._thread_handle = handle
                handle = None
                should_stop = False
        if handle:
            _win32_close_handle(handle)
        try:
            if should_stop:
                return
            fd = self._stream.fileno()
            while not self._cancelled:
                try:
                    chunk = os.read(fd, 65536)
                except OSError:
                    break
                if not chunk:
                    break
                self._chunks.append(chunk)
        finally:
            with self._lock:
                stored_handle = self._thread_handle
                self._thread_handle = None
            if stored_handle:
                _win32_close_handle(stored_handle)
            with contextlib.suppress(OSError):
                self._stream.close()


def _terminate_process_tree(proc, job=None, job_assigned=False):
    if os.name == "nt":
        terminated = False
        if job is not None and job_assigned:
            terminated = _win32_terminate_job(job)
        if not terminated:
            with contextlib.suppress(OSError, subprocess.SubprocessError):
                _ORIGINAL_SUBPROCESS_RUN(
                    ["taskkill", "/F", "/T", "/PID", str(proc.pid)],
                    stdout=subprocess.DEVNULL,
                    stderr=subprocess.DEVNULL,
                    check=False,
                    timeout=min(2.0, max(PIPE_CLEANUP_TIMEOUT_SECONDS, 1.0)),
                )
        with contextlib.suppress(OSError):
            proc.kill()
        return
    try:
        os.killpg(proc.pid, signal.SIGKILL)
    except ProcessLookupError:
        pass
    except PermissionError:
        with contextlib.suppress(OSError):
            proc.kill()


def _run_subprocess_posix(cmd, cwd, timeout, deadline):
    popen_kwargs = {
        "cwd": str(cwd),
        "stdout": subprocess.PIPE,
        "stderr": subprocess.PIPE,
        "text": False,
        "bufsize": 0,
        "start_new_session": True,
    }
    stdout_chunks = []
    stderr_chunks = []
    proc = None
    selector = selectors.DefaultSelector()
    cleanup_deadline = None
    terminated = False

    def drain_until(limit_deadline):
        while selector.get_map():
            remaining = _remaining_budget(limit_deadline)
            if remaining <= 0:
                return False
            events = selector.select(timeout=remaining)
            if not events:
                return not selector.get_map()
            for key, _mask in events:
                stream, chunks = key.data
                try:
                    chunk = os.read(key.fd, 65536)
                except BlockingIOError:
                    continue
                except OSError:
                    chunk = b""
                if chunk:
                    chunks.append(chunk)
                else:
                    selector.unregister(key.fileobj)
                    with contextlib.suppress(OSError):
                        stream.close()
        return True

    def close_registered_streams():
        for key in list(selector.get_map().values()):
            stream, _chunks = key.data
            with contextlib.suppress(KeyError, ValueError):
                selector.unregister(key.fileobj)
            with contextlib.suppress(OSError):
                stream.close()

    try:
        proc = subprocess.Popen(cmd, **popen_kwargs)
        for stream, chunks in (
            (proc.stdout, stdout_chunks),
            (proc.stderr, stderr_chunks),
        ):
            if stream is not None:
                os.set_blocking(stream.fileno(), False)
                selector.register(stream, selectors.EVENT_READ, (stream, chunks))
        proc.stdout = None
        proc.stderr = None

        timed_out = not drain_until(deadline)
        if not timed_out:
            try:
                proc.wait(timeout=_remaining_budget(deadline))
            except subprocess.TimeoutExpired:
                timed_out = True

        if timed_out:
            cleanup_deadline = time.monotonic() + PIPE_CLEANUP_TIMEOUT_SECONDS
            terminated = True
            _terminate_process_tree(proc)
            rem = _remaining_budget(cleanup_deadline)
            if proc.poll() is None and rem > 0:
                with contextlib.suppress(subprocess.TimeoutExpired, OSError):
                    proc.wait(timeout=rem)
            if selector.get_map() and _remaining_budget(cleanup_deadline) > 0:
                drain_until(cleanup_deadline)
            close_registered_streams()
            raise subprocess.TimeoutExpired(
                cmd=cmd,
                timeout=timeout,
                output=_decode_pipe_chunks(stdout_chunks),
                stderr=_decode_pipe_chunks(stderr_chunks),
            ) from None

        return subprocess.CompletedProcess(
            cmd,
            proc.returncode,
            _decode_pipe_chunks(stdout_chunks),
            _decode_pipe_chunks(stderr_chunks),
        )
    finally:
        if proc is not None and proc.poll() is None and not terminated:
            finally_deadline = (
                cleanup_deadline
                if cleanup_deadline is not None
                else time.monotonic() + PIPE_CLEANUP_TIMEOUT_SECONDS
            )
            _terminate_process_tree(proc)
            rem = _remaining_budget(finally_deadline)
            if rem > 0:
                with contextlib.suppress(subprocess.TimeoutExpired, OSError):
                    proc.wait(timeout=rem)
        close_registered_streams()
        with contextlib.suppress(OSError):
            selector.close()
        if proc is not None:
            for stream in (proc.stdout, proc.stderr):
                if stream is not None:
                    with contextlib.suppress(OSError):
                        stream.close()


def _run_subprocess_windows(cmd, cwd, timeout, deadline):
    popen_kwargs = {
        "cwd": str(cwd),
        "stdout": subprocess.PIPE,
        "stderr": subprocess.PIPE,
        "text": False,
        "bufsize": 0,
    }
    job = _win32_create_kill_on_close_job()
    if job is not None:
        popen_kwargs["creationflags"] = _WIN32_CREATE_SUSPENDED
    job_assigned = False
    proc = None
    stdout_reader = None
    stderr_reader = None
    cleanup_deadline = None
    terminated = False

    def close_job():
        nonlocal job
        if job is not None:
            _win32_close_handle(job)
            job = None

    def stop_readers(limit_deadline):
        readers = [r for r in (stdout_reader, stderr_reader) if r is not None]
        for reader in readers:
            rem = _remaining_budget(limit_deadline)
            if reader.is_alive() and rem > 0:
                reader.join(timeout=rem)
        alive = [r for r in readers if r.is_alive()]
        if alive:
            for reader in alive:
                reader.cancel()
            grace_deadline = time.monotonic() + 0.05
            for reader in alive:
                rem = _remaining_budget(grace_deadline)
                if reader.is_alive() and rem > 0:
                    reader.join(timeout=rem)
            for reader in alive:
                if reader.is_alive():
                    reader.cancel()

    try:
        proc = subprocess.Popen(cmd, **popen_kwargs)
        if job is not None:
            job_assigned = _win32_assign_process_to_job(job, proc)
            if not _win32_resume_process(proc):
                raise OSError("Failed to resume suspended subprocess")

        if proc.stdout is not None:
            stdout_reader = _PipeReader(proc.stdout)
            proc.stdout = None
            stdout_reader.start()
        if proc.stderr is not None:
            stderr_reader = _PipeReader(proc.stderr)
            proc.stderr = None
            stderr_reader.start()

        timed_out = False
        try:
            proc.wait(timeout=_remaining_budget(deadline))
        except subprocess.TimeoutExpired:
            timed_out = True

        if not timed_out:
            for reader in (stdout_reader, stderr_reader):
                if reader is None:
                    continue
                rem = _remaining_budget(deadline)
                if reader.is_alive():
                    reader.join(timeout=rem)
                if reader.is_alive():
                    timed_out = True
                    break

        if timed_out:
            cleanup_deadline = time.monotonic() + PIPE_CLEANUP_TIMEOUT_SECONDS
            terminated = True
            _terminate_process_tree(proc, job=job, job_assigned=job_assigned)
            close_job()
            rem = _remaining_budget(cleanup_deadline)
            if proc.poll() is None and rem > 0:
                with contextlib.suppress(subprocess.TimeoutExpired, OSError):
                    proc.wait(timeout=rem)
            stop_readers(cleanup_deadline)
            raise subprocess.TimeoutExpired(
                cmd=cmd,
                timeout=timeout,
                output=stdout_reader.snapshot() if stdout_reader is not None else "",
                stderr=stderr_reader.snapshot() if stderr_reader is not None else "",
            ) from None

        return subprocess.CompletedProcess(
            cmd,
            proc.returncode,
            stdout_reader.snapshot() if stdout_reader is not None else "",
            stderr_reader.snapshot() if stderr_reader is not None else "",
        )
    finally:
        if proc is not None and proc.poll() is None and not terminated:
            finally_deadline = (
                cleanup_deadline
                if cleanup_deadline is not None
                else time.monotonic() + PIPE_CLEANUP_TIMEOUT_SECONDS
            )
            _terminate_process_tree(proc, job=job, job_assigned=job_assigned)
            close_job()
            rem = _remaining_budget(finally_deadline)
            if rem > 0:
                with contextlib.suppress(subprocess.TimeoutExpired, OSError):
                    proc.wait(timeout=rem)
        else:
            close_job()
        for reader in (stdout_reader, stderr_reader):
            if reader is not None and reader.is_alive():
                reader.cancel()
        if proc is not None:
            for stream in (proc.stdout, proc.stderr):
                if stream is not None:
                    with contextlib.suppress(OSError):
                        stream.close()


def _run_subprocess(cmd, cwd, timeout):
    if subprocess.run is not _ORIGINAL_SUBPROCESS_RUN:
        return subprocess.run(
            cmd,
            cwd=str(cwd),
            capture_output=True,
            text=True,
            check=False,
            timeout=timeout,
        )

    deadline = time.monotonic() + timeout
    if os.name == "nt":
        return _run_subprocess_windows(cmd, cwd, timeout, deadline)
    return _run_subprocess_posix(cmd, cwd, timeout, deadline)


def remote_tag_sha(source, tag, token, repo_root, timeout=None):
    url = git_push_url(source)
    cmd_timeout = request_timeout() if timeout is None else max(0.001, float(timeout))
    print(f"  git ls-remote {mask_url(url, (token,))} refs/tags/{tag}")
    secrets = (token, git_basic_auth_value(source, token)) if token else ()
    with git_auth_config(source, token) as auth_args:
        cmd = [
            "git",
            *auth_args,
            "ls-remote",
            "--tags",
            url,
            f"refs/tags/{tag}",
            f"refs/tags/{tag}^{{}}",
        ]
        try:
            remote = _run_subprocess(cmd, cwd=repo_root, timeout=cmd_timeout)
        except subprocess.TimeoutExpired as error:
            print(
                f"  warning: git ls-remote {_timeout_detail(error, active_secrets(secrets))}"
            )
            return None, False
    if remote.returncode != 0:
        return None, False
    return parse_remote_tag_output(remote.stdout, tag), True


def _format_duration(seconds):
    if seconds >= 60 and seconds % 60 == 0:
        return f"{seconds // 60} minutes"
    return f"{seconds} seconds"


def wait_for_tag_sync(source, tag, token, repo_root):
    timeout_seconds = tag_sync_timeout()
    duration_text = _format_duration(timeout_seconds)
    now = time.monotonic()
    start_t = now
    deadline = now + timeout_seconds
    print(f"  waiting up to {duration_text} for {source['host']} to mirror tag {tag}")
    attempt = 0
    while True:
        remaining = deadline - now
        if remaining <= 0:
            elapsed = max(0.0, now - start_t)
            raise GitCodeMirrorDegradedError(
                f"Tag {tag} did not appear on {source['host']} after {duration_text} (elapsed {elapsed:.2f}s); the mirror "
                "repository may still be syncing. Re-run this workflow once "
                "the mirror catches up."
            )
        attempt += 1
        remote_sha, reachable = remote_tag_sha(
            source, tag, token, repo_root, timeout=remaining
        )
        if reachable and remote_sha:
            elapsed = max(0.0, now - start_t)
            print(
                f"  [gitcode][tag-sync] 镜像标签 {tag} 已就绪（第 {attempt} 次轮询，耗时 {elapsed:.2f}s）"
            )
            return remote_sha
        now = time.monotonic()
        remaining = deadline - now
        if remaining <= 0:
            elapsed = max(0.0, now - start_t)
            raise GitCodeMirrorDegradedError(
                f"Tag {tag} did not appear on {source['host']} after {duration_text} (elapsed {elapsed:.2f}s); the mirror "
                "repository may still be syncing. Re-run this workflow once "
                "the mirror catches up."
            )
        # 指数退避轮询间隔（10s -> 20s -> 30s 上限），并严格裁剪至剩余预算内
        backoff_poll = min(TAG_SYNC_POLL_SECONDS, 10 * (2 ** min(attempt - 1, 2)))
        sleep_seconds = min(backoff_poll, remaining)
        elapsed = max(0.0, now - start_t)
        print(
            f"  tag {tag} is not mirrored yet (elapsed {elapsed:.2f}s); checking again in {sleep_seconds:g} seconds"
        )
        time.sleep(sleep_seconds)
        now = time.monotonic()


def ensure_tag(channel, source, tag, token, repo_root):
    url = git_push_url(source)
    cmd_timeout = request_timeout()
    secrets = (token, git_basic_auth_value(source, token)) if token else ()
    remote_sha, reachable = remote_tag_sha(
        source, tag, token, repo_root, timeout=cmd_timeout
    )
    if not reachable:
        print(f"  warning: cannot reach {source['host']} (read-only?); continuing")
        return
    try:
        local = _run_subprocess(
            ["git", "rev-parse", f"{tag}^{{}}"],
            cwd=repo_root,
            timeout=cmd_timeout,
        )
    except subprocess.TimeoutExpired as error:
        raise ValueError(
            f"git rev-parse {_timeout_detail(error, active_secrets(secrets))}"
        ) from None
    local_sha = local.stdout.strip() if local.returncode == 0 else ""
    if remote_sha:
        if local_sha and local_sha != remote_sha:
            raise ValueError(
                f"Remote tag {tag} points to {remote_sha} but local tag is {local_sha}"
            )
        print(f"  tag {tag} already exists")
        return
    with git_auth_config(source, token) as auth_args:
        push_cmd = ["git", *auth_args, "push", url, f"refs/tags/{tag}"]
        try:
            push = _run_subprocess(push_cmd, cwd=repo_root, timeout=cmd_timeout)
        except subprocess.TimeoutExpired as error:
            stderr_text = _timeout_detail(error, active_secrets(secrets))
            print(f"  warning: tag push was rejected: {stderr_text}")
            push = None
    if push is not None and push.returncode == 0:
        print(f"  pushed tag {tag}")
        return
    if push is not None:
        stderr_text = sanitize_text(push.stderr.strip(), active_secrets(secrets))[:500]
        print(f"  warning: tag push was rejected: {stderr_text}")
    if channel != "gitcode":
        print("  warning: relying on the release API")
        return
    remote_sha = wait_for_tag_sync(source, tag, token, repo_root)
    if local_sha and local_sha != remote_sha:
        raise ValueError(
            f"Remote tag {tag} points to {remote_sha} but local tag is {local_sha}"
        )
    print(f"  mirrored tag {tag} is now visible")


def find_release(source, version, token):
    url = release_lookup_url(source, version)
    headers = api_auth_headers(source, token)
    if _is_gitcode_source(source):
        status, body = _gitcode_http_with_403_backoff(
            "find_release",
            lambda: http_request(url, headers=headers, secrets=(token,)),
            secrets=(token,),
        )
    else:
        status, body = http_request(url, headers=headers, secrets=(token,))
    if status == 404:
        return None
    if status != 200:
        safe_body = sanitize_text(body, (token,))[:500]
        raise ValueError(f"Release lookup failed: HTTP {status}: {safe_body}")
    return json.loads(body)


def create_release(source, version, notes_text, token):
    payload = build_release_payload(version, notes_text)
    data = urllib.parse.urlencode(payload).encode("utf-8")
    headers = {
        "Content-Type": "application/x-www-form-urlencoded",
        **api_auth_headers(source, token),
    }
    url = api_base_url(source) + "/releases"
    if _is_gitcode_source(source):
        status, body = _gitcode_http_with_403_backoff(
            "create_release",
            lambda: http_request(
                url, method="POST", data=data, headers=headers, secrets=(token,)
            ),
            secrets=(token,),
        )
    else:
        status, body = http_request(
            url, method="POST", data=data, headers=headers, secrets=(token,)
        )
    if status not in (200, 201):
        safe_body = sanitize_text(body, (token,))[:500]
        raise ValueError(f"Release creation failed: HTTP {status}: {safe_body}")
    return json.loads(body)


def update_release_body(source, release, notes_text, token):
    release_id = release.get("id")
    if release_id is None:
        print("  warning: release id missing; skipping notes update")
        return
    data = urllib.parse.urlencode({"body": notes_text}).encode("utf-8")
    headers = {
        "Content-Type": "application/x-www-form-urlencoded",
        **api_auth_headers(source, token),
    }
    status, _body = http_request(
        f"{api_base_url(source)}/releases/{release_id}",
        method="PATCH",
        data=data,
        headers=headers,
        secrets=(token,),
    )
    if status not in (200, 201):
        print(
            f"  warning: release notes update not supported (HTTP {status}); keeping existing body"
        )


def list_attachments(source, release_id, token):
    url = f"{api_base_url(source)}/releases/{release_id}/attach_files"
    status, body = http_request(
        url, headers=api_auth_headers(source, token), secrets=(token,)
    )
    if status != 200:
        safe_body = sanitize_text(body, (token,))[:500]
        raise ValueError(f"Attachment listing failed: HTTP {status}: {safe_body}")
    data = json.loads(body)
    if isinstance(data, dict):
        data = data.get("files") or data.get("attach_files") or []
    return [item for item in data if isinstance(item, dict)]


def list_attachment_names(source, release_id, token):
    return [item.get("name", "") for item in list_attachments(source, release_id, token)]


def _extract_asset_download_urls(items, wanted_names):
    urls = {}
    wanted = set(wanted_names)
    for item in items or ():
        if not isinstance(item, dict):
            continue
        name = item.get("name", "")
        if name not in wanted:
            continue
        url = (
            item.get("browser_download_url")
            or item.get("download_url")
            or item.get("url")
            or ""
        )
        if isinstance(url, str) and url.strip():
            urls[name] = url.strip()
    return urls


def upload_asset(channel, source, release_id, asset, token):
    body, content_type = encode_multipart(
        {},
        [("file", asset.name, asset.read_bytes())],
    )
    url = f"{api_base_url(source)}/releases/{release_id}/attach_files"
    headers = {"Content-Type": content_type, **api_auth_headers(source, token)}
    failure = ""
    for attempt in range(1, UPLOAD_ATTEMPTS + 1):
        print(f"  第 {attempt} 次上传 {asset.name} 到 {channel}")
        try:
            status, response = http_request(
                url, method="POST", data=body, headers=headers, secrets=(token,)
            )
        except (urllib.error.URLError, TimeoutError, OSError) as error:
            failure = sanitize_text(f"network error: {error}", (token,))
        else:
            if status in (200, 201):
                print(f"  uploaded {asset.name}")
                return
            failure = sanitize_text(f"HTTP {status}: {response[:500]}", (token,))
            if status < 500:
                raise ValueError(f"Asset upload failed: {failure}")
        if attempt < UPLOAD_ATTEMPTS:
            delay = UPLOAD_BACKOFF_SECONDS[attempt - 1]
            print(
                f"  upload of {asset.name} failed ({failure}); retrying in {delay} seconds"
            )
            time.sleep(delay)
    raise ValueError(
        f"Asset upload failed after {UPLOAD_ATTEMPTS} attempts ({asset.name}): {failure}"
    )


def gitcode_attachments(release):
    assets = release.get("assets") or []
    return [
        item
        for item in assets
        if item.get("type", "attach") == "attach" and item.get("name")
    ]


def gitcode_attachment_names(release):
    return [item.get("name", "") for item in gitcode_attachments(release)]


def delete_gitcode_attachment(source, tag, attach_id, name, token):
    url = f"{api_base_url(source)}/releases/{urllib.parse.quote(tag, safe='')}/attach_files/{attach_id}"
    status, body = http_request(
        url, method="DELETE", headers=api_auth_headers(source, token), secrets=(token,)
    )
    if status not in (200, 204, 404):
        safe_body = sanitize_text(body, (token,))[:200]
        print(
            f"  warning: delete gitcode attachment {name} ({attach_id}) returned HTTP {status}: {safe_body}"
        )
    else:
        print(f"  deleted old gitcode attachment {name} (id={attach_id})")


def upload_asset_gitcode(source, tag, asset, token):
    q = urllib.parse.urlencode({"file_name": asset.name})
    meta_url = f"{api_base_url(source)}/releases/{urllib.parse.quote(tag, safe='')}/upload_url?{q}"
    raw = asset.read_bytes()
    failure = ""
    for attempt in range(1, UPLOAD_ATTEMPTS + 1):
        print(f"  第 {attempt} 次上传 {asset.name} 到 gitcode")
        try:
            status, body = _gitcode_http_with_403_backoff(
                f"upload_url:{asset.name}",
                lambda: http_request(
                    meta_url, headers=api_auth_headers(source, token), secrets=(token,)
                ),
                secrets=(token,),
            )
            if status != 200:
                safe_body = sanitize_text(body, (token,))[:400]
                raise ValueError(f"upload_url failed: HTTP {status}: {safe_body}")
            info = json.loads(body)
            put_url = info.get("url") or info.get("upload_url")
            if not put_url:
                safe_body = sanitize_text(body, (token,))[:400]
                raise ValueError(f"upload_url response missing url: {safe_body}")
            put_headers = dict(info.get("headers") or {})
            put_headers.setdefault("Content-Type", "application/octet-stream")
            put_status, put_body = http_request(
                put_url, method="PUT", data=raw, headers=put_headers, secrets=(token,)
            )
            if put_status in (200, 201, 204):
                print(f"  uploaded {asset.name}")
                return
            failure = sanitize_text(
                f"PUT HTTP {put_status}: {put_body[:400]}", (token,)
            )
            if put_status < 500:
                raise ValueError(f"GitCode asset PUT failed: {failure}")
        except (urllib.error.URLError, TimeoutError, OSError) as error:
            failure = sanitize_text(f"network error: {error}", (token,))
        if attempt < UPLOAD_ATTEMPTS:
            delay = UPLOAD_BACKOFF_SECONDS[attempt - 1]
            print(
                f"  upload of {asset.name} failed ({failure}); retrying in {delay} seconds"
            )
            time.sleep(delay)
    raise ValueError(
        f"GitCode asset upload failed after {UPLOAD_ATTEMPTS} attempts ({asset.name}): {failure}"
    )


def delete_release(channel, source, release, tag, token):
    if channel == "gitcode" and release.get("id") is None:
        url = f"{api_base_url(source)}/releases/{urllib.parse.quote(tag, safe='')}"
    else:
        url = f"{api_base_url(source)}/releases/{release.get('id')}"
    status, body = http_request(
        url, method="DELETE", headers=api_auth_headers(source, token), secrets=(token,)
    )
    if status not in (200, 204, 404):
        safe_body = sanitize_text(body, (token,))[:400]
        raise ValueError(f"Release deletion failed: HTTP {status}: {safe_body}")
    print(f"  deleted existing release for replacement ({tag})")


def run_channel(
    channel, source, token, version, notes_text, assets, repo_root, replace=False
):
    tag = f"v{version}"
    channel_start = time.monotonic()
    print(f"[{channel}] publishing {tag} to {source['host']}/{source['owner']}")
    stage_start = time.monotonic()
    ensure_tag(channel, source, tag, token, repo_root)
    print(f"  [{channel}][stage:ensure_tag] 完成，耗时 {time.monotonic() - stage_start:.2f}s")
    stage_start = time.monotonic()
    release = find_release(source, version, token)
    if release is not None and replace and channel != "gitcode":
        delete_release(channel, source, release, tag, token)
        release = None
    if release is None:
        release = create_release(source, version, notes_text, token)
        print(f"  created release id={release.get('id')}")
    else:
        print(f"  release already exists id={release.get('id')}")
        update_release_body(source, release, notes_text, token)
    print(f"  [{channel}][stage:release_entry] 完成，耗时 {time.monotonic() - stage_start:.2f}s")
    stage_start = time.monotonic()
    if channel == "gitcode" and release.get("id") is None:
        existing_map = {
            item.get("name", ""): item for item in gitcode_attachments(release)
        }
        for asset in assets:
            old = existing_map.get(asset.name)
            if old is not None:
                local_digest = (
                    f"sha256:{hashlib.sha256(asset.read_bytes()).hexdigest()}"
                )
                if old.get("digest") == local_digest:
                    print(f"  asset already up-to-date: {asset.name}")
                    continue
                if not replace:
                    print(f"  asset already attached: {asset.name}")
                    continue
                if old.get("id") is not None:
                    delete_gitcode_attachment(source, tag, old["id"], asset.name, token)
            upload_asset_gitcode(source, tag, asset, token)
        print(f"  [{channel}][stage:upload_assets] 完成，耗时 {time.monotonic() - stage_start:.2f}s")
        refreshed = find_release(source, version, token) or {}
        attachments = gitcode_attachments(refreshed)
        names = [item.get("name", "") for item in attachments]
        missing = [asset.name for asset in assets if asset.name not in names]
        if missing:
            raise ValueError(f"Attachments missing after upload: {', '.join(missing)}")
        print(
            f"  verified attachments: {', '.join(asset.name for asset in assets)} "
            f"(总耗时 {time.monotonic() - channel_start:.2f}s)"
        )
        asset_urls = _extract_asset_download_urls(
            attachments, [asset.name for asset in assets]
        )
        return {
            "channel": channel,
            "tag": tag,
            "version": version,
            "ok": True,
            "assets": asset_urls,
        }
    release_id = release.get("id")
    if release_id is None:
        raise ValueError("Release response has no id")
    names = list_attachment_names(source, release_id, token)
    for asset in assets:
        if asset.name in names:
            print(f"  asset already attached: {asset.name}")
            continue
        upload_asset(channel, source, release_id, asset, token)
    print(f"  [{channel}][stage:upload_assets] 完成，耗时 {time.monotonic() - stage_start:.2f}s")
    attachments = list_attachments(source, release_id, token)
    names = [item.get("name", "") for item in attachments]
    missing = [asset.name for asset in assets if asset.name not in names]
    if missing:
        raise ValueError(f"Attachments missing after upload: {', '.join(missing)}")
    asset_urls = _extract_asset_download_urls(
        attachments, [asset.name for asset in assets]
    )
    if len(asset_urls) < len(assets):
        refreshed = find_release(source, version, token) or {}
        fallback_urls = _extract_asset_download_urls(
            refreshed.get("assets") or [], [asset.name for asset in assets]
        )
        for name, url in fallback_urls.items():
            asset_urls.setdefault(name, url)
    print(
        f"  verified attachments: {', '.join(asset.name for asset in assets)} "
        f"(总耗时 {time.monotonic() - channel_start:.2f}s)"
    )
    return {
        "channel": channel,
        "tag": tag,
        "version": version,
        "ok": True,
        "assets": asset_urls,
    }


def publish(
    version,
    assets_dir,
    notes_file,
    sources_path,
    repo_root,
    replace=False,
    channels=CHANNELS,
    output_manifest=None,
    allow_gitcode_degrade=False,
):
    verify_version(version)
    archive, checksum, digest = verify_checksum(assets_dir, version)
    print(f"Archive: {archive.name} ({archive.stat().st_size} bytes)")
    print(f"SHA256: {digest}")
    if notes_file is None or not notes_file.is_file():
        raise ValueError(f"Release notes file is missing: {notes_file}")
    notes_text = notes_file.read_text(encoding="utf-8")
    sources = load_sources(sources_path)
    selected = tuple(c for c in channels if c in CHANNELS)
    if not selected:
        raise ValueError("No valid channels selected")
    tokens = {}
    missing = []
    for channel in selected:
        value = os.environ.get(TOKEN_ENVIRON[channel], "")
        if value:
            tokens[channel] = value
        else:
            missing.append(TOKEN_ENVIRON[channel])
    if missing:
        raise ValueError(
            f"Missing tokens: {', '.join(missing)} (set them in the repository secrets)"
        )
    degrade_enabled = bool(allow_gitcode_degrade) or (
        os.environ.get("DOTISLE_ALLOW_GITCODE_DEGRADE", "").strip().lower()
        in ("1", "true", "yes")
    )
    failed = []
    degraded = []
    manifest_channels = {}
    for channel in selected:
        try:
            channel_result = run_channel(
                channel,
                sources[channel],
                tokens[channel],
                version,
                notes_text,
                (archive, checksum),
                repo_root,
                replace=replace,
            )
            if isinstance(channel_result, dict):
                manifest_channels[channel] = {
                    "ok": True,
                    "degraded": False,
                    "assets": dict(channel_result.get("assets") or {}),
                }
            else:
                manifest_channels[channel] = {"ok": True, "degraded": False, "assets": {}}
        except GitCodeMirrorDegradedError as error:
            safe_err = sanitize_text(error, tokens.values())
            if channel == "gitcode" and degrade_enabled:
                print(
                    f"::warning::[gitcode] 镜像只读/同步延迟降级告警（不阻断 Gitee/GitHub 主发布）: {safe_err}"
                )
                degraded.append(channel)
                manifest_channels[channel] = {
                    "ok": False,
                    "degraded": True,
                    "warning": safe_err,
                    "assets": {},
                }
            else:
                print(f"[{channel}] FAILED: {safe_err}")
                failed.append(channel)
                manifest_channels[channel] = {
                    "ok": False,
                    "degraded": False,
                    "error": safe_err,
                    "assets": {},
                }
        except Exception as error:  # noqa: BLE001
            safe_err = sanitize_text(error, tokens.values())
            print(f"[{channel}] FAILED: {safe_err}")
            failed.append(channel)
            manifest_channels[channel] = {
                "ok": False,
                "degraded": False,
                "error": safe_err,
                "assets": {},
            }
    if output_manifest is not None:
        manifest_path = Path(output_manifest)
        manifest_path.parent.mkdir(parents=True, exist_ok=True)
        payload = {
            "schema": "dotisle-mirror-publish-manifest-v1",
            "version": version,
            "tag": f"v{version}",
            "channels": manifest_channels,
        }
        manifest_path.write_text(
            json.dumps(payload, ensure_ascii=False, indent=2) + "\n",
            encoding="utf-8",
        )
    if failed:
        raise ValueError(f"Channel publish failed: {', '.join(failed)}")
    if degraded:
        print(
            f"Published with non-blocking mirror degradation warning ({', '.join(degraded)}) for {version}"
        )
        return 0
    print(f"All channels verified for {version}")
    return 0


def dry_run(version, assets_dir, notes_file, sources_path):
    verify_version(version)
    print(f"Dry-run: publish release channels for {version}")
    print(f"  http timeout: {request_timeout()}s (DOTISLE_PUBLISH_TIMEOUT)")
    print(f"  tag sync timeout: {tag_sync_timeout()}s (DOTISLE_TAG_SYNC_TIMEOUT)")
    archive, checksum, digest = verify_checksum(assets_dir, version)
    print(f"  archive: {archive.name} ({archive.stat().st_size} bytes)")
    print(f"  checksum: {checksum.name}")
    print(f"  sha256: {digest}")
    if notes_file is not None and notes_file.is_file():
        print(f"  notes: {notes_file} ({notes_file.stat().st_size} bytes)")
    else:
        print(f"  notes: missing ({notes_file}); publish mode will fail")
    sources = load_sources(sources_path)
    for channel in CHANNELS:
        source = sources[channel]
        token = os.environ.get(TOKEN_ENVIRON[channel], "")
        print(f"[{channel}] {source['owner']}/{source['repo']} on {source['host']}")
        print(f"  tag: v{version}")
        print(f"  lookup: GET {release_lookup_url(source, version)}")
        print(f"  create: POST {api_base_url(source)}/releases")
        print(f"  upload: POST {api_base_url(source)}/releases/{{id}}/attach_files")
        print(f"  token: {TOKEN_ENVIRON[channel]} (present={bool(token)})")
        print(f"  assets: {archive.name}, {checksum.name}")
    print("Dry-run complete; no network requests were made")
    return 0


def main(argv=None):
    configure_utf8_io()
    parser = argparse.ArgumentParser(
        description="Publish release to Gitee and GitCode mirrors."
    )
    parser.add_argument("--version", required=True)
    parser.add_argument("--assets-dir", type=Path, required=True)
    parser.add_argument("--notes-file", type=Path)
    parser.add_argument("--sources", type=Path)
    parser.add_argument("--dry-run", action="store_true")
    parser.add_argument("--replace", action="store_true")
    parser.add_argument("--channels", default="gitee,gitcode")
    parser.add_argument("--output-manifest", type=Path, default=None)
    parser.add_argument(
        "--allow-gitcode-degrade",
        action="store_true",
        help="GitCode 镜像处于只读同步延迟或标签同步超时时输出降级告警而不阻断主发布。",
    )
    args = parser.parse_args(argv)
    root = Path(__file__).resolve().parents[1]
    sources_path = args.sources or root / "Assets/UpdateSources.json"
    try:
        if args.dry_run:
            return dry_run(args.version, args.assets_dir, args.notes_file, sources_path)
        ch = tuple(c.strip() for c in args.channels.split(",") if c.strip())
        return publish(
            args.version,
            args.assets_dir,
            args.notes_file,
            sources_path,
            root,
            replace=args.replace,
            channels=ch,
            output_manifest=args.output_manifest,
            allow_gitcode_degrade=args.allow_gitcode_degrade,
        )
    except Exception as error:  # noqa: BLE001
        print(f"Error: {sanitize_text(error, active_secrets())}")
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
