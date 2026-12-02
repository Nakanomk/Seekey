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


class InstallerTest(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.home = Path(tmp.name)/'home with spaces'
        self.home.mkdir()
        sandbox_env = {k: v for k, v in os.environ.items() if not k.startswith('GIT_')}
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

    def test_native_archive_survives_original_and_does_not_remember_remote_urls(self):
        self.layout.store(create=True)
        source = self.home/'skia-cpu.tar.gz'
        source.write_bytes(b'local native input')
        env = {'SKIA_BINARIES_URL': 'file://' + str(source)}
        spec = inst.native_archive(env, self.layout.root, self.home, None)
        source.unlink()
        replay = {}
        self.assertEqual(inst.native_archive(replay, self.layout.root, self.home, spec), spec)
        self.assertEqual(env, replay)
        self.assertEqual(Path(env['SKIA_BINARIES_URL'][7:]).read_bytes(), b'local native input')
        remote = {'SKIA_BINARIES_URL': 'https://name:secret@example.invalid/build.tar.gz'}
        self.assertIsNone(inst.native_archive(remote, self.layout.root, self.home, spec))
        reset = {'SKIA_BINARIES_URL': ''}
        self.assertIsNone(inst.native_archive(reset, self.layout.root, self.home, spec))
        self.assertNotIn('SKIA_BINARIES_URL', reset)

    def test_status_probes_distribution_not_path_shadow(self):
        self.legacy()
        distro = self.home/'package/bin/niri'
        distro.parent.mkdir(parents=True)
        distro.write_text('#!/bin/sh\n[ "$1" = --version ] && echo "niri 27.01-1 (abcdef123)"\n')
        distro.chmod(0o755)
        env = dict(os.environ, PATH=str(self.home/'.local/bin') + ':' + os.environ['PATH'])
        status = subprocess.check_output(['bash', inst.PORT/'install.sh', 'status', '--stock-bin', distro],
                                         env=env, text=True)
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
        for options, expected in [([], 'reports commit'),
                (['--revision', rev, '--sha256', '0'*64], 'Invalid archive SHA-256'),
                (['--revision', rev[:-1]+'1', '--sha256', sha], 'Archive Git commit'),
                (['--revision', rev, '--sha256', sha], 'FAILED')]:
            with self.subTest(expected=expected):
                failed = subprocess.run(cmd + options, text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
                self.assertNotEqual(failed.returncode, 0, failed.stdout)
                self.assertIn(expected, failed.stdout)
                self.assertEqual(self.layout.current.resolve(), generation)
                self.assertEqual(self.layout.plan(False), [])
        _, old_sha = self.write_archive(rev, '26.4.0')
        distro.write_text('#!/bin/sh\n[ "$1" = --version ] && echo "niri 27.01 (unknown commit)"\n')
        failed = subprocess.run(cmd + ['--revision', rev, '--sha256', old_sha], text=True,
                                stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        self.assertNotEqual(failed.returncode, 0)
        self.assertIn('does not match stock niri', failed.stdout)
        self.assertEqual(self.layout.current.resolve(), generation)


if __name__ == '__main__':
    unittest.main()
