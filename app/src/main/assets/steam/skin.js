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
    // Steam's chat draws the website's header over itself unless the page says not to; said before it
    // draws, there is none to hide.
    if (chat && config.shell) window.__bHideHeader = true;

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
        // Steam's newer pages write the class of <html> anew as they start, without ours.
        new MutationObserver(function () {
            if (!document.documentElement.classList.contains('dv')) dress();
        }).observe(document.documentElement, { attributes: true, attributeFilter: ['class'] });
        // Steam's chat replaces the whole body's content; the sheet goes back if it went with it.
        new MutationObserver(function () {
            if (!style.isConnected) dress();
        }).observe(document.documentElement, { childList: true, subtree: true });
        if (chat) return messenger();
        watched(tidy, true);
        // Steam's own menus open by a touch, by changing how they are shown.
        document.addEventListener('click', function () {
            [50, 400].forEach(function (delay) { setTimeout(dropdowns, delay); });
        }, true);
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
        if (box.left >= 0 && box.right > document.documentElement.clientWidth + 1) element.style.setProperty('box-sizing', 'border-box', 'important');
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

    function hasWords(element) {
        return Array.prototype.some.call(element.childNodes, function (node) { return node.nodeType === 3 && node.nodeValue.trim(); });
    }

    var BLOCKS = 'div, section, fieldset, table, ul, li, form';
    // What has a shape or a colour of its own that means something.
    var OWN_SHAPE = 'header, .responsive_header, .newmodal, [role="dialog"], [role="progressbar"], [class*="progress"], [class*="Progress"], [class*="slider"], [class*="carousel"], .item, .itemHolder';

    // Steam's square blue and grey blocks, whatever their class is called: the app's rounded cards.
    function block(element) {
        var box = element.getBoundingClientRect();
        if (!box.height) return false;
        if (box.height < 32 || box.width < 120 || element.closest(OWN_SHAPE)) return true;
        // Painted and round, the low strip with a sale price looks like a button with no words.
        if (box.height < 64 && element.querySelector('[class*="StoreSalePrice"], .discount_block')) {
            element.classList.add('dv-ground');
            return true;
        }
        // A field's frame is dressed with its field.
        if (element.querySelector(FIELDS) && !element.textContent.trim()) return true;
        var style = getComputedStyle(element);
        if (/absolute|fixed|sticky/.test(style.position)) return true;
        var fill = gradient(style.backgroundImage);
        if (!fill && style.backgroundImage !== 'none') return true;
        fill = fill || rgb(style.backgroundColor);
        var square = !parseFloat(style.borderTopLeftRadius);
        if (!fill || fill.a < 0.5) {
            if (square && parseFloat(style.borderTopWidth) && parseFloat(style.borderLeftWidth)) element.classList.add('dv-round');
            return true;
        }
        if (own(fill)) {
            if (square && !near(fill, ours.bg)) element.classList.add('dv-round');
            return true;
        }
        // Green, gold and red say something, and so does what is light.
        if (fill.b < fill.r || fill.g > fill.b * 1.15 || light(fill) > 0.3) return true;
        // A block taller than a screen is the page's ground, not a card.
        if (box.height > window.innerHeight * 1.5) {
            element.classList.add('dv-ground');
            return true;
        }
        element.classList.add('dv-card');
        if (element.parentElement.closest('.dv-card')) element.classList.add('dv-inner');
        return true;
    }

    // A name cut with dots gets a second line; a question mark in a square becomes a round one.
    function words(element) {
        // A cell of a table is left a cell.
        if (/^(TD|TH)$/.test(element.tagName) || !hasWords(element)) return;
        if (element.textContent.trim() === '?') {
            var box = element.getBoundingClientRect();
            if (box.width && box.width <= 28 && box.height <= 28) element.classList.add('dv-dot');
            return;
        }
        if (element.scrollWidth > element.clientWidth + 1 && getComputedStyle(element).textOverflow === 'ellipsis'
            && !element.closest('header, .responsive_header')) element.classList.add('dv-two');
    }

    // A table wider than the screen is swiped through where it stands.
    function tables() {
        var wide = Math.min(document.documentElement.clientWidth, window.screen.width);
        Array.prototype.forEach.call(document.querySelectorAll('table:not(.wallet_history_table)'), function (table) {
            if (table.offsetWidth > wide + 1 && !table.closest('.dv-scroll')) table.classList.add('dv-scroll');
        });
    }

    // Any other block wider than the screen: first held to the screen, its row let wrap; what still
    // does not fit is swiped through inside it. Nothing is hidden. Written on the element itself, so
    // that no change of class calls for one more pass.
    var held = new Set(), heldFor = 0;
    var BROAD = 'div, section, article, ul, ol, dl, table, pre, form, fieldset, nav, p, h1, h2, h3, img, video, iframe, canvas';

    function cut(element, edge) {
        for (var up = element.parentElement; up && up !== document.body; up = up.parentElement) {
            if (getComputedStyle(up).overflowX !== 'visible' && up.getBoundingClientRect().right <= edge) return true;
        }
        return false;
    }

    function spill() {
        var wide = Math.min(document.documentElement.clientWidth, window.screen.width);
        // Only pages that lay themselves out for a phone: one drawn for a wide window alone is scaled
        // down whole by fit.js, and held to the screen its columns came to a letter a line.
        var page = document.documentElement.classList;
        if (page.contains('dv-points') || !page.contains('responsive')) return;
        // The phone was turned: all is measured anew.
        if (heldFor !== window.screen.width) {
            held.forEach(function (element) {
                ['max-width', 'min-width', 'box-sizing', 'flex-wrap', 'white-space', 'overflow-x'].forEach(function (name) {
                    element.style.removeProperty(name);
                });
            });
            held.clear();
            heldFor = window.screen.width;
        }
        function set(element, name, value) { element.style.setProperty(name, value, 'important'); }
        // The outer before the inner, which is measured in what is left to it.
        Array.prototype.forEach.call(document.body.querySelectorAll(BROAD), function (element) {
            var box = element.getBoundingClientRect();
            // What stands off the screen is a menu or a slide waiting its turn.
            if (!box.width || box.left < -1 || box.left > wide - 80) return;
            // A block that fits may still hold a line that runs off the screen out of it.
            var runs = element.scrollWidth > element.clientWidth + 1 && box.left + element.scrollWidth > wide + 1;
            if (box.right <= wide + 1 && !runs) return;
            var style = getComputedStyle(element);
            if (/absolute|fixed/.test(style.position) || cut(element, wide + 1)) return;
            if (box.right <= wide + 1) {
                // A line that may not wrap does, or the price at its end is off the screen.
                if (style.whiteSpace === 'nowrap' && style.overflowX === 'visible' && element.clientWidth) {
                    held.add(element);
                    set(element, 'white-space', 'normal');
                }
                return;
            }
            held.add(element);
            set(element, 'max-width', Math.floor(wide - box.left) + 'px');
            set(element, 'min-width', '0px');
            set(element, 'box-sizing', 'border-box');
            // What stands beside it in a row goes under it.
            var row = element.parentElement, around = getComputedStyle(row);
            if (/flex/.test(around.display) && around.flexDirection === 'row') {
                held.add(row);
                set(row, 'flex-wrap', 'wrap');
            }
            if (/^(IMG|VIDEO)$/.test(element.tagName)) return set(element, 'height', 'auto');
            if (/flex/.test(style.display) && style.flexDirection === 'row') set(element, 'flex-wrap', 'wrap');
            if (style.whiteSpace === 'nowrap') set(element, 'white-space', 'normal');
        });
        // The inner before the outer: the smallest block that cannot shrink is the one swiped. One
        // that cuts off what sticks out of it is swiped as well, or a price would be gone for good.
        Array.from(held).reverse().forEach(function (element) {
            if (element.scrollWidth > element.clientWidth + 1 && !/auto|scroll/.test(getComputedStyle(element).overflowX)) {
                set(element, 'overflow-x', 'auto');
            }
        });
    }

    // Steam's old pages keep room above and below for a header and pictures that are not shown. Only
    // those pages: the newer ones hold empty blocks of their own to keep a long list's place.
    function gaps() {
        var start = document.querySelector('.responsive_page_template_content');
        if (!config.shell || !start) return;
        trim(start, 'top', 'firstElementChild', 'nextElementSibling');
        trim(start, 'bottom', 'lastElementChild', 'previousElementSibling');
    }

    function trim(start, side, child, next) {
        var element = start;
        for (var depth = 0; element && depth < 6; depth++) {
            var style = getComputedStyle(element);
            ['padding-', 'margin-'].forEach(function (kind) {
                if (parseFloat(style.getPropertyValue(kind + side)) > 16) element.style.setProperty(kind + side, '8px', 'important');
            });
            var inner = element[child];
            while (inner && !filled(inner)) inner = inner[next];
            element = inner;
        }
    }

    // Whether there is something to see in a block at an end of the page. An empty one is put away, and
    // brought back once Steam has put something into it.
    function filled(element) {
        if (/^(SCRIPT|STYLE|LINK|TEMPLATE|NOSCRIPT)$/.test(element.tagName)) return false;
        var content = 'img, video, canvas, svg, iframe, input, button, select, textarea';
        var something = element.textContent.trim() || element.matches(content) || element.querySelector(content);
        if (element.classList.contains('dv-empty')) {
            if (!something) return false;
            element.classList.remove('dv-empty');
        }
        var style = getComputedStyle(element);
        if (style.display === 'none' || /absolute|fixed/.test(style.position)) return false;
        if (something || style.backgroundImage.indexOf('url(') >= 0) return true;
        // A height written on the block itself is kept: something measures by it. Where money is paid or
        // things change hands, a block that is still empty may be about to get a graph or a form: it
        // stays, and only the room it keeps around nothing goes.
        var height = element.offsetHeight;
        if (height <= 24 || element.style.height) return false;
        if (careful) {
            ['min-height', 'padding-top', 'padding-bottom', 'margin-top', 'margin-bottom'].forEach(function (name) {
                element.style.setProperty(name, '0px', 'important');
            });
        } else if (height < 400) {
            element.classList.add('dv-empty');
        }
        return false;
    }

    // A gradient as one colour: the middle of all it goes through.
    function wash(image) {
        var stops = (image.match(/rgba?\([^)]*\)/g) || []).map(rgb);
        if (!stops.length) return null;
        var sum = { r: 0, g: 0, b: 0, a: 0 };
        stops.forEach(function (c) {
            sum.r += c.r * c.a; sum.g += c.g * c.a; sum.b += c.b * c.a; sum.a += c.a;
        });
        if (!sum.a) return null;
        return { r: sum.r / sum.a, g: sum.g / sum.a, b: sum.b / sum.a, a: sum.a / stops.length };
    }

    function over(top, under) {
        function mix(name) { return top[name] * top.a + under[name] * (1 - top.a); }
        return { r: mix('r'), g: mix('g'), b: mix('b'), a: 1 };
    }

    // Words that cannot be told from what they are written on: all that is painted behind them, one
    // layer over another. What a real picture behind them looks like cannot be told, so dark words
    // on one are made light with a dark edge, which reads on anything.
    function readable(element) {
        var words = element.matches('input[type="button"], input[type="submit"]') ? element.value : hasWords(element);
        if (!words) return true;
        var box = element.getBoundingClientRect();
        if (!box.width || !box.height) return false;
        var color = rgb(getComputedStyle(element).color);
        if (!color || !ours.bg) return true;
        var layers = [];
        for (var up = element; up && up !== document.documentElement; up = up.parentElement) {
            var style = getComputedStyle(up);
            var fill = rgb(style.backgroundColor);
            var image = style.backgroundImage;
            if (image.indexOf('url(') >= 0) {
                // A picture drawn once over a colour of its own is an icon beside the words.
                if (!(style.backgroundRepeat.indexOf('no-repeat') >= 0 && fill && fill.a > 0.9)) {
                    if (light(color) < 0.2) element.classList.add('dv-halo');
                    return true;
                }
            } else if (image !== 'none') {
                var washed = wash(image);
                if (washed) layers.push(washed);
                if (washed && washed.a > 0.9) break;
            }
            if (fill && fill.a > 0) layers.push(fill);
            if (fill && fill.a > 0.9) break;
        }
        var ground = layers.reduceRight(function (under, layer) { return over(layer, under); }, ours.bg);
        var a = light(over(color, ground)), b = light(ground);
        var contrast = (Math.max(a, b) + 0.05) / (Math.min(a, b) + 0.05);
        if (near(ground, ours.accent)) {
            if (contrast < 3.5) element.classList.add('dv-dark');
        } else if (contrast < 2.6 && b < 0.2 && a < 0.2) {
            element.classList.add('dv-light');
        }
        return true;
    }

    var FIELDS = 'textarea, input[type="text"], input[type="search"], input[type="email"], input[type="number"], input[type="password"], input[type="tel"], input[type="url"], input:not([type])';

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
        // A comment's field is dressed by the sheet alone: its buttons come only once it is written in.
        if (area.classList.contains('commentthread_textarea')) return;
        var home = null;
        for (var up = area.parentElement, depth = 0; up && up !== document.body && depth < 5; up = up.parentElement, depth++) {
            if (up.querySelectorAll('textarea').length > 1) return;
            if (up.querySelector('.emoticon_button')) { home = up; break; }
        }
        if (!home || home.classList.contains('dv-composer')) return;
        var found = Array.prototype.filter.call(home.querySelectorAll('.emoticon_button, button, select, .dselect_container, input[type="submit"], a[class*="btn"], a.dv-pill, div.dv-pill'), function (element) {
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
            if (element === style || element.id === 'dv-next') continue;
            if (seen.has(element)) {
                if (seen.get(element) === element.getAttribute('class')) continue;
                // Steam has changed its state: dressed anew. Forgotten first, so that taking the marks
                // off does not call for one more pass.
                seen.delete(element);
                element.classList.remove('dv-pill', 'dv-paint', 'dv-go', 'dv-light', 'dv-dark', 'dv-halo', 'dv-card', 'dv-inner', 'dv-ground', 'dv-round');
            }
            var done = true;
            if (element.matches(FIELDS)) done = field(element);
            else if (element.matches(BUTTONS)) done = button(element);
            else if (element.matches(BLOCKS)) done = block(element);
            words(element);
            if (done) fresh.push(element);
        }
        fresh.forEach(function (element) {
            if (readable(element)) seen.set(element, element.getAttribute('class'));
        });
        Array.prototype.forEach.call(document.querySelectorAll('textarea'), composer);
        if (/^\/account\/?$|^\/account\//.test(path)) sections();
        if (/^\/news\b/.test(path)) newsbar();
        searches();
        onward();
        tables();
        spill();
        gaps();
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

    // What leads on in the queue of recommendations. A game's page has Steam's button, which submits
    // a form. The newer queue lies over a page of the store, known by the link in it, and goes on by
    // the right arrow of a keyboard.
    var TRIGGER = '.btn_next_in_queue_trigger', FORM = '#next_in_queue_form', OVERLAY = '[role="dialog"] a[href*="dq=widget"]';

    var DIALOG = '[role="dialog"], [aria-modal="true"], .newmodal';

    function onScreen(element) {
        var box = element.getBoundingClientRect();
        return box.width > 0 && box.height > 0 && box.bottom > 0 && box.top < window.innerHeight && box.right > 0 && box.left < window.innerWidth
            && (!element.checkVisibility || element.checkVisibility({ opacityProperty: true, visibilityProperty: true }));
    }

    // What "Next" would lead on in now: the queue lying over the page, or the page's own. Nothing
    // while any other window is open, where a tap meant for it must not lead away.
    function wayOn() {
        var dialogs = Array.prototype.filter.call(document.querySelectorAll(DIALOG), onScreen);
        var link = document.querySelector(OVERLAY);
        var over = link && link.closest('[role="dialog"]');
        if (dialogs.indexOf(over) < 0) over = null;
        var other = dialogs.some(function (dialog) { return !over || !over.contains(dialog) && !dialog.contains(over); });
        if (other) return null;
        if (over) return { over: over };
        var trigger = document.querySelector(TRIGGER), form = document.querySelector(FORM);
        return trigger || form ? { trigger: trigger, form: form } : null;
    }

    function goOn() {
        var way = wayOn();
        if (!way) return;
        if (way.over) document.body.dispatchEvent(new KeyboardEvent('keydown', { key: 'ArrowRight', code: 'ArrowRight', bubbles: true }));
        else if (way.trigger) way.trigger.click();
        else way.form.submit();
    }

    // "Next" at the foot of the screen, in reach wherever Steam has put its own. The queue lying
    // over the page ends above it.
    var looking = 0;
    function onward() {
        var way = wayOn();
        var next = document.getElementById('dv-next');
        var over = way && way.over;
        if (over && !over.classList.contains('dv-over-next')) over.classList.add('dv-over-next');
        document.documentElement.classList.toggle('dv-queued', !!way);
        // Windows are also shown and hidden by their style alone, which nothing else here watches.
        if (!looking && document.querySelector([TRIGGER, FORM, OVERLAY].join())) looking = setInterval(onward, 500);
        if (!way) {
            if (next) next.hidden = true;
            return;
        }
        if (next) {
            next.hidden = false;
            return;
        }
        next = document.createElement('button');
        next.id = 'dv-next';
        next.type = 'button';
        // Steam's own word, which is in the player's language.
        var word = document.querySelector('.next_in_queue_content span');
        next.textContent = ((word ? word.textContent.trim() : '') + ' \u2192').trim();
        next.setAttribute('aria-label', 'Next');
        next.addEventListener('click', function (event) {
            event.stopPropagation();
            goOn();
        });
        document.body.appendChild(next);
    }

    // A swipe to the left goes on as well.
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
            // The queue over the page follows the finger itself.
            var way = from && wayOn();
            if (!way || way.over) return;
            var touch = event.changedTouches[0];
            var dx = touch.clientX - from.x, dy = touch.clientY - from.y;
            if (dx > -90 || Math.abs(dy) > -dx / 2 || Date.now() - from.at > 700) return;
            from = null;
            goOn();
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

    // Whatever stands over the chat at the very top of the page is the website's, under whatever name;
    // and no room is left above the chat for it.
    function overhead(chat) {
        for (var up = chat; up && up !== document.body; up = up.parentElement) {
            for (var before = up.previousElementSibling; before; before = before.previousElementSibling) {
                var box = before.getBoundingClientRect();
                if (box.height && box.height < 160 && box.top < 16 && box.width >= window.innerWidth / 2
                    && !before.matches('[role="menu"], [role="dialog"]') && !before.querySelector('.contextMenuItem, [role="menu"], [role="dialog"]')) {
                    before.classList.add('dv-gone');
                }
            }
            ['padding-top', 'margin-top'].forEach(function (name) {
                if (up !== chat && parseFloat(getComputedStyle(up).getPropertyValue(name)) > 0) up.style.setProperty(name, '0px', 'important');
            });
        }
    }

    // The website's header over the chat leads to the store and the community: whatever it is made
    // of, it is the biggest part of the page with such a link and no chat in it.
    function unhead() {
        var chatting = '.friendsui-container, .chat_main';
        var chat = document.querySelector(chatting);
        if (!chat) return;
        if (config.shell) overhead(chat);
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
        Array.prototype.forEach.call(document.querySelectorAll('.contextMenuItem, [role="menuitem"]'), function (item) {
            for (var up = item.parentElement; up && up !== document.body; up = up.parentElement) {
                var where = getComputedStyle(up).position;
                if (where === 'absolute' || where === 'fixed') return inside(up, true);
            }
        });
    }

    // The menus of the website's pages: only sideways, for the page under them scrolls up and down.
    function dropdowns() {
        Array.prototype.forEach.call(document.querySelectorAll('.popup_block, .popup_block_new, .popup_menu, [role="menu"]'), function (menu) {
            if (menu.offsetWidth && /absolute|fixed/.test(getComputedStyle(menu).position)) inside(menu, false);
        });
    }

    function inside(menu, both) {
        // The width of the screen, whatever a menu past its edge has made of the window's.
        var wide = Math.min(window.innerWidth, document.documentElement.clientWidth);
        // First the look, which holds it to the screen: only then is its size the one to place.
        menu.classList.add('dv-popup');
        var box = menu.getBoundingClientRect();
        var x = Math.max(8, Math.min(box.left, wide - box.width - 8));
        var y = both ? Math.max(8, Math.min(box.top, window.innerHeight - box.height - 8)) : box.top;
        if (Math.abs(x - box.left) < 1 && Math.abs(y - box.top) < 1) return;
        menu.style.translate = (x - box.left + shift(menu, 0)) + 'px ' + (y - box.top + shift(menu, 1)) + 'px';
    }

    function shift(menu, axis) {
        return parseFloat((menu.style.translate || '0 0').split(' ')[axis]) || 0;
    }
})
