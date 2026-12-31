// Keeps a page of Steam inside the screen, in both of its looks: (this file)(screen, chat).
// Steam lays parts of many pages out wider than a phone. Such a page is laid out at the width it
// needs and scaled down, so that nothing is cut off at the edge. [screen] is the width of the view in
// CSS pixels; [chat] the least width Steam's chat is given, or 0.
(function (screen, chat) {
    'use strict';
    var page = document.documentElement;
    if (!page || !document.head) return;
    if (window.__dvFit) {
        window.__dvFit(screen, chat);
        return;
    }
    var MOST = 1280;
    var width = 0, path = '', steps = 0, waiting = 0;

    function base() {
        return Math.max(screen, location.pathname.indexOf('/chat') === 0 ? chat : 0);
    }

    function apply() {
        var meta = document.querySelector('meta[name=viewport]');
        if (!meta) {
            meta = document.createElement('meta');
            meta.name = 'viewport';
            document.head.appendChild(meta);
        }
        var scale = screen / width;
        var content = 'width=' + width + ', initial-scale=' + scale + ', minimum-scale=' + scale;
        if (meta.content !== content) meta.content = content;
        if (!document.getElementById('dv-fit')) {
            var style = document.createElement('style');
            style.id = 'dv-fit';
            // "clip", not "hidden", on the root as well: "hidden" makes the root a box that scrolls in
            // the eyes of Steam's long lists, which then watch that box, as high as one screen, and never
            // draw what is further down. A web view too old for "clip" keeps the first of the two.
            style.textContent = 'html { overflow-x: hidden !important; overflow-x: clip !important } body { overflow-x: clip !important }';
            document.head.appendChild(style);
        }
    }

    // Whether what sticks out of [element] is cut or scrolled on purpose: a row that is swiped
    // through, a carousel, words ending in dots. A wrapper as wide as the screen that merely cuts
    // off what does not fit is none of these.
    function held(element, edge) {
        for (var up = element; up && up !== document.body && up !== page; up = up.parentElement) {
            var style = getComputedStyle(up);
            if (style.overflowX === 'visible') continue;
            var box = up.getBoundingClientRect();
            if (box.right > edge) continue;
            if (style.overflowX === 'auto' || style.overflowX === 'scroll') return true;
            if (style.textOverflow === 'ellipsis' || up.scrollWidth > up.clientWidth * 1.5) return true;
            if (box.left > 4 || box.right < edge - 6) return true;
        }
        return false;
    }

    function seen(element) {
        return !element.checkVisibility || element.checkVisibility({ opacityProperty: true, visibilityProperty: true });
    }

    // How wide the page has to be for all its words, pictures and controls to be on it.
    function needed() {
        var edge = page.clientWidth + 1, most = 0;
        function take(box, element) {
            // What stands wholly past the edge is a menu waiting to be slid in.
            if (box.width < 2 || box.height < 2 || box.right <= edge || box.left >= edge - 1 || box.right <= most) return;
            if (seen(element) && !held(element, edge)) most = box.right;
        }
        var walker = document.createTreeWalker(document.body, NodeFilter.SHOW_TEXT);
        var range = document.createRange();
        for (var node = walker.nextNode(); node; node = walker.nextNode()) {
            if (!node.nodeValue.trim()) continue;
            range.selectNodeContents(node);
            take(range.getBoundingClientRect(), node.parentElement);
        }
        var things = document.body.querySelectorAll('img, video, canvas, iframe, input, button, select, textarea');
        for (var i = 0; i < things.length; i++) take(things[i].getBoundingClientRect(), things[i]);
        return Math.ceil(most);
    }

    function check() {
        waiting = 0;
        if (!document.body) return;
        // The newer pages change their address without loading anew: each starts from the screen.
        if (path !== location.pathname) {
            path = location.pathname;
            width = base();
            steps = 0;
            apply();
            later(600);
            return;
        }
        apply();
        // The points shop is laid out for phones already. Its long rows stick out by a little, and a
        // wider page only makes its carousels stick out further, until nothing can be read.
        if (page.classList.contains('dv-points')) return;
        var need = Math.min(needed(), MOST);
        // A few steps at most: a page that grows with its viewport would otherwise never stop.
        if (need > width + 1 && steps < 5) {
            steps++;
            width = need;
            apply();
            later(300);
        }
    }

    function later(delay) {
        if (!waiting) waiting = setTimeout(check, delay);
    }

    window.__dvFit = function (nextScreen, nextChat) {
        screen = nextScreen;
        chat = nextChat;
        path = '';
        check();
    };
    check();
    [1500, 4000, 9000].forEach(function (delay) { setTimeout(check, delay); });
    new MutationObserver(function () { later(900); }).observe(page, { childList: true, subtree: true });
    window.addEventListener('load', function () { later(100); }, true);
})
