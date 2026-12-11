"""Fetch immutable AppImage assets, verifying bytes before replacing cached tools."""
import hashlib
import json
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]


def checksum(path):
    with path.open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


def sources(entry):
    """Our own mirror first: upstream `continuous` assets get deleted when they are rebuilt."""
    return [url for url in (entry.get('mirror_url'), entry.get('url'), entry.get('upstream_url')) if url]


def download(url, path):
    command = ['curl', '--fail', '--location', '--retry', '3', '--silent', '--show-error',
               '--proto', '=https', '--proto-redir', '=https']
    if url.startswith('https://api.github.com/'):
        command += ['--header', 'Accept: application/octet-stream']
    try:
        subprocess.run(command + [url, '--output', str(path)], check=True)
    except subprocess.CalledProcessError:
        return False
    return True


def fetch_tool(entry, destination):
    destination.mkdir(parents=True, exist_ok=True)
    target = destination / entry['name']
    if target.is_file() and checksum(target) == entry['sha256']:
        target.chmod(0o755)
        return target
    with tempfile.NamedTemporaryFile(dir=destination, delete=False) as stream:
        temporary = Path(stream.name)
    tried = []
    try:
        for url in sources(entry):
            if not download(url, temporary):
                tried.append(f'{url}: download failed')
                continue
            if checksum(temporary) != entry['sha256']:
                tried.append(f'{url}: checksum mismatch')
                continue
            temporary.chmod(0o755)
            temporary.replace(target)
            return target
    finally:
        temporary.unlink(missing_ok=True)
    raise RuntimeError(f"Checksum mismatch or failed download for {target.name} ({entry['sha256']}) from every source:\n  "
                       + "\n  ".join(tried)
                       + "\nReview packaging/tools.lock.json; do not bypass verification.")


def main():
    for entry in json.loads((ROOT / 'packaging/tools.lock.json').read_text()):
        fetch_tool(entry, ROOT / 'build/packaging/tools')


if __name__ == '__main__':
    main()
