#!/usr/bin/env python3
"""Draws the remote's setup page for the manual, from the remote's own page code, with example values.

Needs RelayControl-Remote checked out beside this repository and built once (pio run), Google
Chrome, and: pip install playwright
"""
import pathlib
import re

from playwright.sync_api import sync_playwright

HERE = pathlib.Path(__file__).resolve().parent
REMOTE = HERE.parents[2] / "RelayControl-Remote"
LIB = next(REMOTE.glob(".pio/libdeps/*/WiFiManager"))
STR = r'"((?:[^"\\]|\\.)*)"'
UNESC = lambda s: s.replace('\\"', '"').replace("\\n", "\n").replace("\\\\", "\\")


def constant(src, name):
    """The value of a C string constant made of adjacent literals."""
    m = re.search(rf"\b{name}\[\][^=]*=\s*((?:\s*{STR}|\s*//[^\n]*)+)", src)
    return UNESC("".join(re.findall(STR, re.sub(r"(?m)^\s*//.*$", "", m[1]))))


lib = re.sub(r"(?m)^\s*//.*$", "", (LIB / "wm_strings_en.h").read_text())
net = (REMOTE / "src/net.cpp").read_text()
head_src = next(t for f in (REMOTE / "src").glob("*.*") if re.search(r"PORTAL_HEAD\[\]", t := f.read_text(errors="ignore")))
raw = re.search(r'PORTAL_HEAD\[\][^=]*=\s*R"(\w*)\((.*?)\)\1"', head_src, re.S)
L = lambda n: constant(lib, n)
head = lambda title: (L("HTTP_HEAD_START").replace("{v}", title) + L("HTTP_SCRIPT") + L("HTTP_STYLE")
                      + (raw[2] if raw else constant(head_src, "PORTAL_HEAD")) + L("HTTP_HEAD_END").replace("{c}", ""))

menu = dict(re.findall(r"\"<form action='/(\w+)'(.*?)\"\s*,\s*// ?MENU", lib))
button = lambda k: UNESC(f"<form action='/{k}'{menu[k]}")
MENU = head("Door Remote") + L("HTTP_ROOT_MAIN").replace("{t}", "Door Remote").replace("{v}", "Door-Remote-1A2B") + button("wifi") + button("exit") + L("HTTP_STATUS_NONE") + L("HTTP_END")

attr = {n: UNESC("".join(re.findall(STR, re.search(rf"\*{n} = (.*?);", net, re.S)[1]))) for n in ("CODE_ATTR", "ADDR_ATTR")}
CODE = "rc1-0a1b2c3d-" + "0123456789abcdef" * 4
VALUES = {"nm": "Hall", "a1": "relaycontrol-a1b2.local", "c1": CODE, "a2": "relaycontrol-c3d4.local", "c2": CODE}
fields = ""
for body in re.findall(r"WiFiManagerParameter p\w+\((.*?)\);", net, re.S):
    s = [UNESC(x) for x in re.findall(STR, body)]
    if body.lstrip().startswith('"<p>'):
        fields += "".join(s)
        continue
    extra = next((attr[k] for k in attr if k in body), "".join(s[3:]))
    fields += (L("HTTP_FORM_LABEL") + L("HTTP_FORM_PARAM")).replace("{i}", s[0]).replace("{n}", s[0]).replace("{t}", s[1]).replace(
        "{l}", "120").replace("{v}", VALUES.get(s[0], "GMT0BST,M3.5.0/1,M10.5.0")).replace("{c}", extra)
item = L("HTTP_ITEM").replace("{qp}", "").replace("{qi}", L("HTTP_ITEM_QI"))
nets = "".join(item.replace("{V}", n).replace("{v}", n).replace("{r}", "80").replace("{q}", q).replace("{i}", "l").replace("{h}", "")
               for n, q in (("HomeNetwork", "4"), ("Neighbour", "2")))
FORM = (head("Config ESP") + nets + L("HTTP_BR") + L("HTTP_FORM_START").replace("{v}", "wifisave")
        + L("HTTP_FORM_WIFI").replace("{v}", "").replace("{p}", "") + L("HTTP_FORM_PARAM_HEAD") + fields + L("HTTP_FORM_END")
        + L("HTTP_SCAN_LINK") + L("HTTP_STATUS_NONE") + L("HTTP_END"))

with sync_playwright() as p:
    browser = p.chromium.launch(channel="chrome")
    page = browser.new_page(viewport={"width": 390, "height": 400}, device_scale_factor=2)
    page.set_content(MENU)
    page.screenshot(path=HERE / "img/remote-page-menu.png", full_page=True)
    page.set_content(FORM)
    page.click("text=HomeNetwork")
    page.fill("#p", "example-pass")
    page.evaluate("document.activeElement.blur()")
    top = page.evaluate("document.querySelector('hr').getBoundingClientRect().top + scrollY")
    door = page.evaluate("document.querySelector('label[for=a1]').getBoundingClientRect().top + scrollY - 10")
    tz = page.evaluate("document.querySelector('label[for=tz]').getBoundingClientRect().top + scrollY")
    print("page", page.evaluate("document.documentElement.scrollHeight"), "hr", top, "door", door, "tz", tz)
    shot = lambda n, y0, y1: page.screenshot(path=HERE / f"img/{n}.png", full_page=True, clip={"x": 0, "y": y0, "width": 390, "height": y1 - y0})
    shot("remote-page-wifi", 0, door)
    shot("remote-page-doors", door, page.evaluate("document.querySelector('button[type=submit]').getBoundingClientRect().bottom + scrollY + 10"))
    browser.close()
