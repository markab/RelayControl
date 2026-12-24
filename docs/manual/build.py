#!/usr/bin/env python3
"""Builds the manual's PDF from manual.html, manual.css and figures.py.

Needs Google Chrome, and: pip install playwright pypdf
Prints twice: the first pass finds the page of each heading, the second fills in the contents.
"""
import pathlib
import re
import sys

from playwright.sync_api import sync_playwright
from pypdf import PdfReader

import figures

HERE = pathlib.Path(__file__).resolve().parent
OUT = HERE / "RelayControl-manual.pdf"
TMP = HERE / "_build.html"


def assemble(pages):
    """Number the headings, figures and tables, resolve references and write the contents."""
    src = (HERE / "manual.html").read_text()
    refs, toc, n = {}, [], [0, 0]

    def heading(m):
        level, attrs, title = int(m[1]), m[2], m[3]
        if level == 1:
            n[0] += 1
            n[1] = 0
            app = "app" in attrs
            num = chr(64 + n[0] - heading.last) if app else str(n[0])
            if not app:
                heading.last = n[0]
            heading.num = num
        else:
            n[1] += 1
            num = f"{heading.num}.{n[1]}"
        key = re.search(r"id='([^']+)'", attrs)
        hid = key[1] if key else "h" + num.replace(".", "-")
        refs[hid] = ("Appendix " if heading.num.isalpha() and level == 1 else "section ") + num
        label = f"Appendix {num}" if level == 1 and num.isalpha() else num
        toc.append((level, label, title, hid))
        return f"<h{level} id='{hid}'><span class='n'>{label}</span> {title}</h{level}>"

    heading.last = 0
    src = re.sub(r"<h([12])([^>]*)>(.*?)</h\1>", heading, src)
    count = {"Figure": 0, "Table": 0}

    def numbered(kind):
        def f(m):
            count[kind] += 1
            refs[m[1]] = f"{kind} {count[kind]}"
            return f"{m[0][:m[0].index('>') + 1]}{kind} {count[kind]}.  "
        return f

    src = re.sub(r"<figcaption id='([^']+)'>", numbered("Figure"), src)
    src = re.sub(r"<caption id='([^']+)'>", numbered("Table"), src)
    src = re.sub(r"\{\{fig:(\w+)\}\}", lambda m: figures.FIGS[m[1]](), src)
    src = re.sub(r"\{\{ref:([\w-]+)\}\}", lambda m: f"<a href='#{m[1]}'>{refs[m[1]]}</a>", src)
    pin = lambda i: f"<td>{i + 1}</td><td>{figures.H1[i]}</td><td>{figures.H2[i]}</td>"
    src = src.replace("{{pins}}", "".join(f"<tr>{pin(i)}{pin(i + 10)}</tr>" for i in range(10)))
    rows = "".join(f"<li class='l{l}'><a href='#{i}'>{num}&ensp;{t}</a><i></i>{pages.get(i, 0)}</li>" for l, num, t, i in toc)
    return src.replace("{{toc}}", f"<ul class='toc'>{rows}</ul>"), toc


def main():
    with sync_playwright() as p:
        browser = p.chromium.launch(channel="chrome")
        page = browser.new_page()
        pages = {}
        for _ in range(3):
            html, toc = assemble(pages)
            TMP.write_text(html)
            page.goto(TMP.as_uri())
            broken = page.evaluate("[...document.images].filter(i => !i.naturalWidth).map(i => i.src)")
            if broken:
                sys.exit(f"Missing pictures: {broken}")
            page.pdf(path=str(OUT), prefer_css_page_size=True, print_background=True, outline=True, tagged=True)
            reader = PdfReader(OUT)
            found = {k: reader.get_destination_page_number(d) + 1 for k, d in reader.named_destinations.items()}
            new = {i: found[i] for *_, i in toc if i in found} or found
            new = {k.lstrip("/"): v for k, v in new.items()}
            if new == pages:
                break
            pages = new
        else:
            sys.exit("The contents page numbers did not settle")
        browser.close()
    TMP.unlink()
    missing = [i for *_, i in toc if i not in pages]
    if missing:
        sys.exit(f"No page found for: {missing}")
    print(f"{OUT.name}: {len(reader.pages)} pages, {OUT.stat().st_size // 1024} KB")


if __name__ == "__main__":
    main()
