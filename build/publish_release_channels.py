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
from pathlib import Path
import re
import subprocess
import sys
import urllib.error
import urllib.parse
import urllib.request
import uuid


CHANNELS = ('gitee', 'gitcode')
TOKEN_ENVIRON = {'gitee': 'GITEE_TOKEN', 'gitcode': 'GITCODE_TOKEN'}
RELEASE_NAME = '点屿 DotIsle {version}'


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
        source['owner'], urllib.parse.quote(token, safe=''), source['host'], source['owner'], source['repo'])


def mask_url(url):
    return re.sub(r'//[^@/]+@', '//***@', url)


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


def http_request(url, method='GET', data=None, headers=None):
    request = urllib.request.Request(url, data=data, method=method)
    for key, value in (headers or {}).items():
        request.add_header(key, value)
    try:
        with urllib.request.urlopen(request, timeout=60) as response:
            return response.status, response.read().decode('utf-8', 'replace')
    except urllib.error.HTTPError as error:
        return error.code, error.read().decode('utf-8', 'replace')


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


def ensure_tag(source, tag, token, repo_root):
    url = git_push_url(source, token)
    print('  git ls-remote %s refs/tags/%s' % (mask_url(url), tag))
    remote = subprocess.run(['git', 'ls-remote', '--tags', url, 'refs/tags/%s' % tag],
                            cwd=str(repo_root), capture_output=True, text=True)
    if remote.returncode != 0:
        print('  warning: cannot reach %s (read-only?); continuing' % source['host'])
        return
    local = subprocess.run(['git', 'rev-parse', tag],
                           cwd=str(repo_root), capture_output=True, text=True)
    local_sha = local.stdout.strip() if local.returncode == 0 else ''
    if remote.stdout.strip():
        remote_sha = remote.stdout.split()[0]
        if local_sha and local_sha != remote_sha:
            raise ValueError('Remote tag %s points to %s but local tag is %s'
                             % (tag, remote_sha, local_sha))
        print('  tag %s already exists' % tag)
        return
    push = subprocess.run(['git', 'push', url, 'refs/tags/%s' % tag],
                          cwd=str(repo_root), capture_output=True, text=True)
    if push.returncode != 0:
        print('  warning: tag push failed (read-only?); relying on release API')
        print('  %s' % push.stderr.strip()[:500])


def find_release(source, version, token):
    url = '%s?access_token=%s' % (release_lookup_url(source, version),
                                  urllib.parse.quote(token, safe=''))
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
    status, body = http_request(api_base_url(source) + '/releases', method='POST', data=data,
                                headers={'Content-Type': 'application/x-www-form-urlencoded'})
    if status not in (200, 201):
        raise ValueError('Release creation failed: HTTP %d: %s' % (status, body[:500]))
    return json.loads(body)


def update_release_body(source, release, notes_text, token):
    release_id = release.get('id')
    if release_id is None:
        print('  warning: release id missing; skipping notes update')
        return
    data = urllib.parse.urlencode({'body': notes_text, 'access_token': token}).encode('utf-8')
    status, body = http_request(api_base_url(source) + '/releases/%s' % release_id, method='PATCH',
                                data=data,
                                headers={'Content-Type': 'application/x-www-form-urlencoded'})
    if status not in (200, 201):
        print('  warning: release notes update not supported (HTTP %d); keeping existing body' % status)


def list_attachment_names(source, release_id, token):
    url = '%s/releases/%s/attach_files?access_token=%s' % (
        api_base_url(source), release_id, urllib.parse.quote(token, safe=''))
    status, body = http_request(url)
    if status != 200:
        raise ValueError('Attachment listing failed: HTTP %d: %s' % (status, body[:500]))
    data = json.loads(body)
    if isinstance(data, dict):
        data = data.get('files') or data.get('attach_files') or []
    return [item.get('name', '') for item in data]


def upload_asset(source, release_id, asset, token):
    body, content_type = encode_multipart({'access_token': token},
                                          [('file', asset.name, asset.read_bytes())])
    url = '%s/releases/%s/attach_files' % (api_base_url(source), release_id)
    status, response = http_request(url, method='POST', data=body,
                                    headers={'Content-Type': content_type})
    if status not in (200, 201):
        raise ValueError('Asset upload failed: HTTP %d: %s' % (status, response[:500]))
    print('  uploaded %s' % asset.name)


def run_channel(channel, source, token, version, notes_text, assets, repo_root):
    tag = 'v%s' % version
    print('[%s] publishing %s to %s/%s' % (channel, tag, source['host'], source['owner']))
    ensure_tag(source, tag, token, repo_root)
    release = find_release(source, version, token)
    if release is None:
        release = create_release(source, version, notes_text, token)
        print('  created release id=%s' % release.get('id'))
    else:
        print('  release already exists id=%s' % release.get('id'))
        update_release_body(source, release, notes_text, token)
    release_id = release.get('id')
    if release_id is None:
        raise ValueError('Release response has no id')
    names = list_attachment_names(source, release_id, token)
    for asset in assets:
        if asset.name in names:
            print('  asset already attached: %s' % asset.name)
            continue
        upload_asset(source, release_id, asset, token)
    names = list_attachment_names(source, release_id, token)
    missing = [asset.name for asset in assets if asset.name not in names]
    if missing:
        raise ValueError('Attachments missing after upload: %s' % ', '.join(missing))
    print('  verified attachments: %s' % ', '.join(asset.name for asset in assets))


def publish(version, assets_dir, notes_file, sources_path, repo_root):
    verify_version(version)
    archive, checksum, digest = verify_checksum(assets_dir, version)
    print('Archive: %s (%d bytes)' % (archive.name, archive.stat().st_size))
    print('SHA256: %s' % digest)
    if notes_file is None or not notes_file.is_file():
        raise ValueError('Release notes file is missing: %s' % notes_file)
    notes_text = notes_file.read_text(encoding='utf-8')
    sources = load_sources(sources_path)
    tokens = {}
    missing = []
    for channel in CHANNELS:
        value = os.environ.get(TOKEN_ENVIRON[channel], '')
        if value:
            tokens[channel] = value
        else:
            missing.append(TOKEN_ENVIRON[channel])
    if missing:
        raise ValueError('Missing tokens: %s (set them in the repository secrets)'
                         % ', '.join(missing))
    failed = []
    for channel in CHANNELS:
        try:
            run_channel(channel, sources[channel], tokens[channel], version, notes_text,
                        (archive, checksum), repo_root)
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
    args = parser.parse_args(argv)
    root = Path(__file__).resolve().parents[1]
    sources_path = args.sources or root / 'Assets/UpdateSources.json'
    try:
        if args.dry_run:
            return dry_run(args.version, args.assets_dir, args.notes_file, sources_path)
        return publish(args.version, args.assets_dir, args.notes_file, sources_path, root)
    except Exception as error:
        print('Error: %s' % error)
        return 1


if __name__ == '__main__':
    raise SystemExit(main())