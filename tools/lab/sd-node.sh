#!/usr/bin/env bash
# Run inside ONE VS node. Also works via docker exec -i ... bash -s -- ...
set -euo pipefail
exec python3 - "$@" <<'PY'
import fcntl
import hashlib
import json
import os
from pathlib import Path, PurePosixPath
import re
import shutil
import signal
import stat
import subprocess
import sys
import tarfile
import tempfile
import time

ROOT = Path('/opt/switch-driver')
PID = ROOT/'shadow.pid'
PROC = Path('/proc')
PROFILE = Path('/usr/share/sonic/hwsku/sai.profile')
VERSION = Path('/etc/sonic/sonic_version.yml')
EXE = 'bin/switch-driver'
DUMP = Path('/var/log/swss/switch-driver.json')
LOG = DUMP.with_suffix('.log')


def require(ok, why):
    if not ok:
        raise RuntimeError(why)


def link(name):
    path = ROOT/name
    if not path.is_symlink():
        require(not path.exists(), 'unmanaged deployment directory')
        return None
    p = path.resolve(strict=True)
    require(p.parent == ROOT/'releases' and re.fullmatch('[0-9a-f]{64}', p.name), 'invalid release pointer')
    return p


def point(name, version):
    dest = ROOT/name
    if not version:
        dest.unlink(missing_ok=True)
        return
    tmp = ROOT/('.' + name + '.' + str(os.getpid()))
    tmp.symlink_to(version)
    tmp.replace(dest)


def processes():
    for p in PROC.glob('[0-9]*'):
        try:
            if (p/'cmdline').read_bytes():
                yield int(p.name), (p/'comm').read_text(errors='replace').strip()
        except (FileNotFoundError, ProcessLookupError):
            continue


def managed():
    try:
        pid = int(PID.read_text())
        if pid <= 1:
            return None
        proc = PROC/str(pid)
        args = (proc/'cmdline').read_bytes().split(b'\0')
        if args[1:3] != [b'--mode', b'shadow']:
            return None
        current = link('current')
        if current and (proc/'exe').resolve(strict=True) == current/EXE:
            return pid
    except (ProcessLookupError, FileNotFoundError, ValueError):
        # A restarted container may have recycled a PID. Never signal it.
        return None


def preflight(stopping=False):
    require(re.search(r'''(?m)^\s*asic_type:\s*['"]?vs['"]?\s*$''', VERSION.read_text()), 'not a SONiC VS node')
    require(os.getenv('SD_MODE', 'off') in ('off', ''), 'only a stock node with SD_MODE=off is supported')
    if stopping:
        return
    procs = list(processes())
    names = {name for _, name in procs}
    require({'orchagent','syncd'} <= names, 'stock orchagent and syncd must be running')
    own = managed()
    require(all(pid == own for pid, name in procs if name == 'switch-driver'), 'unmanaged driver detected')
    require(PROFILE.is_file(), 'missing VS profile')


def digest_tree(path):
    """Detect a partial or modified installation before reusing it."""
    digest = hashlib.sha256()
    for p in sorted(path.rglob('*')):
        meta = p.lstat()
        digest.update(os.fsencode(p.relative_to(path)) + b'\0')
        digest.update(str(meta.st_mode).encode() + b'\0')
        if stat.S_ISLNK(meta.st_mode):
            digest.update(os.fsencode(os.readlink(p)) + b'\0')
        elif stat.S_ISREG(meta.st_mode):
            digest.update(str(meta.st_size).encode() + b'\0')
            with p.open('rb') as f:
                while chunk := f.read(1024*1024):
                    digest.update(chunk)
        else:
            require(stat.S_ISDIR(meta.st_mode), 'unexpected file in release')
    return digest.hexdigest()


def check_release(path):
    stamp = path.with_suffix('.sha256')
    require(not path.is_symlink() and (path/EXE).is_file() and (path/'VERSION').is_file()
            and not stamp.is_symlink() and stamp.is_file() and stamp.read_text() == digest_tree(path),
            'damaged installed bundle: ' + path.name)


def unpack(archive, expected):
    require(re.fullmatch('[0-9a-f]{64}', expected), 'expected SHA256 required')
    require(re.fullmatch(r'/tmp/sd-[a-f0-9]{24,64}\.tar\.gz', archive), 'invalid bundle path')
    base = ROOT/'releases'
    base.mkdir(exist_ok=True)
    require(not base.is_symlink(), 'unsafe release path')
    final = base/expected
    with os.fdopen(os.open(archive, os.O_RDONLY | os.O_NOFOLLOW | os.O_NONBLOCK), 'rb') as f:
        info = os.fstat(f.fileno())
        require(stat.S_ISREG(info.st_mode) and info.st_size <= 512*1024**2, 'invalid bundle file')
        # Copy to a private file while hashing, so the verified bytes cannot
        # be swapped between verification and extraction.
        with tempfile.TemporaryFile(dir=base) as stream:
            sha = hashlib.sha256()
            while chunk := f.read(1024*1024):
                sha.update(chunk)
                stream.write(chunk)
                require(stream.tell() <= 512*1024**2, 'archive grew beyond limit')
            require(sha.hexdigest() == expected, 'bundle checksum mismatch')
            if final.exists() or final.is_symlink():
                check_release(final)
                return final
            stream.seek(0)
            with tempfile.TemporaryDirectory(dir=base) as td, tarfile.open(fileobj=stream, mode='r:gz') as tar:
                target = Path(td)/'payload'
                target.mkdir()
                size = 0
                for count, member in enumerate(tar):
                    p = PurePosixPath(member.name)
                    if member.isdir() and str(p) in ('opt','opt/switch-driver'):
                        continue
                    require(count < 8192 and p.parts[:2] == ('opt','switch-driver') and
                            '..' not in p.parts and len(p.parts) >= 3, 'invalid archive path')
                    out = target.joinpath(*p.parts[2:])
                    require(target in out.resolve().parents and not out.is_symlink(), 'unsafe member')
                    out.parent.mkdir(exist_ok=True, parents=True)
                    if member.isdir():
                        out.mkdir(exist_ok=True)
                    elif member.issym():
                        require(out.parent == target/'lib' and re.fullmatch(r'lib[\w.+-]+',member.linkname),
                                'invalid library link')
                        out.symlink_to(member.linkname)
                    else:
                        size += member.size
                        require(member.isfile() and size <= 1024**3, 'invalid archive entry or size')
                        with tar.extractfile(member) as src, out.open('xb') as dst:
                            shutil.copyfileobj(src, dst)
                        out.chmod(0o755 if member.mode & 0o111 else 0o644)
                require((target/EXE).is_file() and (target/'VERSION').is_file(), 'missing driver/version')
                require(re.fullmatch(r'[a-zA-Z0-9][a-zA-Z0-9_.-]{0,79}', (target/'VERSION').read_text().strip()),
                        'invalid version')
                info = subprocess.check_output([target/EXE,'--sai-version'], text=True, timeout=10)
                require('library=vs' in info, 'bundle must use libsaivs')
                stamp = Path(td)/'sha256'
                stamp.write_text(digest_tree(target))
                stamp.replace(final.with_suffix('.sha256'))
                target.rename(final)
    return final


def stop():
    pid = managed()
    if pid:
        try:
            os.kill(pid, signal.SIGTERM)
        except ProcessLookupError:
            pass
        for _ in range(100):
            if managed() != pid:
                break
            time.sleep(.1)
        else:
            raise RuntimeError('shadow did not stop; leaving active release unchanged')
        DUMP.unlink(missing_ok=True)
    PID.unlink(missing_ok=True)


def snapshot_ready():
    try:
        return bool(json.loads(DUMP.read_text()).get('port'))
    except (OSError, ValueError, AttributeError):
        return False


def start(path):
    DUMP.parent.mkdir(exist_ok=True, parents=True)
    DUMP.unlink(missing_ok=True)
    mac = subprocess.check_output(['sonic-db-cli','CONFIG_DB','hget','DEVICE_METADATA|localhost','mac'],
                                  text=True, timeout=5).strip()
    if not re.fullmatch(r'(?:[0-9a-fA-F]{2}:){5}[0-9a-fA-F]{2}', mac):
        mac = Path('/sys/class/net/eth0/address').read_text().strip()
    with LOG.open('ab') as log:
        p = subprocess.Popen([path/EXE,'--mode','shadow','--platform','vs','--sai-profile',PROFILE,
                              '--mac',mac,'--dump-json',DUMP], start_new_session=True,
                             stdin=subprocess.DEVNULL, stdout=log, stderr=log)
    try:
        PID.write_text(str(p.pid))
        for i in range(150):
            require(p.poll() is None, 'driver exited; inspect switch-driver.log')
            if i >= 5 and snapshot_ready():
                return
            time.sleep(.1)
        raise RuntimeError('no fresh port snapshot after 15s')
    except Exception:
        # The child can be alive even if persisting its PID failed.
        if p.poll() is None:
            p.terminate()
            try:
                p.wait(timeout=5)
            except subprocess.TimeoutExpired:
                p.kill()
                p.wait()
        PID.unlink(missing_ok=True)
        DUMP.unlink(missing_ok=True)
        raise


def activate(target):
    old, previous = link('current'), link('previous')
    running = managed()
    check_release(target)
    if old and old != target:
        check_release(old)  # a rollback must remain possible
    if old == target and running and snapshot_ready():
        return
    stop()
    try:
        point('current', target)
        start(target)
        if old != target:
            point('previous', old)
    except Exception as error:
        try:
            stop()
            point('current', old)
            point('previous', previous)
            if running:
                start(old)
        except Exception as rollback:
            raise RuntimeError(f'activation failed: {error}; rollback FAILED: {rollback}') from rollback
        raise RuntimeError(f'activation failed: {error}; prior state restored') from error


def report():
    def describe(name):
        path = link(name)
        if not path:
            return None
        version = path/'VERSION'
        return {'sha256':path.name, 'version':version.read_text().strip()[:80] if version.is_file() else None}
    pid = managed()
    print(json.dumps(dict(mode='shadow' if pid else 'off', pid=pid, running=bool(pid),
                          healthy=bool(pid and snapshot_ready()), current=describe('current'),
                          previous=describe('previous'), stock=sorted(n for _,n in processes()
                          if n in ('orchagent','syncd')))))


def main(args):
    if args == ['status']:
        report()
        return
    require(args in (['rollback'], ['stop']) or (len(args)==3 and args[0] in ('deploy','upgrade')),
            'usage: status | deploy ARCHIVE SHA256 | upgrade ARCHIVE SHA256 | rollback | stop')
    require(os.geteuid()==0 and not ROOT.is_symlink(), 'run as root inside VS only')
    preflight(args[0]=='stop')
    ROOT.mkdir(exist_ok=True)
    with (ROOT/'.shadow.lock').open('a') as lock:
        fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        preflight(args[0]=='stop')
        if args[0] == 'stop':
            stop()
        else:
            if args[0] == 'upgrade':
                require(link('current') is not None, 'deploy a shadow before upgrading it')
            target = link('previous') if args[0]=='rollback' else unpack(args[1],args[2])
            require(target is not None, 'no previous version')
            activate(target)
        report()


if __name__ == '__main__':
    try:
        main(sys.argv[1:])
    except Exception as exc:
        print('sd-node:', exc, file=sys.stderr)
        sys.exit(1)
PY
