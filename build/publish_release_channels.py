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
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import time
import urllib.error
import urllib.parse
import urllib.request
import uuid


CHANNELS = ('gitee', 'gitcode')
TOKEN_ENVIRON = {'gitee': 'GITEE_TOKEN', 'gitcode': 'GITCODE_TOKEN'}
RELEASE_NAME = '点屿 DotIsle {version}'
DEFAULT_TIMEOUT_SECONDS = 600
UPLOAD_ATTEMPTS = 3
UPLOAD_BACKOFF_SECONDS = (5, 20, 60)
TAG_SYNC_TIMEOUT_SECONDS = 20 * 60
TAG_SYNC_TIMEOUT_ENV = 'DOTISLE_TAG_SYNC_TIMEOUT'
TAG_SYNC_POLL_SECONDS = 30


def configure_utf8_io():
    """Ensure Windows GBK consoles can print UTF-8 output without UnicodeEncodeError."""
    for stream_name in ('stdout', 'stderr'):
        stream = getattr(sys, stream_name, None)
        if stream is not None and hasattr(stream, 'reconfigure'):
            try:
                stream.reconfigure(encoding='utf-8', errors='replace')
            except (OSError, ValueError):
                pass


def parse_repo_url(url):
    parts = urllib.parse.urlparse(url)
    if parts.scheme not in ('http', 'https') or not parts.netloc:
        raise ValueError('Invalid repository URL: %s' % url)
    path = parts.path.strip('/')
    if path.endswith('.git'):
        path = path[:-4]
    segments = [segment for segment in path.split('/') if segment]
    if len(segments) != 2:
        raise ValueError('Invalid repository URL: %s' % url)
    return {'host': parts.netloc, 'owner': segments[0], 'repo': segments[1], 'url': url}


def load_sources(sources_path):
    data = json.loads(sources_path.read_text(encoding='utf-8'))
    sources = {}
    for channel in CHANNELS:
        key = '%sRepository' % channel
        if key not in data:
            raise ValueError('Missing %s in %s' % (key, sources_path))
        sources[channel] = parse_repo_url(data[key])
    return sources


def api_base_url(source):
    return 'https://%s/api/v5/repos/%s/%s' % (source['host'], source['owner'], source['repo'])


def release_lookup_url(source, version):
    return '%s/releases/tags/%s' % (api_base_url(source), urllib.parse.quote('v%s' % version, safe=''))


def git_remote_url(source):
    return 'https://%s/%s/%s.git' % (source['host'], source['owner'], source['repo'])


def git_push_url(source, token=None):
    del token  # Credentials are passed via git http.extraHeader env config, never in the URL.
    return git_remote_url(source)


def git_basic_credentials(source, token):
    raw = '%s:%s' % (source['owner'], token)
    return base64.b64encode(raw.encode('utf-8')).decode('ascii')


def git_auth_env(source, token, base_env=None):
    env = dict(os.environ if base_env is None else base_env)
    env['GIT_TERMINAL_PROMPT'] = '0'
    if not token:
        return env
    raw_count = str(env.get('GIT_CONFIG_COUNT', '')).strip()
    try:
        count = int(raw_count) if raw_count else 0
        if count < 0:
            count = 0
    except ValueError:
        count = 0
    scope_key = 'http.https://%s/.extraHeader' % source['host']
    env['GIT_CONFIG_KEY_%d' % count] = scope_key
    env['GIT_CONFIG_VALUE_%d' % count] = 'Authorization: Basic %s' % git_basic_credentials(source, token)
    env['GIT_CONFIG_COUNT'] = str(count + 1)
    return env


def api_auth_headers(token, source=None, channel=None):
    if not token:
        return {}
    headers = {'Authorization': 'Bearer %s' % token}
    host = (source or {}).get('host', '').lower()
    if channel == 'gitcode' or 'gitcode' in host:
        headers['PRIVATE-TOKEN'] = token
    return headers


def active_env_secrets():
    values = []
    for env_name in TOKEN_ENVIRON.values():
        value = os.environ.get(env_name, '')
        if value:
            values.append(value)
    return tuple(values)


def _normalize_secrets(secrets):
    if not secrets:
        return ()
    if isinstance(secrets, str):
        items = (secrets,)
    else:
        items = tuple(secrets)
    unique = []
    seen = set()
    for item in items:
        if not item:
            continue
        value = str(item)
        if value not in seen:
            seen.add(value)
            unique.append(value)
    unique.sort(key=len, reverse=True)
    return tuple(unique)


def sanitize_secret_text(text, secrets=()):
    """Scrub raw/encoded secrets, auth headers, access_token queries, and URL credentials."""
    if text is None:
        return ''
    result = str(text)
    if not result:
        return result

    for secret in _normalize_secrets(secrets):
        exact_variants = [secret]
        if len(secret) >= 4:
            exact_variants.append(base64.b64encode(secret.encode('utf-8')).decode('ascii'))
        for variant in exact_variants:
            if variant and variant in result:
                result = result.replace(variant, '***')

        encoded_variants = []
        for encoded in (
            urllib.parse.quote(secret, safe=''),
            urllib.parse.quote(secret, safe='/'),
            urllib.parse.quote_plus(secret),
        ):
            if encoded and encoded != secret and encoded not in encoded_variants:
                encoded_variants.append(encoded)
        for encoded in encoded_variants:
            result = re.sub(re.escape(encoded), '***', result, flags=re.IGNORECASE)

    result = re.sub(r'(https?://)([^/\s]+)@', r'\1***@', result, flags=re.IGNORECASE)
    result = re.sub(r'(//)([^/\s]+)@', r'\1***@', result)
    result = re.sub(
        r'(\b(?:access_token|private_token)=)([^&\s\'"#;,)]+)',
        r'\1***',
        result,
        flags=re.IGNORECASE,
    )
    result = re.sub(
        r'(Authorization\s*:\s*(?:Basic|Bearer|token)\s+)([^\s\'"\r\n;,)]+)',
        r'\1***',
        result,
        flags=re.IGNORECASE,
    )
    result = re.sub(
        r'(PRIVATE-TOKEN\s*:\s*)([^\s\'"\r\n;,)]+)',
        r'\1***',
        result,
        flags=re.IGNORECASE,
    )
    result = re.sub(
        r'((?:["\']Authorization["\'])\s*:\s*["\'](?:Basic|Bearer|token)\s+)([^"\']+)(["\'])',
        r'\1***\3',
        result,
        flags=re.IGNORECASE,
    )
    result = re.sub(
        r'((?:["\']PRIVATE-TOKEN["\'])\s*:\s*["\'])([^"\']+)(["\'])',
        r'\1***\3',
        result,
        flags=re.IGNORECASE,
    )
    return result


def format_sanitized_exception(error, secrets=()):
    """Format an exception and its cause/context/URLError chain with all secrets scrubbed."""
    parts = []
    seen = set()
    current = error
    while current is not None and id(current) not in seen:
        seen.add(id(current))
        msg = sanitize_secret_text(str(current), secrets)
        if msg and msg not in parts:
            parts.append(msg)
        if isinstance(current, urllib.error.URLError):
            reason = getattr(current, 'reason', None)
            if isinstance(reason, BaseException):
                reason_msg = sanitize_secret_text(str(reason), secrets)
                if reason_msg and reason_msg not in parts and reason_msg not in msg:
                    parts.append(reason_msg)
        next_err = getattr(current, '__cause__', None)
        if next_err is None:
            next_err = getattr(current, '__context__', None)
        current = next_err
    return ' <- '.join(parts) if parts else sanitize_secret_text(repr(error), secrets)


def mask_url(url, secrets=()):
    return sanitize_secret_text(url, secrets)


def verify_version(version):
    if not re.fullmatch(r'\d+\.\d+\.\d+(?:-rc[1-9]\d*)?', version):
        raise ValueError('Invalid version: %s' % version)


def collect_assets(assets_dir, version):
    if not assets_dir.is_dir():
        raise ValueError('Assets directory does not exist: %s' % assets_dir)
    archives = [p for p in sorted(assets_dir.iterdir())
                if p.is_file() and version in p.name and p.name.endswith(('.zip', '.7z'))]
    checksums = [p for p in sorted(assets_dir.iterdir())
                 if p.is_file() and version in p.name and p.name.endswith('.txt') and 'SHA256' in p.name]
    if len(archives) != 1:
        raise ValueError('Expected exactly one archive for %s in %s, found: %s'
                         % (version, assets_dir, [p.name for p in archives]))
    if len(checksums) != 1:
        raise ValueError('Expected exactly one SHA256 checksum for %s in %s, found: %s'
                         % (version, assets_dir, [p.name for p in checksums]))
    return archives[0], checksums[0]


def verify_checksum(assets_dir, version):
    archive, checksum = collect_assets(assets_dir, version)
    match = re.search(r'^([0-9a-f]{64})\s+(\S+)', checksum.read_text(encoding='utf-8'), re.M)
    if not match:
        raise ValueError('Invalid checksum file: %s' % checksum)
    digest = hashlib.sha256(archive.read_bytes()).hexdigest()
    if digest != match.group(1):
        raise ValueError('Checksum mismatch: %s declares %s but %s is %s'
                         % (checksum.name, match.group(1), archive.name, digest))
    if match.group(2) != archive.name:
        raise ValueError('Checksum file %s names %s but archive is %s'
                         % (checksum.name, match.group(2), archive.name))
    return archive, checksum, digest


def build_release_payload(version, notes_text):
    tag = 'v%s' % version
    return {
        'tag_name': tag,
        'name': RELEASE_NAME.format(version=version),
        'body': notes_text,
        'target_commitish': tag,
        'prerelease': 'false',
    }


def _positive_int_env(env_name, default_value):
    raw = os.environ.get(env_name, '').strip()
    if not raw:
        return default_value
    try:
        value = int(raw)
    except ValueError:
        raise ValueError('Invalid %s: %s' % (env_name, raw))
    if value <= 0:
        raise ValueError('%s must be positive: %s' % (env_name, raw))
    return value


def request_timeout():
    return _positive_int_env('DOTISLE_PUBLISH_TIMEOUT', DEFAULT_TIMEOUT_SECONDS)


def tag_sync_timeout():
    return _positive_int_env(TAG_SYNC_TIMEOUT_ENV, TAG_SYNC_TIMEOUT_SECONDS)


def _extract_header_secrets(headers):
    found = []
    for key, value in (headers or {}).items():
        if not value:
            continue
        low = key.lower()
        if low == 'private-token':
            found.append(str(value))
        elif low == 'authorization':
            raw = str(value).strip()
            found.append(raw)
            parts = raw.split(None, 1)
            if len(parts) == 2 and parts[1]:
                found.append(parts[1])
    return tuple(found)


def http_request(url, method='GET', data=None, headers=None, secrets=None):
    all_secrets = _normalize_secrets(
        tuple(_normalize_secrets(secrets)) + _extract_header_secrets(headers) + active_env_secrets()
    )
    request = urllib.request.Request(url, data=data, method=method)
    for key, value in (headers or {}).items():
        request.add_header(key, value)
    try:
        with urllib.request.urlopen(request, timeout=request_timeout()) as response:
            return response.status, response.read().decode('utf-8', 'replace')
    except urllib.error.HTTPError as error:
        try:
            raw_body = error.read().decode('utf-8', 'replace')
        except Exception:
            raw_body = str(error)
        return error.code, sanitize_secret_text(raw_body, all_secrets)
    except urllib.error.URLError as error:
        reason = error.reason if isinstance(error.reason, BaseException) else error
        safe_reason = format_sanitized_exception(reason, all_secrets)
        raise urllib.error.URLError(safe_reason) from None
    except (TimeoutError, OSError) as error:
        safe_msg = format_sanitized_exception(error, all_secrets)
        raise OSError(safe_msg) from None


def encode_multipart(fields, files):
    boundary = '----dotisle-' + uuid.uuid4().hex
    body = b''
    for key, value in fields.items():
        body += ('--%s\r\nContent-Disposition: form-data; name="%s"\r\n\r\n%s\r\n'
                 % (boundary, key, value)).encode('utf-8')
    for field, filename, content in files:
        body += ('--%s\r\nContent-Disposition: form-data; name="%s"; filename="%s"\r\n'
                 'Content-Type: application/octet-stream\r\n\r\n'
                 % (boundary, field, filename)).encode('utf-8')
        body += content + b'\r\n'
    body += ('--%s--\r\n' % boundary).encode('utf-8')
    return body, 'multipart/form-data; boundary=%s' % boundary


def parse_remote_tag_output(output, tag):
    """Return the commit SHA of `tag` from `git ls-remote --tags` output.

    An annotated tag is listed twice: the tag object under refs/tags/<tag>
    and its peeled commit under refs/tags/<tag>^{}. Prefer the peeled commit
    so comparisons use commits even when one side is a lightweight tag.
    """
    plain = ''
    peeled = ''
    plain_ref = 'refs/tags/%s' % tag
    peeled_ref = plain_ref + '^{}'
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


def remote_tag_sha(source, tag, token, repo_root):
    url = git_push_url(source)
    print('  git ls-remote %s refs/tags/%s' % (mask_url(url, (token,)), tag))
    remote = subprocess.run(['git', 'ls-remote', '--tags', url,
                             'refs/tags/%s' % tag, 'refs/tags/%s^{}' % tag],
                            cwd=str(repo_root), capture_output=True, text=True,
                            encoding='utf-8', errors='replace',
                            env=git_auth_env(source, token))
    if remote.returncode != 0:
        return None, False
    return parse_remote_tag_output(remote.stdout, tag), True


def _format_duration(seconds):
    if seconds < 60:
        return '%d seconds' % seconds
    if seconds % 60 == 0:
        return '%d minutes' % (seconds // 60)
    return '%d seconds' % seconds


def wait_for_tag_sync(source, tag, token, repo_root):
    timeout_seconds = tag_sync_timeout()
    deadline = time.monotonic() + timeout_seconds
    duration_text = _format_duration(timeout_seconds)
    print('  waiting up to %s for %s to mirror tag %s'
          % (duration_text, source['host'], tag))
    while True:
        remote_sha, reachable = remote_tag_sha(source, tag, token, repo_root)
        if reachable and remote_sha:
            return remote_sha
        if time.monotonic() >= deadline:
            raise ValueError('Tag %s did not appear on %s after %s; the mirror '
                             'repository may still be syncing. Re-run this workflow once '
                             'the mirror catches up.'
                             % (tag, source['host'], duration_text))
        print('  tag %s is not mirrored yet; checking again in %d seconds'
              % (tag, TAG_SYNC_POLL_SECONDS))
        time.sleep(TAG_SYNC_POLL_SECONDS)


def ensure_tag(channel, source, tag, token, repo_root):
    url = git_push_url(source)
    git_secrets = (token, git_basic_credentials(source, token)) if token else ()
    remote_sha, reachable = remote_tag_sha(source, tag, token, repo_root)
    if not reachable:
        print('  warning: cannot reach %s (read-only?); continuing' % source['host'])
        return
    local = subprocess.run(['git', 'rev-parse', '%s^{}' % tag],
                           cwd=str(repo_root), capture_output=True, text=True,
                           encoding='utf-8', errors='replace')
    local_sha = local.stdout.strip() if local.returncode == 0 else ''
    if remote_sha:
        if local_sha and local_sha != remote_sha:
            raise ValueError('Remote tag %s points to %s but local tag is %s'
                             % (tag, remote_sha, local_sha))
        print('  tag %s already exists' % tag)
        return
    push = subprocess.run(['git', 'push', url, 'refs/tags/%s' % tag],
                          cwd=str(repo_root), capture_output=True, text=True,
                          encoding='utf-8', errors='replace',
                          env=git_auth_env(source, token))
    if push.returncode == 0:
        print('  pushed tag %s' % tag)
        return
    safe_stderr = sanitize_secret_text(push.stderr.strip(), git_secrets)[:500]
    print('  warning: tag push was rejected: %s' % safe_stderr)
    if channel != 'gitcode':
        print('  warning: relying on the release API')
        return
    remote_sha = wait_for_tag_sync(source, tag, token, repo_root)
    if local_sha and local_sha != remote_sha:
        raise ValueError('Remote tag %s points to %s but local tag is %s'
                         % (tag, remote_sha, local_sha))
    print('  mirrored tag %s is now visible' % tag)


def _parse_json_response(body, context, expected_types, secrets=()):
    try:
        parsed = json.loads(body)
    except ValueError:
        safe_body = sanitize_secret_text(body, secrets)[:500]
        raise ValueError('%s returned invalid JSON: %s' % (context, safe_body)) from None
    if not isinstance(parsed, expected_types):
        safe_body = sanitize_secret_text(body, secrets)[:500]
        raise ValueError('%s returned unexpected JSON payload: %s' % (context, safe_body))
    return parsed


def find_release(source, version, token):
    url = release_lookup_url(source, version)
    headers = api_auth_headers(token, source=source)
    status, body = http_request(url, headers=headers)
    if status == 404:
        return None
    if status != 200:
        safe_body = sanitize_secret_text(body, (token,))[:500]
        raise ValueError('Release lookup failed: HTTP %d: %s' % (status, safe_body))
    return _parse_json_response(body, 'Release lookup', (dict,), secrets=(token,))


def create_release(source, version, notes_text, token):
    payload = build_release_payload(version, notes_text)
    data = urllib.parse.urlencode(payload).encode('utf-8')
    headers = {'Content-Type': 'application/x-www-form-urlencoded'}
    headers.update(api_auth_headers(token, source=source))
    status, body = http_request(api_base_url(source) + '/releases', method='POST', data=data,
                                headers=headers)
    if status not in (200, 201):
        safe_body = sanitize_secret_text(body, (token,))[:500]
        raise ValueError('Release creation failed: HTTP %d: %s' % (status, safe_body))
    return _parse_json_response(body, 'Release creation', (dict,), secrets=(token,))


def update_release_body(source, release, notes_text, token):
    release_id = release.get('id')
    if release_id is None:
        print('  warning: release id missing; skipping notes update')
        return
    data = urllib.parse.urlencode({'body': notes_text}).encode('utf-8')
    headers = {'Content-Type': 'application/x-www-form-urlencoded'}
    headers.update(api_auth_headers(token, source=source))
    status, body = http_request(api_base_url(source) + '/releases/%s' % release_id, method='PATCH',
                                data=data,
                                headers=headers)
    if status not in (200, 201):
        print('  warning: release notes update not supported (HTTP %d); keeping existing body' % status)


def list_attachment_names(source, release_id, token):
    url = '%s/releases/%s/attach_files' % (api_base_url(source), release_id)
    headers = api_auth_headers(token, source=source)
    status, body = http_request(url, headers=headers)
    if status != 200:
        safe_body = sanitize_secret_text(body, (token,))[:500]
        raise ValueError('Attachment listing failed: HTTP %d: %s' % (status, safe_body))
    data = _parse_json_response(body, 'Attachment listing', (list, dict), secrets=(token,))
    if isinstance(data, dict):
        data = data.get('files') or data.get('attach_files') or []
        if not isinstance(data, list):
            safe_body = sanitize_secret_text(body, (token,))[:500]
            raise ValueError('Attachment listing returned unexpected files field: %s' % safe_body)
    return [item.get('name', '') for item in data if isinstance(item, dict)]


def upload_asset(channel, source, release_id, asset, token):
    body, content_type = encode_multipart({}, [('file', asset.name, asset.read_bytes())])
    url = '%s/releases/%s/attach_files' % (api_base_url(source), release_id)
    headers = {'Content-Type': content_type}
    headers.update(api_auth_headers(token, source=source, channel=channel))
    failure = ''
    for attempt in range(1, UPLOAD_ATTEMPTS + 1):
        print('  第 %d 次上传 %s 到 %s' % (attempt, asset.name, channel))
        try:
            status, response = http_request(url, method='POST', data=body, headers=headers)
        except (urllib.error.URLError, TimeoutError, OSError) as error:
            failure = 'network error: %s' % format_sanitized_exception(error, (token,))
        else:
            if status in (200, 201):
                print('  uploaded %s' % asset.name)
                return
            safe_response = sanitize_secret_text(response, (token,))[:500]
            failure = 'HTTP %d: %s' % (status, safe_response)
            if status < 500:
                raise ValueError('Asset upload failed: %s' % failure)
        if attempt < UPLOAD_ATTEMPTS:
            delay = UPLOAD_BACKOFF_SECONDS[attempt - 1]
            print('  upload of %s failed (%s); retrying in %d seconds'
                  % (asset.name, failure, delay))
            time.sleep(delay)
    raise ValueError('Asset upload failed after %d attempts (%s): %s'
                     % (UPLOAD_ATTEMPTS, asset.name, failure))


def gitcode_attachments(release):
    assets = release.get('assets') or []
    return [item for item in assets if isinstance(item, dict) and item.get('type', 'attach') == 'attach' and item.get('name')]


def gitcode_attachment_names(release):
    return [item.get('name', '') for item in gitcode_attachments(release)]


def delete_gitcode_attachment(source, tag, attach_id, name, token):
    url = '%s/releases/%s/attach_files/%s' % (
        api_base_url(source), urllib.parse.quote(tag, safe=''), attach_id)
    headers = api_auth_headers(token, source=source, channel='gitcode')
    status, body = http_request(url, method='DELETE', headers=headers)
    if status not in (200, 204, 404):
        safe_body = sanitize_secret_text(body, (token,))[:200]
        print('  warning: delete gitcode attachment %s (%s) returned HTTP %d: %s' % (name, attach_id, status, safe_body))
    else:
        print('  deleted old gitcode attachment %s (id=%s)' % (name, attach_id))


def upload_asset_gitcode(source, tag, asset, token):
    q = urllib.parse.urlencode({'file_name': asset.name})
    meta_url = '%s/releases/%s/upload_url?%s' % (
        api_base_url(source), urllib.parse.quote(tag, safe=''), q)
    meta_headers = api_auth_headers(token, source=source, channel='gitcode')
    raw = asset.read_bytes()
    failure = ''
    for attempt in range(1, UPLOAD_ATTEMPTS + 1):
        print('  第 %d 次上传 %s 到 gitcode' % (attempt, asset.name))
        try:
            status, body = http_request(meta_url, headers=meta_headers)
            if status != 200:
                safe_body = sanitize_secret_text(body, (token,))[:400]
                failure = 'upload_url HTTP %d: %s' % (status, safe_body)
                if status < 500:
                    raise ValueError('upload_url failed: HTTP %d: %s' % (status, safe_body))
            else:
                info = _parse_json_response(body, 'upload_url', (dict,), secrets=(token,))
                put_url = info.get('url') or info.get('upload_url')
                if not isinstance(put_url, str) or not put_url.startswith(('http://', 'https://')):
                    safe_body = sanitize_secret_text(body, (token,))[:400]
                    raise ValueError('upload_url response missing valid http(s) url: %s' % safe_body)
                raw_headers = info.get('headers')
                if raw_headers is not None and not isinstance(raw_headers, dict):
                    raise ValueError('upload_url response has invalid headers field')
                put_headers = dict(raw_headers or {})
                put_headers.setdefault('Content-Type', 'application/octet-stream')
                put_status, put_body = http_request(
                    put_url, method='PUT', data=raw, headers=put_headers, secrets=(token,))
                if put_status in (200, 201, 204):
                    print('  uploaded %s' % asset.name)
                    return
                safe_put_body = sanitize_secret_text(put_body, (token,))[:400]
                failure = 'PUT HTTP %d: %s' % (put_status, safe_put_body)
                if put_status < 500:
                    raise ValueError('GitCode asset PUT failed: %s' % failure)
        except (urllib.error.URLError, TimeoutError, OSError) as error:
            failure = 'network error: %s' % format_sanitized_exception(error, (token,))
        if attempt < UPLOAD_ATTEMPTS:
            delay = UPLOAD_BACKOFF_SECONDS[attempt - 1]
            print('  upload of %s failed (%s); retrying in %d seconds' % (asset.name, failure, delay))
            time.sleep(delay)
    raise ValueError('GitCode asset upload failed after %d attempts (%s): %s' % (UPLOAD_ATTEMPTS, asset.name, failure))


def delete_release(channel, source, release, tag, token):
    if channel == 'gitcode' and release.get('id') is None:
        url = '%s/releases/%s' % (api_base_url(source), urllib.parse.quote(tag, safe=''))
    else:
        url = '%s/releases/%s' % (api_base_url(source), release.get('id'))
    headers = api_auth_headers(token, source=source, channel=channel)
    status, body = http_request(url, method='DELETE', headers=headers)
    if status not in (200, 204, 404):
        safe_body = sanitize_secret_text(body, (token,))[:400]
        raise ValueError('Release deletion failed: HTTP %d: %s' % (status, safe_body))
    print('  deleted existing release for replacement (%s)' % tag)


def run_channel(channel, source, token, version, notes_text, assets, repo_root, replace=False):
    tag = 'v%s' % version
    print('[%s] publishing %s to %s/%s' % (channel, tag, source['host'], source['owner']))
    ensure_tag(channel, source, tag, token, repo_root)
    release = find_release(source, version, token)
    if release is not None and replace and channel != 'gitcode':
        delete_release(channel, source, release, tag, token)
        release = None
    if release is None:
        release = create_release(source, version, notes_text, token)
        print('  created release id=%s' % release.get('id'))
    else:
        print('  release already exists id=%s' % release.get('id'))
        update_release_body(source, release, notes_text, token)
    if channel == 'gitcode' and release.get('id') is None:
        existing_map = {item.get('name', ''): item for item in gitcode_attachments(release)}
        for asset in assets:
            old = existing_map.get(asset.name)
            if old is not None:
                local_digest = 'sha256:%s' % hashlib.sha256(asset.read_bytes()).hexdigest()
                if old.get('digest') == local_digest:
                    print('  asset already up-to-date: %s' % asset.name)
                    continue
                if not replace:
                    print('  asset already attached: %s' % asset.name)
                    continue
                if old.get('id') is not None:
                    delete_gitcode_attachment(source, tag, old['id'], asset.name, token)
            upload_asset_gitcode(source, tag, asset, token)
        refreshed = find_release(source, version, token) or {}
        names = gitcode_attachment_names(refreshed)
        missing = [asset.name for asset in assets if asset.name not in names]
        if missing:
            raise ValueError('Attachments missing after upload: %s' % ', '.join(missing))
        print('  verified attachments: %s' % ', '.join(asset.name for asset in assets))
        return
    release_id = release.get('id')
    if release_id is None:
        raise ValueError('Release response has no id')
    names = list_attachment_names(source, release_id, token)
    for asset in assets:
        if asset.name in names:
            print('  asset already attached: %s' % asset.name)
            continue
        upload_asset(channel, source, release_id, asset, token)
    names = list_attachment_names(source, release_id, token)
    missing = [asset.name for asset in assets if asset.name not in names]
    if missing:
        raise ValueError('Attachments missing after upload: %s' % ', '.join(missing))
    print('  verified attachments: %s' % ', '.join(asset.name for asset in assets))


def build_retry_command(version, assets_dir, notes_file, failed_channels, replace=False):
    parts = [
        'python', 'build/publish_release_channels.py',
        '--version', version,
        '--assets-dir', str(assets_dir),
        '--notes-file', str(notes_file),
        '--channels', ','.join(failed_channels),
    ]
    if replace:
        parts.append('--replace')
    return ' '.join(parts)


def format_mirror_summary(version, results, assets_dir, notes_file, replace=False):
    succeeded = [item['channel'] for item in results if item['status'] == 'SUCCEEDED']
    failed = [item for item in results if item['status'] != 'SUCCEEDED']
    if not failed:
        overall = 'ALL_SUCCEEDED'
    elif succeeded:
        overall = 'PARTIAL_FAILURE'
    else:
        overall = 'ALL_FAILED'
    lines = [
        '### Mirror Publish Summary (v%s)' % version,
        '',
        '- Overall status: `%s` (succeeded: %d, failed: %d)' % (overall, len(succeeded), len(failed)),
    ]
    for item in results:
        if item['status'] == 'SUCCEEDED':
            lines.append('- `%s`: SUCCEEDED' % item['channel'])
        else:
            lines.append('- `%s`: FAILED — %s' % (item['channel'], item['error']))
    if failed:
        failed_names = [item['channel'] for item in failed]
        retry_cmd = build_retry_command(version, assets_dir, notes_file, failed_names, replace=replace)
        lines.extend([
            '',
            'Retry failed mirror channel(s) without rebuilding binaries:',
            '```bash',
            retry_cmd,
            '```',
        ])
    return overall, '\n'.join(lines) + '\n'


def write_step_summary(markdown_text):
    summary_path = os.environ.get('GITHUB_STEP_SUMMARY', '').strip()
    if not summary_path:
        return
    try:
        with open(summary_path, 'a', encoding='utf-8', newline='\n') as handle:
            handle.write('\n' + markdown_text)
    except OSError as error:
        print('  warning: failed to write GITHUB_STEP_SUMMARY: %s' % error)


def publish(version, assets_dir, notes_file, sources_path, repo_root,
            replace=False, channels=CHANNELS, allow_mirror_failure=False):
    verify_version(version)
    request_timeout()
    tag_sync_timeout()
    archive, checksum, digest = verify_checksum(assets_dir, version)
    print('Archive: %s (%d bytes)' % (archive.name, archive.stat().st_size))
    print('SHA256: %s' % digest)
    if notes_file is None or not notes_file.is_file():
        raise ValueError('Release notes file is missing: %s' % notes_file)
    notes_text = notes_file.read_text(encoding='utf-8')
    sources = load_sources(sources_path)
    selected = tuple(c for c in channels if c in CHANNELS)
    if not selected:
        raise ValueError('No valid channels selected')
    tokens = {}
    missing = []
    for channel in selected:
        value = os.environ.get(TOKEN_ENVIRON[channel], '')
        if value:
            tokens[channel] = value
        else:
            missing.append(TOKEN_ENVIRON[channel])
    if missing and not allow_mirror_failure:
        raise ValueError('Missing tokens: %s (set them in the repository secrets)'
                         % ', '.join(missing))
    all_secrets = tuple(tokens.values())
    results = []
    failed = []
    for channel in selected:
        if channel not in tokens:
            reason = 'Missing token: %s' % TOKEN_ENVIRON[channel]
            print('[%s] FAILED: %s' % (channel, reason))
            results.append({'channel': channel, 'status': 'FAILED', 'error': reason})
            failed.append(channel)
            continue
        try:
            run_channel(channel, sources[channel], tokens[channel], version, notes_text,
                        (archive, checksum), repo_root, replace=replace)
        except Exception as error:
            safe_error = format_sanitized_exception(error, all_secrets)
            print('[%s] FAILED: %s' % (channel, safe_error))
            results.append({'channel': channel, 'status': 'FAILED', 'error': safe_error})
            failed.append(channel)
        else:
            results.append({'channel': channel, 'status': 'SUCCEEDED', 'error': ''})
    overall, summary_md = format_mirror_summary(version, results, assets_dir, notes_file, replace=replace)
    write_step_summary(summary_md)
    if failed:
        print(summary_md, end='')
        if allow_mirror_failure:
            print('Mirror publish finished with %s (failed channels: %s); continuing because --allow-mirror-failure is enabled'
                  % (overall, ', '.join(failed)))
            return 0
        raise ValueError('Channel publish failed (%s): %s' % (overall, ', '.join(failed)))
    print('All channels verified for %s' % version)
    return 0


def dry_run(version, assets_dir, notes_file, sources_path):
    verify_version(version)
    print('Dry-run: publish release channels for %s' % version)
    print('  http timeout: %ds (DOTISLE_PUBLISH_TIMEOUT)' % request_timeout())
    print('  tag sync timeout: %ds (%s)' % (tag_sync_timeout(), TAG_SYNC_TIMEOUT_ENV))
    archive, checksum, digest = verify_checksum(assets_dir, version)
    print('  archive: %s (%d bytes)' % (archive.name, archive.stat().st_size))
    print('  checksum: %s' % checksum.name)
    print('  sha256: %s' % digest)
    if notes_file is not None and notes_file.is_file():
        print('  notes: %s (%d bytes)' % (notes_file, notes_file.stat().st_size))
    else:
        print('  notes: missing (%s); publish mode will fail' % notes_file)
    sources = load_sources(sources_path)
    for channel in CHANNELS:
        source = sources[channel]
        token = os.environ.get(TOKEN_ENVIRON[channel], '')
        print('[%s] %s/%s on %s' % (channel, source['owner'], source['repo'], source['host']))
        print('  tag: v%s' % version)
        print('  lookup: GET %s' % release_lookup_url(source, version))
        print('  create: POST %s/releases' % api_base_url(source))
        print('  upload: POST %s/releases/{id}/attach_files' % api_base_url(source))
        print('  token: %s (present=%s)' % (TOKEN_ENVIRON[channel], bool(token)))
        print('  assets: %s, %s' % (archive.name, checksum.name))
    print('Dry-run complete; no network requests were made')
    return 0


def main(argv=None):
    configure_utf8_io()
    parser = argparse.ArgumentParser(description='Publish release to Gitee and GitCode mirrors.')
    parser.add_argument('--version', required=True)
    parser.add_argument('--assets-dir', type=Path, required=True)
    parser.add_argument('--notes-file', type=Path)
    parser.add_argument('--sources', type=Path)
    parser.add_argument('--dry-run', action='store_true')
    parser.add_argument('--replace', action='store_true')
    parser.add_argument('--channels', default='gitee,gitcode')
    parser.add_argument(
        '--allow-mirror-failure',
        action='store_true',
        help='Report mirror failures honestly without returning a non-zero exit code.',
    )
    args = parser.parse_args(argv)
    root = Path(__file__).resolve().parents[1]
    sources_path = args.sources or root / 'Assets/UpdateSources.json'
    try:
        if args.dry_run:
            return dry_run(args.version, args.assets_dir, args.notes_file, sources_path)
        ch = tuple(c.strip() for c in args.channels.split(',') if c.strip())
        return publish(
            args.version,
            args.assets_dir,
            args.notes_file,
            sources_path,
            root,
            replace=args.replace,
            channels=ch,
            allow_mirror_failure=args.allow_mirror_failure,
        )
    except Exception as error:
        print('Error: %s' % format_sanitized_exception(error, active_env_secrets()))
        return 1


if __name__ == '__main__':
    raise SystemExit(main())