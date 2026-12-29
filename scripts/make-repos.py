# SPDX-License-Identifier: GPL-2.0-or-later
"""Package sources for the Linux edition (docs/LINUX.md, "Updates"), so updates come with the
system's own update (pacman -Syu, apt upgrade):

  <out>/repo-x86_64/, <out>/repo-aarch64/   pacman repository "pocketspectra": the package and
                                            pocketspectra.db (what repo-add writes, unsigned)
  <out>/repo-apt/                           flat apt repository: the .deb files, Packages(.gz), Release

Each directory becomes the release of the same name; its files are what that release holds.
Usage: python3 -I scripts/make-repos.py <dir with *.pkg.tar.zst and *.deb> <out>
Needs: python3, bsdtar (reads .PKGINFO) and dpkg-deb.
"""
import gzip, hashlib, io, os, shutil, subprocess, sys, tarfile, time

# keys of .PKGINFO -> fields of a repository's desc, in the order repo-add writes them
DESC = [('pkgname', 'NAME'), ('pkgbase', 'BASE'), ('pkgver', 'VERSION'), ('pkgdesc', 'DESC')]
DESC_AFTER = [('url', 'URL'), ('license', 'LICENSE'), ('arch', 'ARCH'), ('builddate', 'BUILDDATE'),
              ('packager', 'PACKAGER'), ('replaces', 'REPLACES'), ('conflict', 'CONFLICTS'),
              ('provides', 'PROVIDES'), ('depend', 'DEPENDS'), ('optdepend', 'OPTDEPENDS'),
              ('makedepend', 'MAKEDEPENDS'), ('checkdepend', 'CHECKDEPENDS')]


def digest(path, algo):
    h = hashlib.new(algo)
    with open(path, 'rb') as f:
        for b in iter(lambda: f.read(1 << 20), b''):
            h.update(b)
    return h.hexdigest()


def pkginfo(path):
    text = subprocess.run(['bsdtar', '-xOf', path, '.PKGINFO'], check=True, capture_output=True).stdout.decode()
    info = {}
    for line in text.splitlines():
        if line.startswith('#') or ' = ' not in line:
            continue
        k, v = line.split(' = ', 1)
        info.setdefault(k, []).append(v)
    return info


def desc(path, info):
    """The desc entry of one package, as repo-add writes it (without %PGPSIG%: unsigned)."""
    def block(name, values):
        return f'%{name}%\n' + ''.join(v + '\n' for v in values) + '\n'
    out = block('FILENAME', [os.path.basename(path)])
    for k, f in DESC:
        out += block(f, info[k])
    out += block('CSIZE', [str(os.path.getsize(path))])
    out += block('ISIZE', info.get('size', ['0']))
    out += block('MD5SUM', [digest(path, 'md5')])
    out += block('SHA256SUM', [digest(path, 'sha256')])
    for k, f in DESC_AFTER:
        if k in info:
            out += block(f, info[k])
    return out


def pacman_db(pkgs, db):
    """pocketspectra.db: a gzip tar with <name>-<version>/desc per package."""
    with tarfile.open(db, 'w:gz') as t:
        for p in pkgs:
            info = pkginfo(p)
            d = f"{info['pkgname'][0]}-{info['pkgver'][0]}"
            dirinfo = tarfile.TarInfo(d)
            dirinfo.type, dirinfo.mode, dirinfo.mtime = tarfile.DIRTYPE, 0o755, int(time.time())
            t.addfile(dirinfo)
            data = desc(p, info).encode()
            fi = tarfile.TarInfo(d + '/desc')
            fi.size, fi.mode, fi.mtime = len(data), 0o644, int(time.time())
            t.addfile(fi, io.BytesIO(data))


def deb_entry(path):
    control = subprocess.run(['dpkg-deb', '-f', path], check=True, capture_output=True).stdout.decode().rstrip('\n')
    return (control + f'\nFilename: ./{os.path.basename(path)}\nSize: {os.path.getsize(path)}\n'
            f'MD5sum: {digest(path, "md5")}\nSHA256: {digest(path, "sha256")}\n')


def apt_repo(debs, out):
    packages = '\n'.join(deb_entry(d) for d in debs)
    with open(os.path.join(out, 'Packages'), 'w') as f:
        f.write(packages)
    with gzip.GzipFile(os.path.join(out, 'Packages.gz'), 'wb', mtime=0) as f:
        f.write(packages.encode())
    archs = sorted({line.split(': ', 1)[1] for line in packages.splitlines() if line.startswith('Architecture: ')})
    rel = ['Origin: Pocket Spectra', 'Label: Pocket Spectra',
           'Date: ' + time.strftime('%a, %d %b %Y %H:%M:%S UTC', time.gmtime()),
           'Architectures: ' + ' '.join(archs), 'Description: Pocket Spectra (Linux edition)']
    for field, algo in (('MD5Sum', 'md5'), ('SHA256', 'sha256')):
        rel.append(field + ':')
        for n in ('Packages', 'Packages.gz'):
            p = os.path.join(out, n)
            rel.append(f' {digest(p, algo)} {os.path.getsize(p):>16} {n}')
    with open(os.path.join(out, 'Release'), 'w') as f:
        f.write('\n'.join(rel) + '\n')


def main(src, out):
    files = sorted(os.listdir(src))
    for arch in ('x86_64', 'aarch64'):
        pkgs = [os.path.join(src, f) for f in files if f.endswith(f'-{arch}.pkg.tar.zst')]
        if not pkgs:
            continue
        d = os.path.join(out, 'repo-' + arch)
        os.makedirs(d, exist_ok=True)
        for p in pkgs:
            shutil.copy2(p, d)
        pacman_db([os.path.join(d, os.path.basename(p)) for p in pkgs], os.path.join(d, 'pocketspectra.db'))
    debs = [os.path.join(src, f) for f in files if f.endswith('.deb')]
    if debs:
        d = os.path.join(out, 'repo-apt')
        os.makedirs(d, exist_ok=True)
        for p in debs:
            shutil.copy2(p, d)
        apt_repo([os.path.join(d, os.path.basename(p)) for p in debs], d)


if __name__ == '__main__':
    main(sys.argv[1], sys.argv[2])
