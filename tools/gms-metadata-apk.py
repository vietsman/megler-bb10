#!/usr/bin/env python3
"""Build a metadata-only GMS APK from microG's APK.

The framework reads the GmsCore package manifest and resources to answer PackageManager and component
resolution. In mgcagent mode it does not host GmsCore code in each app, so the APK Megler mounts for
GmsCore only needs AndroidManifest.xml, resources.arsc and res/ (labels, icons, resource references).
"""
import sys
import zipfile


def main():
    if len(sys.argv) != 3:
        sys.exit("usage: gms-metadata-apk.py <microg.apk> <out.apk>")
    src, dst = sys.argv[1], sys.argv[2]
    with zipfile.ZipFile(src) as zin, zipfile.ZipFile(dst, "w") as zout:
        for info in zin.infolist():
            name = info.filename
            if name in ("AndroidManifest.xml", "resources.arsc") or name.startswith("res/"):
                out = zipfile.ZipInfo(name, date_time=info.date_time)
                out.compress_type = info.compress_type
                out.external_attr = info.external_attr
                out.create_system = info.create_system
                zout.writestr(out, zin.read(name))


if __name__ == "__main__":
    main()
