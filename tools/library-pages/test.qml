// The library's pages (app/bb10-library/assets) with stand-ins for Cascades' controls (bb/) and for the library itself (megler, below): run by tools/test-library-pages.py.
import QtQuick 2.9
import bb.cascades 1.3
import "store.js" as Store
import "pages/notes.js" as Notes

Things {
    id: root
    property string pagesFolder: Qt.resolvedUrl("pages/")
    property int checks: 0
    property int failed: 0

    // The library: its settings.ini as Library.cpp's setting() and setSetting() have it, and every write told.
    QtObject {
        id: megler
        property string version: "0.1.0.99"
        property bool busy: false
        property string status: ""
        property string otaState: ""
        property bool otaRuns: false
        property int outdated: 0
        property int appsRevision: 1
        property var apps: [ { "package": "a.b", "label": "Ab", "state": "", "version": "1.2 (3)", "icon": "" } ]
        property bool sdCard: false

        signal finished(string what, string pkg, bool ok, string message)
        signal askGooglePlay()
        signal askFreeSpace()
        signal askPermissions(string pkg)
        signal cacheCleared(string pkg, bool done)
        signal otaOffer(string version, string size, string notes)
        signal otaChanged()
        signal rootChecked(bool ok, string text)
        signal freeSpaceFound(var things, int unmeasured, bool listed)
        signal freeSpaceDone(string freed, int failed, string later)
        signal freeSpaceAt(string pkg)

        function setting(k) { return Store.stored[k] || ""; }
        function setSetting(k, v) {
            Store.writes.push(k + "=" + v);
            if (v) Store.stored[k] = v; else delete Store.stored[k];
        }
        function t(k) { return k; }
        function tf(k, m) { return k; }
        function tn(k, n, m) { return k; }
        function languageName() { return "ru"; }
        function phoneLocale() { return "ru-RU"; }
        function googleServicesInstalled() { return true; }
        function phoneHasKeys() { return true; }
        function googlePlayBundled() { return true; }
        function chooseGoogleServices(v, before) { setSetting("megler.googleServices", v == "microg" ? "microg" : ""); }
        function names() { return sdCard ? [ "Download", "Pictures", "SD Card" ] : [ "Download", "Pictures" ]; }
        function folders(pkg) {
            var list = pkg ? setting("app." + pkg + ".folders") || setting("megler.folders") : setting("megler.folders"), out = [], n = names();
            for (var i = 0; i < n.length; i++) out.push({ "name": n[i], "path": "/accounts/1000/shared/" + n[i], "on": !list || list.split(",").indexOf(n[i]) >= 0 });
            return out;
        }
        function setFolder(pkg, name, on) { Store.writes.push("folder " + pkg + " " + name + " " + on); }
        function defaultOf(k) { return Store.defaults[k] || ""; }
        function setDefault(k, v) {
            Store.writes.push("default " + k + "=" + v);
            if (v) Store.defaults[k] = v; else delete Store.defaults[k];
        }
        function browsers() { return [ { "label": "Bee", "package": "b.ee", "id": "b.ee/.Main" }, { "label": "Sea", "package": "s.ea", "id": "s.ea/.Main" } ]; }
        function alwaysAnswers(pkg) { return pkg ? [] : [ { "key": "always.x", "kind": "PDF", "app": "Ab" } ]; }
        function setBackground(pkg, v) { setSetting(pkg ? "app." + pkg + ".background" : "megler.background", v); }
        function setPush(on) { setSetting("megler.push", on ? "on" : "off"); }
        function setHub(on) { setSetting("megler.hub", on ? "" : "off"); }
        function pushState() { return Store.stored["megler.push"] == "on" ? "Connected to Google" : ""; }
        function setPhone(pkg, on) { setSetting("app." + pkg + ".phone", on ? "on" : ""); }
        function phoneWanted(pkg) { return true; }
        function linkDomains(pkg) { return [ { "host": "ab.example", "verify": true } ]; }
        function permissionsOf(pkg) {
            var g = [ "CAMERA", "LOCATION" ], out = [];
            for (var i = 0; i < g.length; i++) out.push({ "group": g[i], "title": g[i], "state": setting("app." + pkg + ".permission." + g[i]) });
            return out;
        }
        function setPermission(pkg, group, state) { setSetting("app." + pkg + ".permission." + group, state); }
        function afterUpdateList() { return "/accounts/1000/shared/misc/megler/update-after.txt"; }
        function afterUpdateListState() { return "none"; }
        function app(pkg) {
            if (pkg == "com.android.settings") return { "package": pkg, "label": "Settings", "icon": "", "version": "9", "home": false, "read": false, "runnable": false, "brought": true };
            return { "package": pkg, "label": "Ab", "icon": "", "version": "1", "home": true, "runnable": true, "read": true };
        }
        function installBrought(pkg) { Store.writes.push("brought " + pkg); }
        function storageSizes(pkg) { return { "app": "9 MB", "data": "2 MB", "cache": "1 MB", "total": "12 MB", "at": "today" }; }
        function open(pkg) { Store.writes.push("open " + pkg); }
        function installHome(pkg) { Store.writes.push("home " + pkg); }
        function uninstall(pkg) { Store.writes.push("uninstall " + pkg); }
        function remove(pkg) { Store.writes.push("remove " + pkg); }
        function clearDataNow(pkg) { Store.writes.push("clear-data-now " + pkg); }
        function clearData(pkg) { Store.writes.push("clear-data " + pkg); }
        function clearCache(pkg) { Store.writes.push("clear-cache " + pkg); }
        function dataZip(pkg, zip, how, folder) { Store.writes.push("zip " + pkg + " " + how); }
        function appLogText(pkg) { return ""; }
        function logText() { return ""; }
        function inWords(n) { return n + " B"; }
        function freeSpaceLook() { freeSpaceFound([ { "kind": "cache", "package": "a.b", "title": "Ab", "key": "cache:a.b", "bytes": 5, "chosen": false } ], 0, true); }
        function checkOta() {}
        function checkRoot() {}
        function saveLogs() {}
        function probe() {}
        function openUrl(u) {}
        function updateAll() {}
        function downloads() { return []; }
        function refresh() {}
    }

    ComponentDefinition { id: settingsDef; source: "SettingsPage.qml" }
    ComponentDefinition { id: appSettingsDef; source: "AppSettingsPage.qml" }
    ComponentDefinition { id: appDef; source: "AppPage.qml" }
    ComponentDefinition { id: logDef; source: "LogPage.qml" }
    ComponentDefinition { id: freeDef; source: "FreeSpacePage.qml" }
    ComponentDefinition { id: mainDef; source: "main.qml" }

    function check(what, ok) {
        checks++;
        if (!ok) failed++;
        console.log((ok ? "ok    " : "FAIL  ") + what);
    }

    function find(item, title, out) {
        for (var i = 0; i < item.children.length; i++) {
            var c = item.children[i];
            if (c.options !== undefined && c.title === title) out.push(c);
            find(c, title, out);
        }
        return out;
    }
    function boxes(item, out) {
        for (var i = 0; i < item.children.length; i++) {
            if (item.children[i].checked !== undefined && item.children[i].name !== undefined) out.push(item.children[i]);
            boxes(item.children[i], out);
        }
        return out;
    }
    // The buttons that are shown, by their texts; and one of them pressed.
    function buttons(item, out) {
        for (var i = 0; i < item.children.length; i++) {
            var c = item.children[i];
            if (c.clicked !== undefined && c.text !== undefined && c.visible) out.push(c.text);
            buttons(c, out);
        }
        return out;
    }
    // A page's actions, one that cannot be chosen with a "-"; and its dialogs that end with an answer.
    function actions(p) {
        var out = [];
        for (var i = 0; i < p.actions.length; i++) out.push((p.actions[i].enabled ? "" : "-") + p.actions[i].title);
        return out;
    }
    function dialogs(p) {
        var out = [];
        for (var i = 0; i < p.attachedObjects.length; i++) if (p.attachedObjects[i].confirmButton !== undefined) out.push(p.attachedObjects[i]);
        return out;
    }
    function press(item, text) {
        for (var i = 0; i < item.children.length; i++) {
            var c = item.children[i];
            if (c.clicked !== undefined && c.text === text) c.clicked();
            press(c, text);
        }
    }
    function pick(d, value) {
        for (var i = 0; i < d.count(); i++) if (d.at(i).value === value) { d.selectedIndex = i; return true; }
        return false;
    }
    function text(o) { return JSON.stringify(o, Object.keys(o).sort()); }

    // Megler's own settings: [the drop-down's title, the setting, a choice that is not the default, as it is stored, the default's value]
    property var own: [
        [ "settings.locale", "megler.locale", "de-DE", "de-DE", "phone" ],
        [ "settings.theme", "megler.night", "1", "1", "0" ],
        [ "settings.location", "megler.location", "place", "place", "phone" ],
        [ "bb10.density", "megler.density", "360", "360", "screen" ],
        [ "settings.services", "megler.googleServices", "microg", "microg", "google" ],
        [ "settings.gmsLocation", "megler.gmsLocation", "deny", "deny", "allow" ],
        [ "settings.render", "megler.renderCap", "960", "960", "1280" ],
        [ "settings.background", "megler.background", "rest", "rest", "run" ],
        [ "bb10.push", "megler.push", "on", "on", "off" ],
        [ "bb10.hub", "megler.hub", "off", "off", "on" ],
        [ "settings.updates", "megler.ota", "asked", "asked", "start" ],
        [ "settings.afterUpdate", "megler.afterUpdate", "listed", "listed", "all" ],
        [ "settings.language", "megler.language", "ru", "ru", "phone" ]
    ]
    // An app's: the same, by the name after app.<package>.
    property var apps: [
        [ "settings.locale", "locale", "de-DE", "de-DE", "megler" ],
        [ "settings.theme", "night", "1", "1", "megler" ],
        [ "bb10.density", "density", "360", "360", "megler" ],
        [ "settings.services", "googleServices", "microg", "microg", "megler" ],
        [ "settings.render", "renderCap", "960", "960", "megler" ],
        [ "settings.background", "background", "rest", "rest", "megler" ],
        [ "bb10.push.app", "push", "off", "off", "on" ],
        [ "bb10.phone", "phone", "on", "on", "no" ],
        [ "CAMERA", "permission.CAMERA", "granted", "granted", "default" ],
        [ "LOCATION", "permission.LOCATION", "denied-fixed", "denied-fixed", "default" ]
    ]

    function openOwn() {
        var p = settingsDef.createObject();
        if (p) p.nav = null;
        return p;
    }
    function openApp() {
        var p = appSettingsDef.createObject();
        if (p) { p.pkg = "a.b"; p.appLabel = "Ab"; p.ready = true; }
        return p;
    }

    function page(what, open, list, key) {
        var i, p, before, d, s;
        // Nothing chosen yet: a look at the page is not a choice.
        Store.stored = {}; Store.defaults = {}; Store.writes = [];
        p = open();
        check(what + ": opens", !!p);
        if (!p) return;
        check(what + ": opened with nothing chosen, nothing is written" + (Store.writes.length ? " (" + Store.writes.join("; ") + ")" : ""), Store.writes.length == 0);
        for (i = 0; i < list.length; i++) {
            d = find(p, list[i][0], [])[0];
            check(what + ": " + list[i][0] + " shows the default" + (d && d.selectedValue !== list[i][4] ? " (" + d.selectedValue + ")" : ""), !!d && d.selectedValue === list[i][4]);
        }
        // Everything chosen otherwise: kept as the page opens, and shown.
        s = {};
        for (i = 0; i < list.length; i++) s[key(list[i][1])] = list[i][3];
        Store.stored = s; Store.writes = [];
        Store.defaults = { "browser": "s.ea/.Main", "links.a.b": "all" };
        before = text(s) + text(Store.defaults);
        p = open();
        check(what + ": what was chosen is kept as the page opens" + (text(Store.stored) + text(Store.defaults) != before ? " (" + text(Store.stored) + text(Store.defaults) + ")" : ""),
              text(Store.stored) + text(Store.defaults) == before);
        check(what + ": and nothing is written" + (Store.writes.length ? " (" + Store.writes.join("; ") + ")" : ""), Store.writes.length == 0);
        for (i = 0; i < list.length; i++) {
            d = find(p, list[i][0], [])[0];
            check(what + ": " + list[i][0] + " shows " + list[i][2] + (d && d.selectedValue !== list[i][2] ? " (" + d.selectedValue + ")" : ""), !!d && d.selectedValue === list[i][2]);
            // The user's choice is written, there and back.
            check(what + ": " + list[i][0] + " set to the default", pick(d, list[i][4]) && (megler.setting(key(list[i][1])) === "" || megler.setting(key(list[i][1])) === list[i][4]));
            check(what + ": " + list[i][0] + " set to " + list[i][2], pick(d, list[i][2]) && megler.setting(key(list[i][1])) === list[i][3]);
        }
        check(what + ": in the end all is as it was", text(Store.stored) == text(s));
        // The folders' check boxes.
        Store.stored = {}; Store.writes = [];
        p = open();
        d = boxes(p, []);
        check(what + ": the folders' boxes", d.length == 2 && d[0].checked && d[1].checked && Store.writes.length == 0);
        if (d.length != 2) return;
        d[1].checked = false;
        check(what + ": a folder taken out is told" + " (" + Store.writes.join("; ") + ")", Store.writes.length == 1 && Store.writes[0] == "folder " + d[1].pkg + " Pictures false");
        return p;
    }

    // (By a timer: a quit that comes before the program's loop is not heard.)
    Timer {
        interval: 1
        running: true
        onTriggered: {
            try { root.test(); } catch (e) { root.failed++; console.log("FAIL  " + e + " (line " + e.lineNumber + ")"); }
            console.log(root.checks + " checks, " + root.failed + " failed");
            Qt.quit();
        }
    }

    function test() {
        var p, d, q;
        page("Megler's settings", openOwn, own, function (n) { return n; });
        Store.defaults = { "browser": "s.ea/.Main" }; Store.writes = [];
        p = openOwn();
        d = p ? find(p, "settings.browser", [])[0] : null;
        check("the browser chosen is shown", !!d && d.selectedValue === "s.ea/.Main" && Store.writes.length == 0);
        check("another is written", !!d && pick(d, "b.ee/.Main") && megler.defaultOf("browser") == "b.ee/.Main");
        check("and the phone's own again", !!d && pick(d, "own") && megler.defaultOf("browser") == "");
        page("An app's settings", openApp, apps, function (n) { return "app.a.b." + n; });
        Store.defaults = { "links.a.b": "all" }; Store.writes = [];
        p = openApp();
        d = p ? find(p, "settings.links", [])[0] : null;
        check("the app's links as chosen", !!d && d.selectedValue === "all" && Store.writes.length == 0);
        check("and otherwise", !!d && pick(d, "off") && megler.defaultOf("links.a.b") == "off");
        q = appDef.createObject();
        if (q) q.pkg = "a.b";
        check("an app's page opens", !!q);
        d = q ? buttons(q, []) : [];
        check("with what is to be done with it (" + d.join(", ") + ")", ["app.clearData", "app.clearCache", "bb10.uninstallHome", "app.uninstallApp", "app.restore"].every(function (x) { return d.indexOf(x) >= 0; }) && d.indexOf("install.button") < 0);
        d = q ? actions(q) : [];
        check("and its actions (" + d.join(", ") + ")", d.join() == "bb10.open,-bb10.home,bb10.settings,bb10.log");
        // Uninstall asks twice: whether, and what becomes of the data. Nothing goes before the second answer, and the data only where it was said.
        var ends = [ [ "ConfirmButtonSelection", "remove a.b,clear-data-now a.b" ], [ "CancelButtonSelection", "remove a.b" ], [ "None", "" ] ];
        for (var e = 0; e < ends.length && q; e++) {
            Store.writes = [];
            press(q, "app.uninstallApp");
            dialogs(q)[0].finished("CancelButtonSelection");
            check("a no to Uninstall takes nothing", Store.writes.length == 0);
            press(q, "app.uninstallApp");
            dialogs(q)[0].finished("ConfirmButtonSelection");
            check("nothing is taken before its data is asked about", Store.writes.length == 0);
            dialogs(q)[1].finished(ends[e][0]);
            check("and then as it was answered: " + ends[e][0], Store.writes.join() == ends[e][1]);
        }
        q = appDef.createObject();
        if (q) q.pkg = "com.android.settings";
        d = q ? buttons(q, []) : [];
        check("one that Megler brings and the library has not can be installed, and no more (" + d.join(", ") + ")", d.join() == "install.button");
        d = q ? actions(q) : [];
        check("nor by its actions (" + d.join(", ") + ")", d.join() == "install.button,-bb10.home,-bb10.settings,bb10.log");
        Store.writes = [];
        if (q) press(q, "install.button");
        check("and is asked for", Store.writes.join() == "brought com.android.settings");
        q = logDef.createObject();
        if (q) q.pkg = "a.b";
        check("the log opens", !!q);
        q = freeDef.createObject();
        check("Free Up Space opens", !!q);
        q = mainDef.createObject();
        check("the library opens", !!q);
        megler.askFreeSpace();
        check("Free Up Space is opened by an app's asking", q.count() == 2);
        megler.askPermissions("");
        check("the apps, where none is named", q.count() == 1);
        megler.askPermissions("a.b");
        check("an app's settings, where its permissions are asked for", q.count() == 2 && q.at(1).pkg == "a.b" && q.at(1).ready == true);
        megler.askPermissions("a.b");
        check("and no second page over the first", q.count() == 2);
        news();
    }

    // A release's text for the update's dialog: the user's language where the notes have it, no marks of Markdown.
    function news() {
        var notes = "## Megler 1.2 for BlackBerry 10\r\n\r\n**Good** news, see [the page](https://a.b/c).\r\n\r\n### What is new\r\n- One `flag`\r\n- Two\r\n\r\n---\r\n\r\n### По-русски\r\n\r\n**Хорошие** новости.\r\n\r\n#### Что нового\r\n- Раз\r\n";
        var en = "Good news, see the page.\n\nWHAT IS NEW\n\u2022 One flag\n\u2022 Two", ru = "Хорошие новости.\n\nЧТО НОВОГО\n\u2022 Раз";
        check("a release's text in Russian", Notes.plain(notes, "ru", 1500) === ru);
        check("and in English for every other language", Notes.plain(notes, "en", 1500) === en && Notes.plain(notes, "vi", 1500) === en);
        check("English where it has no Russian part", Notes.plain("Plain *text*, 2 - 1", "ru", 1500) === "Plain *text*, 2 - 1" && Notes.plain("", "ru", 1500) === "");
        check("a long one cut where a line ends", Notes.plain(notes, "en", 45) === "Good news, see the page.\n\nWHAT IS NEW\n\u2026");
        check("the update's dialog opens with it", (function () { megler.otaOffer("1.2", "3 MB", notes); return true; })());
    }
}
