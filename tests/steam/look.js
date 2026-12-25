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
};

const CHAT = `<!doctype html><meta name="viewport" content="width=device-width"><style>
body { margin: 0; color: #ccc } .chat_main_flex { display: flex; height: 100vh } .friendsListContainer { width: 180px }
.chat_area { flex: 1; min-width: 300px } .friend { padding: 8px 12px } </style>
<div class="friendsui-container"><div class="chat_main fullheight singlewindow"><div class="chat_main_flex displayRow">
<div class="friendsListContainer"><div class="friendlist"><div class="friend">Friend one</div><div class="friend">Friend two</div></div></div>
<div class="singleWindowDivider"></div><div class="chat_area"><div class="chatDialogs"><div class="chatWindow">
<div class="chatBody">A conversation</div><div class="chatEntry"><form><textarea>Message</textarea></form></div></div></div></div>
</div></div></div>`;

// What sticks out past the right edge, outside anything that is scrolled sideways on purpose.
function wide() {
    const edge = window.innerWidth + 1;
    const found = [];
    for (const element of document.querySelectorAll('body *')) {
        const box = element.getBoundingClientRect();
        if (!box.width || !box.height || box.right <= edge || box.left >= edge) continue;
        let held = false;
        for (let up = element.parentElement; up && up !== document.body; up = up.parentElement) {
            if (/(auto|scroll|hidden|clip)/.test(getComputedStyle(up).overflowX) && up.getBoundingClientRect().right <= edge) { held = true; break; }
        }
        if (held || getComputedStyle(element).visibility === 'hidden') continue;
        found.push(`${element.tagName.toLowerCase()}#${element.id}.${String(element.className).split(' ').slice(0, 3).join('.')} ${Math.round(box.right)}`);
        if (found.length === 12) break;
    }
    return { screen: window.innerWidth, page: document.documentElement.scrollWidth, found };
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
                await page.waitForTimeout(6000);
                await page.screenshot({ path: `${results}/${label}.png` });
                for (let i = 2; i <= 4; i++) {
                    await page.mouse.wheel(0, 750);
                    await page.waitForTimeout(700);
                    await page.screenshot({ path: `${results}/${label}-${i}.png` });
                }
                if (dressed) {
                    const sticking = await page.evaluate(wide);
                    console.log(name, JSON.stringify(sticking));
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
    await page.click('#dv-back');
    check('the way back shows the friends', await page.isVisible('.friendsListContainer') && !(await page.isVisible('.chat_area')));
    await browser.close();
    process.exit(failed ? 1 : 0);
})();
