"""Writes the pages of the website from i18n/*.json: four pages, English at the root
and the rest under /<language>/.

Run it in this branch after changing a text or the layout: python3 build.py
"""

import json
import pathlib
import struct

REPO = "https://github.com/Strebulaev-Sergey-JR/Deviant"
APK = REPO + "/releases/latest/download/Deviant.apk"
SITE = "https://strebulaev-sergey-jr.github.io/Deviant/"
ROOT = pathlib.Path(__file__).parent
# The languages of the app: code, its own name.
LANGUAGES = list(json.loads((ROOT / "i18n" / "languages.json").read_text(encoding="utf-8")).items())


def icon(paths):
    return ('<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.8" stroke-linecap="round" '
            f'stroke-linejoin="round" aria-hidden="true">{paths}</svg>')


ICONS = {
    "download": icon('<path d="M12 4v11m0 0-4.5-4.5M12 15l4.5-4.5M5 20h14"/>'),
    "github": icon('<path d="M9 19c-4 1.3-4-2-6-2.5m12 4.5v-3.5c0-1 .1-1.4-.5-2 2.8-.3 5.5-1.4 5.5-6a4.6 4.6 0 0 0-1.3-3.2 4.2 4.2 0 0 0-.1-3.2s-1-.3-3.4 1.3a11.6 11.6 0 0 0-6.2 0C6.6 2.8 5.6 3.1 5.6 3.1a4.2 4.2 0 0 0-.1 3.2 4.6 4.6 0 0 0-1.3 3.2c0 4.6 2.700 5.700 5.500 6-.6.600-.600 1.200-.500 2V21"/>'),
    "menu": icon('<path class="open" d="M4 7h16M4 12h16M4 17h16"/>'),
    "close": icon('<path class="shut" d="M6 6l12 12M18 6 6 18"/>'),
    "globe": icon('<circle cx="12" cy="12" r="9"/><path d="M3 12h18M12 3c2.500 2.700 3.800 5.700 3.800 9s-1.300 6.300-3.800 9c-2.500-2.700-3.800-5.700-3.800-9S9.500 5.700 12 3Z"/>'),
    "pad": icon('<rect x="2" y="7" width="20" height="11" rx="5.500"/><path d="M7 10.500v4M5 12.500h4M15.500 11.500h.010M18 13.500h.010"/>'),
    "shop": icon('<path d="M5 8h14l-1 12H6L5 8Zm4 0V6a3 3 0 0 1 6 0v2"/>'),
}


# The pages: folder, the words of its link and of its heading.
PAGES = {"": None, "screens": "nav_screens", "guide": "how", "faq": "nav_faq"}


def address(code, name=""):
    return SITE + ("" if code == "en" else f"{code}/") + (f"{name}/" if name else "")


def size(path):
    data = (ROOT / "shots" / path).read_bytes()
    if path.endswith(".png"):
        return struct.unpack(">II", data[16:24])
    at = 2
    while True:
        marker, length = data[at + 1], struct.unpack(">H", data[at + 2:at + 4])[0]
        if marker in (0xC0, 0xC1, 0xC2):
            high, wide = struct.unpack(">HH", data[at + 5:at + 9])
            return wide, high
        at += 2 + length


def page(code, name, t):
    depth = (code != "en") + bool(name)
    up = "../" * depth
    home = up + ("" if code == "en" else f"{code}/")

    def shot(file, alt, eager=False, zoom=False):
        wide, high = size(file)
        kind = "wide" if wide > high else "tall"
        lazy = ' fetchpriority="high"' if eager else ' loading="lazy" decoding="async"'
        inside = f'<img src="{up}shots/{file}" width="{wide}" height="{high}" alt="{alt}"{lazy}>'
        if zoom:
            return f'<a class="phone {kind}" href="{up}shots/{file}" data-zoom>{inside}</a>'
        return f'<div class="phone {kind}">{inside}</div>'

    def figure(file, key):
        return f'<figure>{shot(file, t[key], zoom=True)}<figcaption>{t[key]}</figcaption></figure>'

    faq = [(t[f"q{i}"], t[f"a{i}"]) for i in range(1, 8)]
    title = f'{t[PAGES[name]]} · Deviant' if name else t["title"]
    data = []
    if not name:
        data = [{"@context": "https://schema.org", "@type": "SoftwareApplication", "name": "Deviant", "operatingSystem": "Android 11+",
                 "applicationCategory": "GameApplication", "offers": {"@type": "Offer", "price": "0", "priceCurrency": "USD"},
                 "downloadUrl": APK, "url": address(code), "description": t["desc"], "inLanguage": code,
                 "license": "https://www.gnu.org/licenses/gpl-3.0.html"}]
    elif name == "faq":
        data = [{"@context": "https://schema.org", "@type": "FAQPage", "inLanguage": code,
                 "mainEntity": [{"@type": "Question", "name": q, "acceptedAnswer": {"@type": "Answer", "text": a}} for q, a in faq]}]
    ld = "".join(f'<script type="application/ld+json">{json.dumps(one, ensure_ascii=False)}</script>\n' for one in data)
    alternates = "".join(f'<link rel="alternate" hreflang="{c}" href="{address(c, name)}">\n' for c, _ in LANGUAGES)
    languages = "".join(
        f'<a href="{up}{"" if c == "en" else c + "/"}{name + "/" if name else ""}" hreflang="{c}" lang="{c}" data-lang="{c}"'
        f'{" aria-current=true" if c == code else ""}>{own}</a>' for c, own in LANGUAGES)
    links = "".join(
        f'<a href="{home}{folder}/"{" aria-current=page" if folder == name else ""}>{t[key]}</a>'
        for folder, key in PAGES.items() if folder)

    # The first visit to the front address goes to the reader's own language; a choice made by hand stays.
    redirect = "" if code != "en" or name else """<script>
(function(){var all=%s,want;try{want=localStorage.getItem('lang')}catch(e){}
if(!want){(navigator.languages||[]).some(function(l){var two=l.slice(0,2).toLowerCase();
return want=all.filter(function(c){return c.slice(0,2)===two})[0]})}
if(want&&want!=='en'&&all.indexOf(want)>=0)location.replace(want+'/'+location.hash)})();
</script>
""" % json.dumps([c for c, _ in LANGUAGES])

    download = f'<a class="button primary" href="{APK}">{ICONS["download"]}<span>{t["download"]}</span></a>'
    github = f'<a class="button secondary" href="{REPO}">{ICONS["github"]}<span>GitHub</span></a>'

    def band():
        return f"""<section class="band"><div><h2>{t["h1a"]} {t["h1b"]}</h2><p class="small">{t["note_early"]}</p></div>
<div class="actions">{download}{github}</div></section>"""

    def row(n, art, flip=False):
        return (f'<section class="row{" flip" if flip else ""}"><div class="words"><h2>{t[f"f{n}_t"]}</h2><p>{t[f"f{n}_p"]}</p></div>'
                f'<div class="art">{art}</div></section>')

    if not name:
        cards = "".join(f'<div>{ICONS[icon]}<h3>{t[f"f{i}_t"]}</h3><p>{t[f"f{i}_p"]}</p></div>'
                        for i, icon in ((2, "pad"), (4, "shop"), (5, "globe")))
        main = f"""<section class="hero">
<div class="intro">
  <h1>{t["h1a"]} {t["h1b"]}</h1>
  <p class="lead">{t["lead"]}</p>
  <div class="actions">{download}<a class="button secondary" href="{home}guide/"><span>{t["how"]}</span></a></div>
  <p class="small">{t["note_early"]}</p>
</div>
<figure>{shot("gameplay.jpg", t["alt_game"], True)}<figcaption>{t["alt_game"]}</figcaption></figure>
</section>
{row(1, shot("library.png", t["cap_library"]) + shot("game.png", t["cap_game"]))}
{row(3, shot("launch-settings.png", t["cap_settings"]) + shot("presets.png", t["cap_presets"]), True)}
<section class="cards">{cards}</section>
{band()}"""
    elif name == "screens":
        phones = "".join(figure(file, key) for file, key in [
            ("library.png", "cap_library"), ("game.png", "cap_game"), ("launch-settings.png", "cap_settings"),
            ("presets.png", "cap_presets"), ("stores.png", "cap_store"), ("languages.png", "cap_lang")])
        main = f"""<div class="title"><h1>{t["nav_screens"]}</h1><p>{t["gallery_note"]}</p></div>
<div class="landscape">{figure("gameplay.jpg", "alt_game")}{figure("starting.jpg", "cap_start")}</div>
<div class="grid">{phones}</div>
<dialog class="viewer" aria-label="{t["nav_screens"]}"><button type="button" aria-label="{t["close"]}">{ICONS["close"]}</button><img alt=""></dialog>"""
    elif name == "guide":
        steps = "".join(
            f'<li><span class="num">{i}</span><div><h2>{t[f"s{i}_t"]}</h2><p>{t[f"s{i}_p"]}</p>{extra}</div>{art}</li>' for i, extra, art in [
                (1, f'<div class="actions">{download}</div>', ""),
                (2, "", shot("stores.png", t["cap_store"])),
                (3, "", shot("game.png", t["cap_game"]))])
        main = f"""<div class="title"><h1>{t["steps_t"]}</h1><p>{t["note_early"]}</p></div>
<ol class="steps">{steps}</ol>
<p><a class="button secondary" href="{REPO}/blob/main/docs/guide.md"><span>{t["docs"]}</span></a></p>"""
    else:
        answers = "".join(f"<section><h2>{q}</h2><p>{a}</p></section>" for q, a in faq)
        main = f"""<div class="title"><h1>{t["nav_faq"]}</h1></div>
<div class="answers">{answers}</div>
<aside><h2>{t["warn_t"]}</h2><p>{t["warn_p"]}</p></aside>
<p><a class="button secondary" href="{REPO}/issues"><span>{t["report"]}</span></a></p>"""

    pages = "".join(
        f'<a href="{home}{folder + "/" if folder else ""}"{" aria-current=page" if folder == name else ""}>{t[key or "nav_home"]}</a>'
        for folder, key in PAGES.items()) if True else ""
    bar = "".join(
        f'<a href="{home}{folder}/"{" aria-current=page" if folder == name else ""}>{t[key]}</a>'
        for folder, key in PAGES.items() if folder)
    current = dict(LANGUAGES)[code]

    return f"""<!doctype html>
<html lang="{code}" class="no-js">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1,viewport-fit=cover">
<script>document.documentElement.className='js'</script>
{redirect}<title>{title}</title>
<meta name="description" content="{t["desc"]}">
<link rel="canonical" href="{address(code, name)}">
{alternates}<link rel="alternate" hreflang="x-default" href="{address("en", name)}">
<link rel="icon" href="{up}icon.svg" type="image/svg+xml">
<link rel="apple-touch-icon" href="{up}icon-180.png">
<link rel="preload" href="{up}fonts/manrope-{"cyrillic" if code in ("ru", "uk") else "latin"}.woff2" as="font" type="font/woff2" crossorigin>
<meta name="theme-color" content="#0f131b">
<meta name="color-scheme" content="dark">
<meta property="og:type" content="website">
<meta property="og:site_name" content="Deviant">
<meta property="og:title" content="{title}">
<meta property="og:description" content="{t["desc"]}">
<meta property="og:url" content="{address(code, name)}">
<meta property="og:image" content="{SITE}shots/gameplay.jpg">
<meta name="twitter:card" content="summary_large_image">
{ld}<link rel="stylesheet" href="{up}style.css">
</head>
<body>
<a class="skip" href="#main">{t["skip"]}</a>
<header>
  <div class="wrap">
    <a class="brand" href="{home or './'}"><img src="{up}icon.svg" alt="" width="20" height="26">Deviant</a>
    <nav class="bar" aria-label="{t["foot_pages"]}">{bar}<a href="{REPO}">GitHub</a></nav>
    <details class="lang"><summary aria-label="{t["language"]}: {current}">{ICONS["globe"]}<span>{current}</span></summary><div>{languages}</div></details>
    <a class="button primary small-button" href="{APK}">{ICONS["download"]}<span>APK</span></a>
    <button type="button" class="burger" aria-expanded="false" aria-controls="drawer" aria-label="{t["menu"]}">{ICONS["menu"]}{ICONS["close"]}</button>
  </div>
</header>
<div class="drawer" id="drawer">
  <nav aria-label="{t["menu"]}">{pages}<a href="{REPO}">GitHub</a></nav>
  <p class="label">{t["language"]}</p>
  <div class="tongues">{languages}</div>
  {download}
</div>
<main class="wrap" id="main">
{main}
</main>
<footer>
  <div class="wrap">
    <div class="columns">
      <div><a class="brand" href="{home or './'}"><img src="{up}icon.svg" alt="" width="20" height="26">Deviant</a><p class="small">{t["trademarks"]}</p></div>
      <nav aria-label="{t["foot_pages"]}"><p class="label">{t["foot_pages"]}</p>{pages}</nav>
      <nav aria-label="{t["foot_project"]}"><p class="label">{t["foot_project"]}</p><a href="{REPO}">{t["source"]}</a><a href="{REPO}/blob/main/docs/faq.md">{t["docs"]}</a><a href="{REPO}/issues">{t["report"]}</a><a href="{REPO}/blob/main/PRIVACY.md">{t["privacy"]}</a><a href="{REPO}/blob/main/LICENSE">GNU GPL 3.0</a></nav>
    </div>
  </div>
</footer>
<script src="{up}site.js" defer></script>
</body>
</html>
"""


english = json.loads((ROOT / "i18n" / "en.json").read_text(encoding="utf-8"))
for code, _ in LANGUAGES:
    words = json.loads((ROOT / "i18n" / f"{code}.json").read_text(encoding="utf-8"))
    assert words.keys() == english.keys(), (code, words.keys() ^ english.keys())
    for name in PAGES:
        folder = ROOT / ("" if code == "en" else code) / name
        folder.mkdir(parents=True, exist_ok=True)
        (folder / "index.html").write_text(page(code, name, words), encoding="utf-8")

urls = "".join(f"<url><loc>{address(c, n)}</loc></url>" for c, _ in LANGUAGES for n in PAGES)
(ROOT / "sitemap.xml").write_text(
    f'<?xml version="1.0" encoding="UTF-8"?>\\n<urlset xmlns="http://www.sitemaps.org/schemas/sitemap/0.9">{urls}</urlset>\\n')
