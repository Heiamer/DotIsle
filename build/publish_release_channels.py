"""Publish a built release to the Gitee and GitCode mirror repositories.

The GitHub side of the release is handled by the workflow with `gh`. This
script takes care of the two mirrors: it makes sure the version tag exists,
creates or updates the release entry, uploads the portable archive and its
SHA256 checksum, and finally verifies that both attachments are in place.

Token values are read from GITEE_TOKEN / GITCODE_TOKEN. Missing tokens in a
real publish run are a hard error before any network call is made.
"""

import argparse
import hashlib
import json
import os
import re
import subprocess
import sys
import time
import urllib.error
import urllib.parse
import urllib.request
import uuid
from pathlib import Path

CHANNELS = ('gitee', 'gitcode')
TOKEN_ENVIRON = {'gitee': 'GITEE_TOKEN', 'gitcode': 'GITCODE_TOKEN'}
RELEASE_NAME = '点屿 DotIsle {version}'
DEFAULT_TIMEOUT_SECONDS = 600
UPLOAD_ATTEMPTS = 3
UPLOAD_BACKOFF_SECONDS = (5, 20, 60)
TAG_SYNC_TIMEOUT_SECONDS = 20 * 60
TAG_SYNC_POLL_SECONDS = 30


def parse_repo_url(url):
    parts = urllib.parse.urlparse(url)
    if parts.scheme not in ('http', 'https') or not parts.netloc:
        raise ValueError(f'Invalid repository URL: {url}')
    path = parts.path.strip('/')
    if path.endswith('.git'):
        path = path[:-4]
    segments = [segment for segment in path.split('/') if segment]
    if len(segments) != 2:
        raise ValueError(f'Invalid repository URL: {url}')
    return {'host': parts.netloc, 'owner': segments[0], 'repo': segments[1], 'url': url}


def load_sources(sources_path):
    data = json.loads(sources_path.read_text(encoding='utf-8'))
    sources = {}
    for channel in CHANNELS:
        key = f'{channel}Repository'
        if key not in data:
            raise ValueError(f'Missing {key} in {sources_path}')
        sources[channel] = parse_repo_url(data[key])
    return sources


def api_base_url(source):
    return f'https://{source["host"]}/api/v5/repos/{source["owner"]}/{source["repo"]}'


def release_lookup_url(source, version):
    return f'{api_base_url(source)}/releases/tags/{urllib.parse.quote(f"v{version}", safe="")}'


def git_push_url(source, token):
    return (
        f'https://{source["owner"]}:{urllib.parse.quote(token, safe="")}'
        f'@{source["host"]}/{source["owner"]}/{source["repo"]}.git'
    )


def mask_url(url):
    return re.sub(r'//[^@/\s]+@', '//***@', url)


def verify_version(version):
    if not re.fullmatch(r'\d+\.\d+\.\d+(?:-rc[1-9]\d*)?', version):
        raise ValueError(f'Invalid version: {version}')


def collect_assets(assets_dir, version):
    if not assets_dir.is_dir():
        raise ValueError(f'Assets directory does not exist: {assets_dir}')
    archives = [
        p
        for p in sorted(assets_dir.iterdir())
        if p.is_file() and version in p.name and p.name.endswith(('.zip', '.7z'))
    ]
    checksums = [
        p
        for p in sorted(assets_dir.iterdir())
        if p.is_file() and version in p.name and p.name.endswith('.txt') and 'SHA256' in p.name
    ]
    if len(archives) != 1:
        raise ValueError(
            f'Expected exactly one archive for {version} in {assets_dir}, found: {[p.name for p in archives]}'
        )
    if len(checksums) != 1:
        raise ValueError(
            f'Expected exactly one SHA256 checksum for {version} in {assets_dir}, found: {[p.name for p in checksums]}'
        )
    return archives[0], checksums[0]


def verify_checksum(assets_dir, version):
    archive, checksum = collect_assets(assets_dir, version)
    match = re.search(r'^([0-9a-f]{64})\s+(\S+)', checksum.read_text(encoding='utf-8'), re.M)
    if not match:
        raise ValueError(f'Invalid checksum file: {checksum}')
    digest = hashlib.sha256(archive.read_bytes()).hexdigest()
    if digest != match.group(1):
        raise ValueError(f'Checksum mismatch: {checksum.name} declares {match.group(1)} but {archive.name} is {digest}')
    if match.group(2) != archive.name:
        raise ValueError(f'Checksum file {checksum.name} names {match.group(2)} but archive is {archive.name}')
    return archive, checksum, digest


def build_release_payload(version, notes_text):
    tag = f'v{version}'
    return {
        'tag_name': tag,
        'name': RELEASE_NAME.format(version=version),
        'body': notes_text,
        'target_commitish': tag,
        'prerelease': 'false',
    }


def request_timeout():
    raw = os.environ.get('DOTISLE_PUBLISH_TIMEOUT', '').strip()
    if not raw:
        return DEFAULT_TIMEOUT_SECONDS
    try:
        value = int(raw)
    except ValueError:
        raise ValueError(f'Invalid DOTISLE_PUBLISH_TIMEOUT: {raw}')
    if value <= 0:
        raise ValueError(f'DOTISLE_PUBLISH_TIMEOUT must be positive: {raw}')
    return value


def http_request(url, method='GET', data=None, headers=None):
    request = urllib.request.Request(url, data=data, method=method)
    for key, value in (headers or {}).items():
        request.add_header(key, value)
    try:
        with urllib.request.urlopen(request, timeout=request_timeout()) as response:
            return response.status, response.read().decode('utf-8', 'replace')
    except urllib.error.HTTPError as error:
        return error.code, error.read().decode('utf-8', 'replace')


def encode_multipart(fields, files):
    boundary = '----dotisle-' + uuid.uuid4().hex
    body = b''
    for key, value in fields.items():
        body += f'--{boundary}\r\nContent-Disposition: form-data; name="{key}"\r\n\r\n{value}\r\n'.encode()
    for field, filename, content in files:
        body += (
            f'--{boundary}\r\nContent-Disposition: form-data; name="{field}"; filename="{filename}"\r\n'
            'Content-Type: application/octet-stream\r\n\r\n'
        ).encode()
        body += content + b'\r\n'
    body += f'--{boundary}--\r\n'.encode()
    return body, f'multipart/form-data; boundary={boundary}'


def parse_remote_tag_output(output, tag):
    """Return the commit SHA of `tag` from `git ls-remote --tags` output.

    An annotated tag is listed twice: the tag object under refs/tags/<tag>
    and its peeled commit under refs/tags/<tag>^{}. Prefer the peeled commit
    so comparisons use commits even when one side is a lightweight tag.
    """
    plain = ''
    peeled = ''
    plain_ref = f'refs/tags/{tag}'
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
    url = git_push_url(source, token)
    print(f'  git ls-remote {mask_url(url)} refs/tags/{tag}')
    remote = subprocess.run(
        ['git', 'ls-remote', '--tags', url, f'refs/tags/{tag}', f'refs/tags/{tag}^{{}}'],
        cwd=str(repo_root),
        capture_output=True,
        text=True,
    )
    if remote.returncode != 0:
        return None, False
    return parse_remote_tag_output(remote.stdout, tag), True


def wait_for_tag_sync(source, tag, token, repo_root):
    deadline = time.monotonic() + TAG_SYNC_TIMEOUT_SECONDS
    print(f'  waiting up to {TAG_SYNC_TIMEOUT_SECONDS // 60} minutes for {source["host"]} to mirror tag {tag}')
    while True:
        remote_sha, reachable = remote_tag_sha(source, tag, token, repo_root)
        if reachable and remote_sha:
            return remote_sha
        if time.monotonic() >= deadline:
            raise ValueError(
                f'Tag {tag} did not appear on {source["host"]} after {TAG_SYNC_TIMEOUT_SECONDS // 60} minutes; '
                'the mirror repository may still be syncing. Re-run this workflow once '
                'the mirror catches up.'
            )
        print(f'  tag {tag} is not mirrored yet; checking again in {TAG_SYNC_POLL_SECONDS} seconds')
        time.sleep(TAG_SYNC_POLL_SECONDS)


def ensure_tag(channel, source, tag, token, repo_root):
    url = git_push_url(source, token)
    remote_sha, reachable = remote_tag_sha(source, tag, token, repo_root)
    if not reachable:
        print(f'  warning: cannot reach {source["host"]} (read-only?); continuing')
        return
    local = subprocess.run(['git', 'rev-parse', f'{tag}^{{}}'], cwd=str(repo_root), capture_output=True, text=True)
    local_sha = local.stdout.strip() if local.returncode == 0 else ''
    if remote_sha:
        if local_sha and local_sha != remote_sha:
            raise ValueError(f'Remote tag {tag} points to {remote_sha} but local tag is {local_sha}')
        print(f'  tag {tag} already exists')
        return
    push = subprocess.run(['git', 'push', url, f'refs/tags/{tag}'], cwd=str(repo_root), capture_output=True, text=True)
    if push.returncode == 0:
        print(f'  pushed tag {tag}')
        return
    print(f'  warning: tag push was rejected: {mask_url(push.stderr.strip())[:500]}')
    if channel != 'gitcode':
        print('  warning: relying on the release API')
        return
    remote_sha = wait_for_tag_sync(source, tag, token, repo_root)
    if local_sha and local_sha != remote_sha:
        raise ValueError(f'Remote tag {tag} points to {remote_sha} but local tag is {local_sha}')
    print(f'  mirrored tag {tag} is now visible')


def find_release(source, version, token):
    url = f'{release_lookup_url(source, version)}?access_token={urllib.parse.quote(token, safe="")}'
    status, body = http_request(url)
    if status == 404:
        return None
    if status != 200:
        raise ValueError(f'Release lookup failed: HTTP {status}: {body[:500]}')
    return json.loads(body)


def create_release(source, version, notes_text, token):
    payload = build_release_payload(version, notes_text)
    payload['access_token'] = token
    data = urllib.parse.urlencode(payload).encode('utf-8')
    status, body = http_request(
        api_base_url(source) + '/releases',
        method='POST',
        data=data,
        headers={'Content-Type': 'application/x-www-form-urlencoded'},
    )
    if status not in (200, 201):
        raise ValueError(f'Release creation failed: HTTP {status}: {body[:500]}')
    return json.loads(body)


def update_release_body(source, release, notes_text, token):
    release_id = release.get('id')
    if release_id is None:
        print('  warning: release id missing; skipping notes update')
        return
    data = urllib.parse.urlencode({'body': notes_text, 'access_token': token}).encode('utf-8')
    status, body = http_request(
        f'{api_base_url(source)}/releases/{release_id}',
        method='PATCH',
        data=data,
        headers={'Content-Type': 'application/x-www-form-urlencoded'},
    )
    if status not in (200, 201):
        print(f'  warning: release notes update not supported (HTTP {status}); keeping existing body')


def list_attachment_names(source, release_id, token):
    url = f'{api_base_url(source)}/releases/{release_id}/attach_files?access_token={urllib.parse.quote(token, safe="")}'
    status, body = http_request(url)
    if status != 200:
        raise ValueError(f'Attachment listing failed: HTTP {status}: {body[:500]}')
    data = json.loads(body)
    if isinstance(data, dict):
        data = data.get('files') or data.get('attach_files') or []
    return [item.get('name', '') for item in data]


def upload_asset(channel, source, release_id, asset, token):
    body, content_type = encode_multipart({'access_token': token}, [('file', asset.name, asset.read_bytes())])
    url = f'{api_base_url(source)}/releases/{release_id}/attach_files'
    headers = {'Content-Type': content_type}
    failure = ''
    for attempt in range(1, UPLOAD_ATTEMPTS + 1):
        print(f'  第 {attempt} 次上传 {asset.name} 到 {channel}')
        try:
            status, response = http_request(url, method='POST', data=body, headers=headers)
        except (urllib.error.URLError, TimeoutError, OSError) as error:
            failure = f'network error: {error}'
        else:
            if status in (200, 201):
                print(f'  uploaded {asset.name}')
                return
            failure = f'HTTP {status}: {response[:500]}'
            if status < 500:
                raise ValueError(f'Asset upload failed: {failure}')
        if attempt < UPLOAD_ATTEMPTS:
            delay = UPLOAD_BACKOFF_SECONDS[attempt - 1]
            print(f'  upload of {asset.name} failed ({failure}); retrying in {delay} seconds')
            time.sleep(delay)
    raise ValueError(f'Asset upload failed after {UPLOAD_ATTEMPTS} attempts ({asset.name}): {failure}')


def gitcode_attachments(release):
    assets = release.get('assets') or []
    return [item for item in assets if item.get('type', 'attach') == 'attach' and item.get('name')]


def gitcode_attachment_names(release):
    return [item.get('name', '') for item in gitcode_attachments(release)]


def delete_gitcode_attachment(source, tag, attach_id, name, token):
    url = (
        f'{api_base_url(source)}/releases/{urllib.parse.quote(tag, safe="")}'
        f'/attach_files/{attach_id}?access_token={urllib.parse.quote(token, safe="")}'
    )
    status, body = http_request(url, method='DELETE')
    if status not in (200, 204, 404):
        print(f'  warning: delete gitcode attachment {name} ({attach_id}) returned HTTP {status}: {body[:200]}')
    else:
        print(f'  deleted old gitcode attachment {name} (id={attach_id})')


def upload_asset_gitcode(source, tag, asset, token):
    q = urllib.parse.urlencode({'file_name': asset.name, 'access_token': token})
    meta_url = f'{api_base_url(source)}/releases/{urllib.parse.quote(tag, safe="")}/upload_url?{q}'
    raw = asset.read_bytes()
    failure = ''
    for attempt in range(1, UPLOAD_ATTEMPTS + 1):
        print(f'  第 {attempt} 次上传 {asset.name} 到 gitcode')
        try:
            status, body = http_request(meta_url)
            if status != 200:
                raise ValueError(f'upload_url failed: HTTP {status}: {body[:400]}')
            info = json.loads(body)
            put_url = info.get('url') or info.get('upload_url')
            if not put_url:
                raise ValueError(f'upload_url response missing url: {body[:400]}')
            put_headers = dict(info.get('headers') or {})
            put_headers.setdefault('Content-Type', 'application/octet-stream')
            put_status, put_body = http_request(put_url, method='PUT', data=raw, headers=put_headers)
            if put_status in (200, 201, 204):
                print(f'  uploaded {asset.name}')
                return
            failure = f'PUT HTTP {put_status}: {put_body[:400]}'
            if put_status < 500:
                raise ValueError(f'GitCode asset PUT failed: {failure}')
        except (urllib.error.URLError, TimeoutError, OSError) as error:
            failure = f'network error: {error}'
        if attempt < UPLOAD_ATTEMPTS:
            delay = UPLOAD_BACKOFF_SECONDS[attempt - 1]
            print(f'  upload of {asset.name} failed ({failure}); retrying in {delay} seconds')
            time.sleep(delay)
    raise ValueError(f'GitCode asset upload failed after {UPLOAD_ATTEMPTS} attempts ({asset.name}): {failure}')


def delete_release(channel, source, release, tag, token):
    if channel == 'gitcode' and release.get('id') is None:
        url = (
            f'{api_base_url(source)}/releases/{urllib.parse.quote(tag, safe="")}'
            f'?access_token={urllib.parse.quote(token, safe="")}'
        )
    else:
        url = f'{api_base_url(source)}/releases/{release.get("id")}?access_token={urllib.parse.quote(token, safe="")}'
    status, body = http_request(url, method='DELETE')
    if status not in (200, 204, 404):
        raise ValueError(f'Release deletion failed: HTTP {status}: {body[:400]}')
    print(f'  deleted existing release for replacement ({tag})')


def run_channel(channel, source, token, version, notes_text, assets, repo_root, replace=False):
    tag = f'v{version}'
    print(f'[{channel}] publishing {tag} to {source["host"]}/{source["owner"]}')
    ensure_tag(channel, source, tag, token, repo_root)
    release = find_release(source, version, token)
    if release is not None and replace and channel != 'gitcode':
        delete_release(channel, source, release, tag, token)
        release = None
    if release is None:
        release = create_release(source, version, notes_text, token)
        print(f'  created release id={release.get("id")}')
    else:
        print(f'  release already exists id={release.get("id")}')
        update_release_body(source, release, notes_text, token)
    if channel == 'gitcode' and release.get('id') is None:
        existing_map = {item.get('name', ''): item for item in gitcode_attachments(release)}
        for asset in assets:
            old = existing_map.get(asset.name)
            if old is not None:
                local_digest = f'sha256:{hashlib.sha256(asset.read_bytes()).hexdigest()}'
                if old.get('digest') == local_digest:
                    print(f'  asset already up-to-date: {asset.name}')
                    continue
                if not replace:
                    print(f'  asset already attached: {asset.name}')
                    continue
                if old.get('id') is not None:
                    delete_gitcode_attachment(source, tag, old['id'], asset.name, token)
            upload_asset_gitcode(source, tag, asset, token)
        refreshed = find_release(source, version, token) or {}
        names = gitcode_attachment_names(refreshed)
        missing = [asset.name for asset in assets if asset.name not in names]
        if missing:
            raise ValueError(f'Attachments missing after upload: {", ".join(missing)}')
        print(f'  verified attachments: {", ".join(asset.name for asset in assets)}')
        return
    release_id = release.get('id')
    if release_id is None:
        raise ValueError('Release response has no id')
    names = list_attachment_names(source, release_id, token)
    for asset in assets:
        if asset.name in names:
            print(f'  asset already attached: {asset.name}')
            continue
        upload_asset(channel, source, release_id, asset, token)
    names = list_attachment_names(source, release_id, token)
    missing = [asset.name for asset in assets if asset.name not in names]
    if missing:
        raise ValueError(f'Attachments missing after upload: {", ".join(missing)}')
    print(f'  verified attachments: {", ".join(asset.name for asset in assets)}')


def _load_sign_manifest_module():
    build_dir = str(Path(__file__).resolve().parent)
    if build_dir not in sys.path:
        sys.path.insert(0, build_dir)
    import sign_manifest

    return sign_manifest


def mirror_upload_assets(archive, checksum):
    sig = checksum.with_name(checksum.name + '.sig')
    if not sig.is_file():
        raise ValueError(f'Missing detached signature file: {sig.name}')
    sm = _load_sign_manifest_module()
    try:
        key_id, _ = sm.parse_detached_signature(sig.read_text(encoding='ascii'))
    except Exception as error:
        raise ValueError(f'Invalid detached signature file {sig.name}: {error}') from error
    if key_id == sm.EPHEMERAL_KEY_ID:
        raise ValueError(f'Refusing to upload ephemeral-signed manifest ({sig.name}, key={key_id}) to public mirrors')
    return (archive, checksum, sig)


def publish(version, assets_dir, notes_file, sources_path, repo_root, replace=False, channels=CHANNELS):
    verify_version(version)
    archive, checksum, digest = verify_checksum(assets_dir, version)
    upload_assets = mirror_upload_assets(archive, checksum)
    print(f'Archive: {archive.name} ({archive.stat().st_size} bytes)')
    print(f'SHA256: {digest}')
    if len(upload_assets) == 3:
        print(f'Signature: {upload_assets[2].name} ({upload_assets[2].stat().st_size} bytes)')
    if notes_file is None or not notes_file.is_file():
        raise ValueError(f'Release notes file is missing: {notes_file}')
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
    if missing:
        raise ValueError(f'Missing tokens: {", ".join(missing)} (set them in the repository secrets)')
    failed = []
    for channel in selected:
        try:
            run_channel(
                channel,
                sources[channel],
                tokens[channel],
                version,
                notes_text,
                upload_assets,
                repo_root,
                replace=replace,
            )
        except Exception as error:
            print(f'[{channel}] FAILED: {error}')
            failed.append(channel)
    if failed:
        raise ValueError(f'Channel publish failed: {", ".join(failed)}')
    print(f'All channels verified for {version}')
    return 0


def dry_run(version, assets_dir, notes_file, sources_path):
    verify_version(version)
    print(f'Dry-run: publish release channels for {version}')
    print(f'  http timeout: {request_timeout()}s (DOTISLE_PUBLISH_TIMEOUT)')
    archive, checksum, digest = verify_checksum(assets_dir, version)
    upload_assets = mirror_upload_assets(archive, checksum)
    print(f'  archive: {archive.name} ({archive.stat().st_size} bytes)')
    print(f'  checksum: {checksum.name}')
    if len(upload_assets) == 3:
        print(f'  signature: {upload_assets[2].name}')
    print(f'  sha256: {digest}')
    if notes_file is not None and notes_file.is_file():
        print(f'  notes: {notes_file} ({notes_file.stat().st_size} bytes)')
    else:
        print(f'  notes: missing ({notes_file}); publish mode will fail')
    sources = load_sources(sources_path)
    for channel in CHANNELS:
        source = sources[channel]
        token = os.environ.get(TOKEN_ENVIRON[channel], '')
        print(f'[{channel}] {source["owner"]}/{source["repo"]} on {source["host"]}')
        print(f'  tag: v{version}')
        print(f'  lookup: GET {release_lookup_url(source, version)}')
        print(f'  create: POST {api_base_url(source)}/releases')
        print(f'  upload: POST {api_base_url(source)}/releases/{{id}}/attach_files')
        print(f'  token: {TOKEN_ENVIRON[channel]} (present={bool(token)})')
        print(f'  assets: {", ".join(asset.name for asset in upload_assets)}')
    print('Dry-run complete; no network requests were made')
    return 0


def main(argv=None):
    try:
        sys.stdout.reconfigure(encoding='utf-8', errors='replace')
    except Exception:
        pass
    parser = argparse.ArgumentParser(description='Publish release to Gitee and GitCode mirrors.')
    parser.add_argument('--version', required=True)
    parser.add_argument('--assets-dir', type=Path, required=True)
    parser.add_argument('--notes-file', type=Path)
    parser.add_argument('--sources', type=Path)
    parser.add_argument('--dry-run', action='store_true')
    parser.add_argument('--replace', action='store_true')
    parser.add_argument('--channels', default='gitee,gitcode')
    args = parser.parse_args(argv)
    root = Path(__file__).resolve().parents[1]
    sources_path = args.sources or root / 'Assets/UpdateSources.json'
    try:
        if args.dry_run:
            return dry_run(args.version, args.assets_dir, args.notes_file, sources_path)
        ch = tuple(c.strip() for c in args.channels.split(',') if c.strip())
        return publish(
            args.version, args.assets_dir, args.notes_file, sources_path, root, replace=args.replace, channels=ch
        )
    except Exception as error:
        print(f'Error: {error}')
        return 1


if __name__ == '__main__':
    raise SystemExit(main())
