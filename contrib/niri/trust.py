"""Path checks for the user-local compositor installer and source preparer."""
import os
from pathlib import Path
import stat
import sys


class Refuse(Exception):
    pass


def trusted_dir(path, *, create=False, owned=False):
    """Check top down, before opening or creating any descendant. Never follow links."""
    if not path.is_absolute() or '..' in path.parts:
        raise Refuse(f'Expected an absolute path without ..: {path}')
    uid = os.geteuid()
    for part in (*reversed(path.parents), path):
        try:
            info = part.lstat()
        except FileNotFoundError:
            if not create:
                return False
            try:
                part.mkdir(mode=0o700)
            except FileExistsError:
                pass  # Validate the actual entry, not the one we meant to create.
            info = part.lstat()
        # Under a trusted sticky ancestor (e.g. /tmp), another UID cannot
        # replace the next component after its owner has also been checked.
        sticky_ancestor = part != path and info.st_mode & stat.S_ISVTX
        if (not stat.S_ISDIR(info.st_mode) or info.st_uid not in (0, uid)
                or (info.st_mode & 0o022 and not sticky_ancestor)
                or (part == path and owned and info.st_uid != uid)):
            raise Refuse(f'Unsafe directory owner, permissions or link: {part}')
    return True


def trusted_file(path):
    if not trusted_dir(path.parent):
        return False
    try:
        info = path.lstat()
    except FileNotFoundError:
        return False
    if not stat.S_ISREG(info.st_mode) or info.st_uid != os.geteuid() or info.st_mode & 0o022:
        raise Refuse(f'Unsafe file owner, permissions or link: {path}')
    return True


if __name__ == '__main__':
    try:
        trusted_dir(Path(sys.argv[1]).absolute(), create=True)
    except (OSError, Refuse) as exc:
        sys.exit(f'seekey-stacklife: {exc}')
