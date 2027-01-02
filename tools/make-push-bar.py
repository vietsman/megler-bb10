#!/usr/bin/env python3
"""The package of megler-push (app/bb10-push), as megler-lib.sh gives it to BlackBerry 10's installer: an app without an icon on the home screen, whose part without a window the phone starts.

    tools/make-push-bar.py <megler-push> <icon.png> <version> <out.bar>

Written by hand, as the player writes the packages of apps (app/bb10/tool.c, tool_bar): the NDK's packager knows no program without a window. The same bytes make the same package.
"""
import base64, hashlib, sys, zipfile

program, icon, version, out = sys.argv[1:5]
ID, NAME = 'megler.push', 'Megler Notifications'


def b64(data): return base64.urlsafe_b64encode(data).decode().rstrip('=')


def test_id(text): return 'test' + b64(text.ljust(17).encode())


h = 0
for c in ID: h = (31 * h + ord(c)) & 0xffffffff
package = ('testDev_' + ID.replace('.', '_')[-11:] + '%x' % h).ljust(27, '_')
files = [('native/bar-descriptor.xml', ('<?xml version="1.0" encoding="utf-8"?>\n<qnx xmlns="http://www.qnx.com/schemas/application/1.0">\n  <id>%s</id>\n  <name>%s</name>\n  <versionNumber>%s</versionNumber>\n'
                                        '  <description>Notifications of the Android apps that are closed</description>\n  <author>Megler</author>\n  <asset path="megler-push" entry="true" type="Qnx/Elf">megler-push</asset>\n'
                                        '  <asset path="icon.png">icon.png</asset>\n</qnx>\n' % (ID, NAME, version)).encode(), None),
         ('native/megler-push', open(program, 'rb').read(), 'Qnx/Elf'), ('native/icon.png', open(icon, 'rb').read(), None)]
# (post_notification: the phone has settings of an app's notices, their sound and light, for one that asks it alone; a chat in the Hub was silent without them.)
entry = ('Entry-Point-Name: %s\nEntry-Point-Key: %s\nEntry-Point: app/native/megler-push%s\nEntry-Point-Type: Qnx/Elf\nEntry-Point-Orientation: auto\nEntry-Point-Icon: native/icon.png\n'
         'Entry-Point-User-Actions: access_shared,access_internet,run_when_backgrounded,post_notification\nEntry-Point-System-Actions: run_native,%s\n\n')
manifest = ('Archive-Manifest-Version: 1.5\nArchive-Created-By: Megler %s\n\n'
            'Package-Type: application\nPackage-Author: Megler\nPackage-Author-Id: %s\nPackage-Name: %s\nPackage-Id: %s\nPackage-Version: %s\nPackage-Version-Id: %s\nPackage-Architecture: armle-v7\n\n'
            'Application-Name: %s\nApplication-Id: %s\nApplication-Description: Notifications of the Android apps that are closed\nApplication-Version: %s\nApplication-Version-Id: %s\n'
            'Application-Requires-System: BlackBerry 10/10.2.1.0\nApplication-Development-Mode: true\n\n' % (version, test_id('Megler'), ID, package, version, test_id(version), NAME, package, version, test_id(version)))
manifest += entry % (NAME, 'e1', ' --ask', '_sys_run_headless,_sys_headless_nostop,_sys_access_pim_unified,hidden') + entry % (NAME, 'e2', '', '_sys_run_headless,_sys_headless_nostop,_sys_access_pim_unified,hidden')
manifest += ('Invoke-Target-Key: %s.headless\nInvoke-Target-Entry-Point-Ref: e2\nInvoke-Target-Type: application.headless\n'
             'Invoke-Target-Filter: actions=bb.action.system.STARTED;types=application/vnd.blackberry.system.event.STARTED;uris=data://local;\n'
             # (The phone's timer that brings it back: push.c, timer_set.)
             'Invoke-Target-Filter: actions=bb.action.system.TIMER_FIRED;types=application/vnd.blackberry.system.event.TIMER_FIRED;uris=data://local;\n'
             'Invoke-Target-Filter: actions=bb.action.OPEN;types=application/x-megler-push;\n'
             # (A chat of the Hub's that is pressed: hub.c.)
             'Invoke-Target-Filter: actions=bb.action.VIEW;types=application/x-megler-chat;uris=pim:,data://local,file://,http://,https://;\n\n' % ID)
manifest += '\n'.join('Archive-Asset-Name: %s\nArchive-Asset-SHA-512-Digest: %s\n%s' % (n, b64(hashlib.sha512(d).digest()), 'Archive-Asset-Type: %s\n' % t if t else '') for n, d, t in files)
with zipfile.ZipFile(out, 'w', zipfile.ZIP_DEFLATED) as z:
    for name, data in [('META-INF/MANIFEST.MF', manifest.encode())] + [(n, d) for n, d, _ in files]:
        e = zipfile.ZipInfo(name, (2026, 1, 1, 0, 0, 0))
        e.compress_type, e.external_attr = zipfile.ZIP_DEFLATED, 0o644 << 16
        z.writestr(e, data)
print(out, 'megler.push.' + package)
