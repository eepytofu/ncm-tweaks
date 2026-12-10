(function (root) {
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
        _hijackMain: false,
        _hijackMini: false,
        _cashierBlocked: 0,
        _sendVipBlocked: 0,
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
            var boot = root.__ncmTweaksBoot || {};
            return {
                version: settings.version,
                settings: settings.get(),
                earlyBootstrap: root.__ncmTweaksEarlyHook === true,
                hijackMain: api._hijackMain,
                hijackMini: api._hijackMini,
                cashierBlocked: api._cashierBlocked,
                sendVipBlocked: api._sendVipBlocked,
                dawnSkipped: !!boot.dawn,
                logStackSkipped: !!boot.logStack,
                wapmFpsSkipped: !!boot.wapmFps,
                wapmUploadSkipped: !!boot.wapmUpload,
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

    var FLAG_KEYS = [
        "fixLyricTiming",
        "blockTelemetry",
        "blockPromoPopups",
        "optimizePerf",
        "optimizeStorage",
        "hideHomeBanners",
        "hidePetIcon"
    ];

    function syncFlags(s) {
        var early = root.__ncmTweaksEarly;
        FLAG_KEYS.forEach(function (k) {
            var val = !!s[k];
            api[k] = val;
            if (early) early[k] = val;
        });
        var hideFollow = !!(s.cleanSidebar && s.hideSidebarFollowing);
        api.hideFollowRedDot = hideFollow;
        if (early) early.hideFollowRedDot = hideFollow;
    }

    syncFlags(settings.get());
    root.__ncmTweaks = api;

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
            var clickListener = null;

            function cleanupClick() {
                if (!clickListener) return;
                document.removeEventListener("click", clickListener, true);
                clickListener = null;
            }

            function hydrate() {
                if (mounted) return;
                mounted = true;
                cleanupClick();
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
                clickListener = function (e) {
                    if (mounted) {
                        cleanupClick();
                        return;
                    }
                    var t = e.target;
                    if (t && t.closest && t.closest('[title="BetterNCM"]')) {
                        cleanupClick();
                        setTimeout(hydrate, 0);
                    }
                };
                document.addEventListener("click", clickListener, true);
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
        syncFlags(next);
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
