(function (root) {
    // Blocks NetEase external telemetry/APM script loads and reporting beacons when enabled.
    var NS = (root.NcmTweaks = root.NcmTweaks || {});
    var settings = NS.settings;

    var SCRIPT_HOSTS = Object.assign(Object.create(null), {
        "acstatic-dun.126.net": true,
        "acstatic.dun.163yun.com": true,
        "ac.dun.163.com": true
    });
    var BEACON_HOSTS = Object.assign(Object.create(null), {
        "apm.music.163.com": true,
        "netapm.music.163.com": true,
        "clientlog.music.163.com": true,
        "clientlog3.music.163.com": true,
        "mam.netease.com": true,
        "crash.163.com": true,
        "ac.dun.163.com": true,
        "acstatic-dun.126.net": true,
        "acstatic.dun.163yun.com": true,
        "ir.mail.163.com": true
    });
    var SCRIPT_FILE_RE = /^(?:musicapm|desktopApmSdk|watchman|music-corona)[^/]*\.js$/i;
    var BEACON_PATH_RE = /(?:^|\/)(?:weapi|api)\/feedback\/weblog(?:\/|$)|(?:^|\/)bilog(?:\/|$)|(?:^|\/)api\/open\/event\/uploadEvents(?:\/|$)/i;

    var blockedCount = 0;
    var recentBlocked = [];

    function isEnabled() {
        return !!(settings && settings.value("blockTelemetry"));
    }

    function extractUrl(input) {
        if (typeof input === "string") return input;
        if (input && typeof input.href === "string") return input.href;
        if (input && typeof input.url === "string") return input.url;
        return "";
    }

    function parseUrl(raw) {
        if (!raw) return null;
        try {
            return new URL(raw, (root.location && root.location.href) || "https://music.163.com/");
        } catch (err) {
            return null;
        }
    }

    function isBlockedScriptUrl(raw) {
        var parsed = parseUrl(raw);
        if (!parsed) return false;
        var host = parsed.hostname.toLowerCase();
        if (SCRIPT_HOSTS[host]) return true;
        var path = parsed.pathname || "";
        var slash = path.lastIndexOf("/");
        var file = slash === -1 ? path : path.slice(slash + 1);
        return SCRIPT_FILE_RE.test(file);
    }

    function isBlockedBeaconUrl(raw) {
        var parsed = parseUrl(raw);
        if (!parsed) return false;
        var host = parsed.hostname.toLowerCase();
        if (BEACON_HOSTS[host]) return true;
        return BEACON_PATH_RE.test(parsed.pathname || "");
    }

    function recordBlock(url) {
        blockedCount += 1;
        if (recentBlocked.length >= 20) recentBlocked.shift();
        recentBlocked.push(String(url));
    }

    function isTelemetryScript(node) {
        if (!node || node.tagName !== "SCRIPT") return false;
        var src = node.src || (node.getAttribute && node.getAttribute("src")) || "";
        return isBlockedScriptUrl(src);
    }

    function interceptNodeInsert(proto, method) {
        var orig = proto && proto[method];
        if (typeof orig !== "function") return;
        proto[method] = function (node) {
            if (isEnabled() && isTelemetryScript(node)) {
                recordBlock(node.src || node.getAttribute("src"));
                // dispatchEvent also invokes an assigned node.onload handler once.
                setTimeout(function () {
                    try {
                        node.dispatchEvent(new Event("load"));
                    } catch (err) {}
                }, 0);
                return node;
            }
            return orig.apply(this, arguments);
        };
    }

    function resetXhrProps(xhr) {
        if (!xhr.__ntHasOverrides) return;
        ["readyState", "status", "statusText", "responseURL", "responseText", "response"].forEach(function (k) {
            try { delete xhr[k]; } catch (err) {}
        });
        xhr.__ntHasOverrides = false;
    }

    function syncFlag() {
        var on = isEnabled();
        root.__ncmTweaksBlockTelemetry = on;
        if (root.__ncmTweaksEarly) root.__ncmTweaksEarly.blockTelemetry = on;
    }

    function install() {
        syncFlag();
        if (settings && typeof settings.onChange === "function") {
            settings.onChange(syncFlag);
        }
        // Take over script URL matching inside the early <head> hook when present.
        root.__ncmTweaksMatchScript = isBlockedScriptUrl;
        if (!root.__ncmTweaksEarlyHook) {
            interceptNodeInsert(Node.prototype, "appendChild");
            interceptNodeInsert(Node.prototype, "insertBefore");
        }

        if (navigator && typeof navigator.sendBeacon === "function") {
            var origBeacon = navigator.sendBeacon.bind(navigator);
            navigator.sendBeacon = function (url) {
                var raw = extractUrl(url);
                if (isEnabled() && isBlockedBeaconUrl(raw)) {
                    recordBlock(raw);
                    return true;
                }
                return origBeacon.apply(navigator, arguments);
            };
        }

        if (typeof root.fetch === "function") {
            var origFetch = root.fetch.bind(root);
            root.fetch = function (input) {
                var raw = extractUrl(input);
                if (isEnabled() && isBlockedBeaconUrl(raw)) {
                    recordBlock(raw);
                    return Promise.resolve(new Response("{}", {
                        status: 200,
                        headers: { "Content-Type": "application/json" }
                    }));
                }
                return origFetch.apply(root, arguments);
            };
        }

        if (root.XMLHttpRequest && root.XMLHttpRequest.prototype) {
            var xhrProto = root.XMLHttpRequest.prototype;
            var origOpen = xhrProto.open;
            var origSend = xhrProto.send;
            var origSetHeader = xhrProto.setRequestHeader;
            var origAbort = xhrProto.abort;

            xhrProto.open = function (method, url, asyncFlag) {
                if (this.__ntBlockedTimer) {
                    clearTimeout(this.__ntBlockedTimer);
                    this.__ntBlockedTimer = 0;
                }
                resetXhrProps(this);
                var raw = extractUrl(url);
                this.__ntBlockedUrl = (isEnabled() && isBlockedBeaconUrl(raw)) ? raw : null;
                this.__ntBlockedAsync = arguments.length < 3 || asyncFlag !== false;
                this.__ntBlockedSent = false;
                if (this.__ntBlockedUrl) {
                    // Cancel any earlier real request on a reused XHR and expose OPENED state.
                    if (typeof origAbort === "function") {
                        try { origAbort.call(this); } catch (err) {}
                    }
                    this.__ntHasOverrides = true;
                    Object.defineProperty(this, "readyState", { configurable: true, value: 1 });
                    try { this.dispatchEvent(new Event("readystatechange")); } catch (err) {}
                    return;
                }
                return origOpen.apply(this, arguments);
            };

            if (typeof origSetHeader === "function") {
                xhrProto.setRequestHeader = function () {
                    if (this.__ntBlockedUrl) return;
                    return origSetHeader.apply(this, arguments);
                };
            }

            if (typeof origAbort === "function") {
                xhrProto.abort = function () {
                    var wasPending = !!this.__ntBlockedTimer;
                    if (this.__ntBlockedTimer) {
                        clearTimeout(this.__ntBlockedTimer);
                        this.__ntBlockedTimer = 0;
                    }
                    if (this.__ntBlockedUrl) {
                        this.__ntBlockedUrl = null;
                        this.__ntBlockedSent = false;
                        resetXhrProps(this);
                        if (wasPending) {
                            try {
                                this.dispatchEvent(new Event("abort"));
                                this.dispatchEvent(new Event("loadend"));
                            } catch (err) {}
                        }
                        return;
                    }
                    return origAbort.apply(this, arguments);
                };
            }

            xhrProto.send = function () {
                if (this.__ntBlockedUrl) {
                    if (this.__ntBlockedSent) return;
                    this.__ntBlockedSent = true;
                    var blockedUrl = this.__ntBlockedUrl;
                    recordBlock(blockedUrl);
                    var xhr = this;
                    function finishBlocked() {
                        xhr.__ntBlockedTimer = 0;
                        try {
                            var resp = xhr.responseType === "json" ? {} : "{}";
                            xhr.__ntHasOverrides = true;
                            Object.defineProperty(xhr, "readyState", { configurable: true, value: 4 });
                            Object.defineProperty(xhr, "status", { configurable: true, value: 200 });
                            Object.defineProperty(xhr, "statusText", { configurable: true, value: "OK" });
                            Object.defineProperty(xhr, "responseURL", { configurable: true, value: blockedUrl });
                            Object.defineProperty(xhr, "responseText", { configurable: true, value: "{}" });
                            Object.defineProperty(xhr, "response", { configurable: true, value: resp });
                            xhr.dispatchEvent(new Event("readystatechange"));
                            xhr.dispatchEvent(new Event("load"));
                            xhr.dispatchEvent(new Event("loadend"));
                        } catch (err) {}
                    }
                    if (!xhr.__ntBlockedAsync) {
                        finishBlocked();
                        return;
                    }
                    xhr.__ntBlockedTimer = setTimeout(finishBlocked, 0);
                    return;
                }
                return origSend.apply(this, arguments);
            };
        }
    }

    NS.telemetry = {
        install: install,
        stats: function (native) {
            var early = Array.isArray(root.__ncmTweaksEarlyBlocked) ? root.__ncmTweaksEarlyBlocked : [];
            var earlyCount = typeof root.__ncmTweaksEarlyBlockedCount === "number"
                ? root.__ncmTweaksEarlyBlockedCount
                : early.length;
            if (native === undefined) native = settings.nativeStatus();
            return {
                blockedCount: blockedCount + earlyCount,
                nativeBlockedCount: native && native.ok ? native.biBlockedCount : null,
                nativeUploadBlockedCount: native && native.ok ? native.biUploadBlockedCount : null,
                nativeApmBlockedCount: native && native.ok ? native.apmBlockedCount : null,
                recent: early.concat(recentBlocked).slice(-20)
            };
        }
    };
})(window);
