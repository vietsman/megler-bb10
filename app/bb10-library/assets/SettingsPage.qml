// Megler's settings (the W10M shell's SettingsScreen): what every app is told unless it has its own, Megler's language,
// root, the logs, who made it.
import bb.cascades 1.3
import bb.system 1.2

Page {
    id: page
    property variant nav
    // Whether the page is made. A list chooses its first option before it knows the setting, and says so: this page wrote every setting's default as it was opened, and what the user had
    // chosen was gone (two Passports' logs, 2026-12-28). So nothing is written until then, here and in what is made later (tools/test-library-pages.py).
    property bool ready: false

    titleBar: TitleBar {
        title: megler.t("bb10.settings")
    }

    function pick(key, value) {
        megler.setSetting(key, value == "phone" ? "" : value);
    }

    ScrollView {
        Container {
            leftPadding: 30
            rightPadding: 30
            topPadding: 10
            bottomPadding: 40

            Header { title: megler.t("settings.locale") }
            DropDown {
                id: locale
                property string cur: megler.setting("megler.locale")
                title: megler.t("settings.locale")
                options: [
                    Option { text: megler.t("settings.locale.phone"); description: megler.tf("settings.locale.phone.detail", { "locale": megler.phoneLocale() }); value: "phone"; selected: locale.cur == "" },
                    Option { text: "Русский (Россия)"; value: "ru-RU"; selected: locale.cur == value },
                    Option { text: "English (United States)"; value: "en-US"; selected: locale.cur == value },
                    Option { text: "English (United Kingdom)"; value: "en-GB"; selected: locale.cur == value },
                    Option { text: "Українська"; value: "uk-UA"; selected: locale.cur == value },
                    Option { text: "Беларуская"; value: "be-BY"; selected: locale.cur == value },
                    Option { text: "Қазақ тілі"; value: "kk-KZ"; selected: locale.cur == value },
                    Option { text: "Deutsch"; value: "de-DE"; selected: locale.cur == value },
                    Option { text: "Français"; value: "fr-FR"; selected: locale.cur == value },
                    Option { text: "Español"; value: "es-ES"; selected: locale.cur == value },
                    Option { text: "Português (Brasil)"; value: "pt-BR"; selected: locale.cur == value },
                    Option { text: "Tiếng Việt"; value: "vi-VN"; selected: locale.cur == value },
                    Option { text: "中文 (简体)"; value: "zh-CN"; selected: locale.cur == value }
                ]
                onSelectedValueChanged: if (page.ready && selectedValue) page.pick("megler.locale", selectedValue)
            }
            Label { text: megler.t("settings.locale.footer"); multiline: true; textStyle.base: SystemDefaults.TextStyles.SubtitleText }

            Header { title: megler.t("settings.theme") }
            DropDown {
                id: theme
                property string cur: megler.setting("megler.night")
                title: megler.t("settings.theme")
                options: [
                    Option { text: megler.t("settings.theme.light"); description: megler.t("settings.theme.light.detail"); value: "0"; selected: theme.cur != "1" },
                    Option { text: megler.t("settings.theme.dark"); description: megler.t("settings.theme.dark.detail"); value: "1"; selected: theme.cur == "1" }
                ]
                onSelectedValueChanged: if (page.ready && selectedValue) megler.setSetting("megler.night", selectedValue == "1" ? "1" : "")
            }
            Label { text: megler.t("bb10.theme.footer"); multiline: true; textStyle.base: SystemDefaults.TextStyles.SubtitleText }

            Header { title: megler.t("settings.location") }
            DropDown {
                id: location
                property string cur: megler.setting("megler.location")
                title: megler.t("settings.location")
                options: [
                    Option { text: megler.t("settings.location.phone"); description: megler.t("settings.location.phone.detail"); value: "phone"; selected: location.cur != "place" },
                    Option { text: megler.t("settings.location.set"); value: "place"; selected: location.cur == "place" }
                ]
                onSelectedValueChanged: if (page.ready && selectedValue) page.pick("megler.location", selectedValue)
            }
            TextField {
                visible: location.selectedValue == "place"
                hintText: "55.751244, 37.618423"
                text: megler.setting("megler.location.place")
                inputMode: TextFieldInputMode.NumbersAndPunctuation
                onTextChanged: {
                    var m = text.replace(/\s/g, "").match(/^(-?\d+(\.\d+)?),(-?\d+(\.\d+)?)$/);
                    if (page.ready && m && Math.abs(m[1]) <= 90 && Math.abs(m[3]) <= 180) megler.setSetting("megler.location.place", m[1] + "," + m[3]);
                }
            }
            Label { text: megler.t("settings.location.footer"); multiline: true; textStyle.base: SystemDefaults.TextStyles.SubtitleText }

            Header { title: megler.t("bb10.timezone") }
            TextField {
                hintText: megler.t("bb10.timezone.auto")
                text: megler.setting("megler.timezone")
                onTextChanged: if (page.ready) megler.setSetting("megler.timezone", text.trim())
            }
            Label { text: megler.t("bb10.timezone.footer"); multiline: true; textStyle.base: SystemDefaults.TextStyles.SubtitleText }

            // What a letter of the phone's keys is (app/bb10/input.c, player_key_norm), and Vietnamese by Telex (app/bb10/telex.h).
            Header { title: megler.t("bb10.typing") }
            DropDown {
                id: letters
                property string cur: megler.setting("megler.letters")
                visible: megler.phoneHasKeys()
                title: megler.t("bb10.typing.letters")
                options: [
                    Option { text: megler.t("bb10.typing.letters.printed"); value: "printed"; selected: letters.cur == "" },
                    Option { text: megler.t("bb10.typing.letters.azerty"); description: megler.t("bb10.typing.letters.azerty.detail"); value: "azerty"; selected: letters.cur == value },
                    Option { text: megler.t("bb10.typing.letters.qwertz"); description: megler.t("bb10.typing.letters.qwertz.detail"); value: "qwertz"; selected: letters.cur == value }
                ]
                onSelectedValueChanged: if (page.ready && selectedValue) megler.setSetting("megler.letters", selectedValue == "printed" ? "" : selectedValue)
            }
            DropDown {
                id: vietnamese
                // (Not said: Telex where the phone's language is Vietnamese; keyboard.c, telex_on.)
                property string cur: megler.setting("megler.vietnamese") != "" ? megler.setting("megler.vietnamese") : (megler.phoneLocale().substring(0, 2) == "vi" ? "telex" : "off")
                title: megler.t("bb10.typing.vietnamese")
                options: [
                    Option { text: megler.t("bb10.typing.vietnamese.off"); value: "off"; selected: vietnamese.cur == value },
                    Option { text: "Telex"; description: megler.t("bb10.typing.vietnamese.telex.detail"); value: "telex"; selected: vietnamese.cur == value }
                ]
                onSelectedValueChanged: if (page.ready && selectedValue) megler.setSetting("megler.vietnamese", selectedValue)
            }
            Label { text: megler.t("bb10.typing.footer"); multiline: true; textStyle.base: SystemDefaults.TextStyles.SubtitleText }

            Header { title: megler.t("bb10.density") }
            DropDown {
                id: density
                property string cur: megler.setting("megler.density")
                title: megler.t("bb10.density")
                options: [
                    Option { text: megler.t("bb10.density.default"); value: "screen"; selected: density.cur == "" },
                    Option { text: "240 dpi"; value: "240"; selected: density.cur == value },
                    Option { text: "280 dpi"; value: "280"; selected: density.cur == value },
                    Option { text: "320 dpi"; value: "320"; selected: density.cur == value },
                    Option { text: "360 dpi"; value: "360"; selected: density.cur == value },
                    Option { text: "400 dpi"; value: "400"; selected: density.cur == value },
                    Option { text: "480 dpi"; value: "480"; selected: density.cur == value }
                ]
                onSelectedValueChanged: if (page.ready && selectedValue) megler.setSetting("megler.density", selectedValue == "screen" ? "" : selectedValue)
            }
            Label { text: megler.t("bb10.density.footer"); multiline: true; textStyle.base: SystemDefaults.TextStyles.SubtitleText }

            Header { title: megler.t("settings.services") }
            DropDown {
                id: services
                property string cur: megler.setting("megler.googleServices")
                title: megler.t("settings.services")
                options: [
                    Option { text: megler.t("settings.services.google"); description: megler.googleServicesInstalled() ? megler.t("settings.services.google.detail") : megler.googlePlayBundled() ? megler.t("googlePlay.install") : megler.t("settings.services.google.missing"); value: "google"; selected: services.cur != "microg" },
                    Option { text: megler.t("settings.services.mgcagent.label"); description: megler.mgcagentAvailable() ? megler.t("settings.services.mgcagent.detail") : megler.t("settings.services.mgcagent.missing"); value: "microg"; selected: services.cur == "microg" }
                ]
                onSelectedValueChanged: if (page.ready && selectedValue) megler.chooseGoogleServices(selectedValue, services.cur)
            }
            Label { text: megler.t("settings.services.footer"); multiline: true; textStyle.base: SystemDefaults.TextStyles.SubtitleText }
            DropDown {
                id: gmsLocation
                property string cur: megler.setting("megler.gmsLocation")
                title: megler.t("settings.gmsLocation")
                options: [
                    Option { text: megler.t("settings.gmsLocation.allow"); description: megler.t("settings.gmsLocation.allow.detail"); value: "allow"; selected: gmsLocation.cur != "deny" },
                    Option { text: megler.t("settings.gmsLocation.deny"); description: megler.t("settings.gmsLocation.deny.detail"); value: "deny"; selected: gmsLocation.cur == "deny" }
                ]
                onSelectedValueChanged: if (page.ready && selectedValue) megler.setSetting("megler.gmsLocation", selectedValue == "deny" ? "deny" : "")
            }

            Header { title: megler.t("settings.folders") }
            Container {
                id: folderBox
                function fill() {
                    removeAll();
                    var list = megler.folders("");
                    for (var i = 0; i < list.length; i++) {
                        var c = folderDef.createObject();
                        c.pkg = "";
                        c.name = list[i].name;
                        c.text = list[i].name + "  (" + list[i].path.replace("/accounts/1000/shared/", "") + ")";
                        c.checked = list[i].on;
                        c.ready = true;
                        add(c);
                    }
                }
                onCreationCompleted: fill()
            }
            Label { text: megler.t("bb10.folders.footer"); multiline: true; textStyle.base: SystemDefaults.TextStyles.SubtitleText }

            // Render Size (megler.renderCap): the longer side of the surface an app draws to; the player scales it to the screen.
            Header { title: megler.t("settings.render") }
            DropDown {
                id: render
                property string cur: megler.setting("megler.renderCap")
                title: megler.t("settings.render")
                options: [
                    Option { text: "960"; description: megler.t("settings.render.960"); value: "960"; selected: render.cur == "960" },
                    Option { text: "1280"; description: megler.t("settings.render.1280"); value: "1280"; selected: render.cur == "1280" || render.cur == "" },
                    Option { text: "1600"; description: megler.t("settings.render.1600"); value: "1600"; selected: render.cur == "1600" },
                    Option { text: megler.t("settings.render.native"); description: megler.t("settings.render.native.detail"); value: "0"; selected: render.cur == "0" }
                ]
                onSelectedValueChanged: if (page.ready && selectedValue) megler.setSetting("megler.renderCap", selectedValue == "1280" ? "" : selectedValue)
            }
            Label { text: megler.t("settings.render.footer") + " " + megler.t("settings.applies.megler"); multiline: true; textStyle.base: SystemDefaults.TextStyles.SubtitleText }

            // What an app does out of sight (megler.background; LibraryMore.cpp setBackground makes the BARs again).
            Header { title: megler.t("settings.background") }
            DropDown {
                id: background
                property string cur: megler.setting("megler.background")
                title: megler.t("settings.background")
                options: [
                    Option { text: megler.t("settings.background.runs"); description: megler.t("bb10.background.runs.detail"); value: "run"; selected: background.cur != "rest" },
                    Option { text: megler.t("settings.background.rests"); description: megler.t("bb10.background.rests.detail"); value: "rest"; selected: background.cur == "rest" }
                ]
                onSelectedValueChanged: if (page.ready && selectedValue && selectedValue != (background.cur == "rest" ? "rest" : "run")) {
                    background.cur = selectedValue == "rest" ? "rest" : "";
                    megler.setBackground("", background.cur);
                }
            }
            Label { text: megler.t("bb10.background.footer"); multiline: true; textStyle.base: SystemDefaults.TextStyles.SubtitleText }

            // Google's messages for apps that are closed (ClosedApps.cpp).
            Header { title: megler.t("bb10.push") }
            DropDown {
                id: push
                property string cur: megler.setting("megler.push")
                title: megler.t("bb10.push")
                options: [
                    Option { text: megler.t("bb10.push.on"); description: megler.t("bb10.push.on.detail"); value: "on"; selected: push.cur == "on" },
                    Option { text: megler.t("bb10.push.off"); description: megler.t("bb10.push.off.detail"); value: "off"; selected: push.cur != "on" }
                ]
                onSelectedValueChanged: if (page.ready && selectedValue && (selectedValue == "on") != (push.cur == "on")) {
                    push.cur = selectedValue;
                    megler.setPush(push.cur == "on");
                }
            }
            DropDown {
                id: hub
                property string cur: megler.setting("megler.hub")
                title: megler.t("bb10.hub")
                options: [
                    Option { text: megler.t("bb10.push.on"); description: megler.t("bb10.hub.on.detail"); value: "on"; selected: hub.cur != "off" },
                    Option { text: megler.t("bb10.push.off"); description: megler.t("bb10.hub.off.detail"); value: "off"; selected: hub.cur == "off" }
                ]
                onSelectedValueChanged: if (page.ready && selectedValue && (selectedValue == "off") != (hub.cur == "off")) {
                    hub.cur = selectedValue == "off" ? "off" : "";
                    megler.setHub(selectedValue != "off");
                }
            }
            Label { text: (megler.pushState() ? megler.pushState() + ". " : "") + megler.t("bb10.push.footer"); multiline: true; textStyle.base: SystemDefaults.TextStyles.SubtitleText }

            // The browser web links open in, and what "Always" in "Open with" was said to (Defaults.cpp, megler.Resolver).
            Header { title: megler.t("settings.browser") }
            DropDown {
                id: browser
                title: megler.t("settings.browser")
                function fill() {
                    removeAll();
                    var cur = megler.defaultOf("browser");
                    var own = optionDef.createObject();
                    own.text = megler.t("bb10.browser.own");
                    own.description = megler.t("bb10.browser.own.detail");
                    own.value = "own";
                    own.selected = cur == "" || cur == "windows";
                    add(own);
                    var list = megler.browsers();
                    for (var i = 0; i < list.length; i++) {
                        var o = optionDef.createObject();
                        o.text = list[i].label;
                        o.description = list[i].package;
                        o.value = list[i].id;
                        o.selected = cur == list[i].id;
                        add(o);
                    }
                }
                onCreationCompleted: fill()
                onSelectedValueChanged: if (page.ready && selectedValue) megler.setDefault("browser", selectedValue == "own" ? "" : selectedValue)
            }
            Label { text: megler.t("bb10.browser.footer"); multiline: true; textStyle.base: SystemDefaults.TextStyles.SubtitleText }

            Header { title: megler.t("settings.always") }
            Container {
                id: alwaysBox
                function fill() {
                    removeAll();
                    var list = megler.alwaysAnswers("");
                    for (var i = 0; i < list.length; i++) {
                        var b = forgetDef.createObject();
                        b.key = list[i].key;
                        b.text = list[i].kind;
                        b.detail = megler.tf("settings.always.forget", { "app": list[i].app });
                        add(b);
                    }
                    if (list.length == 0) {
                        var l = labelDef.createObject();
                        l.text = megler.t("settings.always.none") + ": " + megler.t("settings.always.none.detail");
                        add(l);
                    }
                }
                onCreationCompleted: fill()
            }
            Label { text: megler.t("settings.always.footer"); multiline: true; textStyle.base: SystemDefaults.TextStyles.SubtitleText }

            Header { title: megler.t("settings.updates") }
            Label { text: megler.otaState; multiline: true }
            Button {
                text: megler.t("settings.updates.checkNow")
                horizontalAlignment: HorizontalAlignment.Fill
                onClicked: megler.checkOta()
            }
            DropDown {
                id: ota
                property string cur: megler.setting("megler.ota")
                title: megler.t("settings.updates")
                options: [
                    Option { text: megler.t("settings.updates.atStart"); description: megler.t("settings.updates.atStart.detail").replace("GitHub", "GitHub"); value: "start"; selected: ota.cur != "asked" },
                    Option { text: megler.t("settings.updates.whenAsked"); description: megler.t("settings.updates.whenAsked.detail"); value: "asked"; selected: ota.cur == "asked" }
                ]
                onSelectedValueChanged: if (page.ready && selectedValue) megler.setSetting("megler.ota", selectedValue == "asked" ? "asked" : "")
            }
            Label { text: megler.t("bb10.updates.footer"); multiline: true; textStyle.base: SystemDefaults.TextStyles.SubtitleText }

            // Update All by itself at a new Megler's first start: every outdated app, or only the testers' list's (LibraryMore.cpp).
            Header { title: megler.t("settings.afterUpdate") }
            DropDown {
                id: afterUpdate
                property string cur: megler.setting("megler.afterUpdate")
                property string list: megler.afterUpdateList().replace("/accounts/1000/shared/", "")
                title: megler.t("settings.afterUpdate")
                options: [
                    Option { text: megler.t("settings.afterUpdate.all"); description: megler.t("settings.afterUpdate.all.detail"); value: "all"; selected: afterUpdate.cur == "all" || (afterUpdate.cur == "" && megler.afterUpdateListState() == "none") },
                    Option { text: megler.t("settings.afterUpdate.listed"); description: megler.tf("settings.afterUpdate.listed.detail", { "file": afterUpdate.list }); value: "listed"; selected: afterUpdate.cur == "listed" || (afterUpdate.cur == "" && megler.afterUpdateListState() != "none") }
                ]
                onSelectedValueChanged: if (page.ready && selectedValue) megler.setSetting("megler.afterUpdate", selectedValue)
            }
            Label {
                text: megler.t("settings.afterUpdate.footer") +
                      (megler.afterUpdateListState() == "none" ? " " + megler.tf("settings.afterUpdate.noList", { "file": afterUpdate.list }) :
                       megler.afterUpdateListState() == "empty" ? " " + megler.tf("settings.afterUpdate.emptyList", { "file": afterUpdate.list }) : "")
                multiline: true
                textStyle.base: SystemDefaults.TextStyles.SubtitleText
            }

            // Free Up Space (FreeSpace.cpp): what Megler can remove, which Android's Settings' Storage opens too.
            Header { title: megler.t("free.title") }
            Button {
                text: megler.t("free.title")
                horizontalAlignment: HorizontalAlignment.Fill
                onClicked: {
                    var p = freeDef.createObject();
                    p.nav = nav;
                    nav.push(p);
                }
            }
            Label { text: megler.t("free.entry.detail"); multiline: true; textStyle.base: SystemDefaults.TextStyles.SubtitleText }

            // Checks (the W10M shell's): the probe, how Android code can run on this phone, measured; its lines in a log.
            Header { title: megler.t("bb10.checks") }
            Label { text: megler.t("bb10.checks.about"); multiline: true; textStyle.base: SystemDefaults.TextStyles.SubtitleText }
            Button {
                text: megler.t("checks.probe")
                horizontalAlignment: HorizontalAlignment.Fill
                enabled: !megler.busy
                onClicked: megler.probe()
            }

            Header { title: megler.t("settings.language") }
            DropDown {
                id: language
                property string cur: megler.setting("megler.language")
                title: megler.t("settings.language")
                options: [
                    Option { text: megler.t("settings.language.system"); value: "phone"; selected: language.cur == "" },
                    Option { text: "English"; value: "en"; selected: language.cur == value },
                    Option { text: "Русский"; value: "ru"; selected: language.cur == value },
                    Option { text: "Deutsch"; value: "de"; selected: language.cur == value },
                    Option { text: "Español"; value: "es"; selected: language.cur == value },
                    Option { text: "Français"; value: "fr"; selected: language.cur == value },
                    Option { text: "Português (Brasil)"; value: "pt-BR"; selected: language.cur == value },
                    Option { text: "Tiếng Việt"; value: "vi"; selected: language.cur == value },
                    Option { text: "中文 (简体)"; value: "zh-CN"; selected: language.cur == value }
                ]
                onSelectedValueChanged: if (page.ready && selectedValue) page.pick("megler.language", selectedValue)
            }
            Label { text: megler.t("settings.language.footer"); multiline: true; textStyle.base: SystemDefaults.TextStyles.SubtitleText }

            Header { title: megler.t("bb10.root") }
            Button {
                text: megler.t("bb10.root.check")
                horizontalAlignment: HorizontalAlignment.Fill
                onClicked: {
                    rootResult.text = megler.t("library.reading");
                    megler.checkRoot();
                }
            }
            Label { id: rootResult; multiline: true }
            Label { text: megler.t("bb10.root.footer"); multiline: true; textStyle.base: SystemDefaults.TextStyles.SubtitleText }

            Header { title: megler.t("bb10.log") }
            Button {
                text: megler.t("bb10.log")
                horizontalAlignment: HorizontalAlignment.Fill
                onClicked: nav.push(logDef.createObject())
            }
            Button {
                text: megler.t("log.saveAll")
                horizontalAlignment: HorizontalAlignment.Fill
                onClicked: megler.saveLogs()
            }
            Label { text: megler.t("bb10.log.footer"); multiline: true; textStyle.base: SystemDefaults.TextStyles.SubtitleText }

            Header { title: megler.t("settings.about") }
            Label {
                multiline: true
                text: "Megler " + megler.version + "\n" + megler.t("bb10.about.device")
            }

            Header { title: megler.t("settings.developer") }
            Label { text: megler.t("settings.developer.by"); textStyle.base: SystemDefaults.TextStyles.TitleText }
            Label { text: megler.t("settings.developer.by.detail"); multiline: true }
            Button { text: megler.t("settings.developer.profile"); horizontalAlignment: HorizontalAlignment.Fill; onClicked: megler.openUrl("https://4pda.to/forum/index.php?showuser=4458524") }
            Button { text: megler.t("settings.developer.channel"); horizontalAlignment: HorizontalAlignment.Fill; onClicked: megler.openUrl("https://t.me/cmplog") }
            Button { text: megler.t("settings.developer.donate"); horizontalAlignment: HorizontalAlignment.Fill; onClicked: megler.openUrl("https://pay.cloudtips.ru/p/83821e32") }
            Label { text: megler.t("settings.developer.outside") + " " + megler.t("settings.developer.outside.detail"); multiline: true; textStyle.base: SystemDefaults.TextStyles.SubtitleText }

            Header { title: megler.t("settings.thanks") }
            Label {
                multiline: true
                text: "vietsman (Alex Nguyen): " + megler.t("bb10.thanks.vietsman") + "\n\n"
                    + "LV: " + megler.t("settings.thanks.lv") + "\n\n"
                    + "mayconus: " + megler.t("settings.thanks.mayconus") + "\n\n"
                    + "zemonkamin (WinArchive): " + megler.t("settings.thanks.zemonkamin") + "\n\n"
                    + "a7ex-turcan: " + megler.t("settings.thanks.a7ex") + "\n\n"
                    + "Pedro1234-code: " + megler.t("settings.thanks.pedro") + "\n\n"
                    + "airisu-dev: " + megler.t("settings.thanks.airisu") + "\n\n"
                    + "vietsman: " + megler.t("settings.thanks.vietsman") + "\n\n"
                    + "Starkka15: " + megler.t("settings.thanks.starkka") + "\n\n"
                    + megler.t("settings.thanks.testers") + ": " + megler.tf("settings.thanks.testers.names", { "names": "wukenadela, DimaSWE, JOHN-decm, Jevil7452, Xaker-USSR, dascaluvlad01-ux, msydh, sur-f0x" })
            }
        }
    }

    attachedObjects: [
        ComponentDefinition {
            id: logDef
            source: "LogPage.qml"
        },
        ComponentDefinition {
            id: freeDef
            source: "FreeSpacePage.qml"
        },
        ComponentDefinition {
            id: optionDef
            Option {}
        },
        ComponentDefinition {
            id: labelDef
            Label { multiline: true }
        },
        ComponentDefinition {
            // An "Always" answer: tapped, forgotten ("Open with" asks again).
            id: forgetDef
            Container {
                id: fc
                property string key
                property alias text: kindLabel.text
                property alias detail: appLabel.text
                topPadding: 10
                bottomPadding: 10
                Label { id: kindLabel; multiline: true }
                Label { id: appLabel; multiline: true; textStyle.base: SystemDefaults.TextStyles.SubtitleText }
                gestureHandlers: TapHandler {
                    onTapped: {
                        megler.setDefault(fc.key, "");
                        alwaysBox.fill();
                    }
                }
            }
        },
        ComponentDefinition {
            id: folderDef
            CheckBox {
                property string name
                property string pkg
                property bool ready: false
                onCheckedChanged: if (ready) megler.setFolder(pkg, name, checked)
            }
        }
    ]

    function probeDone(what, pkg, ok, message) {
        if (what != "probe") return;
        var p = logDef.createObject();
        p.pkg = "megler-probe";
        nav.push(p);
    }

    onCreationCompleted: {
        ready = true;
        megler.rootChecked.connect(function (ok, text) { rootResult.text = (ok ? megler.t("bb10.root.yes") : megler.t("bb10.root.no")) + "\n\n" + text; });
        megler.finished.connect(probeDone);
    }
}
