// The layout of one of Steam's pages with nothing of the player in it: (this file)(known) gives a line
// for each element. It reads only what is listed here and touches nothing.
//
// [known] are the class names and ids of Steam's public style sheets and of the app's own. Any other
// name is written as "?": it may be a person's name or a token.
(function (known) {
    'use strict';
    var MOST = 6000, DEEPEST = 60;
    var TAGS = ('a abbr address area article aside audio b bdi bdo blockquote body br button canvas caption cite code col '
        + 'colgroup data datalist dd del details dfn dialog div dl dt em embed fieldset figcaption figure footer form '
        + 'h1 h2 h3 h4 h5 h6 header hr html i iframe img input ins kbd label legend li main map mark menu meter nav '
        + 'object ol optgroup option output p picture pre progress q rp rt ruby s samp section select small source '
        + 'span strong sub summary sup svg table tbody td template textarea tfoot th thead time tr track u ul var '
        + 'video wbr center font').split(' ');
    var ROLES = ('alert alertdialog application article banner button cell checkbox columnheader combobox complementary '
        + 'contentinfo definition dialog directory document feed figure form grid gridcell group heading img link list '
        + 'listbox listitem log main marquee math menu menubar menuitem menuitemcheckbox menuitemradio navigation none '
        + 'note option presentation progressbar radio radiogroup region row rowgroup rowheader scrollbar search '
        + 'searchbox separator slider spinbutton status switch tab table tablist tabpanel term textbox timer toolbar '
        + 'tooltip tree treegrid treeitem').split(' ');
    // What is inside these is not the page's layout.
    var SHUT = ['script', 'style', 'noscript', 'template', 'svg', 'iframe', 'object', 'canvas', 'video', 'audio'];
    // Each with the value that goes without saying.
    var STYLES = [
        ['display', ''], ['position', 'static'], ['visibility', 'visible'], ['float', 'none'], ['overflow-x', 'visible'],
        ['overflow-y', 'visible'], ['flex-direction', 'row'], ['flex-wrap', 'nowrap'], ['box-sizing', 'content-box'],
        ['white-space', 'normal'], ['text-overflow', 'clip'], ['z-index', 'auto'], ['opacity', '1'],
        ['font-size', ''], ['line-height', 'normal'], ['color', ''], ['background-color', 'rgba(0, 0, 0, 0)'],
        ['margin', '0px'], ['padding', '0px'],
    ];
    var PLAIN = /^[a-z0-9 .,%()-]{1,60}$/i;

    var names = Object.create(null);
    var digits = function (word) { return word.replace(/[0-9]+/g, '#'); };
    known.forEach(function (word) { names[digits(word)] = true; });

    function name(word) {
        var masked = digits(word);
        if (names[masked]) return masked;
        // A known name with a number after it: one of many of a kind.
        var stem = /^(.*?)([_-]?#)+$/.exec(masked);
        return stem && names[stem[1]] ? masked : '?';
    }

    var lines = [JSON.stringify({ width: window.innerWidth, height: window.innerHeight })];

    function walk(element, depth) {
        if (lines.length > MOST || depth > DEEPEST) return;
        var tag = String(element.tagName).toLowerCase();
        if (tag === 'script' || tag === 'style' || tag === 'noscript') return;
        var line = { d: depth, t: TAGS.indexOf(tag) < 0 ? 'x' : tag };
        var classes = String(element.getAttribute('class') || '').split(/\s+/).filter(Boolean);
        if (classes.length) line.c = classes.map(name);
        var id = element.getAttribute('id');
        if (id) line.i = name(String(id));
        var role = element.getAttribute('role');
        if (role && ROLES.indexOf(role) >= 0) line.r = role;
        var box = element.getBoundingClientRect();
        line.b = [box.left, box.top, box.width, box.height].map(Math.round);
        var style = window.getComputedStyle(element);
        var kept = {};
        STYLES.forEach(function (one) {
            var value = style.getPropertyValue(one[0]);
            if (value && value !== one[1] && PLAIN.test(value)) kept[one[0]] = value;
        });
        line.s = kept;
        var length = 0;
        var children = element.childNodes;
        for (var i = 0; i < children.length; i++) {
            if (children[i].nodeType === 3) length += children[i].nodeValue.trim().length;
        }
        if (length) line.n = length;
        lines.push(JSON.stringify(line));
        if (SHUT.indexOf(tag) >= 0) return;
        for (var j = 0; j < children.length; j++) {
            if (children[j].nodeType === 1) walk(children[j], depth + 1);
        }
    }

    if (document.body) walk(document.body, 0);
    return lines;
})
