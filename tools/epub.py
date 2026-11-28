#!/usr/bin/env python3
"""
epub.py — składa kurs z docs/*.md w e-book EPUB 3 (np. na Kindle przez „Send to Kindle”).

    python3 tools/epub.py                 # → build/kurs-rtos.epub

Wymaga: Python 3 z markdown-it-py, Inkscape (SVG → PNG; Kindle słabo radzi sobie z SVG).
Ramki GitHuba (> [!TIP], > [!NOTE], > [!WARNING], > [!IMPORTANT]) dostają własne style,
linki między rozdziałami prowadzą do odpowiednich plików w książce.
"""
import datetime
import html
import os
import re
import subprocess
import sys
import unicodedata
import urllib.parse
import uuid
import xml.dom.minidom
import zipfile

from markdown_it import MarkdownIt

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DOCS = os.path.join(ROOT, "docs")
BUILD = os.path.join(ROOT, "build")
IMG_CACHE = os.path.join(BUILD, "epub-img")
OUT = os.path.join(BUILD, "kurs-rtos.epub")

TITLE = "JJ OS — własny RTOS na Cortex-M7"
SUBTITLE = "Kurs od pętli while(1) do sterowników pod RTOS-em"
AUTHOR = "Jan Jakubik"
LANG = "pl"

CHAPTERS = [  # (plik .md, tytuł w spisie treści)
    ("README.md", "Wstęp, spis rozdziałów, słowniczek"),
    ("01-od-petli-do-rtosa.md", "01. Od pętli while(1) do RTOS-a"),
    ("02-srodowisko-i-pierwszy-start.md", "02. Środowisko i pierwszy start"),
    ("03-przelaczanie-kontekstu.md", "03. Przełączanie kontekstu"),
    ("03a-konsola-lcd.md", "03a. Konsola na ekranie"),
    ("04-scheduler-priorytetowy.md", "04. Scheduler z priorytetami"),
    ("05-synchronizacja.md", "05. Synchronizacja"),
    ("06-sterowniki.md", "06. Sterowniki pod RTOS-em"),
    ("07-siec.md", "07. Sieć: Ethernet i lwIP"),
    ("08-gui.md", "08. Interfejs graficzny"),
]

ALERTS = {"TIP": "tip", "NOTE": "note", "WARNING": "warning", "IMPORTANT": "important"}

CSS = """
body { font-family: serif; line-height: 1.45; }
h1 { font-size: 1.6em; margin: 0.2em 0 0.8em; }
h2 { font-size: 1.3em; margin-top: 1.4em; border-bottom: 1px solid #999; }
h3 { font-size: 1.1em; margin-top: 1.2em; }
code { font-family: monospace; font-size: 0.9em; }
pre { font-family: monospace; font-size: 0.75em; white-space: pre-wrap; word-wrap: break-word;
      background: #f2f2f2; border: 1px solid #ccc; padding: 0.5em; margin: 0.8em 0; }
pre code { font-size: 1em; }
table { border-collapse: collapse; margin: 0.8em 0; font-size: 0.85em; }
th, td { border: 1px solid #888; padding: 0.25em 0.4em; vertical-align: top; text-align: left; }
th { background: #e6e6e6; }
blockquote { margin: 0.8em 0; padding: 0.4em 0.8em; border-left: 4px solid #888; background: #f5f5f5; }
blockquote.tip { border-left-color: #2e9b4f; }
blockquote.note { border-left-color: #3b78d8; }
blockquote.warning { border-left-color: #cf222e; }
blockquote.important { border-left-color: #7a55d3; }
img { max-width: 100%; }
p.figure { text-align: center; margin: 1em 0; }
.cover { text-align: center; }
"""


def slug(text):
    """Kotwica nagłówka: jak na GitHubie (tak powstały linki w docs/*.md), ale w czystym
    ASCII — czytniki różnie dopasowują polskie znaki w identyfikatorach i odnośnikach."""
    t = re.sub(r"`", "", text.strip().lower())
    t = "".join(c for c in t if c.isalnum() or c in " -_")
    t = t.replace(" ", "-").replace("ł", "l")
    return unicodedata.normalize("NFKD", t).encode("ascii", "ignore").decode()


def render_png(name):
    """SVG z docs/img → PNG 2× (192 dpi) w build/epub-img, z pamięcią podręczną.
    Zrzuty ekranu (docs/img/*.png) idą bez zmian."""
    shot = os.path.join(DOCS, "img", name + ".png")
    if os.path.exists(shot):
        return shot
    os.makedirs(IMG_CACHE, exist_ok=True)
    svg = os.path.join(DOCS, "img", name + ".svg")
    png = os.path.join(IMG_CACHE, name + ".png")
    if not os.path.exists(png) or os.path.getmtime(png) < os.path.getmtime(svg):
        subprocess.run(["inkscape", svg, "--export-type=png", "--export-dpi=192",
                        "--export-filename=" + png], check=True, stderr=subprocess.DEVNULL)
    return png


def preprocess(md_text):
    """Ramki GitHuba → znacznik akapitu, który po renderowaniu zamienimy na klasę."""
    out = []
    for line in md_text.split("\n"):
        m = re.fullmatch(r">\s*\[!(TIP|NOTE|WARNING|IMPORTANT)\]\s*", line)
        if m:
            out.append("> ALERTMARK-" + m.group(1))
            out.append(">")
        else:
            out.append(line)
    return "\n".join(out)


def render_chapter(md, src_name, images):
    text = preprocess(open(os.path.join(DOCS, src_name), encoding="utf-8").read())
    tokens = md.parse(text)
    title = None
    for i, tok in enumerate(tokens):
        if tok.type == "heading_open":
            inline = tokens[i + 1].content
            tok.attrSet("id", slug(inline))
            if title is None and tok.tag == "h1":
                title = re.sub(r"`", "", inline)
        if tok.type == "inline":
            for child in tok.children or []:
                if child.type == "image":
                    src = child.attrGet("src")
                    m = re.fullmatch(r"img/(.+)\.(?:svg|png)", src or "")
                    if m:
                        images.add(m.group(1))
                        child.attrSet("src", "images/%s.png" % m.group(1))
                if child.type == "link_open":
                    href = child.attrGet("href") or ""
                    m = re.fullmatch(r"([0-9A-Za-z_-]*?)(\.md)?#(.*)", href)
                    if m and (m.group(2) or not m.group(1)):
                        page = (m.group(1) + ".xhtml") if m.group(2) else ""
                        child.attrSet("href", page + "#" + slug(urllib.parse.unquote(m.group(3))))
                    else:
                        m = re.fullmatch(r"([0-9A-Za-z_-]+)\.md", href)
                        if m:
                            child.attrSet("href", m.group(1) + ".xhtml")
    body = md.renderer.render(tokens, md.options, {})
    # ramki: <blockquote>\n<p>%%ALERT-TIP%%</p> → <blockquote class="tip">
    body = re.sub(r"<blockquote>\s*<p>ALERTMARK-(\w+)</p>",
                  lambda m: '<blockquote class="%s">' % ALERTS[m.group(1)], body)
    # obrazek sam w akapicie → wyśrodkowany
    body = re.sub(r"<p>(<img [^>]*/>)</p>", r'<p class="figure">\1</p>', body)
    return title or src_name, body


def xhtml_page(title, body):
    return ('<?xml version="1.0" encoding="utf-8"?>\n<!DOCTYPE html>\n'
            '<html xmlns="http://www.w3.org/1999/xhtml" xmlns:epub="http://www.idpf.org/2007/ops" '
            'xml:lang="%s" lang="%s">\n<head><meta charset="utf-8"/><title>%s</title>'
            '<link rel="stylesheet" type="text/css" href="style.css"/></head>\n<body>\n%s\n</body>\n</html>\n'
            % (LANG, LANG, html.escape(title), body))


def cover_png():
    """Okładka: SVG złożone tu, wyrenderowane Inkscape'em do PNG 1600×2400."""
    svg = os.path.join(IMG_CACHE, "okladka.svg")
    png = os.path.join(IMG_CACHE, "okladka.png")
    mapa = os.path.join(DOCS, "img", "00_mapa_kursu.svg")
    font = "DejaVu Sans, Noto Sans, sans-serif"
    open(svg, "w", encoding="utf-8").write(
        '<svg xmlns="http://www.w3.org/2000/svg" xmlns:xlink="http://www.w3.org/1999/xlink" '
        'width="1600" height="2400" viewBox="0 0 1600 2400">'
        '<rect width="1600" height="2400" fill="#1f2328"/>'
        '<rect x="0" y="0" width="1600" height="24" fill="#2e9b4f"/>'
        '<text x="120" y="520" font-family="%s" font-size="150" font-weight="bold" fill="#ffffff">Własny RTOS</text>'
        '<text x="120" y="690" font-family="%s" font-size="110" fill="#8ddb9f">na Cortex-M7</text>'
        '<text x="120" y="860" font-family="%s" font-size="56" fill="#c9d1d9">Kurs od pętli while(1)</text>'
        '<text x="120" y="940" font-family="%s" font-size="56" fill="#c9d1d9">do sterowników pod RTOS-em</text>'
        '<image x="80" y="1160" width="1440" height="485" xlink:href="file://%s"/>'
        '<text x="120" y="2180" font-family="%s" font-size="52" fill="#8b949e">STM32F746G-DISCO · C · bez HAL</text>'
        '<text x="120" y="2270" font-family="%s" font-size="52" fill="#c9d1d9">%s</text>'
        '</svg>' % (font, font, font, font, mapa, font, font, html.escape(AUTHOR)))
    subprocess.run(["inkscape", svg, "--export-type=png", "--export-filename=" + png],
                   check=True, stderr=subprocess.DEVNULL)
    return png


def main():
    md = MarkdownIt("commonmark", {"xhtmlOut": True, "html": False}).enable("table")
    images = set()
    chapters = []
    for i, (src, toc_title) in enumerate(CHAPTERS):
        title, body = render_chapter(md, src, images)
        name = "README.xhtml" if src == "README.md" else src.replace(".md", ".xhtml")
        chapters.append((name, toc_title, xhtml_page(title, body)))

    for name, _, page in chapters:     # każdy plik musi być poprawnym XML-em
        xml.dom.minidom.parseString(page.encode("utf-8"))

    os.makedirs(BUILD, exist_ok=True)
    os.makedirs(IMG_CACHE, exist_ok=True)
    cover = cover_png()
    book_id = "urn:uuid:" + str(uuid.uuid5(uuid.NAMESPACE_URL, "rtos-kurs-" + AUTHOR))
    now = datetime.datetime.now(datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")

    manifest = ['<item id="css" href="style.css" media-type="text/css"/>',
                '<item id="nav" href="nav.xhtml" media-type="application/xhtml+xml" properties="nav"/>',
                '<item id="ncx" href="toc.ncx" media-type="application/x-dtbncx+xml"/>',
                '<item id="cover-img" href="images/okladka.png" media-type="image/png" properties="cover-image"/>',
                '<item id="cover" href="cover.xhtml" media-type="application/xhtml+xml"/>']
    spine = ['<itemref idref="cover" linear="no"/>']
    for k, (name, _, _) in enumerate(chapters):
        manifest.append('<item id="c%d" href="%s" media-type="application/xhtml+xml"/>' % (k, name))
        spine.append('<itemref idref="c%d"/>' % k)
    for img in sorted(images):
        manifest.append('<item id="img-%s" href="images/%s.png" media-type="image/png"/>' % (img, img))

    opf = ('<?xml version="1.0" encoding="utf-8"?>\n'
           '<package xmlns="http://www.idpf.org/2007/opf" version="3.0" unique-identifier="bookid" xml:lang="%s">\n'
           '<metadata xmlns:dc="http://purl.org/dc/elements/1.1/">\n'
           '<dc:identifier id="bookid">%s</dc:identifier>\n<dc:title>%s</dc:title>\n'
           '<dc:creator>%s</dc:creator>\n<dc:language>%s</dc:language>\n'
           '<dc:description>%s</dc:description>\n'
           '<meta property="dcterms:modified">%s</meta>\n<meta name="cover" content="cover-img"/>\n'
           '</metadata>\n<manifest>\n%s\n</manifest>\n<spine toc="ncx">\n%s\n</spine>\n</package>\n'
           % (LANG, book_id, html.escape(TITLE), html.escape(AUTHOR), LANG, html.escape(SUBTITLE), now,
              "\n".join(manifest), "\n".join(spine)))

    nav_items = "\n".join('<li><a href="%s">%s</a></li>' % (n, html.escape(t)) for n, t, _ in chapters)
    nav = xhtml_page("Spis treści", '<nav epub:type="toc" id="toc"><h1>Spis treści</h1><ol>\n%s\n</ol></nav>'
                     % nav_items)
    ncx_points = "\n".join(
        '<navPoint id="n%d" playOrder="%d"><navLabel><text>%s</text></navLabel><content src="%s"/></navPoint>'
        % (k, k + 1, html.escape(t), n) for k, (n, t, _) in enumerate(chapters))
    ncx = ('<?xml version="1.0" encoding="utf-8"?>\n<ncx xmlns="http://www.daisy.org/z3986/2005/ncx/" version="2005-1">\n'
           '<head><meta name="dtb:uid" content="%s"/></head>\n<docTitle><text>%s</text></docTitle>\n'
           '<navMap>\n%s\n</navMap>\n</ncx>\n' % (book_id, html.escape(TITLE), ncx_points))
    cover_page = xhtml_page(TITLE, '<div class="cover"><img src="images/okladka.png" alt="%s"/></div>'
                            % html.escape(TITLE))
    container = ('<?xml version="1.0" encoding="utf-8"?>\n'
                 '<container version="1.0" xmlns="urn:oasis:names:tc:opendocument:xmlns:container">'
                 '<rootfiles><rootfile full-path="OEBPS/content.opf" media-type="application/oebps-package+xml"/>'
                 '</rootfiles></container>\n')

    with zipfile.ZipFile(OUT, "w") as z:
        z.writestr(zipfile.ZipInfo("mimetype"), "application/epub+zip", compress_type=zipfile.ZIP_STORED)
        z.writestr("META-INF/container.xml", container, compress_type=zipfile.ZIP_DEFLATED)
        for path, data in [("OEBPS/content.opf", opf), ("OEBPS/nav.xhtml", nav), ("OEBPS/toc.ncx", ncx),
                           ("OEBPS/style.css", CSS), ("OEBPS/cover.xhtml", cover_page)]:
            z.writestr(path, data, compress_type=zipfile.ZIP_DEFLATED)
        for name, _, page in chapters:
            z.writestr("OEBPS/" + name, page, compress_type=zipfile.ZIP_DEFLATED)
        z.write(cover, "OEBPS/images/okladka.png", compress_type=zipfile.ZIP_DEFLATED)
        for img in sorted(images):
            z.write(render_png(img), "OEBPS/images/%s.png" % img, compress_type=zipfile.ZIP_DEFLATED)

    print("zapisano %s (%d KB, %d rozdziałów, %d schematów)"
          % (OUT, os.path.getsize(OUT) // 1024, len(chapters), len(images)))


if __name__ == "__main__":
    sys.exit(main())
