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

    def shot(file, alt, eager=False):
        wide, high = size(file)
        kind = "wide" if wide > high else "tall"
        lazy = "" if eager else ' loading="lazy"'
        return f'<div class="phone {kind}"><img src="{up}shots/{file}" width="{wide}" height="{high}" alt="{alt}"{lazy}></div>'

    def figure(file, key):
        return f'<figure>{shot(file, t[key])}<figcaption>{t[key]}</figcaption></figure>'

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

    download = f'<a class="button" href="{APK}">{t["download"]}</a>'
    if not name:
        points = "".join(f'<div><h2>{t[f"f{i}_t"]}</h2><p>{t[f"f{i}_p"]}</p></div>' for i in range(1, 6))
        main = f"""<div class="intro">
  <h1>{t["h1a"]} {t["h1b"]}</h1>
  <p class="lead">{t["lead"]}</p>
  <p class="actions">{download}<a href="{home}guide/">{t["how"]} →</a></p>
  <p class="small">{t["note_early"]}</p>
</div>
<figure class="main-shot">{shot("gameplay.jpg", t["alt_game"], True)}<figcaption>{t["alt_game"]}</figcaption></figure>
<div class="points">{points}</div>"""
    elif name == "screens":
        phones = "".join(figure(file, key) for file, key in [
            ("library.png", "cap_library"), ("game.png", "cap_game"), ("launch-settings.png", "cap_settings"),
            ("presets.png", "cap_presets"), ("stores.png", "cap_store"), ("languages.png", "cap_lang")])
        main = f"""<h1>{t["nav_screens"]}</h1>
<p class="small">{t["gallery_note"]}</p>
<div class="landscape">{figure("gameplay.jpg", "alt_game")}{figure("starting.jpg", "cap_start")}</div>
<div class="grid">{phones}</div>"""
    elif name == "guide":
        steps = "".join(
            f'<li><div><h2>{t[f"s{i}_t"]}</h2><p>{t[f"s{i}_p"]}</p>{extra}</div>{art}</li>' for i, extra, art in [
                (1, f"<p>{download}</p>", ""),
                (2, "", shot("stores.png", t["cap_store"])),
                (3, "", shot("game.png", t["cap_game"]))])
        main = f"""<h1>{t["steps_t"]}</h1>
<ol class="steps">{steps}</ol>
<p><a href="{REPO}/blob/main/docs/guide.md">{t["docs"]} →</a></p>"""
    else:
        answers = "".join(f"<h2>{q}</h2><p>{a}</p>" for q, a in faq)
        main = f"""<h1>{t["nav_faq"]}</h1>
<div class="text">{answers}
<aside><h2>{t["warn_t"]}</h2><p>{t["warn_p"]}</p></aside>
<p><a href="{REPO}/issues">{t["report"]} →</a></p></div>"""

    return f"""<!doctype html>
<html lang="{code}">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
{redirect}<title>{title}</title>
<meta name="description" content="{t["desc"]}">
<link rel="canonical" href="{address(code, name)}">
{alternates}<link rel="alternate" hreflang="x-default" href="{address("en", name)}">
<link rel="icon" href="{up}icon.svg" type="image/svg+xml">
<meta name="theme-color" content="#10151f">
<meta property="og:type" content="website">
<meta property="og:title" content="{title}">
<meta property="og:description" content="{t["desc"]}">
<meta property="og:url" content="{address(code, name)}">
<meta property="og:image" content="{SITE}shots/gameplay.jpg">
<meta name="twitter:card" content="summary_large_image">
{ld}<link rel="stylesheet" href="{up}style.css">
</head>
<body>
<header class="wrap">
  <a class="brand" href="{home or './'}"><img src="{up}icon.svg" alt="" width="20" height="26">Deviant</a>
  <nav>{links}<a href="{REPO}">GitHub</a></nav>
  <details class="lang"><summary>{dict(LANGUAGES)[code]}</summary><div>{languages}</div></details>
</header>
<main class="wrap">
{main}
</main>
<footer class="wrap">
  <p><a href="{APK}">{t["download"]}</a><a href="{REPO}">{t["source"]}</a><a href="{REPO}/blob/main/PRIVACY.md">{t["privacy"]}</a><a href="{REPO}/blob/main/LICENSE">GNU GPL 3.0</a></p>
  <p class="small">{t["trademarks"]}</p>
</footer>
<script>
document.querySelectorAll('[data-lang]').forEach(function(a){{a.addEventListener('click',function(){{try{{localStorage.setItem('lang',a.dataset.lang)}}catch(e){{}}}})}});
document.addEventListener('click',function(e){{var m=document.querySelector('.lang');if(m.open&&!m.contains(e.target))m.open=false}});
</script>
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
