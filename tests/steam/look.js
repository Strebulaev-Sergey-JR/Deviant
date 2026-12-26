// Opens Steam's public pages as a phone would, dressed as the app dresses them, takes pictures and
// fails if a page is wider than the screen. The chat needs an account, so a stand-in built of the
// same parts is used for its two views.
// Usage: node look.js RESULTS_FOLDER
const fs = require('fs');
const path = require('path');
const { chromium, devices } = require('playwright');

const results = process.argv[2];
const assets = path.join(__dirname, '../../app/src/main/assets/steam');
const colors = {
    bg: '#0d111a', card: '#182030', high: '#253046', edge: '#2c384e', text: '#f4f7fb',
    muted: '#a0acbf', accent: '#3ddc84', 'on-accent': '#04160c', soft: 'rgba(61,220,132,0.16)',
};
const config = { colors, shell: true, css: fs.readFileSync(path.join(assets, 'skin.css'), 'utf8') };
const script = `(${fs.readFileSync(path.join(assets, 'skin.js'), 'utf8')})(${JSON.stringify(config)})`;

// The same keeping inside the screen that the app does.
const fit = fs.readFileSync(path.join(assets, 'fit.js'), 'utf8');

const STORE = 'https://store.steampowered.com';
const COMMUNITY = 'https://steamcommunity.com';
const PAGES = {
    store: `${STORE}/`,
    home: `${COMMUNITY}/`,
    cart: `${STORE}/cart/`,
    app: `${STORE}/app/620/`,
    search: `${STORE}/search/?term=portal`,
    wishlist: `${STORE}/wishlist/profiles/76561197960287930/`,
    profile: `${COMMUNITY}/id/robinwalker/`,
    hub: `${COMMUNITY}/app/620`,
    discussions: `${COMMUNITY}/app/620/discussions/`,
    market: `${COMMUNITY}/market/`,
    login: `${STORE}/login/`,
    points: `${STORE}/points/shop`,
    charts: `${STORE}/charts/`,
    news: `${STORE}/news/`,
    recommended: `${STORE}/recommended/`,
    workshop: `${COMMUNITY}/workshop/`,
    forum: `${COMMUNITY}/discussions/`,
    item: `${COMMUNITY}/market/listings/440/Mann%20Co.%20Supply%20Crate%20Key`,
    badges: `${COMMUNITY}/id/robinwalker/badges/`,
    screenshots: `${COMMUNITY}/id/robinwalker/screenshots/`,
    groups: `${COMMUNITY}/groups/steamuniverse`,
    support: 'https://help.steampowered.com/en/',
};

const CHAT = `<!doctype html><meta name="viewport" content="width=device-width"><style>
body { margin: 0; color: #ccc } .chat_main_flex { display: flex; height: 100vh } .friendsListContainer { width: 180px }
.chat_area { flex: 1; min-width: 300px } .friend { padding: 8px 12px } </style>
<div class="friendsui-container"><div class="chat_main fullheight singlewindow"><div class="chat_main_flex displayRow">
<div class="friendsListContainer"><div class="friendlist"><div class="friend">Friend one</div><div class="friend">Friend two</div></div></div>
<div class="singleWindowDivider"></div><div class="chat_area"><div class="chatDialogs"><div class="chatWindow">
<div class="chatBody">A conversation</div><div class="chatEntry"><form><textarea>Message</textarea></form></div></div></div></div>
</div></div></div>`;

// Words, pictures and controls that stick out past the right edge, outside anything that is
// scrolled sideways on purpose.
function wide() {
    const edge = document.documentElement.clientWidth + 1;
    const found = [];
    const held = (element) => {
        for (let up = element; up && up !== document.body && up !== document.documentElement; up = up.parentElement) {
            const style = getComputedStyle(up);
            const box = up.getBoundingClientRect();
            if (style.overflowX === 'visible' || box.right > edge) continue;
            if (/auto|scroll/.test(style.overflowX) || style.textOverflow === 'ellipsis' || up.scrollWidth > up.clientWidth * 1.5) return true;
            if (box.left > 4 || box.right < edge - 6) return true;
        }
        return false;
    };
    const take = (box, element) => {
        if (box.width < 2 || box.height < 2 || box.right <= edge + 2 || box.left >= edge - 1) return;
        if (!element.checkVisibility({ opacityProperty: true, visibilityProperty: true }) || held(element)) return;
        if (found.length < 12) found.push(`${element.tagName.toLowerCase()}.${String(element.className).split(' ')[0]} ${Math.round(box.right)}`);
    };
    const walker = document.createTreeWalker(document.body, NodeFilter.SHOW_TEXT);
    const range = document.createRange();
    for (let node = walker.nextNode(); node; node = walker.nextNode()) {
        if (!node.nodeValue.trim()) continue;
        range.selectNodeContents(node);
        take(range.getBoundingClientRect(), node.parentElement);
    }
    for (const element of document.querySelectorAll('img, video, iframe, input, button, select, textarea')) {
        take(element.getBoundingClientRect(), element);
    }
    return { screen: edge - 1, found };
}

(async () => {
    fs.mkdirSync(results, { recursive: true });
    const browser = await chromium.launch();
    let failed = false;
    const phone = { ...devices['Pixel 7'], locale: 'ru-RU' };
    for (const dressed of [false, true]) {
        const context = await browser.newContext(phone);
        await context.addCookies([STORE, COMMUNITY].map((url) => ({ name: 'Steam_Language', value: 'russian', url })));
        if (dressed) await context.addInitScript(script);
        for (const [name, address] of Object.entries(PAGES)) {
            const page = await context.newPage();
            const label = `${name}-${dressed ? 'after' : 'before'}`;
            try {
                await page.goto(address, { waitUntil: 'domcontentloaded', timeout: 60000 });
                await page.waitForTimeout(3000);
                await page.evaluate(`${fit}(${phone.viewport.width}, ${dressed ? 0 : 480})`);
                await page.waitForTimeout(7000);
                await page.screenshot({ path: `${results}/${label}.png` });
                for (let i = 2; i <= 4; i++) {
                    await page.mouse.wheel(0, 750);
                    await page.waitForTimeout(700);
                    await page.screenshot({ path: `${results}/${label}-${i}.png` });
                }
                // In either look nothing may be cut off at the edge of the screen.
                const sticking = await page.evaluate(wide);
                console.log(label, JSON.stringify(sticking));
                if (sticking.found.length) {
                    console.log(label, 'FAIL sticks out of the screen');
                    failed = true;
                }
                if (dressed && name === 'cart') {
                    // The room of the menu row that is not shown must not stay as a gap above the cart.
                    await page.evaluate(() => window.scrollTo(0, 0));
                    const top = await page.evaluate(() => {
                        const words = document.createTreeWalker(document.querySelector('section') || document.body, NodeFilter.SHOW_TEXT);
                        const range = document.createRange();
                        for (let node = words.nextNode(); node; node = words.nextNode()) {
                            range.selectNodeContents(node);
                            const box = range.getBoundingClientRect();
                            if (node.nodeValue.trim() && box.height > 0) return Math.round(box.top);
                        }
                        return -1;
                    });
                    console.log(name, 'first words at', top);
                    if (top > 60) {
                        console.log(name, 'FAIL empty room above the page');
                        failed = true;
                    }
                }
                if (dressed) {
                    // A rule that hides too much leaves a page with nothing to read.
                    const read = await page.evaluate(() => document.body.innerText.trim().length);
                    if (read < 80) {
                        console.log(name, 'FAIL the dressed page is blank');
                        failed = true;
                    }
                    fs.writeFileSync(`${results}/${name}.html`, await page.content());
                }
            } catch (error) {
                console.log('could not open', label, error.message.split('\n')[0]);
            }
            await page.close();
        }
        await context.close();
    }

    // The chat's two views.
    const context = await browser.newContext(phone);
    await context.addInitScript(script);
    await context.route(`${COMMUNITY}/chat/`, (route) => route.fulfill({ contentType: 'text/html', body: CHAT }));
    const page = await context.newPage();
    await page.goto(`${COMMUNITY}/chat/`);
    const check = (what, ok) => { console.log(ok ? 'PASS' : 'FAIL', what); failed = failed || !ok; };
    await page.screenshot({ path: `${results}/chat-friends.png` });
    check('the friends take the screen', await page.isVisible('.friendsListContainer') && !(await page.isVisible('.chat_area')));
    await page.click('text=Friend one');
    await page.screenshot({ path: `${results}/chat-talking.png` });
    check('a friend opens the conversation', await page.isVisible('.chat_area') && !(await page.isVisible('.friendsListContainer')));
    // The app's own "back" asks the page, which has no button of its own for it.
    const back = () => page.evaluate(() => window.__dvBack());
    check('the way back shows the friends', await back() && await page.isVisible('.friendsListContainer') && !(await page.isVisible('.chat_area')));
    check('from the friends the way back is the app\'s', !(await back()));
    await browser.close();
    process.exit(failed ? 1 : 0);
})();
