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


def git_push_url(source, token):
    return 'https://%s:%s@%s/%s/%s.git' % (
        source['owner'],
        urllib.parse.quote(token, safe=''),
        source['host'],
        source['owner'],
        source['repo'],
    )


def mask_url(url):
    return re.sub(r'//[^@/]+@', '//***@', url)


def verify_version(version):
    if not re.fullmatch(r'\d+\.\d+\.\d+(?:-rc[1-9]\d*)?', version):
        raise ValueError('Invalid version: %s' % version)


def collect_assets(assets_dir, version):
    if not assets_dir.is_dir():
        raise ValueError('Assets directory does not exist: %s' % assets_dir)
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
            'Expected exactly one archive for %s in %s, found: %s' % (version, assets_dir, [p.name for p in archives])
        )
    if len(checksums) != 1:
        raise ValueError(
            'Expected exactly one SHA256 checksum for %s in %s, found: %s'
            % (version, assets_dir, [p.name for p in checksums])
        )
    return archives[0], checksums[0]


def verify_checksum(assets_dir, version):
    archive, checksum = collect_assets(assets_dir, version)
    match = re.search(r'^([0-9a-f]{64})\s+(\S+)', checksum.read_text(encoding='utf-8'), re.M)
    if not match:
        raise ValueError('Invalid checksum file: %s' % checksum)
    digest = hashlib.sha256(archive.read_bytes()).hexdigest()
    if digest != match.group(1):
        raise ValueError(
            'Checksum mismatch: %s declares %s but %s is %s' % (checksum.name, match.group(1), archive.name, digest)
        )
    if match.group(2) != archive.name:
        raise ValueError('Checksum file %s names %s but archive is %s' % (checksum.name, match.group(2), archive.name))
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


def request_timeout():
    raw = os.environ.get('DOTISLE_PUBLISH_TIMEOUT', '').strip()
    if not raw:
        return DEFAULT_TIMEOUT_SECONDS
    try:
        value = int(raw)
    except ValueError:
        raise ValueError('Invalid DOTISLE_PUBLISH_TIMEOUT: %s' % raw)
    if value <= 0:
        raise ValueError('DOTISLE_PUBLISH_TIMEOUT must be positive: %s' % raw)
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
        body += ('--%s\r\nContent-Disposition: form-data; name="%s"\r\n\r\n%s\r\n' % (boundary, key, value)).encode(
            'utf-8'
        )
    for field, filename, content in files:
        body += (
            '--%s\r\nContent-Disposition: form-data; name="%s"; filename="%s"\r\n'
            'Content-Type: application/octet-stream\r\n\r\n' % (boundary, field, filename)
        ).encode('utf-8')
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
    url = git_push_url(source, token)
    print('  git ls-remote %s refs/tags/%s' % (mask_url(url), tag))
    remote = subprocess.run(
        ['git', 'ls-remote', '--tags', url, 'refs/tags/%s' % tag, 'refs/tags/%s^{}' % tag],
        cwd=str(repo_root),
        capture_output=True,
        text=True,
    )
    if remote.returncode != 0:
        return None, False
    return parse_remote_tag_output(remote.stdout, tag), True


def wait_for_tag_sync(source, tag, token, repo_root):
    deadline = time.monotonic() + TAG_SYNC_TIMEOUT_SECONDS
    print('  waiting up to %d minutes for %s to mirror tag %s' % (TAG_SYNC_TIMEOUT_SECONDS // 60, source['host'], tag))
    while True:
        remote_sha, reachable = remote_tag_sha(source, tag, token, repo_root)
        if reachable and remote_sha:
            return remote_sha
        if time.monotonic() >= deadline:
            raise ValueError(
                'Tag %s did not appear on %s after %d minutes; the mirror '
                'repository may still be syncing. Re-run this workflow once '
                'the mirror catches up.' % (tag, source['host'], TAG_SYNC_TIMEOUT_SECONDS // 60)
            )
        print('  tag %s is not mirrored yet; checking again in %d seconds' % (tag, TAG_SYNC_POLL_SECONDS))
        time.sleep(TAG_SYNC_POLL_SECONDS)


def ensure_tag(channel, source, tag, token, repo_root):
    url = git_push_url(source, token)
    remote_sha, reachable = remote_tag_sha(source, tag, token, repo_root)
    if not reachable:
        print('  warning: cannot reach %s (read-only?); continuing' % source['host'])
        return
    local = subprocess.run(['git', 'rev-parse', '%s^{}' % tag], cwd=str(repo_root), capture_output=True, text=True)
    local_sha = local.stdout.strip() if local.returncode == 0 else ''
    if remote_sha:
        if local_sha and local_sha != remote_sha:
            raise ValueError('Remote tag %s points to %s but local tag is %s' % (tag, remote_sha, local_sha))
        print('  tag %s already exists' % tag)
        return
    push = subprocess.run(
        ['git', 'push', url, 'refs/tags/%s' % tag], cwd=str(repo_root), capture_output=True, text=True
    )
    if push.returncode == 0:
        print('  pushed tag %s' % tag)
        return
    print('  warning: tag push was rejected: %s' % push.stderr.strip()[:500])
    if channel != 'gitcode':
        print('  warning: relying on the release API')
        return
    remote_sha = wait_for_tag_sync(source, tag, token, repo_root)
    if local_sha and local_sha != remote_sha:
        raise ValueError('Remote tag %s points to %s but local tag is %s' % (tag, remote_sha, local_sha))
    print('  mirrored tag %s is now visible' % tag)


def find_release(source, version, token):
    url = '%s?access_token=%s' % (release_lookup_url(source, version), urllib.parse.quote(token, safe=''))
    status, body = http_request(url)
    if status == 404:
        return None
    if status != 200:
        raise ValueError('Release lookup failed: HTTP %d: %s' % (status, body[:500]))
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
        raise ValueError('Release creation failed: HTTP %d: %s' % (status, body[:500]))
    return json.loads(body)


def update_release_body(source, release, notes_text, token):
    release_id = release.get('id')
    if release_id is None:
        print('  warning: release id missing; skipping notes update')
        return
    data = urllib.parse.urlencode({'body': notes_text, 'access_token': token}).encode('utf-8')
    status, body = http_request(
        api_base_url(source) + '/releases/%s' % release_id,
        method='PATCH',
        data=data,
        headers={'Content-Type': 'application/x-www-form-urlencoded'},
    )
    if status not in (200, 201):
        print('  warning: release notes update not supported (HTTP %d); keeping existing body' % status)


def list_attachment_names(source, release_id, token):
    url = '%s/releases/%s/attach_files?access_token=%s' % (
        api_base_url(source),
        release_id,
        urllib.parse.quote(token, safe=''),
    )
    status, body = http_request(url)
    if status != 200:
        raise ValueError('Attachment listing failed: HTTP %d: %s' % (status, body[:500]))
    data = json.loads(body)
    if isinstance(data, dict):
        data = data.get('files') or data.get('attach_files') or []
    return [item.get('name', '') for item in data]


def upload_asset(channel, source, release_id, asset, token):
    body, content_type = encode_multipart({'access_token': token}, [('file', asset.name, asset.read_bytes())])
    url = '%s/releases/%s/attach_files' % (api_base_url(source), release_id)
    headers = {'Content-Type': content_type}
    failure = ''
    for attempt in range(1, UPLOAD_ATTEMPTS + 1):
        print('  第 %d 次上传 %s 到 %s' % (attempt, asset.name, channel))
        try:
            status, response = http_request(url, method='POST', data=body, headers=headers)
        except (urllib.error.URLError, TimeoutError, OSError) as error:
            failure = 'network error: %s' % error
        else:
            if status in (200, 201):
                print('  uploaded %s' % asset.name)
                return
            failure = 'HTTP %d: %s' % (status, response[:500])
            if status < 500:
                raise ValueError('Asset upload failed: %s' % failure)
        if attempt < UPLOAD_ATTEMPTS:
            delay = UPLOAD_BACKOFF_SECONDS[attempt - 1]
            print('  upload of %s failed (%s); retrying in %d seconds' % (asset.name, failure, delay))
            time.sleep(delay)
    raise ValueError('Asset upload failed after %d attempts (%s): %s' % (UPLOAD_ATTEMPTS, asset.name, failure))


def gitcode_attachments(release):
    assets = release.get('assets') or []
    return [item for item in assets if item.get('type', 'attach') == 'attach' and item.get('name')]


def gitcode_attachment_names(release):
    return [item.get('name', '') for item in gitcode_attachments(release)]


def delete_gitcode_attachment(source, tag, attach_id, name, token):
    url = '%s/releases/%s/attach_files/%s?access_token=%s' % (
        api_base_url(source),
        urllib.parse.quote(tag, safe=''),
        attach_id,
        urllib.parse.quote(token, safe=''),
    )
    status, body = http_request(url, method='DELETE')
    if status not in (200, 204, 404):
        print(
            '  warning: delete gitcode attachment %s (%s) returned HTTP %d: %s' % (name, attach_id, status, body[:200])
        )
    else:
        print('  deleted old gitcode attachment %s (id=%s)' % (name, attach_id))


def upload_asset_gitcode(source, tag, asset, token):
    q = urllib.parse.urlencode({'file_name': asset.name, 'access_token': token})
    meta_url = '%s/releases/%s/upload_url?%s' % (api_base_url(source), urllib.parse.quote(tag, safe=''), q)
    raw = asset.read_bytes()
    failure = ''
    for attempt in range(1, UPLOAD_ATTEMPTS + 1):
        print('  第 %d 次上传 %s 到 gitcode' % (attempt, asset.name))
        try:
            status, body = http_request(meta_url)
            if status != 200:
                raise ValueError('upload_url failed: HTTP %d: %s' % (status, body[:400]))
            info = json.loads(body)
            put_url = info.get('url') or info.get('upload_url')
            if not put_url:
                raise ValueError('upload_url response missing url: %s' % body[:400])
            put_headers = dict(info.get('headers') or {})
            put_headers.setdefault('Content-Type', 'application/octet-stream')
            put_status, put_body = http_request(put_url, method='PUT', data=raw, headers=put_headers)
            if put_status in (200, 201, 204):
                print('  uploaded %s' % asset.name)
                return
            failure = 'PUT HTTP %d: %s' % (put_status, put_body[:400])
            if put_status < 500:
                raise ValueError('GitCode asset PUT failed: %s' % failure)
        except (urllib.error.URLError, TimeoutError, OSError) as error:
            failure = 'network error: %s' % error
        if attempt < UPLOAD_ATTEMPTS:
            delay = UPLOAD_BACKOFF_SECONDS[attempt - 1]
            print('  upload of %s failed (%s); retrying in %d seconds' % (asset.name, failure, delay))
            time.sleep(delay)
    raise ValueError('GitCode asset upload failed after %d attempts (%s): %s' % (UPLOAD_ATTEMPTS, asset.name, failure))


def delete_release(channel, source, release, tag, token):
    if channel == 'gitcode' and release.get('id') is None:
        url = '%s/releases/%s?access_token=%s' % (
            api_base_url(source),
            urllib.parse.quote(tag, safe=''),
            urllib.parse.quote(token, safe=''),
        )
    else:
        url = '%s/releases/%s?access_token=%s' % (
            api_base_url(source),
            release.get('id'),
            urllib.parse.quote(token, safe=''),
        )
    status, body = http_request(url, method='DELETE')
    if status not in (200, 204, 404):
        raise ValueError('Release deletion failed: HTTP %d: %s' % (status, body[:400]))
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


def mirror_upload_assets(archive, checksum):
    sig = checksum.with_name(checksum.name + '.sig')
    if sig.is_file():
        return (archive, checksum, sig)
    return (archive, checksum)


def publish(version, assets_dir, notes_file, sources_path, repo_root, replace=False, channels=CHANNELS):
    verify_version(version)
    archive, checksum, digest = verify_checksum(assets_dir, version)
    upload_assets = mirror_upload_assets(archive, checksum)
    print('Archive: %s (%d bytes)' % (archive.name, archive.stat().st_size))
    print('SHA256: %s' % digest)
    if len(upload_assets) == 3:
        print('Signature: %s (%d bytes)' % (upload_assets[2].name, upload_assets[2].stat().st_size))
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
    if missing:
        raise ValueError('Missing tokens: %s (set them in the repository secrets)' % ', '.join(missing))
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
            print('[%s] FAILED: %s' % (channel, error))
            failed.append(channel)
    if failed:
        raise ValueError('Channel publish failed: %s' % ', '.join(failed))
    print('All channels verified for %s' % version)
    return 0


def dry_run(version, assets_dir, notes_file, sources_path):
    verify_version(version)
    print('Dry-run: publish release channels for %s' % version)
    print('  http timeout: %ds (DOTISLE_PUBLISH_TIMEOUT)' % request_timeout())
    archive, checksum, digest = verify_checksum(assets_dir, version)
    upload_assets = mirror_upload_assets(archive, checksum)
    print('  archive: %s (%d bytes)' % (archive.name, archive.stat().st_size))
    print('  checksum: %s' % checksum.name)
    if len(upload_assets) == 3:
        print('  signature: %s' % upload_assets[2].name)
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
        print('  assets: %s' % ', '.join(asset.name for asset in upload_assets))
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
        print('Error: %s' % error)
        return 1


if __name__ == '__main__':
    raise SystemExit(main())
