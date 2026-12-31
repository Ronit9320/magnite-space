"""Process/HTTP smoke test using the already cached tiny GGUF.

Default and --recovery runs are offline. Only --cycle downloads optional packages.

Run with PYTHONPATH=backend/src .venv/bin/python backend/tests/live_backend_smoke.py.
Never pulls or deletes shared model weights. Requires the cached
aladar/tiny-random-LlamaForCausalLM-GGUF model and llama-cpp-python.
"""
import argparse
from contextlib import contextmanager
import json
import os
from pathlib import Path
import queue
import re
import secrets
import subprocess
import sys
import tempfile
import threading
import time

import httpx


@contextmanager
def backend(home, **settings):
    with tempfile.TemporaryDirectory(prefix="magnite-logs-") as root:
        log = Path(root) / 'backend.log'
        token = secrets.token_hex(32)
        env = {**os.environ, 'MAGNITE_HOME': str(home), 'MAGNITE_API_TOKEN': token,
               'HF_HUB_OFFLINE': '1', 'TRANSFORMERS_OFFLINE': '1', **settings}
        flags = ['-I', '-B'] if sys.flags.isolated else []
        process = subprocess.Popen([sys.executable, *flags, '-m', 'backend.main', '--desktop', '--port', '0'],
                                   env=env, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, text=True)
        lines = queue.Queue()
        def collect():
            with log.open('w') as output:
                for line in process.stderr:
                    output.write(line)
                    output.flush()
                    lines.put(line)
        reader = threading.Thread(target=collect, daemon=True)
        reader.start()
        try:
            deadline = time.monotonic() + 90
            url = None
            while time.monotonic() < deadline:
                if process.poll() is not None:
                    raise AssertionError(log.read_text())
                try:
                    match = re.search(r'starting on (http://127\.0\.0\.1:\d+)', lines.get(timeout=.5))
                    if match:
                        url = match[1]
                        break
                except queue.Empty:
                    pass
            assert url, 'Backend did not advertise a port'
            with httpx.Client(base_url=url, timeout=60, trust_env=False,
                              headers={"Authorization": "Bearer " + token}) as client:
                while time.monotonic() < deadline:
                    try:
                        if client.get('/health').status_code == 200:
                            break
                    except httpx.HTTPError:
                        pass
                    time.sleep(.1)
                else:
                    raise AssertionError('Backend never became healthy')

                def checked(method, route, status=200, **kwargs):
                    result = client.request(method, route, **kwargs)
                    assert result.status_code == status, (route, result.status_code, result.text)
                    return result.json() if result.content else None
                yield client, checked
                checked("POST", "/_desktop/shutdown")
                process.wait(timeout=30)
        except Exception:
            print(log.read_text(), file=sys.stderr)
            raise
        finally:
            if process.poll() is None:
                process.terminate()
            try:
                process.wait(timeout=20)
            except subprocess.TimeoutExpired:
                process.kill()
                process.wait()
            reader.join(timeout=2)
            process.stderr.close()
        assert process.returncode in (0, -15), process.returncode
        assert 'Application shutdown complete' in log.read_text(), log.read_text()
        print('PASS graceful backend shutdown', flush=True)


def check_graphics(checked):
    graphics = checked('GET', '/system/gpu')
    for enabled in (not graphics['use_gpu'], graphics['use_gpu']):
        checked('POST', '/inference/settings', json={'use_gpu': enabled})
        setup = checked('GET', '/system/capabilities')
        gguf = setup['engines']['llamacpp']
        assert gguf['use_gpu'] == enabled
        assert gguf['backend'] == graphics['llama']
        assert gguf['card'] == graphics['card']
        assert gguf['restart_needed'] == graphics['restart_needed']
        assert all('llama' not in row['id'] for row in setup['bundles'])
        assert checked('GET', '/system/packages/install')['state'] == 'idle'
    assert checked('GET', '/system/gpu') == graphics
    print('PASS setup preserves graphics selection and follows the switch', flush=True)


def check_gguf(client, checked):
    records = checked('GET', '/models?source=huggingface')
    identifier = 'huggingface:aladar--tiny-random-LlamaForCausalLM-GGUF'
    assert any(r['id'] == identifier for r in records), 'Required tiny GGUF is not cached'
    result = checked('POST', '/inference/load', json={'model': identifier, 'engine': 'llamacpp'})
    assert result['engine']['name'] == 'llamacpp'
    result = checked('POST', '/inference/completion', json={
        'prompt': 'Hello', 'max_tokens': 8, 'temperature': 0, 'stream': False})
    assert result['choices'][0]['text']
    with client.stream('POST', '/inference/chat', json={
        'messages': [{'role': 'user', 'content': 'Hello'}], 'max_tokens': 8}) as response:
        assert response.status_code == 200, response.read()
        events = [json.loads(line[5:].strip()) for line in response.iter_lines() if line.startswith('data:')]
    assert events[-1].get('done') is True, events
    assert any(event.get('delta') for event in events), events
    checked('POST', '/inference/unload')
    assert checked('GET', '/inference/status')['loaded_model'] is None
    print('PASS discovered GGUF -> llama.cpp load -> completion + chat SSE -> unload', flush=True)


def smoke(home):
    with backend(home) as (client, checked):
        for route in ('/health', '/openapi.json', '/inference/status', '/training/jobs',
                      '/datasets', '/adapters', '/rag/config', '/rag/documents', '/rag/status'):
            checked('GET', route)
        print('PASS random-port process startup, health, OpenAPI and all read route groups', flush=True)
        check_graphics(checked)
        check_gguf(client, checked)
        dataset = checked('POST', '/datasets/ingest', status=201,
                          json={'name': 'smoke', 'format': 'csv', 'content': 'text\nhello world\n'})
        checked('GET', '/datasets/' + dataset['id'])
        checked('DELETE', '/datasets/' + dataset['id'], status=204)
        checked('GET', '/datasets/' + dataset['id'], status=404)
        checked('POST', '/inference/load', status=422, json={'model': 'x', 'engine': 'bad'})
        checked('GET', '/training/status/missing', status=404)
        checked('GET', '/models/pull/missing', status=404)
        print('PASS dataset lifecycle and HTTP validation/error responses', flush=True)


def change(checked, key, action, expected="done"):
    print(f"Requesting {key} {action}, expecting {expected}", flush=True)
    checked("POST", f"/system/bundles/{key}/{action}", 202, json={})
    if expected == "cancelled":
        assert checked("POST", "/system/packages/install/cancel")["cancelled"]
    deadline = time.monotonic() + 1800
    while time.monotonic() < deadline:
        result = checked("GET", "/system/packages/install")
        if result["state"] != "running":
            assert (result["id"], result["action"], result["state"]) == (key, action, expected), result
            assert result["restart_required"] == (expected == "done")
            print("PASS", key, action, expected, flush=True)
            return
        time.sleep(.3)
    raise AssertionError(f"Timed out waiting for {key} {action}")


def managed_root(home):
    return home / "packages" / (".bundles-v1-" + sys.implementation.cache_tag)


def offline_settings(home):
    from huggingface_hub.constants import HF_HUB_CACHE

    # Isolate pip's cache without redirecting the default Hub cache on Linux.
    proxy = "http://127.0.0.1:1"
    offline = {k: proxy for k in ("HTTPS_PROXY", "https_proxy", "HTTP_PROXY", "http_proxy")}
    offline.update(NO_PROXY="", no_proxy="", XDG_CACHE_HOME=str(home / "empty-cache"),
                   HF_HUB_CACHE=HF_HUB_CACHE)
    return offline


def lifecycle(home, key):
    base = managed_root(home)
    initial = None

    def inspect(client, checked, state):
        nonlocal initial
        facts = checked("GET", "/system/capabilities")
        if initial is None:
            initial = facts["engines"]["llamacpp"]
        assert facts["engines"]["llamacpp"] == initial
        assert (base / "pending").exists() == (state == "pending")
        assert not (base / "rollback").exists()
        assert not list(base.glob("stage-*"))
        row = next((r for r in facts["bundles"] if r["id"] == key), None)
        assert row and row["state"] == state, (row, state)
        print(key, state, facts["profile"], facts["engines"]["llamacpp"]["backend"],
              facts["engines"]["torch"]["build"], row["size_hint"], flush=True)
        if state == "missing":
            assert not (base / key).exists()
        if state == "installed":
            assert (base / key).is_dir()
            if key == "torch-cuda":
                assert facts["engines"]["torch"]["build"] == "cuda"
            if key == "vllm":
                assert facts["engines"]["vllm"]["available"]
            if key == "training":
                assert checked("GET", "/training/capabilities")["training_ready"]
            if key == "rag":
                status = checked("GET", "/rag/status")
                assert status["pdf_ready"] and status["engine_ready"]
            if key == "torch-ml":
                assert facts["engines"]["torch"]["available"]
        check_gguf(client, checked)

    with backend(home) as (client, checked):
        check_graphics(checked)
        inspect(client, checked, "missing")
        model_cache = checked("GET", "/system/storage")["model_cache"]
        change(checked, key, "install")
        size = sum(p.stat().st_size for p in (base / "pending").rglob("*") if p.is_file())
        print(f"Staged {size:,} bytes", flush=True)
        inspect(client, checked, "pending")
        checked("POST", f"/system/bundles/{key}/install", 409, json={})

    offline = offline_settings(home)
    # A marker in this disposable profile distinguishes a real replacement from a no-op.
    original = base / key / ".original"
    with backend(home, **offline) as (client, checked):
        inspect(client, checked, "installed")
        assert checked("GET", "/system/storage")["model_cache"] == model_cache
        original.touch()
        change(checked, key, "repair", "cancelled")
        assert original.exists()
        inspect(client, checked, "installed")
        change(checked, key, "repair", "failed")
        assert original.exists()
        inspect(client, checked, "installed")
    with backend(home) as (client, checked):
        inspect(client, checked, "installed")
        change(checked, key, "repair")
        assert original.exists()
        inspect(client, checked, "pending")
    with backend(home, **offline) as (client, checked):
        inspect(client, checked, "installed")
        assert not original.exists()
        if key in ("training", "rag") and (base / "torch-ml").exists():
            checked("POST", "/system/bundles/torch-ml/remove", 409, json={})
        change(checked, key, "remove")
        inspect(client, checked, "pending")
    with backend(home, **offline) as (client, checked):
        inspect(client, checked, "missing")
        if key in ("training", "rag") and (base / "torch-ml").exists():
            assert checked("GET", "/system/capabilities")["engines"]["torch"]["available"]
            change(checked, "torch-ml", "remove")
        else:
            return
    with backend(home, **offline) as (client, checked):
        assert not (base / "torch-ml").exists()
        inspect(client, checked, "missing")


def recovery(home):
    """Simulate a damaged staged library after verification but before first activation."""
    with backend(home, MAGNITE_USE_GPU="1") as (client, checked):
        baseline = checked("GET", "/system/capabilities")["engines"]
        assert baseline["llamacpp"]["available"]
        print("Initial engines:", baseline, flush=True)
        check_gguf(client, checked)

    base = managed_root(home)
    layer = "torch-cuda" if baseline["torch"]["available"] else "torch-ml"
    candidate = base / "pending" / layer / "torch"
    candidate.mkdir(parents=True)
    (candidate / "__init__.py").write_text("raise OSError('simulated broken torch library')")
    with backend(home, MAGNITE_USE_GPU="0") as (client, checked):
        facts = checked("GET", "/system/capabilities")
        assert not facts["engines"]["torch"]["available"]
        assert not facts["engines"]["llamacpp"]["use_gpu"]
        assert (base / "rollback").is_dir()
        check_graphics(checked)
        check_gguf(client, checked)
        assert not checked("GET", "/rag/status")["engine_ready"]
    with backend(home, MAGNITE_USE_GPU="1") as (client, checked):
        engines = checked("GET", "/system/capabilities")["engines"]
        assert engines["llamacpp"] == baseline["llamacpp"]
        for field in ("available", "build", "version"):
            assert engines["torch"][field] == baseline["torch"][field]
        assert not any((base / name).exists() for name in ("pending", "rollback", layer))
        check_gguf(client, checked)
        print("PASS broken optional runtime rolled back across restart", flush=True)


def main():
    if not __debug__:
        raise SystemExit("Run without -O so that verification assertions are enabled.")
    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--recovery", action="store_true", help="Simulate a broken optional library and restart.")
    mode.add_argument("--cycle", choices=("torch-ml", "training", "rag", "torch-cuda", "vllm"),
                      help="Download, repair and remove a real optional bundle in a temporary profile.")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="magnite-http-smoke-") as root:
        home = Path(root) / "Magnite data"
        if args.cycle:
            lifecycle(home, args.cycle)
        elif args.recovery:
            recovery(home)
        else:
            smoke(home)


if __name__ == "__main__":
    main()
