"""Writes the pages of the website from i18n/*.json: English at the root, the rest under /<language>/.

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


def address(code):
    return SITE if code == "en" else f"{SITE}{code}/"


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


def page(code, t):
    up = "" if code == "en" else "../"

    def img(name, alt, eager=False):
        wide, high = size(name)
        lazy = "" if eager else ' loading="lazy"'
        return f'<img src="{up}shots/{name}" width="{wide}" height="{high}" alt="{alt}"{lazy}>'

    def tall(name, alt):
        return f'<div class="phone tall">{img(name, alt)}</div>'

    def wide(name, alt, eager=False):
        return f'<div class="phone wide">{img(name, alt, eager)}</div>'

    faq = [(t[f"q{i}"], t[f"a{i}"]) for i in range(1, 8)]
    data = [
        {"@context": "https://schema.org", "@type": "SoftwareApplication", "name": "Deviant", "operatingSystem": "Android 11+",
         "applicationCategory": "GameApplication", "offers": {"@type": "Offer", "price": "0", "priceCurrency": "USD"},
         "downloadUrl": APK, "url": address(code), "description": t["desc"], "inLanguage": code,
         "license": "https://www.gnu.org/licenses/gpl-3.0.html"},
        {"@context": "https://schema.org", "@type": "FAQPage", "inLanguage": code,
         "mainEntity": [{"@type": "Question", "name": q, "acceptedAnswer": {"@type": "Answer", "text": a}} for q, a in faq]},
    ]
    alternates = "".join(f'<link rel="alternate" hreflang="{c}" href="{address(c)}">\n' for c, _ in LANGUAGES)
    menu = "".join(
        f'<a href="{up}{"" if c == "en" else c + "/"}" hreflang="{c}" lang="{c}" data-lang="{c}"'
        f'{" aria-current=page" if c == code else ""}>{name}</a>' for c, name in LANGUAGES)

    # The first visit to the front address goes to the reader's own language; a choice made by hand stays.
    redirect = "" if code != "en" else """<script>
(function(){var all=%s,want;try{want=localStorage.getItem('lang')}catch(e){}
if(!want){(navigator.languages||[]).some(function(l){var two=l.slice(0,2).toLowerCase();
return want=all.filter(function(c){return c.slice(0,2)===two})[0]})}
if(want&&want!=='en'&&all.indexOf(want)>=0)location.replace(want+'/'+location.hash)})();
</script>""" % json.dumps([c for c, _ in LANGUAGES])

    def feature(n, shots, flip=False):
        return (f'<article class="feature{" flip" if flip else ""}"><div class="words"><span class="num">0{n}</span>'
                f'<h2>{t[f"f{n}_t"]}</h2><p>{t[f"f{n}_p"]}</p></div><div class="art">{shots}</div></article>')

    features = "".join([
        feature(1, tall("library.png", t["cap_library"]) + tall("game.png", t["cap_game"])),
        feature(2, wide("gameplay.jpg", t["alt_game"]), True),
        feature(3, tall("presets.png", t["cap_presets"]) + tall("launch-settings.png", t["cap_settings"])),
        feature(4, tall("stores.png", t["cap_store"]), True),
        feature(5, tall("languages.png", t["cap_lang"])),
    ])
    gallery = "".join(
        f'<figure class="{kind}">{(tall if kind == "t" else wide)(name, t[cap])}<figcaption>{t[cap]}</figcaption></figure>'
        for name, cap, kind in [("starting.jpg", "cap_start", "w"), ("library.png", "cap_library", "t"),
                                ("game.png", "cap_game", "t"), ("landscape.png", "cap_wide", "w"),
                                ("stores.png", "cap_store", "t"), ("presets.png", "cap_presets", "t")])
    marquee = "".join(f"<span>{word}</span>" for word in
                      ["Steam", "GOG", "Epic Games Store", t["no_pc"], t["no_stream"], t["open"]])
    steps = "".join(f'<li><b>{i}</b><h3>{t[f"s{i}_t"]}</h3><p>{t[f"s{i}_p"]}</p></li>' for i in (1, 2, 3))
    questions = "".join(f"<details><summary>{q}</summary><p>{a}</p></details>" for q, a in faq)

    return f"""<!doctype html>
<html lang="{code}">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
{redirect}
<title>{t["title"]}</title>
<meta name="description" content="{t["desc"]}">
<link rel="canonical" href="{address(code)}">
{alternates}<link rel="alternate" hreflang="x-default" href="{SITE}">
<link rel="icon" href="{up}icon.svg" type="image/svg+xml">
<meta name="theme-color" content="#07090d">
<meta property="og:type" content="website">
<meta property="og:title" content="{t["title"]}">
<meta property="og:description" content="{t["desc"]}">
<meta property="og:url" content="{address(code)}">
<meta property="og:image" content="{SITE}shots/gameplay.jpg">
<meta name="twitter:card" content="summary_large_image">
<script type="application/ld+json">{json.dumps(data, ensure_ascii=False)}</script>
<link rel="stylesheet" href="{up}style.css">
</head>
<body>
<header>
  <nav class="wrap">
    <a class="brand" href="#top"><img src="{up}icon.svg" alt="" width="22" height="28">DEVIANT</a>
    <div class="links"><a href="#features">{t["nav_features"]}</a><a href="#screens">{t["nav_screens"]}</a><a href="#faq">{t["nav_faq"]}</a><a href="{REPO}">GitHub</a></div>
    <details class="lang"><summary>{dict(LANGUAGES)[code]}</summary><div>{menu}</div></details>
    <a class="button small" href="{APK}">APK</a>
  </nav>
</header>
<main id="top">
<section class="hero">
  <div class="wrap">
    <p class="eyebrow">{t["eyebrow"]}</p>
    <h1>{t["h1a"]} <em>{t["h1b"]}</em></h1>
    <p class="lead">{t["lead"]}</p>
    <p class="actions"><a class="button" href="{APK}">{t["download"]}</a><a class="button ghost" href="{REPO}/blob/main/docs/guide.md">{t["how"]}</a></p>
    <p class="note">{t["note_early"]}</p>
    {wide("gameplay.jpg", t["alt_game"], True)}
  </div>
</section>
<div class="marquee" aria-hidden="true"><div>{marquee}{marquee}</div></div>
<section class="wrap" id="features">{features}</section>
<section class="gallery" id="screens">
  <div class="wrap"><h2 class="big">{t["gallery_t"]}</h2><p class="note">{t["gallery_note"]}</p></div>
  <div class="strip" tabindex="0">{gallery}</div>
</section>
<section class="paper">
  <div class="wrap"><h2 class="big">{t["steps_t"]}</h2><ol class="steps">{steps}</ol></div>
</section>
<section class="wrap faq" id="faq">
  <h2 class="big">{t["faq_t"]}</h2>
  <div>{questions}<aside><h3>{t["warn_t"]}</h3><p>{t["warn_p"]}</p></aside></div>
</section>
<section class="end">
  <div class="wrap"><h2>{t["end_t"]}</h2>
  <p class="actions"><a class="button dark" href="{APK}">{t["download"]}</a><a class="button line" href="{REPO}/issues">{t["report"]}</a></p></div>
</section>
</main>
<footer class="wrap">
  <p><a href="{REPO}">{t["source"]}</a><a href="{REPO}/blob/main/docs/faq.md">{t["docs"]}</a><a href="{REPO}/blob/main/PRIVACY.md">{t["privacy"]}</a><a href="{REPO}/blob/main/LICENSE">GNU GPL 3.0</a></p>
  <p class="note">{t["trademarks"]}</p>
</footer>
<script>
document.querySelectorAll('[data-lang]').forEach(function(a){{a.addEventListener('click',function(){{try{{localStorage.setItem('lang',a.dataset.lang)}}catch(e){{}}}})}});
</script>
</body>
</html>
"""


english = json.loads((ROOT / "i18n" / "en.json").read_text(encoding="utf-8"))
for code, _ in LANGUAGES:
    words = json.loads((ROOT / "i18n" / f"{code}.json").read_text(encoding="utf-8"))
    assert words.keys() == english.keys(), (code, words.keys() ^ english.keys())
    folder = ROOT if code == "en" else ROOT / code
    folder.mkdir(exist_ok=True)
    (folder / "index.html").write_text(page(code, words), encoding="utf-8")

urls = "".join(f"<url><loc>{address(c)}</loc></url>" for c, _ in LANGUAGES)
(ROOT / "sitemap.xml").write_text(
    f'<?xml version="1.0" encoding="UTF-8"?>\n<urlset xmlns="http://www.sitemaps.org/schemas/sitemap/0.9">{urls}</urlset>\n')
