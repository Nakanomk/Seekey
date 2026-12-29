"""Implementation of install.sh. All public links point through one generation selector."""
import argparse
import contextlib
import fcntl
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile

PORT = Path(__file__).resolve().parent
# Direct execution uses python -I -S. Allow only our own tree for sibling imports.
sys.path.append(str(PORT))
from trust import Refuse, trusted_dir, trusted_file

SOURCE = PORT.parent.parent
MARKER = 'seekey-stacklife local generations v1\n'


def output(*cmd):
    return subprocess.check_output(cmd, text=True).strip()


def link(path):
    if path.is_symlink():
        return os.readlink(path)
    if path.exists():
        raise Refuse(f'Not a managed symlink: {path}')
    return None


class Layout:
    def __init__(self):
        home = Path.home()
        data = Path(os.environ.get('XDG_DATA_HOME') or home/'.local/share')
        config = Path(os.environ.get('XDG_CONFIG_HOME') or home/'.config')
        self.cache = Path(os.environ.get('XDG_CACHE_HOME') or home/'.cache')/'seekey-stacklife'
        for path in (home, data, config, self.cache):
            if not path.is_absolute() or any(ord(c) < 32 for c in str(path)):
                raise Refuse(f'Expected an absolute path without control characters: {path!r}')
        self.root = data/'seekey-stacklife-releases'
        self.current = self.root/'current'
        self.legacy = data/'seekey-stacklife'
        self.public = {
            home/'.local/bin/niri': 'bin/niri', home/'.local/bin/seekey': 'bin/seekey',
            data/'applications/dev.seekey.desktop': 'share/applications/dev.seekey.desktop',
            config/'systemd/user/niri.service.d/80-seekey-stacklife.conf': 'niri-session.conf',
        }

    def store(self, create=False):
        marker = self.root/'.seekey-store'
        if not trusted_dir(self.root, owned=True):
            if not create:
                return False
            trusted_dir(self.root.parent, create=True)
            self.root.mkdir(mode=0o700)
            with marker.open('x') as stream:
                stream.write(MARKER)
        if not trusted_file(marker) or marker.read_text() != MARKER:
            raise Refuse(f'Unrecognized installation directory; leaving it alone: {self.root}')
        return True

    def selected(self):
        name = link(self.current)
        if name is None:
            return None, {}
        generation = self.root/name
        if (not re.fullmatch(r'generation-[a-zA-Z0-9_-]+', name)
                or not trusted_dir(generation, owned=True)
                or not all(trusted_file(generation/rel) for rel in ('build.json', *self.public.values()))):
            raise Refuse(f'Unrecognized selector: {self.current} -> {name}')
        return name, json.loads((generation/'build.json').read_text())

    def is_legacy(self):
        try:
            return all(trusted_file(self.legacy/p) for p in (*self.public.values(), 'rollback'))
        except Refuse:
            return False

    def classify(self, path, rel):
        try:
            old = link(path)
        except Refuse:
            return 'foreign'
        if old is None:
            return 'absent'
        if old == str(self.current/rel):
            return 'managed'
        if old == str(self.legacy/rel) and self.is_legacy():
            return 'legacy'
        return 'foreign'

    def plan(self, adopt, stock=False):
        changes = []
        for path, rel in self.public.items():
            trusted_dir(path.parent)
            kind = self.classify(path, rel)
            if kind == 'foreign' or (kind == 'legacy' and not adopt):
                if stock:
                    print(f'Leaving {kind} entry unchanged: {path}', file=sys.stderr)
                    continue
                hint = ' (pass --adopt-legacy to adopt this layout)' if kind == 'legacy' else ''
                raise Refuse(f'Refusing to replace {kind} entry: {path}{hint}')
            old = {'absent': None, 'managed': str(self.current/rel), 'legacy': str(self.legacy/rel)}[kind]
            new = None if stock else str(self.current/rel)
            if old != new:
                changes.append((path, old, new))
        return changes


def change_link(path, old, new):
    if link(path) != old:
        raise Refuse(f'Link changed while preparing the installation: {path}')
    if new is None:
        path.unlink()
    elif old is None:
        trusted_dir(path.parent, create=True)
        path.symlink_to(new)  # Never replaces a concurrently created file.
    else:
        with tempfile.TemporaryDirectory(dir=path.parent, prefix='.seekey-switch-') as tmp:
            swap = Path(tmp)/'link'
            swap.symlink_to(new)
            os.replace(swap, path)


def transact(changes):
    done = []
    try:
        for path, old, new in changes:
            change_link(path, old, new)
            done.append((path, new, old))
    except BaseException:
        for undo in reversed(done):
            change_link(*undo)
        raise


def packaged(path, layout):
    if not path.is_absolute():
        raise Refuse('--stock-bin must be the absolute path to the distribution executable')
    for local in layout.public:
        if path == local or (local.exists() and path.exists() and path.samefile(local)
                             and layout.classify(local, layout.public[local]) in ('legacy', 'managed')):
            raise Refuse(f'Not a stock executable: {path}')
    if any(path.resolve().is_relative_to(p.resolve()) for p in (layout.root, layout.legacy)):
        raise Refuse(f'Not a stock executable: {path}')
    raw = output(path, '--version')
    match = re.fullmatch(r'niri (\d+\.\d+(?:\.\d+)?)(?:-\d+(?:\.\d+)*)?(?: \((unknown commit|[a-fA-F0-9]{7,40})\))?', raw)
    if not match:
        raise Refuse(f'Cannot identify the packaged niri version/revision: {raw!r}')
    version, commit = match.groups()
    numbers = [int(i) for i in version.split('.')]
    if len(numbers) == 2:
        numbers.append(0)
    return raw, '.'.join(map(str, numbers)), None if commit in (None, 'unknown commit') else commit.lower()


def check_revision(rev, sha, commit):
    if not re.fullmatch('[0-9a-f]{40}', rev) or not re.fullmatch('[0-9a-f]{64}', sha):
        raise Refuse('Expected a full lowercase Git revision and archive SHA-256')
    if commit and not rev.startswith(commit):
        raise Refuse(f'Stock niri reports commit {commit}, not {rev}. Supply the matching --revision and --sha256.')


def release_number(version):
    major, minor, patch = map(int, version.split('.'))
    return f'{major}.{minor:02}' + (f'.{patch}' if patch else '')


def release_archive(work, stock, local_repo):
    """Resolve only the installed release's tag, never origin/HEAD or latest."""
    tag = 'v' + release_number(stock[1])
    ref = f'refs/tags/{tag}'
    if local_repo is not None and not local_repo.is_dir():
        raise Refuse('--upstream-git must name a trusted local niri repository directory')
    remote = str(local_repo.resolve()) if local_repo is not None else 'https://github.com/niri-wm/niri.git'
    repo = work/'upstream.git'
    # Prevent inherited GIT_DIR, worktree or object-directory overrides from
    # turning this fetch into a mutation of the invoking user's repository.
    env = {k: v for k, v in os.environ.items() if not k.startswith('GIT_')}
    env['GIT_TERMINAL_PROMPT'] = '0'
    git = ['git', '--git-dir', str(repo)]
    subprocess.run(['git', 'init', '--bare', '--quiet', repo], env=env, check=True)
    print(f'Checking {ref} against {stock[0]}…', flush=True)
    try:
        subprocess.run([*git, '-c', 'fetch.fsckObjects=true', 'fetch', '--no-tags', '--no-recurse-submodules', '--depth=1',
                        '--', remote, f'+{ref}:{ref}'], env=env, check=True)
        rev = subprocess.check_output([*git, 'rev-parse', '--verify', ref + '^{commit}'],
                                      env=env, text=True).strip()
    except subprocess.CalledProcessError as error:
        raise Refuse(f'Could not resolve exact upstream {tag}; use a verified --revision and --sha256') from error
    if not stock[2] or not rev.startswith(stock[2]):
        raise Refuse(f'Upstream {tag} is {rev}, not the stock commit {stock[2]}; use a verified --revision and --sha256')
    archive = work/'upstream.tar.gz'
    subprocess.run([*git, 'archive', '--format=tar.gz', f'--prefix=niri-{rev}/',
                    '-o', archive, rev], env=env, check=True)
    return rev, digest(archive), archive


def digest(path):
    with path.open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


def native_archive(env, root, work, previous):
    """Give rust-skia a private snapshot; persist only explicitly selected local inputs."""
    url = env.get('SKIA_BINARIES_URL')
    snapshot = work/'native-input'
    if url == '':
        del env['SKIA_BINARIES_URL']
        return None
    if url is not None:
        # 0.93.1 strips file:// and passes the remainder directly to fs::read;
        # it expects literal paths, not percent-encoded paths.
        if not url.startswith('file:///') or '?' in url or '#' in url:
            return None
        src = Path(url.removeprefix('file://'))
        if not src.is_file():
            return None
        shutil.copyfile(src, snapshot)
        spec = {'filename': src.name, 'sha256': digest(snapshot)}
    elif previous:
        spec = previous
    else:
        return None
    name, sha = spec['filename'], spec['sha256']
    if not name or name == '..' or name != Path(name).name or not re.fullmatch('[0-9a-f]{64}', sha):
        raise Refuse('Invalid saved Skia archive identity')
    asset = root/'skia-inputs'/sha/name
    if trusted_file(asset):
        check = asset  # An explicitly supplied snapshot was already hashed above.
        if url is None:
            shutil.copyfile(asset, snapshot)
            check = snapshot  # Hash the bytes Cargo will use, not the mutable cache.
        if digest(check) != sha:
            raise Refuse('Saved Skia archive has changed; supply a verified local file or clear SKIA_BINARIES_URL')
    elif url is None:
        raise Refuse('Saved Skia archive is missing; supply a verified local file or clear SKIA_BINARIES_URL')
    else:
        trusted_dir(asset.parent, create=True, owned=True)
        # Publish a complete, separate inode without replacing an existing archive.
        with tempfile.NamedTemporaryFile(dir=asset.parent) as tmp, snapshot.open('rb') as source:
            shutil.copyfileobj(source, tmp)
            tmp.flush()
            os.link(tmp.name, asset)
    env['SKIA_BINARIES_URL'] = 'file://' + str(snapshot)
    return spec


def stock_file(path):
    stat = path.stat()
    return [stat.st_dev, stat.st_ino, stat.st_size, stat.st_mtime_ns]


def snapshot(src, dest):
    # Only build inputs. No untracked build products, working configuration, or .git.
    for name in ('LICENSE', 'Makefile', 'seekey.ini.example'):
        shutil.copy2(src/name, dest/name)
    for name in ('src', 'protocols', 'data', 'po'):
        shutil.copytree(src/name, dest/name, ignore=shutil.ignore_patterns('*.o', '*.d', '*~', '*.bak'))
    port = dest/'contrib/niri'
    port.mkdir(parents=True)
    for name in ('install.sh', 'installer.py', 'trust.py', 'prepare.sh', 'unpack.py', 'stacklife-material.patch', 'README.md'):
        shutil.copy2(src/'contrib/niri'/name, port/name)
    for name in ('src', 'licenses'):
        shutil.copytree(src/'contrib/niri'/name, port/name)


def cargo_target(base):
    # Never execute artifacts inherited from a general-purpose target tree.
    # Keep incremental builds in a new, dedicated, owner-only subdirectory.
    trusted_dir(base, create=True, owned=True)
    target = base/'seekey-private-v1'
    marker = target/'.seekey-target'
    try:
        target.mkdir(mode=0o700)
    except FileExistsError:
        trusted_dir(target, owned=True)
    else:
        with marker.open('x') as stream:
            stream.write('seekey cargo target v1\n')
    if (target.lstat().st_mode & 0o077 or not trusted_file(marker)
            or marker.read_text() != 'seekey cargo target v1\n'):
        raise Refuse(f'Unrecognized or non-private Cargo target; use a new empty cache: {target}')
    return target


def cargo_build(src, env, defaults, features):
    cmd = ['cargo', 'build', '--manifest-path', str(src/'Cargo.toml'), '--release', '--locked',
           '--bin', 'niri', '--message-format=json-render-diagnostics']
    if not defaults:
        cmd.append('--no-default-features')
    if features:
        cmd.extend(['--features', features])
    # Use Cargo's actual artifact path (configuration may set a target triple).
    binary = None
    with subprocess.Popen(cmd, cwd='/', env=env, stdout=subprocess.PIPE, text=True) as proc:
        for line in proc.stdout:
            msg = json.loads(line)
            if (msg['reason'] == 'compiler-artifact' and msg['target']['name'] == 'niri'
                    and msg.get('executable')):
                binary = Path(msg['executable'])
        if proc.wait():
            raise Refuse('Cargo build failed; existing installation unchanged')
    target = Path(env['CARGO_TARGET_DIR'])
    if binary is None or not binary.is_relative_to(target) or not trusted_file(binary):
        raise Refuse('Cargo did not produce a trusted niri executable inside its target directory')
    return binary


def integration(bundle, layout):
    # systemd and Desktop Entry Exec each have their own escaping grammar.
    niri = str(layout.current/'bin/niri').replace('\\', '\\\\').replace('"', '\\"').replace('%', '%%').replace('$', '$$')
    (bundle/'niri-session.conf').write_text(f'[Service]\nExecStart=\nExecStart="{niri}" --session\n')
    seekey = str(layout.current/'bin/seekey')
    key = lambda s: s.replace('\\', '\\\\')
    quoted = key(re.sub(r'([\\"`$])', r'\\\1', seekey.replace('%', '%%')))
    menu = bundle/'share/applications/dev.seekey.desktop'
    text = re.sub(r'^Exec=seekey(?= |$)', lambda _: f'Exec="{quoted}"', menu.read_text(), flags=re.M)
    menu.write_text(re.sub('^TryExec=seekey$', lambda _: 'TryExec=' + key(seekey), text, flags=re.M))


def build(args, layout, previous, recorded):
    links = layout.plan(args.adopt_legacy)
    identity = stock_file(args.stock_bin)
    stock = packaged(args.stock_bin, layout)
    if bool(args.revision) != bool(args.sha256):
        raise Refuse('--revision and --sha256 must be supplied together')
    if args.revision:
        rev, sha = args.revision, args.sha256
    elif recorded:
        rev, sha = recorded['revision'], recorded['sha256']
    else:
        rev, sha = output('bash', PORT/'prepare.sh', '--pin').split()
    if (recorded and not args.revision and
            tuple(map(int, stock[1].split('.'))) < tuple(map(int, recorded['version'].split('.')))):
        raise Refuse('Distro version is older than the selected build. Use stock, or explicitly pin the verified older source.')
    if (not stock[2] and not args.revision and
            (not recorded or recorded['version'] != stock[1] or recorded['stock_file'] != identity)):
        raise Refuse('This distribution binary reports no commit. Check its package recipe and supply --revision and --sha256.')
    defaults = recorded.get('defaults', True) if args.defaults is None else args.defaults
    features = recorded.get('features', '') if args.features is None else args.features
    env = os.environ.copy()
    target = str(cargo_target(Path(env.get('CARGO_TARGET_DIR') or layout.cache/'target')))
    env.update(SEEKEY_NIRI_STOCK_VERSION=stock[1], CARGO_TARGET_DIR=target,
               CARGO_BUILD_BUILD_DIR=target, SEEKEY_NIRI_ARCHIVE_CACHE=str(layout.cache/'archives'))
    env.pop('NIRI_BUILD_VERSION_STRING', None)
    with tempfile.TemporaryDirectory(prefix='.preparing-', dir=layout.root) as tmp:
        work = Path(tmp)
        archive = args.archive
        if not args.revision and not archive and stock[2] and not rev.startswith(stock[2]):
            rev, sha, archive = release_archive(work, stock, args.upstream_git)
        check_revision(rev, sha, stock[2])
        if not archive and recorded and (rev, sha) == (recorded['revision'], recorded['sha256']):
            archive = layout.root/previous/'upstream.tar.gz'
            if not trusted_file(archive):
                raise Refuse('Saved niri archive is missing; supply a verified --archive')
        env['NIRI_BUILD_COMMIT'] = rev
        prepared = work/'prepared'
        src = prepared/'src'
        bundle = work/'bundle'
        saved = bundle/'source'
        saved.mkdir(parents=True)
        snapshot(SOURCE, saved)
        subprocess.run(['bash', saved/'contrib/niri/prepare.sh', '--with-archive', prepared,
                        archive or '-', rev, sha], env=env, check=True)
        (prepared/'upstream.tar.gz').rename(bundle/'upstream.tar.gz')
        version = stock[1]  # prepare.sh checked the actual source manifest before patching.
        skia = native_archive(env, layout.root, work, recorded.get('skia'))
        binary = cargo_build(src, env, defaults, features)
        expected = f'niri {release_number(version)} ({rev})'
        (bundle/'bin').mkdir(parents=True)
        # Validate the private copy, not the mutable target-dir path.
        shutil.copy2(binary, bundle/'bin/niri')
        if output(bundle/'bin/niri', '--version') != expected:
            raise Refuse('Built niri did not report the expected version and source revision')
        subprocess.run([bundle/'bin/niri', 'validate', '-c', src/'resources/default-config.kdl'], check=True)

        seekey = work/'seekey'
        shutil.copytree(saved, seekey, ignore=shutil.ignore_patterns('contrib'))
        subprocess.run(['make', '-j', str(min(8, len(os.sched_getaffinity(0)))), 'install', 'PREFIX=', 'DESTDIR=../bundle'], cwd=seekey, check=True)
        # --help exits before GTK initialization or opening an input device.
        subprocess.run([bundle/'bin/seekey', '--help'], check=True, stdout=subprocess.DEVNULL)
        integration(bundle, layout)
        shutil.copy2(src/'Cargo.lock', bundle/'Cargo.lock')
        (bundle/'build.json').write_text(json.dumps(dict(stock=stock[0], version=version, revision=rev,
            stock_file=identity, sha256=sha, defaults=defaults, features=features, skia=skia), indent=2) + '\n')
        generation = Path(tempfile.mkdtemp(prefix='generation-', dir=layout.root))
        try:
            os.replace(bundle, generation)
            if (stock_file(args.stock_bin) != identity or packaged(args.stock_bin, layout) != stock
                    or layout.plan(args.adopt_legacy) != links):
                raise Refuse('Stock niri or the activation links changed during the build; retry')
            switch = (layout.current, previous, generation.name)
            transact([switch, *links] if previous is None else [*links, switch])
        except BaseException:
            if link(layout.current) != generation.name:
                shutil.rmtree(generation)
            raise
    print(f'Selected {generation}. No session restarted; see README for the next login.')


def main():
    parser = argparse.ArgumentParser(description='Build and select the user-local Seekey/niri port. Never starts or reloads services.')
    sub = parser.add_subparsers(dest='cmd', required=True)
    for name in ('install', 'update', 'status', 'stock'):
        p = sub.add_parser(name, aliases=['rollback'] if name == 'stock' else [])
        if name != 'stock':
            p.add_argument('--stock-bin', type=Path, default=Path('/usr/bin/niri'), help='absolute distribution binary, not a PATH lookup')
        if name != 'status':
            p.add_argument('--adopt-legacy', action='store_true', help='recognize the original seekey-stacklife links')
        if name in ('install', 'update'):
            p.add_argument('--archive', help='verified upstream git tar.gz (otherwise cache or fetch by commit)')
            p.add_argument('--upstream-git', type=Path, help='trusted local Git repository instead of official upstream for release tag resolution')
            p.add_argument('--revision', help='full Git commit matching the distribution package')
            p.add_argument('--sha256', help='trusted archive digest for that revision')
            p.add_argument('--features', help='additional Cargo features, comma-separated')
            p.add_argument('--default-features', action=argparse.BooleanOptionalAction, dest='defaults', default=None)
    args = parser.parse_args()
    if args.cmd == 'rollback':
        args.cmd = 'stock'
    layout = Layout()
    if args.cmd == 'status':
        exists = layout.store()
        selected, metadata = layout.selected() if exists else (None, {})
        stock = packaged(args.stock_bin, layout)
        print(f'Stock: {args.stock_bin} -> {stock[0]}')
        print(f'Selected generation: {selected or "none"}')
        if metadata:
            print(f'Built for: {metadata["stock"]}; revision: {metadata["revision"]}; archive: {metadata["sha256"]}')
            if stock[0] != metadata['stock'] or stock_file(args.stock_bin) != metadata['stock_file']:
                print('Distribution binary changed: update before using the local session again.')
        for path, rel in layout.public.items():
            print(f'{layout.classify(path, rel):8} {path}')
        return
    if os.geteuid() == 0:
        raise Refuse('Run as the desktop user, never root')
    os.umask(0o077)  # New generation and build-cache contents are private to this desktop user.
    exists = layout.store(create=args.cmd != 'stock')
    # Lock the store directory itself: do not overwrite any user lock file.
    with contextlib.ExitStack() as cleanup:
        if exists:
            fd = os.open(layout.root, os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW)
            cleanup.callback(os.close, fd)
            fcntl.flock(fd, fcntl.LOCK_EX)
        if args.cmd == 'stock':
            changes = layout.plan(args.adopt_legacy, stock=True)
            if not exists:
                changes = [c for c in changes if c[1] is not None and c[1].startswith(str(layout.legacy) + '/')]
            transact(changes)
            print('Owned activation links removed. Binaries, settings, and running sessions were left alone.')
        else:
            name, metadata = layout.selected()
            build(args, layout, name, metadata)


if __name__ == '__main__':
    try:
        main()
    except (Refuse, OSError, subprocess.CalledProcessError) as exc:
        sys.exit(f'seekey-stacklife: {exc}')
