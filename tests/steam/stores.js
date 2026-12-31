// Opens the public pages of GOG and of Epic as a phone would, as the app's "Stores" tab shows them.
// The app lays nothing of its own over these sites, so each is measured as it comes: pictures, and
// whether it is wider than the screen. Where it is, it is kept inside as Steam's pages are (fit.js),
// pictured again, and the run fails: the app would then have to do the same.
// A site that turns a headless browser away is only named in the report; nothing is done about that.
// Usage: node stores.js RESULTS_FOLDER
const fs = require('fs');
const path = require('path');
const { chromium, devices } = require('playwright');

const results = process.argv[2];
const fit = fs.readFileSync(path.join(__dirname, '../../app/src/main/assets/steam/fit.js'), 'utf8');
const PAGES = {
    'gog-home': 'https://www.gog.com/en/',
    'gog-game': 'https://www.gog.com/en/game/the_witcher_3_wild_hunt',
    'epic-home': 'https://store.epicgames.com/en-US/',
};
const WIDTHS = [360, 412];

// What a finger can swipe to sideways, in CSS pixels beyond the screen.
function beyond() {
    const page = document.documentElement;
    const clipped = [page, document.body].some((e) => ['hidden', 'clip'].includes(getComputedStyle(e).overflowX));
    return clipped ? 0 : Math.max(0, page.scrollWidth - page.clientWidth);
}

(async () => {
    fs.mkdirSync(results, { recursive: true });
    const browser = await chromium.launch(process.env.CHROMIUM ? { executablePath: process.env.CHROMIUM } : {});
    let failed = false;
    for (const width of WIDTHS) {
        for (const [name, address] of Object.entries(PAGES)) {
            const label = `${name}-${width}`;
            const context = await browser.newContext({ ...devices['Pixel 7'], viewport: { width, height: 800 } });
            const page = await context.newPage();
            try {
                const answer = await page.goto(address, { waitUntil: 'domcontentloaded', timeout: 60000 });
                await page.waitForTimeout(8000);
                const title = await page.title();
                if (!answer || answer.status() >= 400 || /just a moment|access denied|attention required/i.test(title)) {
                    console.log(`${label}: turned away (${answer && answer.status()}, "${title}"), not looked at`);
                    await page.screenshot({ path: `${results}/${label}-turned-away.png` });
                    continue;
                }
                await page.screenshot({ path: `${results}/${label}-before.png` });
                const over = await page.evaluate(beyond);
                console.log(`${label}: ${over} px wider than the screen`);
                if (over > 1) {
                    failed = true;
                    await page.evaluate(`(${fit})(${width}, 0)`);
                    await page.waitForTimeout(3000);
                    await page.screenshot({ path: `${results}/${label}-after.png` });
                }
            } catch (e) {
                console.log(`${label}: did not open (${e.message.split('\n')[0]})`);
            } finally {
                await context.close();
            }
        }
    }
    await browser.close();
    process.exit(failed ? 1 : 0);
})();
