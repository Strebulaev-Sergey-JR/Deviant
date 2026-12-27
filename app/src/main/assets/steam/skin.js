// Deviant's own look for Steam's pages. The app runs this file as a function in every page of Steam,
// before the page's own scripts: (this file)({css, colors}).
(function (config) {
    'use strict';
    if (window.top !== window || window.__deviant) return;
    window.__deviant = true;

    var host = location.hostname, path = location.pathname;
    // Where a password or money is typed, or things change hands (the market, trades, the inventory),
    // nothing that does anything is hidden: only the look and the layout change.
    var careful = /^(login|checkout)\./.test(host) || /^\/(login|join|cart|checkout|account|steamaccount|digitalgiftcards|phone|twofactor|market|tradeoffer)\b/.test(path)
        || /\/(tradeoffers|inventory)\b/.test(path);
    var chat = host === 'steam-chat.com' || /^\/chat\b/.test(path);
    var kind = chat ? 'dv-chat' : /steamcommunity\.com$/.test(host) ? 'dv-community' : 'dv-store';

    var vars = Object.keys(config.colors).map(function (name) {
        return '--dv-' + name + ':' + config.colors[name] + ';';
    }).join('');
    var style = document.createElement('style');
    style.id = 'dv-style';
    style.textContent = ':root{' + vars + '}\n' + config.css;

    function dress() {
        var page = document.documentElement;
        if (!page) return false;
        page.classList.add('dv', kind);
        if (/^\/points\b/.test(path)) page.classList.add('dv-points');
        if (/\/tradeoffers\b/.test(path)) page.classList.add('dv-trades');
        if (/^\/market\b/.test(path)) page.classList.add('dv-market');
        if (config.shell) page.classList.add('dv-shell');
        if (careful) page.classList.add('dv-careful');
        // Last in the page, so that it has the last word over Steam's own sheets.
        var into = document.body || document.head || page;
        if (style.parentNode !== into) into.appendChild(style);
        return true;
    }

    function ready(work) {
        if (document.readyState === 'loading') document.addEventListener('DOMContentLoaded', work);
        else work();
    }

    if (!dress()) {
        new MutationObserver(function (_, observer) {
            if (dress()) observer.disconnect();
        }).observe(document, { childList: true });
    }
    ready(function () {
        dress();
        // Steam's chat replaces the whole body's content; the sheet goes back if it went with it.
        new MutationObserver(function () {
            if (!style.isConnected) dress();
        }).observe(document.documentElement, { childList: true, subtree: true });
        if (chat) return messenger();
        watched(tidy, true);
        if (/^\/discussions\b/.test(path)) welcome();
        if (/^\/app\/\d/.test(path)) queue();
    });

    // Runs [work] now, when the page has its sheets, and again after the page has built more of itself.
    // With [states], also after Steam has changed the class of something already dressed.
    function watched(work, states) {
        var waiting = 0;
        function later() {
            if (!waiting) waiting = setTimeout(function () { waiting = 0; work(); }, 300);
        }
        later();
        window.addEventListener('load', later);
        setTimeout(later, 2000);
        setTimeout(later, 5000);
        new MutationObserver(function (changes) {
            // Only a change to what was dressed counts, so that nothing keeps calling itself.
            var news = changes.some(function (change) {
                return change.type === 'childList' || seen.has(change.target) && seen.get(change.target) !== change.target.getAttribute('class');
            });
            if (news) later();
        }).observe(document.body, { childList: true, subtree: true, attributes: !!states, attributeFilter: states ? ['class'] : undefined });
    }

    // ------------------------------------------------------------------ one look on every page
    // Most of Steam's pages are only the signed-in player's, and dressed by many sheets of Steam's.
    // So besides what skin.css names, things are dressed by how they look.
    // What has been dressed, with the class it had then.
    var seen = new WeakMap();
    var ours = {};

    function rgb(words) {
        var parts = /^rgba?\(([^)]*)\)/.exec(words);
        if (!parts) return null;
        var n = parts[1].split(/[ ,\/]+/).map(parseFloat);
        return { r: n[0], g: n[1], b: n[2], a: n.length > 3 ? n[3] : 1 };
    }

    function light(c) {
        function channel(v) {
            v /= 255;
            return v <= 0.03928 ? v / 12.92 : Math.pow((v + 0.055) / 1.055, 2.4);
        }
        return 0.2126 * channel(c.r) + 0.7152 * channel(c.g) + 0.0722 * channel(c.b);
    }

    function near(a, b) {
        return !!a && !!b && Math.abs(a.r - b.r) + Math.abs(a.g - b.g) + Math.abs(a.b - b.b) < 12;
    }

    function own(c) {
        return Object.keys(ours).some(function (name) { return near(c, ours[name]); });
    }

    // The colour a background picture drawn by the sheet starts with, or nothing for a real picture.
    function gradient(image) {
        if (image.indexOf('gradient') < 0 || image.indexOf('url(') >= 0) return null;
        var first = /rgba?\([^)]*\)/.exec(image);
        return first ? rgb(first[0]) : null;
    }

    var BUTTONS = 'a, button, input[type="button"], input[type="submit"], [role="button"], [class*="btn"], [class*="Button"]';

    function button(element) {
        // The profile's tiles are dressed by the sheet, all alike.
        if (element.closest('.profile_count_link, .profile_item_links, .community_home_sort_buttons, .chatEntry')) return true;
        var box = element.getBoundingClientRect();
        if (box.height < 18 || box.height > 64 || box.width < 24 || box.width > window.innerWidth) return false;
        // A card that leads somewhere holds a picture or blocks of its own.
        if (element.querySelector('div div, img[width="100%"], table, input, textarea')) return false;
        var style = getComputedStyle(element);
        var fill = gradient(style.backgroundImage);
        if (!fill && style.backgroundImage !== 'none') return true;
        fill = fill || rgb(style.backgroundColor);
        // Some of Steam's buttons are painted on the span inside.
        var inner = element.firstElementChild;
        if ((!fill || fill.a < 0.1) && inner && inner.tagName === 'SPAN') {
            var painted = getComputedStyle(inner);
            fill = gradient(painted.backgroundImage) || rgb(painted.backgroundColor);
        }
        if (!fill || fill.a < 0.1) return true;
        // A picture's own place is not a button.
        element.classList.add('dv-pill');
        if (own(fill) || fill.a < 0.5 && !(element.tagName === 'BUTTON' || /btn|Button/.test(element.className))) return true;
        element.classList.add(fill.g > fill.r * 1.15 && fill.g > fill.b * 1.15 ? 'dv-go' : 'dv-paint');
        // What is painted inside gives way to the button's own paint; a drawn icon stays.
        Array.prototype.forEach.call(element.querySelectorAll('*'), function (part) {
            var painted = getComputedStyle(part);
            var color = rgb(painted.backgroundColor);
            if (painted.backgroundImage.indexOf('url(') < 0 && (gradient(painted.backgroundImage) || color && color.a > 0.1)) part.classList.add('dv-clear');
        });
        return true;
    }

    // Words that cannot be told from what they are written on.
    function readable(element) {
        var words = Array.prototype.some.call(element.childNodes, function (node) { return node.nodeType === 3 && node.nodeValue.trim(); });
        if (!words) return true;
        var box = element.getBoundingClientRect();
        if (!box.width || !box.height) return false;
        var color = rgb(getComputedStyle(element).color);
        var ground = null;
        for (var up = element; up && up !== document.documentElement; up = up.parentElement) {
            var style = getComputedStyle(up);
            var fill = gradient(style.backgroundImage);
            if (!fill && style.backgroundImage !== 'none') return true;
            fill = fill || rgb(style.backgroundColor);
            if (fill && fill.a > 0.5) { ground = fill; break; }
        }
        ground = ground || ours.bg;
        if (!color || !ground) return true;
        var a = light(color), b = light(ground);
        var contrast = (Math.max(a, b) + 0.05) / (Math.min(a, b) + 0.05);
        if (near(ground, ours.accent)) {
            if (contrast < 3.5) element.classList.add('dv-dark');
        } else if (contrast < 2.6 && b < 0.2 && a < 0.2) {
            element.classList.add('dv-light');
        }
        return true;
    }

    var FIELDS = 'textarea, input[type="text"], input[type="search"], input[type="email"], input[type="number"], input[type="password"]';

    // A field inside one frame or two: the outer of them is made the field's one shape.
    function field(element) {
        if (element.closest('.responsive_header, header, .community_home_search_content')) return true;
        var height = element.getBoundingClientRect().height;
        if (!height) return false;
        var frames = [];
        for (var up = element.parentElement; up && up !== document.body; up = up.parentElement) {
            // A block that has words or other fields in it is more than the field's frame.
            if (up.innerText.trim() || up.querySelectorAll(FIELDS + ', select, button').length > 1) break;
            if (up.getBoundingClientRect().height > height + 40) break;
            var style = getComputedStyle(up);
            var fill = rgb(style.backgroundColor);
            if (parseFloat(style.borderTopWidth) > 0 || fill && fill.a > 0.1 || style.boxShadow !== 'none' || gradient(style.backgroundImage)) frames.push(up);
        }
        roomy(element);
        if (!frames.length) return true;
        var box = frames.pop();
        box.classList.add('dv-box');
        if (element.tagName === 'TEXTAREA') box.classList.add('dv-tall');
        frames.forEach(function (frame) { frame.classList.add('dv-open'); });
        element.classList.add('dv-bare');
        return true;
    }

    // A field squeezed beside something so that its hint is cut gets a line of its own.
    function roomy(element) {
        if (!element.placeholder) return;
        var style = getComputedStyle(element);
        var ruler = document.createElement('canvas').getContext('2d');
        ruler.font = style.fontStyle + ' ' + style.fontSize + ' ' + style.fontFamily;
        var room = element.clientWidth - parseFloat(style.paddingLeft) - parseFloat(style.paddingRight);
        if (ruler.measureText(element.placeholder).width <= room) return;
        for (var part = element, depth = 0; part.parentElement && part.parentElement !== document.body && depth < 6; part = part.parentElement, depth++) {
            var row = getComputedStyle(part.parentElement);
            if (row.display !== 'flex' || row.flexDirection !== 'row') continue;
            var beside = Array.prototype.filter.call(part.parentElement.children, function (child) {
                return child !== part && child.offsetWidth > 0;
            });
            if (!beside.length) continue;
            part.parentElement.classList.add('dv-wrap');
            part.classList.add('dv-wide');
            return;
        }
    }

    // Under a status or a comment Steam strews a smiley, "Post" and a game to link: one row of them.
    function composer(area) {
        var home = null;
        for (var up = area.parentElement, depth = 0; up && up !== document.body && depth < 5; up = up.parentElement, depth++) {
            if (up.querySelectorAll('textarea').length > 1) return;
            if (up.querySelector('.emoticon_button')) { home = up; break; }
        }
        if (!home || home.classList.contains('dv-composer')) return;
        var found = Array.prototype.filter.call(home.querySelectorAll('.emoticon_button, button, select, input[type="submit"], a[class*="btn"], a.dv-pill, div.dv-pill'), function (element) {
            return element.getBoundingClientRect().width > 0;
        });
        var controls = found.filter(function (element) {
            return !found.some(function (other) { return other !== element && other.contains(element); });
        });
        if (controls.length < 2) return;
        function flatten(element) {
            for (var up = element.parentElement; up && up !== home; up = up.parentElement) up.classList.add('dv-flat');
        }
        var wide = area;
        while (wide.parentElement !== home && !controls.some(function (c) { return wide.parentElement.contains(c); })) wide = wide.parentElement;
        wide.classList.add('dv-wide');
        flatten(wide);
        controls.forEach(function (control) {
            control.classList.add('dv-control');
            flatten(control);
        });
        home.classList.add('dv-composer');
    }

    // The sections of the account, known by where they lead.
    function sections() {
        var links = ['/account/preferences', '/account/languagepreferences', '/account/cookiepreferences'].map(function (to) {
            return document.querySelector('.page_content a[href*="' + to + '"]');
        }).filter(Boolean);
        if (links.length < 2) return;
        var home = links[0].parentElement;
        while (home && !links.every(function (link) { return home.contains(link); })) home = home.parentElement;
        // A block with far more in it than the sections is not their list.
        if (!home || home.classList.contains('dv-menu') || home.innerText.length > 400) return;
        home.classList.add('dv-menu');
        Array.prototype.forEach.call(home.querySelectorAll('a'), function (link) {
            for (var up = link.parentElement; up !== home; up = up.parentElement) up.classList.add('dv-flat');
        });
    }

    // The news keep their bar as far down as the header the app does not show is high.
    function newsbar() {
        Array.prototype.forEach.call(document.querySelectorAll('div[style*="translateY("]'), function (bar) {
            var parts = bar.parentElement.children;
            var at = /translateY\((-?[\d.]+)px\)/.exec(bar.getAttribute('style'));
            if (!at || getComputedStyle(bar).position !== 'fixed' || bar.offsetHeight > 56 || bar.offsetWidth < window.innerWidth) return;
            var room = Math.max(0, Math.min(parseFloat(at[1]), 61));
            Array.prototype.forEach.call(parts, function (part) {
                if ((part.getAttribute('style') || '').indexOf('translateY') < 0) return;
                var move = room ? '0px -' + room + 'px' : '';
                if (part.style.translate !== move) part.style.translate = move;
            });
        });
    }

    // The community's front page: the fields say what they find, in place of a line over each.
    function searches() {
        Array.prototype.forEach.call(document.querySelectorAll('.community_home_search_content'), function (side) {
            var words = side.querySelector('.community_home_search_title');
            var input = side.querySelector('input[type="text"]');
            if (!words || !input || input.placeholder) return;
            input.placeholder = words.textContent.trim();
            input.removeAttribute('onfocus');
            input.removeAttribute('onblur');
            input.onfocus = input.onblur = null;
            input.value = '';
        });
    }

    // The points shop's carousels start in from the edge and are as wide as the screen all the same.
    function shelves() {
        var wide = document.documentElement.clientWidth;
        Array.prototype.forEach.call(document.querySelectorAll('.responsive_page_template_content div'), function (row) {
            if (row.scrollWidth <= row.clientWidth) return;
            var box = row.getBoundingClientRect();
            if (box.right <= wide || box.left < 0 || box.left > wide / 2 || !/auto|scroll/.test(getComputedStyle(row).overflowX)) return;
            row.style.maxWidth = Math.floor(wide - box.left) + 'px';
        });
        // "View all" beside a long title keeps its size, and goes under the title.
        Array.prototype.forEach.call(document.querySelectorAll('a > button.Focusable'), function (button) {
            var box = button.getBoundingClientRect();
            var holder = button.parentElement.parentElement;
            if (box.right <= wide || box.left >= wide || !holder || !holder.parentElement) return;
            holder.style.flex = 'none';
            holder.parentElement.style.flexWrap = 'wrap';
        });
    }

    function tidy() {
        var all = document.body.getElementsByTagName('*');
        if (!ours.bg) {
            var probe = document.createElement('i');
            document.body.appendChild(probe);
            ['bg', 'card', 'high', 'edge', 'text', 'accent', 'soft'].forEach(function (name) {
                probe.style.color = 'var(--dv-' + name + ')';
                ours[name] = rgb(getComputedStyle(probe).color);
            });
            probe.remove();
        }
        // Buttons first: what words stand on is known only after their ground is painted.
        var fresh = [];
        // So many at a time; what is left over is taken up by the next pass.
        for (var i = 0; i < all.length && fresh.length < 6000; i++) {
            var element = all[i];
            if (element === style) continue;
            if (seen.has(element)) {
                if (seen.get(element) === element.getAttribute('class')) continue;
                // Steam has changed its state: dressed anew.
                element.classList.remove('dv-pill', 'dv-paint', 'dv-go', 'dv-light', 'dv-dark');
            }
            var done = true;
            if (element.matches(FIELDS)) done = field(element);
            else if (element.matches(BUTTONS)) done = button(element);
            if (done) fresh.push(element);
        }
        fresh.forEach(function (element) {
            if (readable(element)) seen.set(element, element.getAttribute('class'));
        });
        Array.prototype.forEach.call(document.querySelectorAll('textarea'), composer);
        if (/^\/account\/?$|^\/account\//.test(path)) sections();
        if (/^\/news\b/.test(path)) newsbar();
        searches();
        if (/^\/points\b/.test(path)) shelves();
    }

    // The long welcome over the discussions opens from its title.
    function welcome() {
        document.addEventListener('click', function (event) {
            if (event.target.closest && event.target.closest('.discussions_page .large_title')) {
                document.documentElement.classList.toggle('dv-welcome');
            }
        });
    }

    // In the queue of recommendations, a swipe to the left goes on to the next game, as Steam's own
    // button under the game does.
    function queue() {
        var from = null;
        function sideways(element) {
            for (; element && element !== document.body; element = element.parentElement) {
                if (element.scrollWidth > element.clientWidth + 4 && /auto|scroll/.test(getComputedStyle(element).overflowX)) return true;
                if (/highlight|carousel|slider/i.test(element.id + ' ' + element.className)) return true;
            }
            return false;
        }
        document.addEventListener('touchstart', function (event) {
            var touch = event.touches[0];
            from = event.touches.length === 1 && !sideways(event.target) ? { x: touch.clientX, y: touch.clientY, at: Date.now() } : null;
        }, { passive: true });
        document.addEventListener('touchend', function (event) {
            var form = document.querySelector('#next_in_queue_form');
            if (!from || !form) return;
            var touch = event.changedTouches[0];
            var dx = touch.clientX - from.x, dy = touch.clientY - from.y;
            if (dx > -90 || Math.abs(dy) > -dx / 2 || Date.now() - from.at > 700) return;
            from = null;
            var next = document.querySelector('.btn_next_in_queue');
            if (next) next.click();
            else form.submit();
        }, { passive: true });
    }

    // The chat as phones know it: the list of friends, and a conversation over the whole screen. The
    // app's own "back" leads from one to the other.
    function messenger() {
        var page = document.documentElement;
        window.__dvBack = function () {
            if (!page.classList.contains('dv-talking')) return false;
            page.classList.remove('dv-talking');
            return true;
        };
        document.addEventListener('click', function (event) {
            var target = event.target;
            if (!target.closest || !target.closest('.friendsListContainer')) return;
            if (target.closest('.friend, .ChatRoomListGroupItem, .chatRoomVoiceChannel')) page.classList.add('dv-talking');
        }, true);
        watched(function () {
            unhead();
            menus();
        });
    }

    // The website's header over the chat leads to the store and the community: whatever it is made
    // of, it is the biggest part of the page with such a link and no chat in it.
    function unhead() {
        var chatting = '.friendsui-container, .chat_main';
        if (!document.querySelector(chatting)) return;
        Array.prototype.forEach.call(document.querySelectorAll('a[href*="store.steampowered.com"]'), function (link) {
            if (link.closest(chatting + ', .dv-gone, .contextMenuItem, [role="menu"], [role="dialog"]')) return;
            var part = link;
            while (part.parentElement && part.parentElement !== document.body && !part.parentElement.querySelector(chatting)) part = part.parentElement;
            // A header, not a menu that floats over the chat.
            if (part !== link && part.getBoundingClientRect().top < 16 && part.offsetHeight < 140) part.classList.add('dv-gone');
        });
    }

    // Steam's menus open where the finger was, and past the edge of a narrow screen: brought back in.
    function menus() {
        Array.prototype.forEach.call(document.querySelectorAll('.contextMenuItem'), function (item) {
            var menu = null;
            for (var up = item.parentElement; up && up !== document.body; up = up.parentElement) {
                var where = getComputedStyle(up).position;
                if (where === 'absolute' || where === 'fixed') { menu = up; break; }
            }
            // The width of the screen, whatever a menu past its edge has made of the window's.
            var wide = Math.min(window.innerWidth, document.documentElement.clientWidth);
            if (!menu || menu.offsetWidth >= wide) return;
            menu.classList.add('dv-popup');
            var box = menu.getBoundingClientRect();
            var x = Math.max(8, Math.min(box.left, wide - box.width - 8));
            var y = Math.max(8, Math.min(box.top, window.innerHeight - box.height - 8));
            if (Math.abs(x - box.left) < 1 && Math.abs(y - box.top) < 1) return;
            menu.style.translate = (x - box.left + shift(menu, 0)) + 'px ' + (y - box.top + shift(menu, 1)) + 'px';
        });
    }

    function shift(menu, axis) {
        return parseFloat((menu.style.translate || '0 0').split(' ')[axis]) || 0;
    }
})
