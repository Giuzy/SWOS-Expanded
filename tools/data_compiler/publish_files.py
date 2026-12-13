#!/usr/bin/env python3
"""Atomic multi-file publication with backup and rollback.

publish({relative path: python object}) writes every file to a temporary
sibling, then replaces all of them; the previous bytes are kept in
<file dir>/.compiler_backups/<name>.<timestamp>.bak. If any step fails, the
files already replaced are restored. Identical content is not rewritten.
"""
import json
import shutil
import time
import tempfile
import os
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]


def encode(obj):
    return (json.dumps(obj, indent=1, ensure_ascii=False) + '\n').encode('utf-8')


def publish(docs):
    plan, seen = [], set()
    for rel, obj in docs.items():
        target = (ROOT / rel).resolve()
        if not target.is_relative_to(ROOT.resolve()):
            raise ValueError('path outside the repository: ' + rel)
        if target in seen:
            raise ValueError('duplicate publication target: ' + rel)
        seen.add(target)
        data = obj if isinstance(obj, bytes) else encode(obj)
        if target.is_file() and target.read_bytes() == data:
            continue
        plan.append((target, data))
    stamp = time.strftime('%Y%m%d-%H%M%S') + '-' + str(time.time_ns())
    done, staged = [], {}
    try:
        for target, data in plan:
            target.parent.mkdir(parents=True, exist_ok=True)
            with tempfile.NamedTemporaryFile(dir=target.parent, prefix=target.name+'.', suffix='.tmp', delete=False) as f:
                staged[target] = Path(f.name)
                f.write(data)
                f.flush()
                os.fsync(f.fileno())
        for target, data in plan:
            bak = None
            if target.is_file():
                bdir = target.parent / '.compiler_backups'
                bdir.mkdir(exist_ok=True)
                bak = bdir / (target.name + '.' + stamp + '.bak')
                shutil.copy2(target, bak)
            staged[target].replace(target)
            done.append((target, bak))
    except OSError:
        for target, bak in reversed(done):
            if bak:
                shutil.copy2(bak, target)
            else:
                target.unlink(missing_ok=True)
        raise
    finally:
        for tmp in staged.values():
            tmp.unlink(missing_ok=True)
    return len(done)
