#!/usr/bin/env python3
"""
The library's pages (app/bb10-library/assets/*.qml) on this PC: do they open, is what the user chose kept as they do, and is a choice written.

    python tools/test-library-pages.py [folder of pages]

Cascades is BlackBerry 10's alone, so its controls are stand-ins of Qt Quick's (tools/library-pages/bb), and the library a stand-in with settings of its own (test.qml).
Qt 5's qml.exe runs it: MEGLER_QML, or the one of C:/Qt/Qt5.9.9. What Qt Quick has no way to say -- names of values such as SystemDefaults.TextStyles.TitleText, attached
properties -- is taken out of the pages' copies in build/library-pages.

And their texts (assets/strings): each language has every one, with the same places to fill in, and none that the pages use speaks of Windows, as those of six languages did: what
is said otherwise on BlackBerry 10 stood in English and Russian alone.

Why it is there: Megler's settings page wrote every setting's default as it opened, before it had read the one there was. Language, theme, density and the services of whoever looked
at the page were gone; two users chose the dark theme and microG again each time (their logs, 2026-12-28).
"""
import glob
import json
import os
import re
import shutil
import subprocess
import sys

HERE = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
PAGES = sys.argv[1] if len(sys.argv) > 1 else os.path.join(HERE, "app", "bb10-library", "assets")
QML = os.environ.get("MEGLER_QML", "C:/Qt/Qt5.9.9/5.9.9/mingw53_32/bin/qml.exe")
NAMES = ("SystemDefaults.TextStyles|HorizontalAlignment|VerticalAlignment|LayoutOrientation|ScalingMethod|TextFieldInputMode|SystemUiResult|Color|FileType|FilePickerMode|"
         "ListSelectionMode|ActionBarPlacement")



def options_first(t):
    """
    A drop-down list's `cur`, which reads the setting, evaluated once its options have been: the order is the engine's own affair, Qt 4.8's on the phone takes the options first (what the
    logs show), and Qt 5's here does not. So here it is given its binding when all others have been evaluated.
    """
    return re.sub(r"(?m)^(\s+)property string cur: (.*)$", r"\1property string cur\n\1Q.Component.onCompleted: cur = Qt.binding(function () { return \2; })",
                  t.replace("import bb.cascades 1.3", "import bb.cascades 1.3\nimport QtQuick 2.9 as Q", 1))


def texts():
    """The texts of all languages against English: how many checks, and what is wrong."""
    folder, wrong, n = os.path.join(PAGES, "strings"), [], 0
    source = "".join(open(f, encoding="utf-8", errors="replace").read() for f in glob.glob(os.path.join(PAGES, "*.qml")) + glob.glob(os.path.join(HERE, "app", "bb10-library", "src", "*.[ch]pp"))
                     + glob.glob(os.path.join(HERE, "app", "bb10", "*.c")))
    asked = set(re.findall(r'"([A-Za-z]\w*(?:\.[\w-]+)+)"', source))
    words = lambda v: [v] if isinstance(v, str) else list(v.values())
    languages = sorted(os.path.basename(f)[:-5] for f in glob.glob(os.path.join(folder, "*.json")) if not os.path.basename(f).startswith("bb10."))
    said = {}
    for l in languages:
        said[l] = json.load(open(os.path.join(folder, l + ".json"), encoding="utf-8"))
        own = json.load(open(os.path.join(folder, "bb10." + l + ".json"), encoding="utf-8"))
        said[l] = dict(said[l], **own)
        n += 1
        if set(own) != set(json.load(open(os.path.join(folder, "bb10.en.json"), encoding="utf-8"))): wrong.append("bb10.%s.json has not the texts bb10.en.json has" % l)
    places = lambda v: set(re.findall(r"\{\w+\}", " ".join(words(v))))
    for k, v in said["en"].items():
        for l in languages:
            its = said[l].get(k)
            n += 1
            if its is None: wrong.append("%s: no %s" % (l, k))
            elif places(its) != places(v): wrong.append("%s: %s has %s where English has %s" % (l, k, sorted(places(its)), sorted(places(v))))
            elif k in asked and not k.startswith("settings.thanks.") and any("Windows" in x for x in words(its)): wrong.append("%s: %s speaks of Windows" % (l, k))
    n += 1
    nowhere = sorted(k for k in set(re.findall(r'\bt[fn]?\("([\w.-]+\w)"', source)) if k not in said["en"])
    if nowhere: wrong.append("asked for and nowhere: " + ", ".join(nowhere))
    print("texts, %d languages of %d each:" % (len(languages), len(said["en"])))
    print("\n".join("  FAIL " + w for w in wrong[:20]))
    return n, len(wrong)


def run(name, change):
    """The pages' copies as `change` makes them, and the test on them: its lines, and whether all is well."""
    out = os.path.join(HERE, "build", "library-pages", name)
    shutil.rmtree(out, ignore_errors=True)
    os.makedirs(os.path.join(out, "pages"))
    shutil.copytree(os.path.join(HERE, "tools", "library-pages", "bb"), os.path.join(out, "bb"))
    for n in ("test.qml", "Things.qml", "store.js"):
        shutil.copy(os.path.join(HERE, "tools", "library-pages", n), out)
    for p in glob.glob(os.path.join(PAGES, "*.qml")):
        t = change(open(p, encoding="utf-8").read())
        t = re.sub(r"\b(?:%s)\.(\w+)" % NAMES, r'"\1"', t)
        t = re.sub(r"(?m)^\s*(?:ActionBar\.placement|textStyle\.fontFamily):.*$", "", t)
        t = t.replace("property variant", "property var").replace("Menu.definition:", "property var menuDefinition:")
        open(os.path.join(out, "pages", os.path.basename(p)), "w", encoding="utf-8", newline="\n").write(t)
    for p in glob.glob(os.path.join(PAGES, "*.js")): shutil.copy(p, os.path.join(out, "pages"))
    env = dict(os.environ, QT_LOGGING_TO_CONSOLE="1", QML2_IMPORT_PATH=out, QT_QPA_PLATFORM="offscreen", PATH=os.path.dirname(QML) + os.pathsep + os.environ["PATH"])
    try:
        said = subprocess.run([QML, "-I", out, os.path.join(out, "test.qml")], env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=30).stdout
    except subprocess.TimeoutExpired as e:
        said = (e.stdout or b"") + b"\nit did not end in 30 seconds"
    said = [re.sub(r"^qml: ", "", x) for x in said.decode("utf-8", "replace").splitlines()]
    end = re.search(r"(\d+) checks, (\d+) failed", "\n".join(said))
    print(name + ":")
    print("\n".join("  " + x for x in said if not x.startswith("ok ")))
    return bool(end) and end.group(2) == "0" and int(end.group(1)) > 80


checks, wrong = texts()
print("  %d checks, %d failed" % (checks, wrong))
if not os.path.isfile(QML):
    sys.exit("no " + QML + ": MEGLER_QML names Qt 5's qml.exe")
good = [wrong == 0, run("as Qt 5 has it", lambda t: t), run("the options first", options_first)]
sys.exit(0 if all(good) else 1)
