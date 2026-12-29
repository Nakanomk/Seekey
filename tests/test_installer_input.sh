#!/usr/bin/env bash
# Run with bash. Requires bubblewrap with user namespaces; no host fallback.
set -euo pipefail
root=$(cd -- "$(dirname -- "$0")/.." && pwd)
exec bwrap --unshare-all --die-with-parent --new-session --uid 0 --gid 0 \
    --ro-bind /usr /usr --tmpfs /usr/local --symlink usr/bin /bin \
    --ro-bind-try /lib /lib --ro-bind-try /lib64 /lib64 --dev /dev --proc /proc \
    --tmpfs /etc --dir /etc/udev/rules.d --tmpfs /home --dir /home/test \
    --tmpfs /work --dir /work/data/bongocat --tmpfs /tmp \
    --ro-bind "$root/install.sh" /work/install.sh --chdir /work \
    --clearenv --setenv HOME /home/test --setenv PATH /usr/bin:/bin \
    /bin/bash -euo pipefail <<'TEST'
trap 'echo "Installer input test failed at sandbox line $LINENO" >&2' ERR
# Only the installer is under test. Supply a built artifact and build-tool
# results; keep install, file comparison and removal real in the namespace.
printf 'test artifact\n' > seekey
: > seekey.ini.example
: > data/bongocat/LICENSE-MIT
: > data/dev.seekey.desktop
mkdir -p po locale/{zh_CN,extra}/LC_MESSAGES
printf 'zh_CN\n' > po/LINGUAS
printf 'translation\n' > locale/zh_CN/LC_MESSAGES/seekey.mo
printf 'stale build\n' > locale/extra/LC_MESSAGES/seekey.mo
mkdir tools
for tool in make pkg-config gcc xgettext msgmerge msgfmt glib-compile-resources wayland-scanner; do
    ln -s /usr/bin/true "tools/$tool"
done
printf '#!/bin/sh\necho "$0" >> /work/forbidden\nexit 1\n' > tools/forbidden
chmod +x tools/forbidden
for tool in sudo udevadm setfacl groupadd usermod gpasswd; do
    ln -s forbidden "tools/$tool"
done
export PATH="/work/tools:$PATH"
installer() { /bin/bash /work/install.sh --no-deps "$@"; }
rules=/etc/udev/rules.d
acl=$rules/70-seekey-input.rules
legacy=$rules/99-seekey.rules
cat > stock-acl <<'RULE'
# Seekey: prefer an active-session ACL, with the input group as fallback.
KERNEL=="event*", SUBSYSTEM=="input", TAG+="uaccess", GROUP="input", MODE="0660"
RULE
cat > stock-group <<'RULE'
# seekey: allow members of the input group to access /dev/input/event*
KERNEL=="event*", SUBSYSTEM=="input", GROUP="input", MODE="0660"
RULE
cat > stock-group-early <<'RULE'
# seekey: allow members of the input group to read /dev/input/event*
KERNEL=="event*", SUBSYSTEM=="input", GROUP="input", MODE="0640"
RULE

# Neither prefix grants raw input. Uninstall must leave unrelated user data.
for scope in --user --system; do
    prefix=$HOME/.local
    if [[ $scope == --system ]]; then prefix=/usr/local; fi
    translations=$prefix/share/locale
    mkdir -p "$translations/extra/LC_MESSAGES"
    printf 'custom translation\n' > "$translations/extra/LC_MESSAGES/seekey.mo"
    installer "$scope"
    cmp seekey "$prefix/bin/seekey"
    cmp locale/zh_CN/LC_MESSAGES/seekey.mo "$translations/zh_CN/LC_MESSAGES/seekey.mo"
    [[ -z $(ls -A "$rules") ]]
    printf 'user data\n' > "$prefix/share/seekey/local.ini"
    installer "$scope" --uninstall
    [[ ! -e $prefix/bin/seekey && -f $prefix/share/seekey/local.ini ]]
    [[ ! -e $translations/zh_CN/LC_MESSAGES/seekey.mo ]]
    [[ $(<"$translations/extra/LC_MESSAGES/seekey.mo") == 'custom translation' ]]
done

# A port-managed desktop link must not be replaced, even during an update.
# Detect the conflict before replacing a regular binary earlier in the list.
prefix=$HOME/.local
menu=$prefix/share/applications/dev.seekey.desktop
printf 'previous binary\n' > "$prefix/bin/seekey"
ln -s /work/data/dev.seekey.desktop "$menu"
if installer; then echo "Overwrote linked desktop entry" >&2; exit 1; fi
[[ $(<"$prefix/bin/seekey") == 'previous binary' ]]
rm "$prefix/bin/seekey"
ln -s /missing "$prefix/bin/seekey"
messages=$prefix/share/locale/zh_CN/LC_MESSAGES
rmdir "$messages"
mkdir private
printf 'private translation\n' > private/seekey.mo
ln -s /work/private "$messages"
installer --uninstall
[[ -L $menu && -L $prefix/bin/seekey && -L $messages ]]
[[ $(<private/seekey.mo) == 'private translation' ]]
rm "$menu" "$prefix/bin/seekey" "$messages"

# Exact historical copies: dry-run and --no-input preserve them; ordinary
# install removes both, while uninstall also recognizes the older 0640 rule.
cp stock-acl "$acl"; cp stock-group "$legacy"
installer --dry-run
installer --no-input
installer --no-input --uninstall
cmp stock-acl "$acl"; cmp stock-group "$legacy"
installer
[[ ! -e $acl && ! -e $legacy ]]
cp stock-group-early "$legacy"
installer --uninstall
[[ ! -e $legacy ]]

# A project header or a symlink to pristine bytes is not proof of ownership.
cp stock-acl custom; printf '# local policy\n' >> custom
cp custom "$acl"; ln -s /work/stock-group "$legacy"
installer --system
installer --system --uninstall
cmp custom "$acl"
[[ -L $legacy && $(readlink "$legacy") == /work/stock-group ]]
rm "$legacy"; ln -s /missing "$legacy"
installer --uninstall
[[ -L $legacy ]]
for option in --input-group --force; do
    if installer "$option"; then echo "Accepted obsolete $option" >&2; exit 1; fi
done
[[ ! -e /work/forbidden ]]
printf 'Installer input migration checks passed.\n'
TEST
