// Runs the app's dump.js over a made-up page full of secrets and fails if any of them is in what it
// gives. Needs no browser: the few things the script reads are stood in for here.
// Usage: node dump.js
const assert = require('assert');
const fs = require('fs');
const path = require('path');
const vm = require('vm');

const script = fs.readFileSync(path.join(__dirname, '../../app/src/main/assets/steam/dump.js'), 'utf8');

const SECRETS = [
    'Gaben Newell', 'gabenewell', 'gaben', '76561197960287930', '103582791429521412', 'eyAidHlwIjogIkpXVCJ9',
    'deadbeefcafef00d', 'owner@example.com', 'owner', '1 234,56', '$1234.56', '1234', 'hunter2', 'XXXXX-YYYYY-ZZZZZ',
];
const all = SECRETS.join(' ');

const text = (value) => ({ nodeType: 3, nodeValue: value });
// Every attribute but the three that may be read holds the secrets, as does every property of the kind.
function element(tag, attributes, children = []) {
    const held = { title: all, alt: all, src: `https://example.com/${all}?token=${all}`, href: `/id/gabenewell?q=${all}`,
        value: all, placeholder: all, 'aria-label': all, 'data-steamid': all, style: all, ...attributes };
    return {
        nodeType: 1, tagName: tag.toUpperCase(), childNodes: children,
        value: all, textContent: all, innerText: all, title: all, alt: all, src: all, href: all,
        getAttribute: (name) => (name in held ? held[name] : null),
        getBoundingClientRect: () => ({ left: 0.4, top: 10, width: 320, height: 48 }),
    };
}

const bad = [
    ...SECRETS.map((secret) => secret.replace(/\s+/g, '_')),
    'persona_gaben', 'friend-gabenewell', 'menu_owner@example.com', 'token_eyAidHlwIjogIkpXVCJ9',
];
const body = element('body', { class: 'responsive_page' }, [
    element('div', { class: `friend ${bad.join(' ')}`, id: 'persona_gaben', role: all }, [text(all)]),
    element('div', { class: 'friend', id: 'group_103582791429521412', role: 'menuitem' }, [text('  abcde  ')]),
    element('input', { id: '76561197960287930', type: 'password' }),
    element('gaben-newell', { id: 'deadbeefcafef00d' }, [element('span', {}, [text(all)])]),
    element('script', {}, [text(all)]),
    element('style', {}, [text(all)]),
    element('svg', {}, [element('title', {}, [text(all)])]),
    element('iframe', {}, [element('p', { class: 'friend' })]),
]);

const styles = {
    display: 'flex', color: 'rgb(1, 2, 3)', 'font-size': '14px', 'background-image': `url(${all})`,
    'font-family': all, content: all, margin: `url(${all})`, padding: `"${all}"`,
};
const sandbox = {
    document: { body, title: all, cookie: all },
    location: { href: `https://steamcommunity.com/id/gabenewell?${all}` },
    window: { innerWidth: 412, innerHeight: 900, getComputedStyle: () => ({ getPropertyValue: (name) => styles[name] || '' }) },
};
const known = ['responsive_page', 'friend', 'group'];
const lines = vm.runInNewContext(`${script}(${JSON.stringify(known)})`, sandbox);
const out = lines.join('\n').toLowerCase();

for (const secret of [...SECRETS, ...bad, 'example.com', 'newell', 'token']) {
    assert(!out.includes(secret.toLowerCase()), `"${secret}" got into the snapshot`);
}
const parts = Array.from(lines).slice(1).map((line) => JSON.parse(line));
assert.deepStrictEqual(parts.map((part) => part.t), ['body', 'div', 'div', 'input', 'x', 'span', 'svg', 'iframe']);
assert.deepStrictEqual(parts[1].c, ['friend', ...bad.map(() => '?')]);
assert.strictEqual(parts[1].i, '?');
assert.strictEqual(parts[1].r, undefined);
assert.strictEqual(parts[2].i, 'group_#');
assert.strictEqual(parts[2].r, 'menuitem');
assert.strictEqual(parts[2].n, 5);
assert.strictEqual(parts[3].i, '?');
assert.deepStrictEqual(parts[0].b, [0, 10, 320, 48]);
assert.deepStrictEqual(parts[0].s, { display: 'flex', 'font-size': '14px', color: 'rgb(1, 2, 3)' });
console.log(`${lines.length} lines, none of ${SECRETS.length} secrets in them`);
