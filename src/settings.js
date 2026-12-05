(function (root) {
    // Persistent settings store and bridge to the native plugin.
    var NS = (root.NcmTweaks = root.NcmTweaks || {});
    var STORAGE_KEY = "ncm-tweaks:settings";
    var VERSION = "0.4.0";

    var DEFAULT_LANG = (root.navigator && /^zh/i.test(root.navigator.language || "")) ? "zh" : "en";

    var DEFAULTS = {
        lang: DEFAULT_LANG,
        fixLyricTiming: true,
        blockP2P: true,
        optimizePerf: true,
        optimizeStorage: true,
        blockTelemetry: true,
        blockPromoPopups: true,
        blockPushToasts: true,
        disableBarBlur: true,
        hideHomeBanners: true,
        hidePetIcon: true,
        cleanSidebar: true,
        hideSidebarPodcasts: true,
        hideSidebarFollowing: true,
        hideSidebarRoam: false,
        hideSidebarRedDots: true
    };

    function isValidValue(key, val) {
        if (key === "lang") return val === "en" || val === "zh";
        return typeof val === "boolean";
    }

    function load() {
        var out = {};
        Object.keys(DEFAULTS).forEach(function (k) { out[k] = DEFAULTS[k]; });
        try {
            var raw = localStorage.getItem(STORAGE_KEY);
            if (raw) {
                var parsed = JSON.parse(raw);
                Object.keys(DEFAULTS).forEach(function (k) {
                    if (isValidValue(k, parsed[k])) out[k] = parsed[k];
                });
            }
        } catch (err) {
            // Fall back to defaults on corrupt storage.
        }
        return out;
    }

    var state = load();
    var listeners = [];

    function clone() {
        var copy = {};
        Object.keys(DEFAULTS).forEach(function (k) { copy[k] = state[k]; });
        return copy;
    }

    function save() {
        try {
            localStorage.setItem(STORAGE_KEY, JSON.stringify(state));
        } catch (err) {
            // Ignore storage quota errors.
        }
    }

    function callNative(cmd) {
        try {
            if (root.betterncm_native && root.betterncm_native.native_plugin &&
                typeof root.betterncm_native.native_plugin.call === "function") {
                var raw = root.betterncm_native.native_plugin.call("ncm_tweaks.control", [cmd]);
                if (typeof raw === "string" && raw.charAt(0) === "{") {
                    return JSON.parse(raw);
                }
            }
        } catch (err) {
            // Native plugin not loaded or unavailable in this environment.
        }
        return null;
    }

    function syncNative() {
        // Match FeatureBit in the native plugin.
        var disabled = (state.fixLyricTiming ? 0 : 1) |
            (state.blockTelemetry ? 0 : 2) |
            (state.blockPromoPopups ? 0 : 4) |
            (state.blockPushToasts ? 0 : 8) |
            (state.blockP2P ? 0 : 16) |
            (state.optimizePerf ? 0 : 32) |
            (state.optimizeStorage ? 0 : 64);
        return callNative("set:" + disabled);
    }

    function update(patch) {
        var changed = false;
        Object.keys(DEFAULTS).forEach(function (k) {
            if (isValidValue(k, patch[k]) && patch[k] !== state[k]) {
                state[k] = patch[k];
                changed = true;
            }
        });
        if (!changed) return;
        save();
        syncNative();
        var snap = clone();
        listeners.slice().forEach(function (fn) {
            try { fn(snap); } catch (err) {}
        });
    }

    function onChange(fn) {
        listeners.push(fn);
        return function () {
            var idx = listeners.indexOf(fn);
            if (idx !== -1) listeners.splice(idx, 1);
        };
    }

    NS.settings = {
        version: VERSION,
        defaults: DEFAULTS,
        get: clone,
        value: function (k) { return state[k]; },
        update: update,
        onChange: onChange,
        nativeStatus: function () { return callNative("status"); },
        syncNative: syncNative
    };
})(window);
