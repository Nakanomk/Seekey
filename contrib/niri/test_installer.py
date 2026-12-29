"""Temporary-HOME activation and refusal tests; no compiler substitutes or host session."""
import hashlib
import io
import json
import os
from pathlib import Path
import subprocess
import tarfile
import tempfile
import unittest
from unittest.mock import patch

import installer as inst
import unpack


class InstallerTest(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.home = Path(tmp.name)/'home with spaces'
        self.home.mkdir()
        sandbox_env = {k: v for k, v in os.environ.items() if not k.startswith('GIT_')}
        # Isolate Cargo configuration while keeping the invoking user's installed toolchain.
        sandbox_env.setdefault('RUSTUP_HOME', str(Path.home()/'.rustup'))
        sandbox_env['CARGO_HOME'] = str(self.home/'cargo-home')
        for key in ('CARGO_TARGET_DIR', 'CARGO_BUILD_BUILD_DIR', 'SEEKEY_NIRI_ARCHIVE_CACHE',
                    'SEEKEY_NIRI_STOCK_VERSION', 'SKIA_BINARIES_URL'):
            sandbox_env.pop(key, None)
        sandbox_env.update(HOME=str(self.home), XDG_DATA_HOME=str(self.home/'data'), LC_ALL='C',
                           XDG_CONFIG_HOME=str(self.home/'config'), XDG_CACHE_HOME=str(self.home/'cache'))
        env = patch.dict(os.environ, sandbox_env, clear=True)
        env.start()
        self.addCleanup(env.stop)
        self.layout = inst.Layout()

    def legacy(self):
        for public, rel in self.layout.public.items():
            path = self.layout.legacy/rel
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text('legacy payload')
            public.parent.mkdir(parents=True, exist_ok=True)
            public.symlink_to(path)
        (self.layout.legacy/'rollback').write_text('legacy recovery')

    def select_fixture(self):
        # Exercise activation bookkeeping independently from the real build.
        self.layout.store(create=True)
        generation = self.layout.root/'generation-original'
        generation.mkdir()
        for rel in self.layout.public.values():
            fixture = generation/rel
            fixture.parent.mkdir(parents=True, exist_ok=True)
            fixture.touch()
        rev, sha = inst.output('bash', inst.PORT/'prepare.sh', '--pin').split()
        (generation/'build.json').write_text(json.dumps(dict(revision=rev, sha256=sha, version='26.4.0',
                                                            stock_file=[], stock='niri 26.04')))
        inst.transact([(self.layout.current, None, generation.name), *self.layout.plan(False)])
        return generation

    def test_adopt_requires_consent_preserves_original_and_stock_is_repeatable(self):
        self.legacy()
        with self.assertRaisesRegex(inst.Refuse, '--adopt-legacy'):
            self.layout.plan(False)
        changes = self.layout.plan(True)
        inst.transact(changes)
        self.assertEqual(self.layout.plan(False), [])
        # Simulate one user replacing a managed link with their own file.
        menu = next(p for p in self.layout.public if p.suffix == '.desktop')
        menu.unlink()
        menu.write_text('my desktop entry')
        inst.transact(self.layout.plan(False, stock=True))
        self.assertEqual(self.layout.plan(False, stock=True), [])
        self.assertEqual(menu.read_text(), 'my desktop entry')
        self.assertFalse((self.home/'.local/bin/niri').is_symlink())
        self.assertEqual((self.layout.legacy/'bin/niri').read_text(), 'legacy payload')
        self.assertEqual((self.layout.legacy/'rollback').read_text(), 'legacy recovery')

    def test_adopt_leaves_redirected_legacy_bundle_alone(self):
        self.legacy()
        binary_dir = self.layout.legacy/'bin'
        elsewhere = self.home/'other programs'
        binary_dir.rename(elsewhere)
        binary_dir.symlink_to(elsewhere)
        with self.assertRaisesRegex(inst.Refuse, 'foreign'):
            self.layout.plan(True)
        inst.transact(self.layout.plan(True, stock=True))
        for path, rel in self.layout.public.items():
            self.assertEqual(os.readlink(path), str(self.layout.legacy/rel))

    def test_conflict_mid_activation_restores_preceding_links(self):
        self.legacy()
        changes = self.layout.plan(True)
        conflict = changes[-1][0]
        conflict.unlink()
        conflict.symlink_to('../my-new-override')
        with self.assertRaisesRegex(inst.Refuse, 'changed'):
            inst.transact(changes)
        for path, old, _ in changes[:-1]:
            self.assertEqual(os.readlink(path), old)
        self.assertEqual(os.readlink(conflict), '../my-new-override')

    def test_foreign_directory_and_dangling_links_not_adopted(self):
        self.layout.root.mkdir(parents=True)
        with self.assertRaisesRegex(inst.Refuse, 'Unrecognized'):
            self.layout.store(create=True)
        niri = self.home/'.local/bin/niri'
        niri.parent.mkdir(parents=True)
        niri.symlink_to('/unrelated/dangling')
        with self.assertRaisesRegex(inst.Refuse, 'foreign'):
            self.layout.plan(True)
        self.assertEqual(os.readlink(niri), '/unrelated/dangling')

    def test_writable_store_ancestor_and_generation_are_refused(self):
        generation = self.select_fixture()
        binary = generation/'bin/niri'
        for path in (self.layout.root, self.layout.root.parent, generation/'bin', binary):
            with self.subTest(path=path):
                mode = path.stat().st_mode & 0o777
                try:
                    path.chmod(mode | 0o020)
                    with self.assertRaisesRegex(inst.Refuse, 'Unsafe'):
                        if self.layout.store():
                            self.layout.selected()
                    self.assertEqual(os.readlink(self.layout.current), generation.name)
                finally:
                    path.chmod(mode)
        alias = self.home/'store-alias'
        alias.symlink_to(self.layout.root, target_is_directory=True)
        with self.assertRaisesRegex(inst.Refuse, 'Unsafe'):
            inst.trusted_dir(alias/'generation-original')

    def test_build_cache_rejects_shared_or_unrecognized_outputs(self):
        cache = self.home/'cache'/'target'
        target = inst.cargo_target(cache)
        self.assertEqual(inst.cargo_target(cache), target)
        cache.chmod(0o770)
        with self.assertRaisesRegex(inst.Refuse, 'Unsafe'):
            inst.cargo_target(cache)
        cache.chmod(0o700)
        target.chmod(0o755)
        with self.assertRaisesRegex(inst.Refuse, 'non-private'):
            inst.cargo_target(cache)
        target.chmod(0o700)
        (target/'.seekey-target').unlink()
        with self.assertRaisesRegex(inst.Refuse, 'Unrecognized'):
            inst.cargo_target(cache)

    def test_real_cargo_ignores_staging_ancestor_config(self):
        crate = self.home/'stage'/'src'
        (crate/'src').mkdir(parents=True)
        (crate/'Cargo.toml').write_text('[package]\nname="niri"\nversion="1.0.0"\nedition="2021"\n')
        (crate/'Cargo.lock').write_text('version = 3\n[[package]]\nname = "niri"\nversion = "1.0.0"\n')
        (crate/'src/main.rs').write_text('fn main() { println!("isolated build"); }\n')
        config = crate.parent/'.cargo'
        config.mkdir()
        (config/'config.toml').write_text('not valid TOML [')
        target = inst.cargo_target(self.home/'target')
        env = dict(os.environ, CARGO_TARGET_DIR=str(target), CARGO_NET_OFFLINE='true')
        binary = inst.cargo_build(crate, env, True, '')
        self.assertEqual(inst.output(binary), 'isolated build')

    def test_native_archive_survives_original_and_does_not_remember_remote_urls(self):
        self.layout.store(create=True)
        source = self.home/'skia-cpu.tar.gz'
        data = b'local native input'
        source.write_bytes(data)
        original = {'SKIA_BINARIES_URL': 'file://' + str(source)}
        spec = None
        snapshots = []
        for label in ('first import', 'already cached', 'reuse'):
            work = self.layout.root/label
            work.mkdir(mode=0o700)
            env = original.copy() if label != 'reuse' else {}
            if label == 'reuse':
                source.unlink()
            saved = inst.native_archive(env, self.layout.root, work, spec)
            if spec is None:
                spec = {'filename': source.name, 'sha256': hashlib.sha256(data).hexdigest()}
            self.assertEqual(saved, spec)
            path = Path(env['SKIA_BINARIES_URL'].removeprefix('file://'))
            self.assertEqual(path.parent, work)
            snapshots.append(path)
        asset = self.layout.root/'skia-inputs'/spec['sha256']/source.name
        self.assertEqual(asset.read_bytes(), data)
        asset.write_bytes(b'changed after verification')
        for path in snapshots:
            self.assertEqual(path.read_bytes(), data)
        replay = {}
        with self.assertRaisesRegex(inst.Refuse, 'changed'):
            inst.native_archive(replay, self.layout.root, self.home, spec)
        self.assertNotIn('SKIA_BINARIES_URL', replay)
        remote = {'SKIA_BINARIES_URL': 'https://name:secret@example.invalid/build.tar.gz'}
        self.assertIsNone(inst.native_archive(remote, self.layout.root, self.home, spec))
        reset = {'SKIA_BINARIES_URL': ''}
        self.assertIsNone(inst.native_archive(reset, self.layout.root, self.home, spec))
        self.assertNotIn('SKIA_BINARIES_URL', reset)

    def test_native_archive_refuses_unsafe_cache_components(self):
        self.layout.store(create=True)
        source = self.home/'skia.tar.gz'
        source.write_bytes(b'known archive')
        spec = {'filename': source.name, 'sha256': inst.digest(source)}
        original = {'SKIA_BINARIES_URL': 'file://' + str(source)}
        for component in ('inputs', 'sha', 'file'):
            for kind in ('symlink', 'writable'):
                with self.subTest(component=component, kind=kind), tempfile.TemporaryDirectory(dir=self.layout.root) as tmp:
                    root = Path(tmp)
                    work = root/'work'
                    work.mkdir(mode=0o700)
                    inputs = root/'skia-inputs'
                    asset = inputs/spec['sha256']/source.name
                    asset.parent.mkdir(parents=True)
                    asset.write_bytes(source.read_bytes())  # A matching digest is not sufficient.
                    entry = {'inputs': inputs, 'sha': asset.parent, 'file': asset}[component]
                    if kind == 'symlink':
                        target = root/'elsewhere'
                        entry.rename(target)
                        entry.symlink_to(target)
                    else:
                        entry.chmod(entry.stat().st_mode | 0o020)
                    replay = {}
                    with self.assertRaisesRegex(inst.Refuse, 'Unsafe'):
                        inst.native_archive(replay, root, work, spec)
                    self.assertNotIn('SKIA_BINARIES_URL', replay)
                    if component != 'file':
                        asset.unlink()  # Cold imports must not publish through this directory either.
                        with self.assertRaisesRegex(inst.Refuse, 'Unsafe'):
                            inst.native_archive(original.copy(), root, work, None)
                        self.assertFalse(asset.exists())

    def test_status_probes_distribution_not_path_shadow(self):
        self.legacy()
        distro = self.home/'package/bin/niri'
        distro.parent.mkdir(parents=True)
        distro.write_text('#!/bin/sh\n[ "$1" = --version ] && echo "niri 27.01-1 (abcdef123)"\n')
        distro.chmod(0o755)
        env = dict(os.environ, PATH=str(self.home/'.local/bin') + ':' + os.environ['PATH'],
                   PYTHONHOME=str(self.home/'unrelated Python prefix'))
        status = subprocess.check_output(['bash', inst.PORT/'install.sh', 'status', '--stock-bin', distro],
                                         env=env, cwd=self.home, text=True)
        self.assertIn('niri 27.01-1 (abcdef123)', status)
        self.assertIn('legacy', status)
        self.assertFalse(self.layout.root.exists())

    def test_release_tag_not_head_and_not_an_unrelated_snapshot(self):
        upstream = self.home/'trusted-niri'
        subprocess.run(['git', 'init', '--quiet', upstream], check=True)
        git = ['git', '-C', upstream, '-c', 'user.name=Fixture', '-c', 'user.email=fixture@example.invalid',
               '-c', 'commit.gpgsign=false', '-c', 'tag.gpgsign=false']
        manifest = upstream/'Cargo.toml'
        manifest.write_text('[package]\nname = "niri"\nversion = "27.1.0"\n')
        subprocess.run([*git, 'add', 'Cargo.toml'], check=True)
        subprocess.run([*git, 'commit', '--quiet', '-m', 'release'], check=True)
        rev = inst.output(*git, 'rev-parse', 'HEAD')
        subprocess.run([*git, 'tag', '-a', 'v27.01', '-m', 'release tag'], check=True)
        manifest.write_text('unreleased HEAD\n')
        subprocess.run([*git, 'commit', '--quiet', '-am', 'unreleased'], check=True)
        head = inst.output(*git, 'rev-parse', 'HEAD')

        work = self.home/'exact'
        work.mkdir()
        resolved, sha, archive = inst.release_archive(work, ('niri 27.01', '27.1.0', rev[:8]), upstream)
        self.assertEqual(resolved, rev)
        self.assertEqual(hashlib.sha256(archive.read_bytes()).hexdigest(), sha)
        with tarfile.open(archive) as t:
            self.assertEqual(t.pax_headers['comment'], rev)
            self.assertIn(b'27.1.0', t.extractfile(f'niri-{rev}/Cargo.toml').read())

        work = self.home/'snapshot'
        work.mkdir()
        with self.assertRaisesRegex(inst.Refuse, 'not the stock commit'):
            inst.release_archive(work, ('niri 27.01', '27.1.0', head[:8]), upstream)
        work = self.home/'missing'
        work.mkdir()
        with self.assertRaisesRegex(inst.Refuse, 'Could not resolve exact upstream'):
            inst.release_archive(work, ('niri 27.02', '27.2.0', head[:8]), upstream)

        if os.geteuid() != 0:
            generation = self.select_fixture()
            distro = self.home/'packaged-niri'
            distro.write_text(f'#!/bin/sh\n[ "$1" = --version ] && echo "niri 27.01 ({rev[:8]})"\n')
            distro.chmod(0o755)
            cmd = ['bash', inst.PORT/'install.sh', 'update', '--stock-bin', distro, '--upstream-git', upstream]
            result = subprocess.run(cmd, text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
            self.assertNotEqual(result.returncode, 0)
            # Matched tag and version, but this minimal crate is not patch-compatible.
            self.assertIn('FAILED', result.stdout)
            self.assertEqual(self.layout.current.resolve(), generation)
            distro.write_text('#!/bin/sh\n[ "$1" = --version ] && echo "niri 27.01 (unknown commit)"\n')
            result = subprocess.run(cmd, text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
            self.assertNotEqual(result.returncode, 0)
            self.assertIn('reports no commit', result.stdout)
            self.assertNotIn('Checking refs/tags', result.stdout)
            self.assertEqual(self.layout.current.resolve(), generation)

    def write_archive(self, revision, version):
        path = self.home/'upstream.tar.gz'
        manifest = f'[package]\nname="niri"\nversion="{version}"\n'.encode()
        with tarfile.open(path, 'w:gz', format=tarfile.PAX_FORMAT, pax_headers={'comment': revision}) as t:
            entry = tarfile.TarInfo('niri/Cargo.toml')
            entry.size = len(manifest)
            t.addfile(entry, io.BytesIO(manifest))
        return path, hashlib.sha256(path.read_bytes()).hexdigest()

    def test_archive_cache_refuses_redirected_reads_and_publication(self):
        rev = 'a' * 40
        source, sha = self.write_archive(rev, '27.1.0')
        cache = self.home/'cache'
        elsewhere = self.home/'elsewhere'
        elsewhere.mkdir()
        cache.symlink_to(elsewhere)
        stage = self.home/'stage'
        (stage/'src').mkdir(parents=True)
        with patch.dict(os.environ, SEEKEY_NIRI_ARCHIVE_CACHE=str(cache)):
            with self.assertRaisesRegex(inst.Refuse, 'Unsafe'):
                unpack.prepare(stage, source, rev, sha)
            self.assertEqual(list(elsewhere.iterdir()), [])
            cache.unlink()
            cache.mkdir()
            (cache/f'{sha}.tar.gz').symlink_to(source)
            with self.assertRaisesRegex(inst.Refuse, 'Unsafe'):
                unpack.prepare(stage, '-', rev, sha)
            self.assertFalse((stage/'upstream.tar.gz').exists())

    @unittest.skipIf(os.geteuid() == 0, 'installer intentionally refuses mutation as root')
    def test_update_rejects_redirected_generation_archive(self):
        generation = self.select_fixture()
        rev = self.layout.selected()[1]['revision']
        archive, sha = self.write_archive(rev, '26.4.0')
        (generation/'upstream.tar.gz').symlink_to(archive)
        distro = self.home/'packaged-niri'
        distro.write_text(f'#!/bin/sh\n[ "$1" = --version ] && echo "niri 26.04 ({rev})"\n')
        distro.chmod(0o755)
        failed = subprocess.run(['bash', inst.PORT/'install.sh', 'update', '--stock-bin', distro],
                                text=True, capture_output=True)
        self.assertNotEqual(failed.returncode, 0)
        self.assertIn('Unsafe file', failed.stderr)
        self.assertEqual(self.layout.current.resolve(), generation)
        self.assertEqual(os.readlink(generation/'upstream.tar.gz'), str(archive))
        self.assertEqual(inst.digest(archive), sha)

    def test_explicit_and_cached_archives_leave_independent_verified_snapshots(self):
        rev = 'a' * 40
        source, sha = self.write_archive(rev, '27.1.0')
        cache = self.home/'archive cache'
        cached = cache/f'{sha}.tar.gz'
        with patch.dict(os.environ, SEEKEY_NIRI_ARCHIVE_CACHE=str(cache), SEEKEY_NIRI_STOCK_VERSION='27.1.0'):
            stages = []
            for name, origin in [('direct', source), ('from cache', '-')]:
                stage = self.home/name
                (stage/'src').mkdir(parents=True)
                unpack.prepare(stage, origin, rev, sha)
                stages.append(stage)
                source.write_bytes(b'changed external file')
            self.assertEqual(inst.digest(cached), sha)
            cached.write_bytes(b'changed cache file')
            for stage in stages:
                self.assertEqual(inst.digest(stage/'upstream.tar.gz'), sha)
                self.assertIn('27.1.0', (stage/'src/Cargo.toml').read_text())

            dest = self.home/'must not publish'
            result = subprocess.run(['bash', inst.PORT/'prepare.sh', '--with-archive', dest, '-', rev, sha],
                                    capture_output=True, text=True)
            self.assertNotEqual(result.returncode, 0)
            self.assertIn('Invalid archive SHA-256', result.stderr)
            self.assertFalse(dest.exists())
            self.assertEqual(list(self.home.glob('.niri-stacklife.*')), [])

    @unittest.skipIf(os.geteuid() == 0, 'installer intentionally refuses mutation as root')
    def test_rejected_upstreams_do_not_change_the_selected_install(self):
        generation = self.select_fixture()
        # Only the explicit distro version probe is a fixture; never fake a successful build.
        distro = self.home/'packaged-niri'
        distro.write_text('#!/bin/sh\n[ "$1" = --version ] && echo "niri 27.01 (abcdef123)"\n')
        distro.chmod(0o755)
        rev = 'abcdef123' + '0'*31
        archive, sha = self.write_archive(rev, '27.1.0')
        cmd = ['bash', inst.PORT/'install.sh', 'update', '--stock-bin', distro, '--archive', archive]
        # An ordinary project can contain an unrelated module with this name.
        # The command must reach the real verifier regardless of its launch directory.
        (self.home/'tarfile.py').touch()
        env = dict(os.environ, PYTHONPATH=str(self.home), PYTHONHOME=str(self.home/'unrelated Python prefix'))
        for options, expected in [([], 'reports commit'),
                (['--revision', rev, '--sha256', '0'*64], 'Invalid archive SHA-256'),
                (['--revision', rev[:-1]+'1', '--sha256', sha], 'Archive Git commit'),
                (['--revision', rev, '--sha256', sha], 'FAILED')]:
            with self.subTest(expected=expected):
                failed = subprocess.run(cmd + options, cwd=self.home, env=env, text=True,
                                        stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
                self.assertNotEqual(failed.returncode, 0, failed.stdout)
                self.assertIn(expected, failed.stdout)
                self.assertEqual(self.layout.current.resolve(), generation)
                self.assertEqual(self.layout.plan(False), [])
        _, old_sha = self.write_archive(rev, '26.4.0')
        distro.write_text('#!/bin/sh\n[ "$1" = --version ] && echo "niri 27.01 (unknown commit)"\n')
        failed = subprocess.run(cmd + ['--revision', rev, '--sha256', old_sha], cwd=self.home, env=env,
                                text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        self.assertNotEqual(failed.returncode, 0)
        self.assertIn('does not match stock niri', failed.stdout)
        self.assertEqual(self.layout.current.resolve(), generation)


if __name__ == '__main__':
    unittest.main()
