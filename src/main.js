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
        blockTelemetry: settings.value("blockTelemetry"),
        blockPromoPopups: settings.value("blockPromoPopups"),
        optimizePerf: settings.value("optimizePerf"),
        optimizeStorage: settings.value("optimizeStorage"),
        hideHomeBanners: settings.value("hideHomeBanners"),
        hidePetIcon: settings.value("hidePetIcon"),
        hideFollowRedDot: settings.value("cleanSidebar") && settings.value("hideSidebarFollowing"),
        _hijackMain: false,
        _hijackMini: false,
        _cashierBlocked: 0,
        _sendVipBlocked: 0,
        _dawnSkipped: false,
        _wapmSkipped: false,
        _appLogSuppressed: 0,
        _statisBlocked: 0,
        _apiBlocked: 0,
        _reqCachePruned: 0,
        _pmLazy: false,
        _pmHydrated: false,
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
                dawnSkipped: api._dawnSkipped,
                wapmSkipped: api._wapmSkipped,
                appLogSuppressed: api._appLogSuppressed,
                statisBlocked: api._statisBlocked,
                apiBlocked: api._apiBlocked,
                reqCachePruned: api._reqCachePruned,
                pmLazy: api._pmLazy,
                pmHydrated: api._pmHydrated,
                native: native,
                telemetry: telemetry.stats(native)
            };
        }
    };
    root.__ncmTweaks = api;

    function syncEarly(s) {
        if (!root.__ncmTweaksEarly) return;
        root.__ncmTweaksEarly.fixLyricTiming = !!s.fixLyricTiming;
        root.__ncmTweaksEarly.blockTelemetry = !!s.blockTelemetry;
        root.__ncmTweaksEarly.blockPromoPopups = !!s.blockPromoPopups;
        root.__ncmTweaksEarly.optimizePerf = !!s.optimizePerf;
        root.__ncmTweaksEarly.optimizeStorage = !!s.optimizeStorage;
        root.__ncmTweaksEarly.hideHomeBanners = !!s.hideHomeBanners;
        root.__ncmTweaksEarly.hidePetIcon = !!s.hidePetIcon;
        root.__ncmTweaksEarly.hideFollowRedDot = !!(s.cleanSidebar && s.hideSidebarFollowing);
    }

    // BetterNCM mounts PluginMarket eagerly on boot even while its overlay is hidden;
    // defer ReactDOM.render and its network fetches until the overlay actually opens.
    function installLazyPluginMarket(plugins) {
        var pm = plugins && plugins.PluginMarket;
        if (!pm || !Array.isArray(pm.injects) || pm.injects.length === 0) return;
        pm.injects.forEach(function (inj) {
            if (!inj || inj.__ntLazyWrapped || inj.configViewElement) return;
            if (typeof inj._getConfigElement !== "function") return;
            inj.__ntLazyWrapped = true;
            var origGet = inj._getConfigElement;
            var placeholder = null;
            var mounted = false;
            var watching = false;

            function hydrate() {
                if (mounted) return;
                mounted = true;
                api._pmHydrated = true;
                var real = origGet.call(inj);
                if (real && real !== placeholder && placeholder && placeholder.parentNode) {
                    placeholder.parentNode.replaceChild(real, placeholder);
                }
            }

            function watchForOpen() {
                if (watching || mounted) return;
                watching = true;
                function attachMgr(mgr) {
                    if (mounted) return;
                    if (mgr.classList.contains("ncmm-show")) {
                        hydrate();
                        return;
                    }
                    var obs = new MutationObserver(function () {
                        if (mgr.classList.contains("ncmm-show")) {
                            obs.disconnect();
                            hydrate();
                        }
                    });
                    obs.observe(mgr, { attributes: true, attributeFilter: ["class"] });
                }
                var mgr = document.querySelector("section.better-ncm-manager");
                if (mgr) {
                    attachMgr(mgr);
                    return;
                }
                document.addEventListener("click", function onBtn(e) {
                    if (mounted) {
                        document.removeEventListener("click", onBtn, true);
                        return;
                    }
                    var t = e.target;
                    if (t && t.closest && t.closest('[title="BetterNCM"]')) {
                        document.removeEventListener("click", onBtn, true);
                        setTimeout(hydrate, 0);
                    }
                }, true);
                requestAnimationFrame(function () {
                    var lateMgr = document.querySelector("section.better-ncm-manager");
                    if (lateMgr) attachMgr(lateMgr);
                });
            }

            inj._getConfigElement = function () {
                if (mounted) return origGet.call(this);
                var mgr = document.querySelector("section.better-ncm-manager");
                if (!api.optimizePerf || (mgr && mgr.classList.contains("ncmm-show"))) {
                    mounted = true;
                    api._pmHydrated = true;
                    return origGet.call(this);
                }
                if (!placeholder) {
                    placeholder = document.createElement("div");
                    placeholder.setAttribute("data-nt-lazy-pm", "1");
                    api._pmLazy = true;
                    watchForOpen();
                }
                return placeholder;
            };
        });
    }

    settings.onChange(function (next) {
        api.fixLyricTiming = !!next.fixLyricTiming;
        api.blockTelemetry = !!next.blockTelemetry;
        api.blockPromoPopups = !!next.blockPromoPopups;
        api.optimizePerf = !!next.optimizePerf;
        api.optimizeStorage = !!next.optimizeStorage;
        api.hideHomeBanners = !!next.hideHomeBanners;
        api.hidePetIcon = !!next.hidePetIcon;
        api.hideFollowRedDot = !!(next.cleanSidebar && next.hideSidebarFollowing);
        syncEarly(next);
        ui.apply(next);
    });

    if (document.readyState === "loading") {
        document.addEventListener("DOMContentLoaded", function () {
            ui.install(settings.get());
        }, { once: true });
    } else {
        ui.install(settings.get());
    }

    installLazyPluginMarket(root.loadedPlugins);

    var host = (typeof plugin !== "undefined" && plugin) ||
        (root.loadedPlugins && root.loadedPlugins["ncm-tweaks"]);
    if (host && typeof host.onAllPluginsLoaded === "function") {
        host.onAllPluginsLoaded(function (plugins) {
            installLazyPluginMarket(plugins || root.loadedPlugins);
        });
    }
    if (host && typeof host.onConfig === "function") {
        host.onConfig(function () {
            return NS.panel.build(api);
        });
    }
})(window);
