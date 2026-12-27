#!/usr/bin/env python3
"""Writes pedal.kicad_sch: the pedal's circuit, for KiCad 10.

    make_schematic.py <KiCad symbols directory> <output.kicad_sch>

Positions are in grid steps of 2.54 mm, y down. KiCad's own symbols are copied into the sheet, as KiCad does.
Run it only to regenerate the drawing: it overwrites edits made in KiCad.
"""
import re
import sys
import uuid

LIB_DIR, OUT = sys.argv[1:3]
G = 2.54
NS = uuid.UUID("6f0a7a1e-5b0e-4a53-9c1f-1d0c0f5b7e11")
PROJECT = "pedal"


class Q(str):
    """A quoted string."""


def parse(text):
    stack = [[]]
    for m in re.finditer(r'"((?:[^"\\]|\\.)*)"|([()])|([^\s()"]+)', text):
        if m[1] is not None:
            stack[-1].append(Q(m[1]))
        elif m[2] == "(":
            stack.append([])
        elif m[2] == ")":
            done = stack.pop()
            stack[-1].append(done)
        else:
            stack[-1].append(m[3])
    return stack[0][0]


def dump(node, depth=0):
    if isinstance(node, Q):
        return f'"{node}"'
    if not isinstance(node, list):
        return str(node)
    if any(isinstance(c, list) for c in node):
        pad = "\n" + "\t" * (depth + 1)
        return "(" + "".join((pad if isinstance(c, list) else (" " if i else "")) + dump(c, depth + 1)
                             for i, c in enumerate(node)) + "\n" + "\t" * depth + ")"
    return "(" + " ".join(dump(c) for c in node) + ")"


def kids(node, key):
    return [c for c in node if isinstance(c, list) and c and c[0] == key]


_libs, lib_symbols = {}, {}


def symbol_def(lib_id):
    if lib_id in lib_symbols:
        return lib_symbols[lib_id]
    lib, name = lib_id.split(":")
    if lib not in _libs:
        root = parse(open(f"{LIB_DIR}/{lib}.kicad_sym", encoding="utf8").read())
        _libs[lib] = {s[1]: s for s in kids(root, "symbol")}
    sym = _libs[lib][name]
    base = kids(sym, "extends")
    if base:  # flatten: the parent's drawing with the child's properties
        parent = _libs[lib][base[0][1]]
        own = {p[1]: p for p in kids(sym, "property")}
        merged = [c for c in parent if not (isinstance(c, list) and c[0] in ("property", "symbol"))]
        merged += [own.pop(p[1], p) for p in kids(parent, "property")] + list(own.values())
        for unit in kids(parent, "symbol"):
            merged.append(["symbol", Q(unit[1].replace(base[0][1], name, 1))] + unit[2:])
        sym = merged
    lib_symbols[lib_id] = ["symbol", Q(lib_id)] + sym[2:]
    return lib_symbols[lib_id]


items, wires, pin_at, pin_points, used = [], [], {}, [], set()
root_uuid = str(uuid.uuid5(NS, "root"))
_count = 0


def uid():
    global _count
    _count += 1
    return ["uuid", Q(str(uuid.uuid5(NS, str(_count))))]


def mm(v):
    return f"{v * G:.4f}".rstrip("0").rstrip(".")


def effects(justify=None, hide=False, size=1.27, bold=False):
    font = ["font", ["size", size, size]] + ([["bold", "yes"]] if bold else [])
    return ["effects", font] + ([["justify"] + justify.split()] if justify else []) + ([["hide", "yes"]] if hide else [])


def transform(px, py, rot, mirror):
    """Symbol coordinates (mm, y up) to a sheet offset in grid steps (y down)."""
    if mirror == "x":
        py = -py
    if mirror == "y":
        px = -px
    c, s = {0: (1, 0), 90: (0, 1), 180: (-1, 0), 270: (0, -1)}[rot]
    return (px * c - py * s) / G, -(px * s + py * c) / G


def place(ref, lib_id, value, x, y, rot=0, mirror=None, unit=1, fp="", refpos=None, valpos=None, just="left",
          on_board=True, hide_ref=False, note=None):
    sym = symbol_def(lib_id)
    node = ["symbol", ["lib_id", Q(lib_id)], ["at", mm(x), mm(y), rot]]
    if mirror:
        node.append(["mirror", mirror])
    node += [["unit", unit], ["exclude_from_sim", "no"], ["in_bom", "no" if lib_id.startswith("Mechanical:") else "yes"],
             ["on_board", "yes" if on_board else "no"], ["dnp", "no"], uid()]
    rx, ry = refpos or (0.8, -0.5)
    vx, vy = valpos or (0.8, 0.5)
    text_rot = 90 if rot in (90, 270) else 0  # KiCad turns the text with the symbol; this keeps it level

    def prop(name, text, px, py, hide=False, justify=just):
        return ["property", Q(name), Q(text), ["at", mm(x + px), mm(y + py), text_rot], effects(justify, hide)]

    node += [prop("Reference", ref, rx, ry, hide_ref), prop("Value", value, vx, vy),
             prop("Footprint", fp, 0, 0, True), prop("Datasheet", "", 0, 0, True)]
    if note:
        node.append(prop("Description", note, 0, 0, True))
    for part in kids(sym, "symbol"):
        part_unit = int(part[1].rsplit("_", 2)[1])
        if part_unit not in (0, unit):
            continue
        for pin in kids(part, "pin"):
            at = kids(pin, "at")[0]
            number = kids(pin, "number")[0][1]
            dx, dy = transform(float(at[1]), float(at[2]), rot, mirror)
            where = (round(x + dx, 3), round(y + dy, 3))
            pin_at[f"{ref}.{number}"] = where
            pin_points.append((where, f"{ref}.{number}"))
            node.append(["pin", Q(number), uid()])
    node.append(["instances", ["project", Q(PROJECT), ["path", Q("/" + root_uuid), ["reference", Q(ref)],
                                                      ["unit", unit]]]])
    items.append(node)


def wire(*points):
    """Joins pins ('R1.2') and coordinates with straight, axis-parallel lines."""
    resolved = [pin_at[p] if isinstance(p, str) else p for p in points]
    for a, b in zip(resolved, resolved[1:]):
        assert a[0] == b[0] or a[1] == b[1], f"diagonal wire {points}"
        if a != b:
            wires.append((a, b))


def label(text, x, y, rot=0):
    items.append(["label", Q(text), ["at", mm(x), mm(y), rot],
                  effects("right bottom" if rot in (180, 270) else "left bottom"), uid()])
    used.add((x, y))


_power = 0


def power(kind, where, rot=0):
    global _power
    _power += 1
    x, y = pin_at[where] if isinstance(where, str) else where
    if kind == "GND":
        pos = (0, 1.5)
    elif rot == 180:
        pos = (0, 1.5)
    else:
        pos = (0, -1.4)
    place(f"#{'FLG' if kind == 'PWR_FLAG' else 'PWR'}{_power:02d}", f"power:{kind}", kind, x, y, rot, valpos=pos,
          just=None, on_board=True, hide_ref=True)


def no_connect(*names):
    for name in names:
        x, y = pin_at[name]
        items.append(["no_connect", ["at", mm(x), mm(y)], uid()])


def text(string, x, y, size=1.27, bold=False):
    items.append(["text", Q(string.replace("\n", "\\n")), ["exclude_from_sim", "no"], ["at", mm(x), mm(y), 0],
                  effects("left top", size=size, bold=bold), uid()])


def box(x1, y1, x2, y2, title):
    items.append(["rectangle", ["start", mm(x1), mm(y1)], ["end", mm(x2), mm(y2)],
                  ["stroke", ["width", 0.15], ["type", "dash"]], ["fill", ["type", "none"]], uid()])
    text(title, x1 + 0.5, y1 + 0.5, size=2, bold=True)


R_FP = "Resistor_THT:R_Axial_DIN0207_L6.3mm_D2.5mm_P7.62mm_Horizontal"
C_FP = "Capacitor_THT:C_Disc_D5.0mm_W2.5mm_P5.00mm"
CP_FP = "Capacitor_THT:CP_Radial_D6.3mm_P2.50mm"
TRIM_FP = "Potentiometer_THT:Potentiometer_Bourns_3296W_Vertical"
POT_FP = "Potentiometer_THT:Potentiometer_Alpha_RD901F-40-00D_Single_Vertical"
XH_FP = "Connector_JST:JST_XH_B2B-XH-A_1x02_P2.50mm_Vertical"

H = dict(rot=90, refpos=(0, -1.3), valpos=(0, 1.4), just=None)   # lying two-pin part, pin 1 on the left


def r(ref, value, x, y, lying=False, **kw):
    place(ref, "Device:R", value, x, y, fp=R_FP, **({**H, "valpos": (0, 1.1), "refpos": (0, -1)} if lying else {}), **kw)


def c(ref, value, x, y, lying=False, **kw):
    place(ref, "Device:C", value, x, y, fp=C_FP, **(H if lying else dict(refpos=(1.1, -0.6), valpos=(1.1, 0.6))), **kw)


def cp(ref, value, x, y, lying=False, **kw):
    place(ref, "Device:C_Polarized", value, x, y, fp=CP_FP,
          **(H if lying else dict(refpos=(1.1, -0.6), valpos=(1.1, 0.6))), **kw)


# --- Power ------------------------------------------------------------------------------------------------------------
box(6, 8, 76, 29, "Power: 9 V centre-negative, or USB")
place("J3", "Connector:Barrel_Jack", "9V DC", 12, 20, mirror="x", fp="Connector_BarrelJack:BarrelJack_Horizontal",
      refpos=(-1.6, -3.4), valpos=(-1.6, 3.2))
place("D1", "Diode:1N5817", "1N5817", 18.5, 19, rot=180, fp="Diode_THT:D_DO-41_SOD81_P10.16mm_Horizontal",
      refpos=(0, -1.4), valpos=(0, 1.4), just=None)
wire("J3.2", "D1.2")
wire("J3.1", (16, 21))
power("GND", (16, 21))
cp("C1", "47u 25V", 23, 20.5)
c("C2", "100n", 28, 20.5)
place("U2", "Regulator_Linear:L7805", "L7805", 33, 19, fp="Package_TO_SOT_THT:TO-220-3_Vertical", refpos=(0, -2.6),
      valpos=(0, -1.6), just=None)
wire("D1.1", "C1.1", "C2.1", "U2.1")
wire((23, 17), "C1.1")
power("+9V", (23, 17))
power("PWR_FLAG", "C2.1")
cp("C3", "10u", 39, 20.5)
c("C4", "100n", 43, 20.5)
wire("U2.3", "C3.1", "C4.1")
wire((39, 17), "C3.1")
power("+5V", (39, 17))
place("D2", "Diode:1N5817", "1N5817", 47.5, 19, rot=180, fp="Diode_THT:D_DO-41_SOD81_P10.16mm_Horizontal",
      refpos=(0, -1.4), valpos=(0, 1.4), just=None)
wire("C4.1", "D2.2")
wire("D2.1", (51, 19), (55, 19))
power("PWR_FLAG", (51, 19))
label("VSYS", 55, 19, 180)
for ref in ("C1.2", "C2.2", "U2.2", "C3.2", "C4.2"):
    power("GND", ref)
power("+3V3", (57, 17))
r("R1", "10", 59.5, 19, lying=True)
wire((57, 17), (57, 19), "R1.1")
cp("C5", "47u", 62, 20.5)
c("C6", "100n", 65, 20.5)
wire("R1.2", "C5.1", "C6.1", (70, 19), (70, 20))
wire((65, 17), "C6.1")
power("+3.3VA", (65, 17))
power("PWR_FLAG", "C5.1")
place("U1", "Amplifier_Operational:MCP6002-xP", "MCP6002-I/P", 71, 23, unit=3, fp="Package_DIP:DIP-8_W7.62mm_Socket",
      refpos=(-0.4, -0.6), valpos=(-0.6, 0.8))
for ref in ("C5.2", "C6.2", "U1.4"):
    power("GND", ref)

# --- Pico -------------------------------------------------------------------------------------------------------------
box(79, 8, 126, 54, "Raspberry Pi Pico or Pico W")
place("A1", "MCU_Module:RaspberryPi_Pico", "Raspberry Pi Pico or Pico W", 103, 33, fp="Module:RaspberryPi_Pico_Common_SMD",
      refpos=(6.5, 12.5), valpos=(6.5, 13.5))
wire("A1.39", (101, 16), (98, 16))
label("VSYS", 98, 16)
power("+3V3", "A1.36")
power("GND", "A1.3")
for pin, name in {"9": "PWM_OUT", "14": "FOOTSWITCH", "15": "PROGRAM",
                  "16": "RELAY", "17": "LED"}.items():
    x, y = pin_at[f"A1.{pin}"]
    wire(f"A1.{pin}", (x - 5, y))
    label(name, x - 5, y)
for pin, name in {"31": "GUITAR_ADC", "32": "KNOB_A",
                  "34": "KNOB_B"}.items():
    x, y = pin_at[f"A1.{pin}"]
    wire(f"A1.{pin}", (x + 5.5, y))
    label(name, x + 5.5, y, 180)
wire("A1.33", (114, 42), (114, 43))
power("GND", (114, 43))
no_connect(*[f"A1.{n}" for n in (1, 2, 4, 5, 6, 7, 10, 11, 12, 19, 20, 21, 22, 24, 25, 26, 27, 29, 30, 35, 37, 40)])

# --- Guitar input -----------------------------------------------------------------------------------------------------
box(6, 32, 76, 58.5, "Guitar input: 1.1 M, gain 1 to 5.5, 16 kHz low-pass")
label("FX_IN", 8, 41)
r("R4", "2.2M", 13, 42.5)
c("C8", "22n", 16.5, 41, lying=True)
wire((8, 41), "R4.1", "C8.1")
r("R5", "2.2M", 20, 39.5)
r("R6", "10k", 23.5, 41, lying=True)
wire("C8.2", "R5.2", "R6.1")
wire("R5.1", (20, 37))
label("VREF", 20, 37)
place("U1", "Amplifier_Operational:MCP6002-xP", "MCP6002-I/P", 30, 42, unit=1, fp="Package_DIP:DIP-8_W7.62mm_Socket",
      refpos=(0, -2.6), valpos=(0, -1.8))
wire("R6.2", "U1.3")
wire("U1.2", (26, 43), (26, 47))
place("RV3", "Device:R_Potentiometer_Trim", "100k GAIN", 30, 47, rot=90, fp=TRIM_FP, refpos=(-1.6, -1.2),
      valpos=(0, 1.2), just=None)
wire((26, 47), "RV3.1")
wire("RV3.3", (34, 47), (34, 42), "U1.1")
wire("RV3.2", (34, 45.5))
c("C9", "47p", 30, 50.5, lying=True)
wire((26, 47), (26, 50.5), "C9.1")
wire("C9.2", (34, 50.5), (34, 47))
r("R7", "22k", 22, 52)
c("C10", "1u", 22, 55)
wire((26, 50.5), "R7.1")
r("R8", "1k", 37.5, 42, lying=True)
c("C11", "10n", 41, 43.5)
wire((34, 42), "R8.1")
wire("R8.2", "C11.1", (47, 42))
label("GUITAR_ADC", 47, 42, 180)
r("R2", "100k", 58, 40.5)
r("R3", "100k", 58, 43.5)
cp("C7", "10u", 63, 43.5)
power("+3.3VA", "R2.1")
wire("R3.1", "C7.1", (68, 42))
label("VREF", 68, 42, 180)
for ref in ("R4.2", "C10.2", "C11.2", "R3.2", "C7.2"):
    power("GND", ref)

# --- Output -----------------------------------------------------------------------------------------------------------
box(6, 60, 76, 79, "Output: 50 kHz PWM carrier filter and level")
label("PWM_OUT", 8, 70)
r("R9", "1k", 14.5, 70, lying=True)
wire((8, 70), "R9.1")
c("C12", "10n", 18, 71.5)
r("R10", "10k", 22.5, 70, lying=True)
wire("R9.2", "C12.1", "R10.1")
r("R11", "10k", 28.5, 70, lying=True)
wire("R10.2", "R11.1")
c("C14", "1n", 32, 71.5)
place("U1", "Amplifier_Operational:MCP6002-xP", "MCP6002-I/P", 40, 71, unit=2, fp="Package_DIP:DIP-8_W7.62mm_Socket",
      refpos=(0, -2.6), valpos=(0, -1.8))
wire("R11.2", "C14.1", "U1.5")
wire("U1.6", (37, 74), (44, 74), (44, 71), "U1.7")
c("C13", "2.2n", 34, 66, lying=True)
wire((25, 70), (25, 66), "C13.1")
wire("C13.2", (44, 66), (44, 71))
cp("C15", "10u", 47.5, 71, lying=True)
wire((44, 71), "C15.1")
place("RV4", "Device:R_Potentiometer_Trim", "10k LEVEL", 53, 72.5, mirror="x", fp=TRIM_FP, refpos=(-1.2, -0.6),
      valpos=(-1.2, 0.6), just="right")
wire("C15.2", "RV4.3")
wire("RV4.2", (60, 72.5))
label("FX_OUT", 60, 72.5, 180)
for ref in ("C12.2", "C14.2", "RV4.1"):
    power("GND", ref)

# --- Bypass -----------------------------------------------------------------------------------------------------------
box(6, 82, 76, 111, "True bypass: relay released = guitar straight to amp, also without power")
place("K1", "Relay:EC2-5NU", "EC2-5NU", 34, 96, fp="Relay_THT:Relay_DPDT_Kemet_EC2_NU", refpos=(7, -0.5), valpos=(7, 0.6))
place("D3", "Diode:1N4148", "1N4148", 24, 96, rot=270, fp="Diode_THT:D_DO-35_SOD27_P7.62mm_Horizontal",
      refpos=(-1, -0.6), valpos=(-1, 0.6), just="right")
wire("D3.1", (24, 91), (30, 91), "K1.1")
wire((24, 91), (20, 91))
label("VSYS", 20, 91)
place("Q1", "Transistor_BJT:2N3904", "2N3904", 29, 104, fp="Package_TO_SOT_THT:TO-92_Inline", refpos=(1.6, -0.5),
      valpos=(1.6, 0.6))
wire("D3.2", (24, 101), (30, 101), "K1.12")
wire((30, 101), "Q1.3")
r("R12", "1k", 22.5, 104, lying=True)
r("R13", "10k", 18, 105.5)
wire("R12.2", "Q1.2")
wire((12, 104), "R13.1", "R12.1")
label("RELAY", 12, 104)
power("GND", "R13.2")
power("GND", "Q1.1")
wire("K1.3", (33, 87), (37, 87), "K1.10")
wire("K1.5", (35, 92))
label("FX_IN", 35, 92, 90)
wire("K1.8", (39, 92))
label("FX_OUT", 39, 92, 90)
wire("K1.4", (34, 101))
label("IN_JACK", 34, 101, 270)
wire("K1.9", (38, 101))
label("OUT_JACK", 38, 101, 270)
for ref, value, y, net in (("J1", "GUITAR IN", 92, "IN_JACK"), ("J2", "AMP OUT", 98, "OUT_JACK")):
    place(ref, "Connector_Generic:Conn_01x02", value, 64, y, fp=XH_FP, refpos=(1, 0), valpos=(1, 1))
    wire(f"{ref}.1", (55, y))
    label(net, 55, y)
    wire(f"{ref}.2", (60, y + 1), (60, y + 2))
    power("GND", (60, y + 2))
text("6.35 mm jacks in the enclosure, on shielded cable:\\n1 = tip, 2 = sleeve. On the guitar jack, join the\\nswitch lug of the tip to the sleeve: silent when unplugged.", 52, 104)

# --- Controls ---------------------------------------------------------------------------------------------------------
box(79, 60, 122, 98, "Controls")
for ref, cap, x, net, name in (("RV1", "C16", 88, "KNOB_A", "10k A"), ("RV2", "C17", 107, "KNOB_B", "10k B")):
    place(ref, "Device:R_Potentiometer", name, x, 70, mirror="x", fp=POT_FP, refpos=(-1.2, -0.6), valpos=(-1.2, 0.6),
          just="right")
    c(cap, "100n", x + 4, 71.5)
    wire(f"{ref}.2", f"{cap}.1", (x + 9, 70))
    label(net, x + 9, 70, 180)
    power("+3.3VA", f"{ref}.3")
    power("GND", f"{ref}.1")
    power("GND", f"{cap}.2")
place("SW1", "Switch:SW_Push", "PROGRAM", 91, 82, fp="Button_Switch_THT:SW_PUSH_6mm", refpos=(0, -2), valpos=(0, 1), just=None)
wire("SW1.1", (83, 82))
label("PROGRAM", 83, 82)
wire("SW1.2", (95, 82), (95, 83))
power("GND", (95, 83))
place("J4", "Connector_Generic:Conn_01x02", "FOOTSWITCH", 112, 82, fp=XH_FP, refpos=(1, 0), valpos=(1, 1))
wire("J4.1", (103, 82))
label("FOOTSWITCH", 103, 82)
wire("J4.2", (108, 83), (108, 84))
power("GND", (108, 84))
r("R14", "1k", 90, 91, lying=True)
place("D4", "Device:LED", "STATUS", 95.5, 91, rot=180, fp="LED_THT:LED_D5.0mm", refpos=(0, -1.6), valpos=(0, 1.6), just=None)
wire((83, 91), "R14.1")
label("LED", 83, 91)
wire("R14.2", "D4.2")
wire("D4.1", (99, 91), (99, 92))
power("GND", (99, 92))

box(125, 60, 158, 78, "Mounting")
for i in range(4):
    place(f"H{i + 1}", "Mechanical:MountingHole", "M3", 129 + 7 * i, 69, fp="MountingHole:MountingHole_3.2mm_M3",
          refpos=(0, -1.6), valpos=(0, 1.6), just=None)

# --- Write ------------------------------------------------------------------------------------------------------------
ends = {}
for a, b in wires:
    for p in (a, b):
        ends[p] = ends.get(p, 0) + 1
for p, _ in pin_points:
    ends[p] = ends.get(p, 0) + 1


def inside(p, a, b):
    return p not in (a, b) and min(a[0], b[0]) <= p[0] <= max(a[0], b[0]) and min(a[1], b[1]) <= p[1] <= max(a[1], b[1]) \
        and (a[0] == b[0] == p[0] or a[1] == b[1] == p[1])


for p, n in sorted(ends.items()):
    through = sum(inside(p, a, b) for a, b in wires)
    if n + 2 * through >= 3:
        items.append(["junction", ["at", mm(p[0]), mm(p[1])], ["diameter", 0], ["color", 0, 0, 0, 0], uid()])
for a, b in wires:
    items.append(["wire", ["pts", ["xy", mm(a[0]), mm(a[1])], ["xy", mm(b[0]), mm(b[1])]],
                  ["stroke", ["width", 0], ["type", "default"]], uid()])

sheet = ["kicad_sch", ["version", "20250610"], ["generator", Q("eeschema")], ["generator_version", Q("9.99")],
         ["uuid", Q(root_uuid)], ["paper", Q("A3")],
         ["title_block", ["title", Q("Pisante guitar pedal")], ["date", Q("2026-12-27")], ["rev", Q("2")],
          ["comment", 1, Q("PedalAdcPwm firmware: guitar GP26, output GP6")]],
         ["lib_symbols"] + list(lib_symbols.values())] + items + \
        [["sheet_instances", ["path", Q("/"), ["page", Q("1")]]], ["embedded_fonts", "no"]]
open(OUT, "w", encoding="utf8").write(dump(sheet) + "\n")
print(f"{OUT}: {len(wires)} wires")
