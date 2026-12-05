(function (root) {
    // Entrypoint for NCM Tweaks (NetEase Cloud Music 3.1.44.205670 under BetterNCM).
    if (root.__ncmTweaks) return;
    var NS = root.NcmTweaks;
    if (!NS || !NS.settings || !NS.telemetry || !NS.ui || !NS.panel) {
        console.error("[ncm-tweaks] modules missing, check manifest injects");
        return;
    }

    var settings = NS.settings;
    var telemetry = NS.telemetry;
    var ui = NS.ui;

    telemetry.install();
    settings.syncNative();

    var api = {
        version: settings.version,
        fixLyricTiming: settings.value("fixLyricTiming"),
        blockPromoPopups: settings.value("blockPromoPopups"),
        _hijackMain: false,
        _hijackMini: false,
        _cashierBlocked: 0,
        _sendVipBlocked: 0,
        settings: settings.get,
        update: function (patch) {
            settings.update(patch);
        },
        onChange: settings.onChange,
        debug: function () {
            var native = settings.nativeStatus();
            return {
                version: settings.version,
                settings: settings.get(),
                hijackMain: api._hijackMain,
                hijackMini: api._hijackMini,
                cashierBlocked: api._cashierBlocked,
                sendVipBlocked: api._sendVipBlocked,
                native: native,
                telemetry: telemetry.stats(native)
            };
        }
    };
    root.__ncmTweaks = api;

    settings.onChange(function (next) {
        api.fixLyricTiming = !!next.fixLyricTiming;
        api.blockPromoPopups = !!next.blockPromoPopups;
        ui.apply(next);
    });

    if (document.readyState === "loading") {
        document.addEventListener("DOMContentLoaded", function () {
            ui.install(settings.get());
        }, { once: true });
    } else {
        ui.install(settings.get());
    }

    var host = (typeof plugin !== "undefined" && plugin) ||
        (root.loadedPlugins && root.loadedPlugins["ncm-tweaks"]);
    if (host && typeof host.onConfig === "function") {
        host.onConfig(function () {
            return NS.panel.build(api);
        });
    }
})(window);
