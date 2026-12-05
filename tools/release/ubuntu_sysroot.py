"""Builds a Linux sysroot from Ubuntu 22.04 (jammy, glibc 2.35) packages, without a container or root:
the .deb files are downloaded from the Ubuntu archive, checked against the sha256 of the archive's package index (whose
own sha256 is checked against the InRelease file), and unpacked (only include/, lib/, share/pkgconfig and
share/wayland-protocols are kept). Absolute symbolic links are made relative to the sysroot.

  python3 ubuntu_sysroot.py OUT_DIR CACHE_DIR [package ...]
      default packages: the C/C++ runtime (glibc, libgcc, libstdc++ 12), Vulkan, and the headers SDL3 builds against
      (X11, Wayland, xkbcommon, EGL/GL, DRM/GBM, ALSA, PulseAudio, PipeWire, udev, D-Bus, libdecor)

The game built against it runs on any distribution with glibc 2.35 or newer (Ubuntu 22.04, Debian 12, Fedora 36...).
"""
import hashlib, io, lzma, os, re, shutil, sys, tarfile

MIRROR = 'https://archive.ubuntu.com/ubuntu'
SUITES = ('jammy-updates', 'jammy')          # (newest first: security / bug fixes of jammy, else the release)
COMPONENTS = ('main', 'universe')
DEFAULT = [
    'libc6-dev', 'linux-libc-dev', 'libgcc-12-dev', 'libstdc++-12-dev', 'libcrypt-dev',
    'libvulkan-dev',
    'libx11-dev', 'libxext-dev', 'libxrandr-dev', 'libxcursor-dev', 'libxi-dev', 'libxfixes-dev', 'libxss-dev',
    'libxtst-dev', 'libxkbcommon-dev', 'libwayland-dev', 'wayland-protocols', 'libegl-dev', 'libgl-dev', 'libgles-dev',
    'libdrm-dev', 'libgbm-dev', 'libasound2-dev', 'libpulse-dev', 'libpipewire-0.3-dev', 'libudev-dev', 'libdbus-1-dev',
    'libdecor-0-dev',
]
# packages never pulled in by dependencies (programs, interpreters: nothing to build against)
SKIP = {'perl', 'perl-base', 'perl-modules-5.34', 'python3', 'python3-minimal', 'python3.10', 'python3.10-minimal',
        'debconf', 'dpkg', 'coreutils', 'bash', 'tzdata', 'systemd', 'libc-bin', 'base-files', 'gcc-12-base',
        'install-info', 'sensible-utils', 'lsb-base', 'adduser', 'passwd', 'login', 'init-system-helpers', 'mount',
        'util-linux', 'ucf', 'dbus', 'pipewire-bin', 'pulseaudio', 'udev', 'xkb-data', 'x11-common', 'libwayland-bin',
        'dconf-service', 'gsettings-desktop-schemas', 'shared-mime-info', 'libglib2.0-bin', 'libglib2.0-data',
        'xdg-user-dirs', 'pkg-config', 'pkgconf', 'cpp', 'cpp-12', 'gcc-12', 'binutils'}
KEEP = re.compile(r'^\./(usr/)?(include|lib|lib64|share/pkgconfig|share/wayland-protocols)(/|$)')


def get(url, tries=3):
    # curl (falls back from IPv6 to IPv4 at once; urllib waited for its timeout on each file on some networks)
    import subprocess
    r = subprocess.run(['curl', '-fsSL', '--retry', str(tries), '--connect-timeout', '20', '-A', 'Inksplash2-sysroot', url],
                       capture_output=True)
    if r.returncode != 0:
        raise OSError(f'download failed ({r.returncode}): {url}: {r.stderr.decode(errors="replace").strip()}')
    return r.stdout


def cached(cache, name, url, sha=None):
    p = os.path.join(cache, name)
    if os.path.exists(p) and (sha is None or hashlib.sha256(open(p, 'rb').read()).hexdigest() == sha):
        return open(p, 'rb').read()
    b = get(url)
    if sha and hashlib.sha256(b).hexdigest() != sha:
        sys.exit(f'sha256 mismatch: {url}')
    open(p + '.part', 'wb').write(b); os.replace(p + '.part', p)
    return b


def index(cache):
    """package -> fields, newest suite first"""
    pk = {}
    for suite in SUITES:
        rel = get(f'{MIRROR}/dists/{suite}/InRelease').decode()
        shas = {}
        sec = False
        for line in rel.splitlines():
            if line.startswith('SHA256:'):
                sec = True; continue
            if sec:
                if not line.startswith(' '):
                    sec = False; continue
                h, _, path = line.split()
                shas[path] = h
        for comp in COMPONENTS:
            path = f'{comp}/binary-amd64/Packages.xz'
            raw = cached(cache, f'{suite}_{comp}_Packages.xz', f'{MIRROR}/dists/{suite}/{path}', shas[path])
            for block in lzma.decompress(raw).decode('utf-8', 'replace').split('\n\n'):
                f = {}
                key = None
                for line in block.splitlines():
                    if line.startswith(' ') and key:
                        f[key] += '\n' + line
                    elif ':' in line:
                        key, v = line.split(':', 1); f[key] = v.strip()
                if 'Package' in f and f['Package'] not in pk:
                    pk[f['Package']] = f
                for prov in (f.get('Provides') or '').split(','):
                    name = prov.strip().split(' ')[0]
                    if name and ('virtual:' + name) not in pk:
                        pk['virtual:' + name] = f
    return pk


def resolve(pk, roots):
    out, todo = {}, list(roots)
    while todo:
        name = todo.pop()
        if name in out or name in SKIP:
            continue
        f = pk.get(name) or pk.get('virtual:' + name)
        if not f:
            print(f'  (not found: {name})'); continue
        out[f['Package']] = f
        out[name] = f
        for dep in (f.get('Depends', '') + ',' + f.get('Pre-Depends', '')).split(','):
            alts = [a.strip().split(' ')[0].split(':')[0] for a in dep.split('|') if a.strip()]
            if alts:
                pick = next((a for a in alts if a in pk or 'virtual:' + a in pk), alts[0])
                todo.append(pick)
    return {f['Package']: f for f in out.values()}


def unpack_deb(b, root):
    # ar archive: debian-binary, control.tar.*, data.tar.*
    assert b[:8] == b'!<arch>\n'
    off = 8
    while off < len(b):
        name = b[off:off + 16].decode().strip().rstrip('/')
        size = int(b[off + 48:off + 58].decode().strip())
        data = b[off + 60:off + 60 + size]
        off += 60 + size + (size & 1)
        if name.startswith('data.tar'):
            if name.endswith('.zst'):
                import subprocess
                data = subprocess.run(['zstd', '-dc'], input=data, capture_output=True, check=True).stdout
                mode = 'r|'
            else:
                mode = 'r|xz' if name.endswith('.xz') else 'r|gz' if name.endswith('.gz') else 'r|'
            # (one streaming pass: getmembers() then extractfile() re-reads a compressed stream from the start for each file)
            with tarfile.open(fileobj=io.BytesIO(data), mode=mode) as t:
                for m in t:
                    if not KEEP.match(m.name) or '..' in m.name.split('/'):
                        continue
                    dst = os.path.join(root, m.name[2:])
                    if m.isdir():
                        os.makedirs(dst, exist_ok=True)
                    elif m.issym():
                        os.makedirs(os.path.dirname(dst), exist_ok=True)
                        target = m.linkname
                        if target.startswith('/'):   # absolute -> relative to the sysroot
                            target = os.path.relpath(os.path.join(root, target[1:]), os.path.dirname(dst))
                        if os.path.lexists(dst):
                            os.remove(dst)
                        os.symlink(target, dst)
                    elif m.isfile():
                        os.makedirs(os.path.dirname(dst), exist_ok=True)
                        with open(dst, 'wb') as o:
                            o.write(t.extractfile(m).read())
                        os.chmod(dst, m.mode & 0o755 | 0o644)


def main():
    if len(sys.argv) < 3:
        sys.exit(__doc__)
    out, cache = os.path.abspath(sys.argv[1]), os.path.abspath(sys.argv[2])
    roots = sys.argv[3:] or DEFAULT
    os.makedirs(cache, exist_ok=True)
    print('reading the Ubuntu 22.04 package index...')
    pk = index(cache)
    pkgs = resolve(pk, roots)
    print(f'{len(pkgs)} packages')
    shutil.rmtree(out, ignore_errors=True)
    os.makedirs(out)
    # downloads in parallel, then unpacked one after the other (the order matters for files shipped by two packages)
    from concurrent.futures import ThreadPoolExecutor
    names = sorted(pkgs)

    def dl(name):
        f = pkgs[name]
        cached(cache, os.path.basename(f['Filename']), f'{MIRROR}/{f["Filename"]}', f['SHA256'])
    with ThreadPoolExecutor(8) as ex:
        for i, _ in enumerate(ex.map(dl, names)):
            if i % 20 == 0:
                print(f'  downloaded {i + 1}/{len(names)}', flush=True)
    total = 0
    for name in names:
        f = pkgs[name]
        b = cached(cache, os.path.basename(f['Filename']), f'{MIRROR}/{f["Filename"]}', f['SHA256'])
        total += len(b)
        unpack_deb(b, out)
    # the multiarch linker scripts name /lib/x86_64-linux-gnu/...: lld prefixes them with the sysroot (kept as they are)
    with open(os.path.join(out, 'PACKAGES.txt'), 'w') as o:
        for name in sorted(pkgs):
            o.write(f'{name} {pkgs[name]["Version"]}\n')
    print(f'sysroot: {out} ({total >> 20} MB of packages)')


if __name__ == '__main__':
    main()
