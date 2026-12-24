"""The manual's drawings, as SVG. All are our own artwork, laid out from the maker's
published board pictures and dimensions."""

INK, GREY, PALE, LINE = "#1d2733", "#5b6773", "#eef1f4", "#9aa5b1"
ORANGE, BLUE, GREEN, RED = "#d9480f", "#1864ab", "#2b8a3e", "#c92a2a"
FONT = "font-family='Helvetica Neue,Arial,sans-serif'"


def svg(w, h, body, cls=""):
    return (f"<svg class='{cls}' viewBox='0 0 {w} {h}' xmlns='http://www.w3.org/2000/svg' {FONT} "
            f"font-size='12' fill='{INK}'>{body}</svg>")


def rect(x, y, w, h, fill="white", stroke=INK, r=0, sw=1.2, extra=""):
    return f"<rect x='{x}' y='{y}' width='{w}' height='{h}' rx='{r}' fill='{fill}' stroke='{stroke}' stroke-width='{sw}' {extra}/>"


def circ(x, y, r, fill="white", stroke=INK, sw=1.2):
    return f"<circle cx='{x}' cy='{y}' r='{r}' fill='{fill}' stroke='{stroke}' stroke-width='{sw}'/>"


def text(x, y, s, size=12, fill=INK, anchor="middle", weight=400, extra=""):
    return f"<text x='{x}' y='{y}' font-size='{size}' fill='{fill}' text-anchor='{anchor}' font-weight='{weight}' {extra}>{s}</text>"


def path(d, stroke=INK, sw=1.6, fill="none", extra=""):
    return f"<path d='{d}' stroke='{stroke}' stroke-width='{sw}' fill='{fill}' stroke-linejoin='round' stroke-linecap='round' {extra}/>"


def dot(x, y, fill=INK):
    return circ(x, y, 3.6, fill, fill)


def callout(n, x, y, tx, ty):
    """Numbered bubble at x,y with a leader to the target tx,ty."""
    return (path(f"M{x} {y}L{tx} {ty}", ORANGE, 1.1) + circ(tx, ty, 2.2, ORANGE, ORANGE)
            + circ(x, y, 10, ORANGE, ORANGE) + text(x, y + 4, n, 11, "white", weight=700))


def screw(x, y, r):
    return circ(x, y, r, "#ced4da", "#495057", 1) + path(f"M{x-r*.6:.1f} {y+r*.6:.1f}L{x+r*.6:.1f} {y-r*.6:.1f}", "#495057", 1.4)


def terminals(x, y, n, pitch, h):
    s = rect(x, y, n * pitch, h, "#51a351", "#2f6b2f", 2)
    for i in range(n):
        cx = x + pitch * (i + .5)
        s += screw(cx, y + h / 2, pitch * .33)
        if i:
            s += path(f"M{x+pitch*i} {y}v{h}", "#3c803c", 1)
    return s


def board_front():
    """Cover on, lettering upright. 840 x 610 units, 5.79 per mm. Origin at the top left of the mounting flange area."""
    s = rect(0, 52, 840, 520, "#2b3036", "#14181c", 6)
    s += "".join(circ(x, y, 12, "white", "#14181c") for x in (22, 818) for y in (102, 512))
    s += rect(30, 42, 784, 562, "#23282d", "#0f1316", 10, 2)
    s += rect(100, 42, 600, 66, "#12361f", "#0f1316", 0, 1)
    s += "".join(circ(x, y, 20, "#0b0e10", "#444b52", 2) for x in (68, 780) for y in (78, 578))
    s += rect(110, 545, 580, 59, "#12361f", "#0f1316", 0, 1)
    s += terminals(148, 45, 3, 31, 56) + terminals(253, 45, 2, 33, 56)
    for x, c in ((334, "#e9ecef"), (353, "#e9ecef"), (372, "#e9ecef"), (391, "#74c0fc")):
        s += rect(x - 6, 56, 12, 22, c, "#868e96", 1, 1)
    s += rect(411, 50, 54, 48, "#ced4da", "#495057", 5) + rect(421, 56, 34, 10, "#343a40", "#343a40", 5)
    s += rect(476, 52, 50, 50, "#343a40", "#868e96", 3) + circ(501, 77, 6, "#0b0e10", "#868e96")
    for x in (555, 602):
        s += rect(x - 20, 52, 40, 24, "#ced4da", "#495057", 3) + rect(x - 9, 46, 18, 10, "#212529", "#212529", 2)
    s += rect(654, 60, 34, 36, "#c9a227", "#7a6110", 3) + rect(660, 2, 22, 60, "#c9a227", "#7a6110", 2)
    s += "".join(path(f"M660 {y}h22", "#7a6110", 1) for y in (10, 17, 24, 31))
    s += rect(110, 130, 582, 68, "#5fb84a", "#2f6b2f", 2)
    for x0, x1, t in ((110, 218, "RS485"), (218, 290, "DC 7–36 V"), (290, 402, "LEDs"), (402, 474, "USB"), (474, 532, "BUZZER"), (532, 584, "RESET"), (584, 640, "BOOT"), (640, 692, "ANT")):
        s += text((x0 + x1) / 2, 188, t, 13, "#0f1316", weight=700)
        if x1 < 692:
            s += path(f"M{x1} 130v68", "#2f6b2f", 1.5)
    for x, t in ((132, "⏚"), (163, "B−"), (196, "A+"), (237, "−"), (270, "+")):
        s += text(x, 160, t, 18, "#0f1316", weight=700)
    for x, t in ((334, "TXD"), (353, "RXD"), (372, "PWR"), (391, "RGB")):
        s += f"<g transform='translate({x+4} 166) rotate(-90)'>" + text(0, 0, t, 11, "#0f1316", "start", 700) + "</g>"
    s += text(401, 300, "ESP32-S3-Relay-6CH", 34, "white", weight=700) + text(401, 334, "Garage door controller", 19, "#adb5bd")
    for i, ch in enumerate((6, 5, 4, 3, 2, 1)):
        x = 106 + i * 97.6
        s += text(x + 46, 430, f"CH{ch}", 19, "white", weight=700)
        for j, t in enumerate(("NO", "COM", "NC")):
            s += rect(x + j * 31, 478, 31, 40, "#23282d", "white", 0, 1.5) + text(x + j * 31 + 15.5, 503, t, 11.5, "white", weight=700)
        s += path(f"M{x+15} 478v-14h9M{x+46} 478v-14l30 -14M{x+77} 478v-24", "#69db7c", 2) + circ(x + 27, 464, 3, "#23282d", "#69db7c", 2)
    s += terminals(148, 550, 18, 30.3, 42)
    return s


def board_open():
    """Cover off, relays at the top. 756 x 520 units."""
    s = rect(0, 5, 756, 468, "#2b3036", "#14181c", 4) + rect(54, 5, 648, 468, "#161b1f", "#0b0e10", 2)
    s += "".join(circ(x, y, 12, "white", "#14181c") for x in (25, 730) for y in (55, 418))
    s += terminals(140, 0, 18, 27.2, 54)
    for i in range(6):
        x = 124 + i * 88.5
        s += rect(x, 70, 80, 100, "#0b0e10", "#6c757d", 3) + text(x + 40, 118, f"CH{i+1}", 18, "white", weight=700) + text(x + 40, 138, "relay", 12, "#adb5bd")
        s += rect(x + 12, 180, 34, 16, "#343a40", "#6c757d", 1, 1)
    s += rect(75, 280, 104, 100, "#adb5bd", "#495057", 3) + text(127, 326, "ESP32-S3", 14, "#212529", weight=700) + text(127, 343, "module", 12, "#212529")
    for y in (298, 388):
        s += rect(184, y, 270, 15, "#343a40", "#868e96", 1, 1)
        s += "".join(rect(188.5 + i * 13.5, y + 4.5, 5, 5, "#c9a227", "#c9a227", 0, 0) for i in range(20))
    s += text(319, 352, "ESP32-S3-Relay-6CH", 17, "white", weight=700)
    s += circ(502, 368, 24, "#adb5bd", "#495057") + rect(525, 235, 40, 105, "#0b0e10", "#6c757d", 2) + rect(470, 243, 48, 48, "#5b6067", "#adb5bd", 3)
    s += path("M112 372C112 330 150 330 155 372V425", "#0b0e10", 6)
    s += rect(138, 424, 38, 36, "#c9a227", "#7a6110", 3) + rect(146, 458, 22, 52, "#c9a227", "#7a6110", 2)
    for x, t in ((217, "BOOT"), (260, "RESET")):
        s += rect(x - 18, 448, 36, 22, "#ced4da", "#495057", 3) + text(x, 441, t, 10, "white", weight=700)
    s += rect(284, 424, 48, 46, "#343a40", "#868e96", 3) + circ(308, 447, 5, "#0b0e10", "#868e96")
    s += rect(339, 426, 51, 44, "#ced4da", "#495057", 5)
    for x, c in ((404, "#74c0fc"), (421, "#e9ecef"), (438, "#e9ecef"), (455, "#e9ecef")):
        s += rect(x - 5, 446, 10, 20, c, "#868e96", 1, 1)
    s += terminals(469, 422, 2, 31.5, 58) + terminals(539, 422, 3, 30, 58)
    s += text(485, 415, "+", 16, "white", weight=700) + text(516, 415, "−", 16, "white", weight=700)
    return s


def remote(cx, cy, d, img):
    """The remote, d units across, showing img."""
    r, k = d / 2, d / 55.0
    s = f"<defs><linearGradient id='al{cx}' x1='0' y1='0' x2='1' y2='1'><stop offset='0' stop-color='#f1f3f5'/><stop offset='1' stop-color='#adb5bd'/></linearGradient><clipPath id='c{cx}'><circle cx='{cx}' cy='{cy}' r='{21.9*k:.1f}'/></clipPath></defs>"
    for a, l in ((-41, 6.4), (36, 4.8)):
        s += f"<g transform='rotate({a} {cx} {cy})'>" + rect(cx + r - 1.2 * k, cy - l * k / 2, 2.4 * k, l * k, "#ced4da", "#495057", k) + "</g>"
    s += circ(cx, cy, r, f"url(#al{cx})", "#495057", 1.4) + circ(cx, cy, 24.5 * k, "black", "#343a40")
    s += f"<image href='img/remote-{img}.png' x='{cx-21.9*k:.1f}' y='{cy-21.9*k:.1f}' width='{43.8*k:.1f}' height='{43.8*k:.1f}' clip-path='url(#c{cx})'/>"
    return s


def door(x, y, w, h, up):
    """Roller door seen from inside. up: 0 closed to 1 open."""
    s = rect(x - 14, y - 34, w + 28, 34, "#ced4da", GREY, 4) + rect(x - 10, y, 10, h, "#dee2e6", GREY) + rect(x + w, y, 10, h, "#dee2e6", GREY)
    ch = h * (1 - up) if up < 1 else 0
    s += rect(x, y, w, h, "#f8f9fa", GREY)
    n = max(1, round(ch / 13))
    s += "".join(rect(x, y + i * ch / n, w, ch / n, "#e3e8ed", LINE, 0, .8) for i in range(n))
    s += path(f"M{x-24} {y+h}h{w+48}", INK, 2)
    return s


def fig_cover():
    return svg(1000, 640, f"<g transform='translate(20 10)'>{board_front()}</g>" + remote(850, 465, 285, "closed"))


def fig_overview():
    s = ""
    def box(x, y, w, h, t, sub, fill="white", c=INK):
        return rect(x, y, w, h, fill, c, 6, 1.4) + text(x + w / 2, y + h / 2 - 2, t, 13, weight=700) + "".join(
            text(x + w / 2, y + h / 2 + 14 + 13 * i, l, 10.5, GREY) for i, l in enumerate(sub))
    s += box(10, 20, 150, 58, "Apple Home", ["HomeKit"]) + box(10, 92, 150, 58, "Alexa", ["Matter"])
    s += box(10, 164, 150, 58, "Web browser", ["setup and control"]) + box(10, 236, 150, 58, "Touchscreen remote", ["one or two doors"])
    s += box(10, 330, 150, 58, "Guru handsets", ["radio"])
    s += path("M160 49H208V265H160M160 121H208M160 193H208M208 157H262", BLUE, 2)
    s += text(212, 40, "Your home Wi-Fi", 11, BLUE, "start", 700)
    s += box(264, 112, 150, 92, "CONTROLLER", ["CH1 up/stop", "CH2 down/stop"], "#e7f0f9", BLUE)
    s += box(264, 318, 150, 82, "Guru GD-RFO12", ["receiver, stays fitted"])
    s += path("M160 359H262", GREY, 2, extra="stroke-dasharray='5 5'") + text(211, 350, "radio", 10.5, GREY)
    s += path("M414 158H470V359H414M470 250H512", ORANGE, 2.4) + dot(470, 250, ORANGE)
    s += text(478, 150, "Button wires, in parallel", 11, ORANGE, "start", 700) + text(478, 164, "COM, CH1, CH2", 10.5, GREY, "start")
    s += box(514, 214, 150, 72, "Door operator", ["motor, limits,", "safety devices"])
    s += path("M589 286V330", INK, 2) + "".join(rect(539, 332 + i * 12, 100, 12, "#e3e8ed", LINE, 0, .8) for i in range(6)) + text(589, 420, "Garage door", 11)
    s += path("M539 392H440V204", GREEN, 1.8, extra="stroke-dasharray='6 4'") + path("M440 204V190H414", GREEN, 1.8, extra="stroke-dasharray='6 4'")
    s += text(434, 432, "Reed switches (optional): real door position", 11, GREEN, "middle", 700)
    return svg(680, 440, s)


def fig_front():
    b = f"<g transform='translate(70 58) scale(.64)'>{board_front()}</g>"
    p = lambda x, y: (70 + x * .64, 58 + y * .64)
    for n, x, tx, ty in ((1, 150, 195, 72), (2, 236, 286, 72), (3, 300, 363, 66), (4, 352, 438, 74), (5, 400, 501, 77), (6, 446, 555, 64), (7, 492, 602, 64), (8, 560, 671, 20)):
        b += callout(n, x + 0, 18, *p(tx, ty))
    b += callout(9, 640, 200, *p(790, 230)) + callout(10, 640, 420, *p(660, 572)) + callout(11, 24, 380, *p(22, 512))
    return svg(680, 460, b)


def fig_open():
    b = f"<g transform='translate(98 42) scale(.64)'>{board_open()}</g>"
    p = lambda x, y: (98 + x * .64, 42 + y * .64)
    b += callout(1, 330, 14, *p(380, 26)) + callout(2, 640, 120, *p(600, 120)) + callout(3, 40, 250, *p(90, 330))
    b += callout(4, 640, 210, *p(440, 305)) + callout(5, 640, 262, *p(440, 395))
    for n, x, tx, ty in ((6, 196, 157, 490), (7, 236, 217, 462), (8, 268, 260, 462), (9, 300, 308, 460), (10, 334, 364, 460), (11, 368, 430, 460), (12, 408, 500, 460), (13, 470, 584, 460)):
        b += callout(n, x, 384, *p(tx, ty))
    return svg(680, 400, b)


def dim(x0, y0, x1, y1, t, off=0):
    vertical = x0 == x1
    s = path(f"M{x0} {y0}L{x1} {y1}", GREY, 1)
    for (x, y, a) in ((x0, y0, 0), (x1, y1, 180)):
        a = a + (90 if vertical else 0)
        s += f"<path d='M0 0l8 -3v6z' fill='{GREY}' transform='translate({x} {y}) rotate({a})'/>"
    mx, my = (x0 + x1) / 2, (y0 + y1) / 2
    if vertical:
        return s + rect(mx - 17, my - 9, 34, 16, "white", "white", 0, 0) + text(mx, my + 4, t, 11.5)
    return s + rect(mx - 24, my - 9, 48, 16, "white", "white", 0, 0) + text(mx, my + 4, t, 11.5)


def fig_dims():
    s = f"<g transform='translate(50 28) scale(.38)'>{board_front()}</g>"
    s += dim(50, 276, 369, 276, "145")
    s += dim(30, 44, 30, 257, "90")
    s += rect(400, 90, 32, 120, "#23282d", "#0f1316", 3) + rect(432, 86, 11, 128, "#2b3036", "#0f1316", 2) + path("M400 232H443M400 226v12M443 226v12", GREY, 1) + text(421, 252, "40", 11.5)
    s += text(210, 300, "Controller", 12, weight=700) + remote(570, 145, 121, "closed") + dim(510, 232, 630, 232, "Ø 55") + text(570, 266, "15.05 thick", 11.5) + text(570, 300, "Touchscreen remote", 12, weight=700)
    return svg(680, 310, s)


def fig_remote():
    s = remote(250, 165, 290, "closed")
    s += callout(1, 480, 40, 361, 68) + callout(2, 480, 290, 368, 251) + callout(3, 60, 60, 190, 90) + callout(4, 250, 338, 250, 306)
    for y, t, u in ((40, "PWR (long button)", "Tap: screen on or off. Hold 2 s: power off."), (290, "BOOT (small button)", "Tap: check the doors. Double-click: settings. Hold 3 s: setup.")):
        s += text(498, y + 1, t, 12, anchor="start", weight=700)
        for i, l in enumerate(u.replace(". ", ".|").split("|")):
            s += text(498, y + 16 + 13 * i, l, 10.5, GREY, "start")
    s += text(60, 88, "Touchscreen", 12, weight=700) + text(268, 342, "USB-C: charging and first install", 12, anchor="start", weight=700)
    return svg(680, 352, s)


def fig_contacts():
    def one(x, on):
        s = rect(x, 20, 250, 120, PALE, LINE, 6) + text(x + 125, 42, "Relay pressed (for the pulse)" if on else "Relay at rest", 13, weight=700)
        for i, t in enumerate(("NO", "COM", "NC")):
            cx = x + 55 + i * 70
            s += rect(cx - 16, 140, 32, 24, "#51a351", "#2f6b2f", 2) + screw(cx, 152, 8) + text(cx, 182, t, 12, weight=700)
        s += path(f"M{x+55} 140V84H{x+88}M{x+195} 140V84H{x+162}") + path(f"M{x+125} 140V112") + dot(x + 125, 112)
        c = ORANGE if on else INK
        s += path(f"M{x+125} 112L{x+(90 if on else 160)} 84", c, 3) + dot(x + 88, 84) + dot(x + 162, 84)
        s += text(x + 125, 202, "COM joined to NO: the button is pressed" if on else "COM joined to NC: the button is not pressed", 11, GREY)
        return s
    return svg(680, 212, one(60, False) + one(370, True))


def hop(x0, x1, y, over, c, sw=2.2):
    d = f"M{x0} {y}"
    for o in over:
        d += f"H{o-6}a6 6 0 0 1 12 0"
    return path(d + f"H{x1}", c, sw)


def fig_wiring():
    C1, C2, CM = ORANGE, BLUE, INK
    s = rect(236, 16, 320, 142, "#e9edf1", INK, 8, 1.6) + text(396, 40, "CONTROLLER", 14, weight=700) + text(396, 56, "terminals seen with the cover lettering upright", 10, GREY)
    for x, ch, role in ((290, 2, "CH2: down/stop"), (430, 1, "CH1: up/stop")):
        s += text(x + 40, 78, role, 11.5, weight=700)
        s += path(f"M{x} 136V96h12M{x+80} 136V96h-12M{x+40} 136v-20l24 -18") + dot(x + 12, 96) + dot(x + 68, 96) + dot(x + 40, 116)
        for i, t in enumerate(("NO", "COM", "NC")):
            s += rect(x + i * 40 - 16, 136, 32, 22, "#51a351", "#2f6b2f", 2) + text(x + i * 40, 151, t, 10.5, "white", weight=700)
        s += path(f"M{x+74} 162l12 12m0 -12l-12 12", RED, 1.8)
    s += text(536, 173, "NC: leave", 10, RED, "start") + text(536, 185, "empty", 10, RED, "start")
    s += path("M290 158V392", C2, 2.4) + path("M330 158V392", CM, 2.4) + path("M430 158V392", C1, 2.4)
    s += path("M470 158V214H436a6 6 0 0 0 -12 0H330", CM, 2.4) + dot(330, 214)
    s += rect(20, 222, 150, 134, "white", GREY, 8, 1.6) + text(84, 250, "GURU", 13, weight=700) + text(84, 266, "GD-RFO12", 11.5, weight=700) + text(84, 282, "receiver", 11, GREY) + text(84, 312, "Existing wires", 10.5, GREY) + text(84, 325, "stay connected", 10.5, GREY)
    for y, t, c, x1, over in ((256, "COM", CM, 330, (290,)), (290, "CH1", C1, 430, (290, 330)), (324, "CH2", C2, 290, ())):
        s += rect(150, y - 11, 40, 22, "#51a351", "#2f6b2f", 2) + text(170, y + 4, t, 10.5, "white", weight=700)
        s += hop(190, x1, y, over, c) + dot(x1, y, c)
    s += rect(236, 414, 320, 74, "#e9edf1", INK, 8, 1.6) + text(396, 454, "DOOR OPERATOR: wall-button terminals", 12.5, weight=700) + text(396, 472, "terminal order varies: go by the names", 10.5, GREY)
    for x, t in ((290, "CH2"), (330, "COM"), (430, "CH1")):
        s += rect(x - 18, 392, 36, 24, "#51a351", "#2f6b2f", 2) + text(x, 408, t, 10.5, "white", weight=700)
    s += rect(590, 30, 84, 70, "white", GREY, 6) + text(632, 52, "Power", 12, weight=700) + text(632, 68, "7–36 V DC", 10.5, GREY) + text(632, 82, "or USB-C 5 V", 10.5, GREY)
    s += path("M590 52H556", RED, 2) + path("M590 78H556", INK, 2) + text(573, 47, "+", 12, RED, weight=700) + text(573, 73, "−", 12, weight=700)
    for i, (c, t) in enumerate(((CM, "COM (common)"), (C1, "CH1 (up/stop)"), (C2, "CH2 (down/stop)"))):
        s += path(f"M520 {250+i*20}h26", c, 3) + text(554, 254 + i * 20, t, 11, anchor="start")
    s += dot(533, 316) + text(554, 320, "wires joined", 11, anchor="start") + path("M520 338h7a6 6 0 0 1 12 0h7", INK, 2) + text(554, 341, "wires cross, not joined", 11, anchor="start")
    return svg(680, 496, s)


H1 = ["5V", "VSYS", "GND", "3V3", "3V3", "IO10", "IO9", "GND", "IO8", "IO7", "3V3", "IO6", "GND", "IO5", "IO4", "IO40", "IO39", "GND", "IO3", "IO21"]
H2 = ["TXD", "RXD", "GND", "IO13", "IO14", "IO15", "IO16", "GND", "IO47", "IO48", "IO17", "IO18", "GND", "IO35", "IO36", "IO37", "IO38", "GND", "IO11", "IO12"]


def reed(x, y, name, sub):
    s = rect(x - 52, y, 104, 62, "#f8f9fa", INK, 6) + path(f"M{x-22} {y}v24M{x+22} {y}v30h-14") + dot(x - 22, y + 24) + path(f"M{x-22} {y+24}L{x+8} {y+18}", INK, 2.4) + dot(x + 8, y + 30)
    return s + text(x, y + 51, "reed switch", 10.5, GREY) + text(x, y + 78, name, 12, weight=700) + text(x, y + 93, sub, 10.5, GREY)


def fig_header():
    p, x0 = 32, 36
    X = lambda n: x0 + (n - 1) * p
    use = {13: (GREEN, "#d3f9d8"), 14: (GREEN, "#d3f9d8"), 15: (ORANGE, "#ffe8cc"), 18: (ORANGE, "#ffe8cc")}
    s = text(20, 16, "Lower header row (H1), relays at the top, antenna to the left", 11.5, anchor="start", weight=700)
    s += rect(20, 62, 640, 30, "#343a40", INK, 3)
    for i, n in enumerate(H1, 1):
        c, f = use.get(i, (GREY, "white"))
        s += circ(X(i), 77, 6.5, "#c9a227", "#7a6110") + text(X(i), 35, i, 10, GREY)
        s += text(X(i), 54, n, 10.5 if len(n) < 5 else 10, c if i in use else INK, weight=700 if i in use else 400)
        if i in use:
            s += circ(X(i), 77, 10, "none", c, 2.4)
    # open sensor: pins 13 (GND) and 14 (IO5); closed sensor: pins 15 (IO4) and 18 (GND)
    s += path(f"M{X(13)} 87V128H250V176", GREEN, 2.4) + path(f"M{X(14)} 87V146H294V176", GREEN, 2.4)
    s += path(f"M{X(15)} 87V146H528V176", ORANGE, 2.4) + path(f"M{X(18)} 87V128H572V176", ORANGE, 2.4)
    s += reed(272, 176, "OPEN sensor (door up)", "GPIO5 and GND: COM and NO wires") + reed(550, 176, "CLOSED sensor (door down)", "GPIO4 and GND: COM and NO wires")
    return svg(680, 276, s)


def fig_reed():
    def one(x, near):
        s = text(x + 130, 18, "Magnet present" if near else "Magnet away", 13, weight=700)
        s += rect(x + 30, 78, 200, 46, "#f8f9fa", INK, 8)
        my = 40 if near else 28
        s += rect(x + 90, my, 80, 24, "#495057", INK, 4) + text(x + 130, my + 16, "magnet", 11, "white")
        s += text(x + 184, my + 16, "" if near else "↑ moved away", 10.5, GREY, "start")
        for i, (t, c) in enumerate((("NO", INK), ("COM", INK), ("NC", LINE))):
            cx = x + 70 + i * 60
            s += path(f"M{cx} 124v34", c, 2.4) + text(cx, 174, t, 12, c, weight=700)
        s += path(f"M{x+70} 124V96h24M{x+190} 124V96h-24M{x+130} 124v-10") + dot(x + 94, 96) + dot(x + 166, 96) + dot(x + 130, 114)
        s += path(f"M{x+130} 114L{x+(96 if near else 164)} 97", ORANGE if near else INK, 3)
        return s + text(x + 130, 194, "COM joined to NO: door is at this end" if near else "COM apart from NO: door is not at this end", 11, GREY)
    return svg(680, 204, one(50, True) + one(370, False))


def fig_door():
    s = ""
    for x, up, t in ((70, 0, "Door closed"), (420, .93, "Door open")):
        w, h, y = 190, 190, 52
        s += door(x, y, w, h, up)
        for sy, n, c, lit in ((y + h - 22, "CLOSED sensor", ORANGE, up == 0), (y + 4, "OPEN sensor", GREEN, up > 0)):
            s += rect(x + w + 11, sy, 13, 20, c if lit else "white", c, 2, 2)
        my = y + h - 20 if up == 0 else y + 5
        s += rect(x + w - 16, my, 13, 16, "#212529", "#212529", 2)
        s += text(x + w / 2, y + h + 22, t, 13, weight=700)
    s += text(290, 70, "OPEN sensor", 11, GREEN, "start", 700) + text(290, 84, "on the guide, at", 10.5, GREY, "start") + text(290, 97, "the open position", 10.5, GREY, "start")
    s += text(290, 202, "CLOSED sensor", 11, ORANGE, "start", 700) + text(290, 216, "on the guide,", 10.5, GREY, "start") + text(290, 229, "near the floor", 10.5, GREY, "start")
    s += rect(76, 176, 160, 18, "white", LINE, 3, 1) + text(156, 189, "one magnet, on the bottom slat", 10.5) + path("M236 190L247 220", INK, 1.2)
    return svg(680, 288, s)


def resistor(x, y, vertical, label, lx, ly):
    return (rect(x - 7, y - 18, 14, 36, "white") if vertical else rect(x - 18, y - 7, 36, 14, "white")) + text(lx, ly, label, 11, anchor="start" if vertical else "middle", weight=700)


def gnd(x, y):
    return path(f"M{x} {y}v10M{x-11} {y+10}h22M{x-7} {y+15}h14M{x-3} {y+20}h6")


def fig_long():
    s = rect(330, 14, 340, 206, "#e9f1ea", GREEN, 8, 1.2, "stroke-dasharray='6 4'") + text(500, 32, "at the controller end, close to the header", 10.5, GREEN)
    s += rect(20, 84, 78, 96, "#f8f9fa", INK, 6) + text(59, 200, "reed switch", 11, GREY)
    s += path("M98 100H70M98 164H70V140M70 100V112") + dot(70, 112) + dot(70, 140) + path("M70 140L54 114", INK, 2.4) + text(88, 95, "NO", 10) + text(83, 176, "COM", 10)
    s += path("M98 100H140C160 100 160 164 180 164S200 100 220 100S240 164 260 164S280 100 300 100H560", BLUE, 2.2)
    s += path("M98 164H140C160 164 160 100 180 100S200 164 220 164S240 100 260 100S280 164 300 164H560", INK, 2.2)
    s += text(220, 84, "twisted pair, away from mains", 11) + text(220, 190, "and motor cables", 11)
    s += path("M380 100V48") + resistor(380, 72, True, "R1  4.7–10 kΩ", 394, 68) + text(380, 45, "3V3", 11.5, RED, weight=700) + dot(380, 100)
    s += resistor(458, 100, False, "R2  1 kΩ", 458, 124)
    s += path("M520 100V126M508 126h24M508 133h24M520 133V164") + dot(520, 100) + dot(520, 164) + text(536, 135, "C1  100 nF", 11, anchor="start", weight=700)
    s += rect(560, 88, 90, 24, "#343a40", INK, 3) + text(605, 104, "GPIO4 or 5", 11, "white", weight=700) + rect(560, 152, 90, 24, "#343a40", INK, 3) + text(605, 168, "GND", 11, "white", weight=700)
    return svg(680, 230, s)


def fig_scope():
    s = rect(20, 14, 400, 200, "#10202b", INK, 6)
    s += "".join(path(f"M{20+40*i} 14v200", "#27404f", .8) for i in range(1, 10)) + "".join(path(f"M20 {14+40*i}h400", "#27404f", .8) for i in range(1, 5))
    s += path("M22 64H140V174H260V64H418", "#ffd43b", 2.4)
    s += path("M20 119H418", "#ff922b", 1, extra="stroke-dasharray='5 4'") + text(404, 113, "trigger ≈ 2.5 V", 10.5, "#ff922b", "end")
    s += path("M140 192H260M140 186v12M260 186v12", "white", 1.4) + text(200, 208, "pulse length", 11, "white", weight=700)
    s += text(30, 56, "≈ 5 V at rest", 11, "white", "start") + text(270, 178, "≈ 0 V, pressed", 11, "white", "start")
    s += rect(490, 26, 170, 84, "#e9edf1", INK, 6) + text(575, 48, "Operator terminals", 11.5, weight=700)
    for x, t in ((525, "COM"), (575, "CH1"), (625, "CH2")):
        s += rect(x - 18, 60, 36, 24, "#51a351", "#2f6b2f", 2) + text(x, 76, t, 10.5, "white", weight=700)
    s += path("M525 84V150", INK, 2.2) + path("M575 84V180", ORANGE, 2.2) + text(520, 166, "ground clip", 11) + text(580, 196, "probe tip", 11, ORANGE) + text(575, 212, "then CH2 for the second reading", 10.5, GREY)
    return svg(680, 224, s)


FIGS = {k[4:]: v for k, v in list(globals().items()) if k.startswith("fig_")}
