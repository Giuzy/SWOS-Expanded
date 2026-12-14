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


def current_bytes(target):
    return target.read_bytes() if target.exists() else None


def require_unchanged(target, old):
    if current_bytes(target) != old:
        raise OSError('publication target changed during staging: ' + str(target))


def publish(docs, root=None):
    root = Path(root or ROOT).resolve()
    plan, seen = [], set()
    for rel, obj in docs.items():
        target = (root / rel).resolve()
        if not target.is_relative_to(root):
            raise ValueError('path outside the repository: ' + rel)
        if target in seen:
            raise ValueError('duplicate publication target: ' + rel)
        seen.add(target)
        data = obj if isinstance(obj, bytes) else encode(obj)
        old = current_bytes(target)
        if old == data:
            continue
        plan.append((target, data, old))
    stamp = time.strftime('%Y%m%d-%H%M%S') + '-' + str(time.time_ns())
    done, staged = [], {}
    try:
        for target, data, old in plan:
            target.parent.mkdir(parents=True, exist_ok=True)
            with tempfile.NamedTemporaryFile(dir=target.parent, prefix=target.name+'.', suffix='.tmp', delete=False) as f:
                staged[target] = Path(f.name)
                f.write(data)
                f.flush()
                os.fsync(f.fileno())
        # Check the whole write set before replacing the first file.
        for target, data, old in plan:
            require_unchanged(target, old)
        for target, data, old in plan:
            require_unchanged(target, old)
            bak = None
            if old is not None:
                bdir = target.parent / '.compiler_backups'
                bdir.mkdir(exist_ok=True)
                bak = bdir / (target.name + '.' + stamp + '.bak')
                bak.write_bytes(old)
            staged[target].replace(target)
            done.append((target, bak, data))
    except OSError as exc:
        failed = []
        for target, bak, data in reversed(done):
            try:
                # Preserve an unrelated edit made after our replacement.
                if current_bytes(target) != data:
                    raise OSError('target changed after replacement')
                if bak:
                    shutil.copy2(bak, target)
                else:
                    target.unlink(missing_ok=True)
            except OSError as rollback_error:
                failed.append(str(target) + ': ' + str(rollback_error))
        if failed:
            raise OSError('publication failed: %s; rollback incomplete: %s' % (exc, '; '.join(failed))) from exc
        raise
    finally:
        for tmp in staged.values():
            tmp.unlink(missing_ok=True)
    return len(done)


def selftest():
    from unittest.mock import patch
    with tempfile.TemporaryDirectory() as td:
        root=Path(td);a=root/'a.json';b=root/'b.json'
        a.write_bytes(b'old A');b.write_bytes(b'old B')
        docs={'a.json':b'new A','b.json':b'new B'}
        original_replace=Path.replace
        def fail_second(path,target):
            if target==b:raise OSError('injected replace failure')
            return original_replace(path,target)
        with patch.object(Path,'replace',fail_second):
            try:publish(docs,root)
            except OSError:pass
            else:raise AssertionError('publication failure ignored')
        assert a.read_bytes()==b'old A' and b.read_bytes()==b'old B'
        original_check=require_unchanged
        def external_edit(target,old):
            if target==b:b.write_bytes(b'external B')
            return original_check(target,old)
        with patch(__name__+'.require_unchanged',external_edit):
            try:publish(docs,root)
            except OSError:pass
            else:raise AssertionError('concurrent edit ignored')
        assert a.read_bytes()==b'old A' and b.read_bytes()==b'external B'
        b.write_bytes(b'old B')
        def fail_after_external(path,target):
            if target==b:
                a.write_bytes(b'external A')
                raise OSError('injected failure after external edit')
            return original_replace(path,target)
        with patch.object(Path,'replace',fail_after_external):
            try:publish(docs,root)
            except OSError as exc:assert 'rollback incomplete' in str(exc)
            else:raise AssertionError('rollback conflict ignored')
        assert a.read_bytes()==b'external A' and b.read_bytes()==b'old B'
        assert publish(docs,root)==2 and publish(docs,root)==0
        assert a.read_bytes()==b'new A' and b.read_bytes()==b'new B'
    print('PASS publication staging guard, rollback, external edit preservation and no-op')


if __name__ == '__main__':
    selftest()
