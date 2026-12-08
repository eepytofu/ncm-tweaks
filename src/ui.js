(function (root) {
    // Fixes BetterNCM's header alignment and overlay navigation, plus UI and sidebar cleanup toggles.
    var NS = (root.NcmTweaks = root.NcmTweaks || {});
    var STYLE_ID = "ncm-tweaks-style";

    var CSS = [
        "body [class^=IconBar_]{width:auto!important;gap:14px!important}",
        "body [class^=MiniModeIconBar_]{width:auto!important;align-items:center;gap:14px!important}",
        "body [class^=MiniModeIconBar_]>*{margin-right:0!important}",
        "body [class^=WindowOpBarContainer_]{width:auto!important;align-items:center;gap:14px!important}",
        "body [class^=WindowOpBarContainer_]::before{content:\"\";width:1px;height:14px;background:var(--colorBlack9,rgba(255,255,255,.18));align-self:center}",
        "body [data-nt-bncm-wrap=\"1\"]{display:inline-flex!important;align-items:center;gap:14px!important;width:auto!important}",
        "body [data-nt-bncm-wrap=\"1\"] .cmd-badge-rightTop{left:18px;right:auto}",
        "body.ncm-tweaks-hide-pet [data-nt-role=\"pet\"]{display:none!important}",
        "body.ncm-tweaks-hide-home-banners [data-log*=\"PC_HOMEPAGE_BANNER_BLOCK\"]{display:none!important}",
        "body.ncm-tweaks-hide-podcasts #left_nav_audio,body.ncm-tweaks-hide-podcasts #left_nav_myAudio{display:none!important}",
        "body.ncm-tweaks-hide-following #left_nav_community{display:none!important}",
        "body.ncm-tweaks-hide-roam #left_nav_privateFm{display:none!important}",
        "body.ncm-tweaks-hide-sidebar-dots [class^=LeftScrollContainer_] .cmd-badge-dot{display:none!important}",
        "body.ncm-tweaks-no-bar-blur .vinyl-page-bar-wrapper,body.ncm-tweaks-no-bar-blur [class^=VinylPageBarWrapper_]{backdrop-filter:none!important;-webkit-backdrop-filter:none!important}",
        // Pause hidden Listen Together dots when not waiting so Chromium stops compositing at 60 FPS at idle.
        "body.ncm-tweaks-opt-perf [class*=VinylCoverContainer_]:not(.a-waiting):not(.z-waiting) .mask-waiting .d1,body.ncm-tweaks-opt-perf [class*=VinylCoverContainer_]:not(.a-waiting):not(.z-waiting) .mask-waiting .d2,body.ncm-tweaks-opt-perf [class*=VinylCoverContainer_]:not(.a-waiting):not(.z-waiting) .mask-waiting .d3{animation-play-state:paused!important}",
        // Drop heavy backdrop-filter readbacks on tiny tags, opaque-surface buttons outside Vinyl, and no-op brightness(1) at rest.
        "body.ncm-tweaks-opt-perf .cmd-tag,body.ncm-tweaks-opt-perf [class*=TagWrapper_],body.ncm-tweaks-opt-perf [class*=StyledPlaylistCardTag_] .free,body.ncm-tweaks-opt-perf [class*=DurationContainer_] .duration-count,body.ncm-tweaks-opt-perf [class*=tagTypeStyle_],body.ncm-tweaks-opt-perf .main-content-glass-mask .cmd-button-surface-dark,body.ncm-tweaks-opt-perf .cmd-portal .cmd-button-surface-dark,body.ncm-tweaks-opt-perf #page_pc_mini_bar .cmd-button-surface-dark{backdrop-filter:none!important;-webkit-backdrop-filter:none!important}",
        "body.ncm-tweaks-opt-perf .cmd-button:not(:hover):not(:active){filter:none!important}",
        // Match 3-row track carousel skeleton height to TrackCardWrapper (84px) so Home and Choice don't jump on scroll.
        "body.ncm-tweaks-opt-perf [class*=trackListItemCls_]{grid-auto-rows:84px;align-items:center}",
        // Skip off-hover backdrop-filter layers on card overlays (opacity:0 at rest) and pause scrolling titles while paused.
        "body.ncm-tweaks-opt-perf [class^=HoverMask_],body.ncm-tweaks-opt-perf [class*=\" HoverMask_\"]{backdrop-filter:none!important;-webkit-backdrop-filter:none!important}",
        "body.ncm-tweaks-opt-perf [class*=CardWrapper_]:hover [class^=HoverMask_],body.ncm-tweaks-opt-perf [class*=CardWrapper_]:hover [class*=\" HoverMask_\"]{backdrop-filter:blur(15px)!important;-webkit-backdrop-filter:blur(15px)!important}",
        "body.ncm-tweaks-opt-perf:not(.ncm-tweaks-playing) [class*=MarqueeWrapper_] .marquee{animation-play-state:paused!important}"
    ].join("\n");

    var observedBar = null;
    var barObserver = null;
    var bootObs = null;
    var tagRaf = 0;
    var navHooked = false;
    var playStoreBound = false;
    var isPlaying = false;

    function closeBetterNcmOverlay() {
        var mgr = document.querySelector("section.better-ncm-manager.ncmm-show");
        if (!mgr) return;
        mgr.classList.remove("ncmm-show");
        var main = mgr.previousElementSibling;
        if (main && main.style && main.style.display === "none") {
            main.removeAttribute("style");
        }
    }

    // BetterNCM only listens to hashchange, so NCM 3.x History API navigation leaves it stuck open.
    function hookNavigation() {
        if (navHooked) return;
        navHooked = true;
        function onNavigate() {
            closeBetterNcmOverlay();
            if (observedBar && !observedBar.isConnected) {
                if (barObserver) {
                    barObserver.disconnect();
                    barObserver = null;
                }
                observedBar = null;
                watchUntilBarMounts();
            }
        }
        if (root.history && typeof root.history.pushState === "function") {
            var origPush = root.history.pushState;
            root.history.pushState = function () {
                var res = origPush.apply(this, arguments);
                onNavigate();
                return res;
            };
        }
        root.addEventListener("popstate", onNavigate);
        document.addEventListener("click", function (e) {
            var target = e.target;
            if (target && target.closest && target.closest('[data-testid="tid_header_back_btn"],[data-testid="tid_header_forward_btn"]')) {
                onNavigate();
            }
        }, true);
    }

    function ensureStyle() {
        var style = document.getElementById(STYLE_ID);
        if (style) {
            if (!style.parentNode && document.head) document.head.appendChild(style);
            return;
        }
        style = document.createElement("style");
        style.id = STYLE_ID;
        style.textContent = CSS;
        if (document.head) document.head.appendChild(style);
    }

    function setPlaying(next) {
        isPlaying = !!next;
        if (document.body) {
            document.body.classList.toggle("ncm-tweaks-playing", isPlaying);
        }
    }

    function bindPlayStateStore() {
        if (playStoreBound) return true;
        try {
            var rootEl = document.getElementById("root");
            if (!rootEl) return false;
            var key = Object.keys(rootEl).find(function (k) { return k.indexOf("__reactContainere$") === 0; });
            if (!key) return false;
            var fiber = rootEl[key];
            for (var depth = 0; depth < 8 && fiber; depth++) {
                var store = fiber.memoizedProps && fiber.memoizedProps.store;
                if (store && typeof store.getState === "function" && typeof store.subscribe === "function") {
                    playStoreBound = true;
                    // Redux playingState: 2 = Playing, 1 = Pause, 0 = Stop, -1 = End.
                    var sync = function () {
                        var st = store.getState();
                        var next = !!(st && st.playing && st.playing.playingState === 2);
                        if (next !== isPlaying) setPlaying(next);
                    };
                    sync();
                    store.subscribe(sync);
                    return true;
                }
                fiber = fiber.child;
            }
        } catch (err) {}
        return false;
    }

    // Tag header wrappers directly because CEF 91 lacks CSS :has().
    function tagHeaderItems(bar) {
        if (!bar) return;
        var miniBar = bar.querySelector("[class^=MiniModeIconBar_]");
        if (!miniBar) return;

        for (var i = 0; i < miniBar.children.length; i++) {
            var child = miniBar.children[i];
            var isPet = child.matches('[aria-label="mini-pet"]') || !!child.querySelector('[aria-label="mini-pet"]');
            if (isPet) {
                if (child.getAttribute("data-nt-role") !== "pet") child.setAttribute("data-nt-role", "pet");
            } else if (child.hasAttribute("data-nt-role")) {
                child.removeAttribute("data-nt-role");
            }

            var hasBncm = !!child.querySelector('[title="BetterNCM"]');
            if (hasBncm) {
                if (child.getAttribute("data-nt-bncm-wrap") !== "1") child.setAttribute("data-nt-bncm-wrap", "1");
            } else if (child.hasAttribute("data-nt-bncm-wrap")) {
                child.removeAttribute("data-nt-bncm-wrap");
            }
        }
    }

    function bindBarObserver(bar) {
        if (!bar || bar === observedBar) return;
        if (barObserver) barObserver.disconnect();
        observedBar = bar;
        tagHeaderItems(bar);
        barObserver = new MutationObserver(function () {
            if (tagRaf) return;
            tagRaf = requestAnimationFrame(function () {
                tagRaf = 0;
                if (observedBar && observedBar.isConnected) tagHeaderItems(observedBar);
            });
        });
        // Scoped only to the top-right IconBar so playback and lyric ticks never trigger it.
        barObserver.observe(bar, { childList: true, subtree: true });
    }

    function ensureBarBound() {
        var bar = document.querySelector("[class^=IconBar_]");
        if (bar) {
            bindBarObserver(bar);
            bindPlayStateStore();
            return true;
        }
        return false;
    }

    function watchUntilBarMounts() {
        if (ensureBarBound()) {
            if (bootObs) {
                bootObs.disconnect();
                bootObs = null;
            }
            return;
        }
        if (bootObs) return;
        var rootNode = document.getElementById("page_pc_main_nav") || document.body || document.documentElement;
        if (!rootNode) return;
        bootObs = new MutationObserver(function () {
            if (ensureBarBound() && bootObs) {
                bootObs.disconnect();
                bootObs = null;
            }
        });
        bootObs.observe(rootNode, { childList: true, subtree: true });
    }

    function apply(s) {
        hookNavigation();
        bindPlayStateStore();
        ensureStyle();
        if (document.body) {
            var sidebarOn = !!s.cleanSidebar;
            document.body.classList.toggle("ncm-tweaks-playing", isPlaying);
            document.body.classList.toggle("ncm-tweaks-hide-pet", !!s.hidePetIcon);
            document.body.classList.toggle("ncm-tweaks-hide-home-banners", !!s.hideHomeBanners);
            document.body.classList.toggle("ncm-tweaks-hide-podcasts", sidebarOn && !!s.hideSidebarPodcasts);
            document.body.classList.toggle("ncm-tweaks-hide-following", sidebarOn && !!s.hideSidebarFollowing);
            document.body.classList.toggle("ncm-tweaks-hide-roam", sidebarOn && !!s.hideSidebarRoam);
            document.body.classList.toggle("ncm-tweaks-hide-sidebar-dots", sidebarOn && !!s.hideSidebarRedDots);
            document.body.classList.toggle("ncm-tweaks-no-bar-blur", !!s.disableBarBlur);
            document.body.classList.toggle("ncm-tweaks-opt-perf", !!s.optimizePerf);
        }
        if (!ensureBarBound()) watchUntilBarMounts();
        else tagHeaderItems(observedBar);
    }

    NS.ui = {
        install: apply,
        apply: apply
    };
})(window);
