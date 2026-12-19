#!/usr/bin/env python3
"""Pass one local display FD to an explicitly selected, trusted PVE guest."""
import argparse
import array
import json
import os
import pwd
import socket
import struct
import uuid
from pathlib import Path

USER = 'n6000-display'
PROGRAM = Path('/opt/n6000-share/bin/viewer')
DISPLAY = '/run/n6000-display/display'


def require(ok, message):
    if not ok:
        raise RuntimeError(message)


def attach(vmid, vm_name):
    require(100 <= vmid <= 999_999_999, 'invalid VM ID')
    with socket.socket(socket.AF_UNIX) as qmp, socket.socket(socket.AF_UNIX) as display:
        display.settimeout(4)
        display.connect(DISPLAY)
        peer = display.getsockopt(socket.SOL_SOCKET, socket.SO_PEERCRED, 12)
        pid, uid, _ = struct.unpack('3i', peer)
        require(uid == pwd.getpwnam(USER).pw_uid and uid > 0, 'unexpected viewer user')
        require(os.path.samefile(f'/proc/{pid}/exe', PROGRAM), 'unexpected viewer process')
        qmp.settimeout(4)
        qmp.connect(f'/run/qemu-server/{vmid}.qmp')
        with qmp.makefile('rb') as stream:
            require('QMP' in json.loads(stream.readline()), 'no QMP greeting')

            def call(operation, fd=None, **args):
                payload = json.dumps(dict(execute=operation, arguments=args)).encode() + b'\r\n'
                rights = [] if fd is None else [
                    (socket.SOL_SOCKET, socket.SCM_RIGHTS, array.array('i', [fd]))]
                written = qmp.sendmsg([payload], rights)
                require(written == len(payload), 'short QMP write')
                while True:
                    message = json.loads(stream.readline())
                    if 'event' in message:
                        continue
                    require('return' in message, f'{operation} failed')
                    return message['return']

            call('qmp_capabilities')
            require(call('query-name').get('name') == vm_name, 'different VM name')
            options = call('query-display-options')
            require(options.get('p2p') and options.get('type') == 'dbus'
                    and options.get('gl') == 'on', 'require a peer D-Bus GL display')
            name = 'viewer' + uuid.uuid4().hex
            call('getfd', fd=display.fileno(), fdname=name)
            call('add_client', protocol='@dbus-display', fdname=name)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('vmid', type=int)
    parser.add_argument('vm_name')
    args = parser.parse_args()
    attach(args.vmid, args.vm_name)
