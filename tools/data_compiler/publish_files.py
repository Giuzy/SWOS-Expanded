#!/usr/bin/env python3
"""Atomic multi-file publication with backup and rollback.

publish({relative path: python object}) writes every file to a temporary
sibling, then replaces all of them; the previous bytes are kept in
<file dir>/.compiler_backups/<name>.<timestamp>.bak. If any step fails, the
files already replaced are restored. Identical content is not rewritten.
"""
import json
import hashlib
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


# Read sets are shared by K/R; use explicit globs so creation/removal is
# detected, including a new TEAM segment or a new candidate shard.
MATRIX_READ_SET = (
    'docs/competition_research/closure/AUTOMATIC_INSERTION.json',
    'docs/competition_research/closure/automatic_insertion/**/*.json',
    'docs/competition_research/structures/2627/*.json',
)
REVIEW_READ_SET = MATRIX_READ_SET + (
    'docs/competition_research/packets/2627/clubs/**/*.json',
    'docs/competition_research/packets/2627/players/**/*.json',
    'docs/competition_research/approvals/2627/*.json',
    'docs/competition_research/squads/2627/*.json',
    'docs/competition_research/locations/2627_*.json',
    'docs/competition_research/*/*/2627/CLUB_LOCATIONS.json',
    'docs/competition_research/closure/countries/2627/*.json',
    'SWOS_Roster_Research/results_2627/competition_candidates/*.json',
    'SWOS_Roster_Research/results_2627/evidence_links/*.json',
    'SWOS_Roster_Research/results_2627/local_assets/*.json',
    'docs/competition_research/bindings/2627/*.json',
    'SWOS_Roster_Research/results_2627/countries/*.json',
    'SWOS_Roster_Research/results_2627/import_candidates/clubs/*.json',
    'SWOS_Roster_Research/results_2627/import_candidates/extras/*.json',
)
NATIVE_READ_SET = REVIEW_READ_SET + (
    'data_json/worlds/2627/teams/*.json',
    'data_json/worlds/2627/squad_extras/*.json',
    'data_json/worlds/2627/competitions/team_files.json',
    'data_json/worlds/2627/competitions/club_locations.json',
    'data_json/coaches/2627.json',
    'docs/NATIONAL_ROSTER_SOURCE_MAP_2627.json',
    'docs/competition_research/ROSTER_RESEARCH_TARGETS.json',
    'docs/competition_research/legacy_dossier_maps/2627/*.json',
    'docs/competition_research/EFEM_CLUB_ROUTE_LEADS.json',
    'SWOS_Roster_Research/results_2627/candidates.json',
)
ROSTER_READ_SET = NATIVE_READ_SET + (
    'data_json/worlds/2627/competitions/bottom_pools.json',
    'diagnostica/squad_extras_2627_manifest.json',
    'SWOS_Roster_Research/results_2627/import_candidates/INDEX.json',
    'SWOS_Roster_Research/results_2627/import_candidates/extras/*.json',
)


CE_READ_SET = ROSTER_READ_SET + (
    'docs/competition_research/ids/ce_ids.json',
    'docs/competition_research/gap_answers/2627/*.txt',
    'docs/competition_research/legacy_dossier_maps/2627/*.json',
    'docs/competition_research/packets/**/*.json',
    'data_json/worlds/2627/**/*.json',
    'sorgenti/include/*.h',
    'sorgenti/src/expanded_ce_*.c',
    'sorgenti/src/expanded_universal_json_leagues.c',
    'sorgenti/src/expanded_international_windows.c',
    'sorgenti/src/expanded_fifa_ranking.c',
    'sorgenti/src/expanded_edition_archive.c',
    'sorgenti/tests/run_test_expanded_ce_world_cycle.sh',
)


BATCH_READ_SET = CE_READ_SET + (
    'docs/competition_research/**/*.json',
    'SWOS_Roster_Research/results_2627/sources/bookmark_gaps/*.json',
    'SWOS_Roster_Research/results_2627/crests/**/*',
    'SWOS_Roster_Research/results_2627/competition_crests/**/*',
    'SWOS_Roster_Research/results_2627/trophies/**/*.png',
    'SWOS_Roster_Research/results_2627/generic_trophies/**/*.png',
    'assets/crests/2627/**/*',
)


def snapshot_guard(root, patterns):
    """Check a bounded read set from before planning through staging.

    This is optimistic validation, not a filesystem lock. A caller must
    still avoid concurrent importers and retain the original sources.
    """
    root = Path(root).resolve()
    patterns = tuple(patterns)

    def capture():
        paths = {p for pattern in patterns for p in root.glob(pattern) if p.is_file()}
        return {p.relative_to(root).as_posix(): hashlib.sha256(p.read_bytes()).digest()
                for p in sorted(paths)}

    before = capture()

    def check():
        after = capture()
        if before != after:
            changed = sorted(k for k in before.keys() | after.keys()
                             if before.get(k) != after.get(k))
            raise OSError('publication read set changed since planning: ' + ', '.join(changed))

    return check


def publish(docs, root=None, *, guard=None):
    root = Path(root or ROOT).resolve()
    if guard is not None:
        guard()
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
        # Revalidate dependencies, including files not being replaced.
        if guard is not None:
            guard()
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
        guard = snapshot_guard(root, ('*.json',))
        c = root/'c.json'; c.write_bytes(b'new dependency')
        try:publish({'a.json':b'stale plan'},root,guard=guard)
        except OSError as exc:assert 'c.json' in str(exc)
        else:raise AssertionError('added dependency ignored')
        assert a.read_bytes()==b'new A'
        guard = snapshot_guard(root, ('*.json',))
        c.unlink()
        try:publish(docs,root,guard=guard)
        except OSError as exc:assert 'c.json' in str(exc)
        else:raise AssertionError('removed dependency ignored')
        guard = snapshot_guard(root, ('*.json',))
        b.write_bytes(b'edited dependency')
        try:publish({'a.json':b'stale plan'},root,guard=guard)
        except OSError as exc:assert 'b.json' in str(exc)
        else:raise AssertionError('modified dependency ignored')
        assert a.read_bytes()==b'new A' and b.read_bytes()==b'edited dependency'
        assert publish({'a.json':b'fresh plan'},root,guard=snapshot_guard(root,('*.json',)))==1
        for relative in ('SWOS_Roster_Research/results_2627/evidence_links/CAM.json',
                         'docs/competition_research/bindings/2627/CAM.json'):
            dep=root/relative
            dep.parent.mkdir(parents=True,exist_ok=True)
            check=snapshot_guard(root,CE_READ_SET)
            dep.write_bytes(b'new scoped dependency')
            try:check()
            except OSError as exc:assert relative in str(exc)
            else:raise AssertionError('missing competition dependency in guard')
            check=snapshot_guard(root,CE_READ_SET)
            dep.write_bytes(b'changed scoped dependency')
            try:check()
            except OSError as exc:assert relative in str(exc)
            else:raise AssertionError('changed competition dependency accepted')
    print('PASS publication staging guard, rollback, external edit preservation and no-op')


if __name__ == '__main__':
    selftest()
